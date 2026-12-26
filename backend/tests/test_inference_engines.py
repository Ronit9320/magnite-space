"""Inference engines: context size, token counts, finish reasons and server failures.

Ollama and vLLM are stand-in HTTP servers with the request and response shapes of the real ones.
"""
import asyncio
import json
import os
import signal
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

import test_regressions as fixtures
from backend.inference import gguf
from backend.inference.context import strip_thinking
from backend.inference.engines import ollama, vllm
from backend.inference.engines.base import estimate_tokens, trained_context
from backend.inference.engines.llamacpp import LlamaCppEngine
from backend.inference.engines.remote import server_message
from backend.inference.schemas import ChatMessage

STANDIN = Path(__file__).with_name("standin_vllm.py")


def user(text):
    return [ChatMessage(role="user", content=text)]


def collect(stream):
    async def run():
        return "".join([part async for part in stream])
    return asyncio.run(run())


class FakeOllama:
    """/api/show, /api/chat, /api/generate and /api/version of an Ollama service."""

    def __init__(self, show, events=()):
        self.show, self.events, self.requests = show, list(events), []
        outer = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def send(self, status, lines):
                self.send_response(status)
                self.end_headers()
                for line in lines:
                    self.wfile.write(json.dumps(line).encode() + b"\n")

            def do_GET(self):
                self.send(200, [{"version": "0.13.0"}])

            def do_POST(self):
                body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                outer.requests.append((self.path, body))
                if self.path == "/api/show":
                    if outer.show is None:
                        return self.send(404, [{"error": f"model '{body['model']}' not found"}])
                    return self.send(200, [outer.show])
                self.send(200, outer.events or [{"done": True, "done_reason": "stop"}])

        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.url = f"http://127.0.0.1:{self.server.server_port}"
        threading.Thread(target=self.server.serve_forever, args=(0.02,), daemon=True).start()

    def stop(self):
        self.server.shutdown()
        self.server.server_close()

    def last(self, path):
        return [body for route, body in self.requests if route == path][-1]


def shown(context=40960, **extra):
    return {"model_info": {"general.architecture": "qwen3", "qwen3.context_length": context}, **extra}


class OllamaTests(unittest.TestCase):
    def serve(self, show, events=()):
        server = FakeOllama(show, events)
        self.addCleanup(server.stop)
        self.enterContext(patch.object(ollama, "OLLAMA_HOST", server.url))
        return server

    def loaded(self, show, events=(), size=0):
        server = self.serve(show, events)
        engine = ollama.OllamaEngine("m", context_size=size)
        engine.load()
        return server, engine

    def test_context_size_comes_from_the_setting_then_the_service_then_the_model_file(self):
        cases = [
            (shown(), 0, 8192),                                                    # nothing set: a usable default
            (shown(), 32768, 32768),                                               # Settings
            (shown(4096), 32768, 4096),                                            # never more than it was trained for
            (shown(2048), 0, 2048),
            (shown(serving_context_length=16384), 0, 16384),                       # OLLAMA_CONTEXT_LENGTH or num_ctx
            (shown(parameters='stop   "<|x|>"\nnum_ctx                        12000'), 0, 12000),  # older service
            (shown(serving_context_length=16384), 4096, 4096),
            ({"model_info": {}}, 0, 8192),                                         # unknown model maximum
            (shown(262144, remote_model="big:cloud"), 0, 262144),                  # cloud model
        ]
        for show, size, expected in cases:
            with self.subTest(show=show, size=size):
                _, engine = self.loaded(show, size=size)
                self.assertEqual(engine.context_size(), expected)

    def test_the_context_is_sent_and_nothing_is_cut_silently(self):
        server, engine = self.loaded(shown(), [{"message": {"content": "hi"}}, {"done": True, "done_reason": "stop"}])
        self.assertEqual(collect(engine.chat_stream(user("hello"), max_tokens=300)), "hi")
        body = server.last("/api/chat")
        self.assertEqual(body["options"]["num_ctx"], 8192)
        self.assertEqual(body["options"]["num_predict"], 300)
        self.assertEqual((body["truncate"], body["shift"]), (False, False))
        self.assertNotIn("think", body)
        self.assertEqual(body["messages"], [{"role": "user", "content": "hello"}])
        collect(engine.chat_stream(user("hello"), tool_mode=True))
        self.assertIs(server.last("/api/chat")["think"], False)

    def test_a_cloud_model_gets_no_num_ctx(self):
        server, engine = self.loaded(shown(remote_model="big:cloud"))
        collect(engine.chat_stream(user("x")))
        self.assertNotIn("num_ctx", server.last("/api/chat")["options"])

    def test_thinking_arrives_in_think_tags_before_the_answer(self):
        _, engine = self.loaded(shown(), [
            {"message": {"content": "", "thinking": "Let me "}}, {"message": {"content": "", "thinking": "see."}},
            {"message": {"content": "Four"}}, {"message": {"content": "."}}, {"done": True, "done_reason": "stop"}])
        text = collect(engine.chat_stream(user("2+2")))
        self.assertEqual(text, "<think>Let me see.</think>\n\nFour.")
        self.assertEqual(engine.finish_reason, "stop")
        self.assertEqual(strip_thinking(text), "Four.")

    def test_a_reply_that_ran_out_while_thinking_is_not_blank_and_says_length(self):
        _, engine = self.loaded(shown(), [{"message": {"content": "", "thinking": "Hmm"}},
                                          {"message": {"content": ""}, "done": True, "done_reason": "length"}])
        text = collect(engine.chat_stream(user("2+2")))
        self.assertEqual((text, engine.finish_reason), ("<think>Hmm", "length"))
        self.assertEqual(strip_thinking(text), "")

    def test_completions_read_their_own_fields(self):
        _, engine = self.loaded(shown(), [{"response": "a"}, {"response": "b", "done": True, "done_reason": "length"}])
        self.assertEqual(collect(engine.complete_stream("x")), "ab")
        self.assertEqual(engine.finish_reason, "length")

    def test_missing_model_and_stopped_service_are_explained(self):
        self.serve(None)
        with self.assertRaisesRegex(RuntimeError, "does not have the model 'm'.*ollama pull m"):
            ollama.OllamaEngine("m").load()
        with patch.object(ollama, "OLLAMA_HOST", "http://127.0.0.1:9"):
            with self.assertRaisesRegex(RuntimeError, "Start Ollama"):
                ollama.OllamaEngine("m").load()

    def test_a_reply_that_just_stops_is_an_error(self):
        _, engine = self.loaded(shown(), [{"message": {"content": "half an"}}])
        with self.assertRaisesRegex(RuntimeError, "before the reply was finished"):
            collect(engine.chat_stream(user("x")))

    def test_a_service_error_keeps_its_own_words(self):
        _, engine = self.loaded(shown(), [{"error": "the input length exceeds the context length"}])
        with self.assertRaisesRegex(RuntimeError, "exceeds the context length"):
            collect(engine.chat_stream(user("x")))

    def test_another_model_loads_after_ollama_stopped(self):
        server, engine = self.loaded(shown())
        sup = fixtures.supervisor()
        sup._engine, sup.model_ref = engine, "m"
        server.stop()
        self.addCleanup(patch.stopall)
        patch.object(server, "stop", lambda: None).start()
        with self.assertLogs(ollama.logger, "WARNING"), \
                patch.object(sup, "make_engine", side_effect=lambda name, ref: fixtures.FakeEngine(ref)):
            sup.load_model("next", "torch")
        self.assertEqual(sup.model_ref, "next")
        self.assertTrue(sup.current_engine().loaded)

    def test_status_lists_ollama_only_while_it_runs(self):
        sup = fixtures.supervisor()
        for url, running in ((None, True), ("http://127.0.0.1:9", False)):
            with patch.object(ollama, "OLLAMA_HOST", url or self.serve(shown()) and ollama.OLLAMA_HOST), \
                    patch.object(ollama, "_probed", (float("-inf"), False)):
                info = next(e for e in sup.available_engines() if e.name == "ollama")
                self.assertEqual((info.available, info.detail), (running, "Running" if running else "Not running"))


@unittest.skipIf(os.name == "nt", "vLLM does not run on Windows")
class VllmTests(unittest.TestCase):
    def setUp(self):
        self.home = self.enterContext(tempfile.TemporaryDirectory())
        self.enterContext(patch.object(vllm, "app_home", return_value=self.home))
        self.pids = Path(self.home) / "pids"

    def start(self, max_len=32768, **options):
        engine = vllm.VllmEngine("m", **options)
        self.addCleanup(engine.unload)
        with patch.object(engine, "command", lambda: [
                sys.executable, str(STANDIN), str(engine.port), json.dumps(max_len), str(self.pids)]):
            engine.load()
        return engine

    def assertGone(self, seconds=15):
        deadline = time.monotonic() + seconds
        alive = [int(pid) for pid in self.pids.read_text().split()]
        while alive and time.monotonic() < deadline:
            for pid in list(alive):
                try:
                    os.kill(pid, 0)
                except ProcessLookupError:
                    alive.remove(pid)
            time.sleep(0.05)
        self.assertEqual(alive, [], "vLLM processes still running")

    def test_context_and_token_counts_come_from_the_server(self):
        engine = self.start()
        self.assertEqual(engine.context_size(), 32768)
        self.assertEqual(engine.count_tokens("one two three"), 3)
        self.assertEqual(engine.count_messages(user("one two three")), 7)
        self.assertFalse(engine.estimates_tokens)

    def test_an_old_server_without_these_still_gets_sensible_values(self):
        model = Path(self.home) / "model"
        model.mkdir()
        (model / "config.json").write_text(json.dumps({"text_config": {"max_position_embeddings": 131072}}))
        engine = self.start(max_len=None)
        self.assertEqual(engine.context_size(), 2048)
        self.assertEqual(engine.count_tokens("hello world"), 2)   # estimated
        self.assertTrue(engine.estimates_tokens)
        engine.model_ref = str(model)
        self.assertEqual(engine._served_context(SimpleNamespace(json=lambda: {"data": [{}]})), 131072)

    def test_replies_carry_why_they_ended(self):
        engine = self.start()
        self.assertEqual(collect(engine.chat_stream(user("hi"))), "hello there")
        self.assertEqual(engine.finish_reason, "stop")
        collect(engine.chat_stream(user("long")))
        self.assertEqual(engine.finish_reason, "length")

    def test_a_refusal_keeps_vllms_reason(self):
        with self.assertRaisesRegex(RuntimeError, "max_tokens is too large"):
            collect(self.start().chat_stream(user("refuse")))

    def test_a_crash_is_reported_and_the_model_is_no_longer_loaded(self):
        engine = self.start()
        sup = fixtures.supervisor()
        sup._engine, sup.model_ref = engine, "m"
        self.assertEqual(sup.status().loaded_model, "m")
        with self.assertRaisesRegex(RuntimeError, "stopped unexpectedly.*vllm.log"):
            collect(sup.chat_stream(user("crash")))
        self.assertIsNone(sup.status().loaded_model)
        self.assertIsNone(sup.status().engine)
        with self.assertRaisesRegex(RuntimeError, "stopped unexpectedly"):
            sup.current_engine()
        self.assertIsNone(sup._snapshot())   # A failed load never tries to bring a dead server back.
        self.assertGone()

    def test_unload_stops_the_server_and_its_workers(self):
        self.start().unload()
        self.assertGone()

    def test_the_server_outlives_the_thread_that_started_it(self):
        engines = []
        thread = threading.Thread(target=lambda: engines.append(self.start()))
        thread.start()
        thread.join()
        time.sleep(0.5)
        self.assertEqual(collect(engines[0].chat_stream(user("hi"))), "hello there")

    def test_a_killed_backend_takes_the_server_with_it(self):
        script = (
            "import os, sys, signal\n"
            "from unittest.mock import patch\n"
            "from backend.inference.engines import vllm\n"
            f"vllm.app_home = lambda: {self.home!r}\n"
            "engine = vllm.VllmEngine('m')\n"
            f"engine.command = lambda: [sys.executable, {str(STANDIN)!r}, str(engine.port), '4096', {str(self.pids)!r}]\n"
            "engine.load()\n"
            "os.kill(os.getpid(), signal.SIGKILL)\n")
        source = str(Path(vllm.__file__).parents[3])
        code = subprocess.run([sys.executable, "-c", script], env={**os.environ, "PYTHONPATH": source},
                              timeout=60).returncode
        self.assertEqual(code, -signal.SIGKILL)
        self.assertGone()

    def test_the_guard_passes_on_the_exit_code_while_the_pipe_is_open(self):
        guard = Path(vllm.__file__).with_name("vllm_guard.py")
        process = subprocess.Popen([sys.executable, str(guard), sys.executable, "-c", "raise SystemExit(3)"],
                                   stdin=subprocess.PIPE, stderr=subprocess.PIPE)
        self.addCleanup(process.stderr.close)
        self.addCleanup(process.stdin.close)
        self.assertEqual(process.wait(30), 3)     # Not an abort: nobody closed the pipe first.
        self.assertEqual(process.stderr.read(), b"")

    def test_a_failed_start_points_to_the_log(self):
        engine = vllm.VllmEngine("m")
        with patch.object(engine, "command", lambda: [sys.executable, "-c", "raise SystemExit(3)"]), \
                self.assertRaisesRegex(RuntimeError, "vllm.log"):
            engine.load()
        self.assertFalse(engine.loaded)

    def test_command_line_per_version_and_setting(self):
        def command(version, size=0, ref="m"):
            with patch.object(vllm, "vllm_version", return_value=version):
                return vllm.VllmEngine(ref, port=1, context_size=size).command()[2:]
        self.assertEqual(command((0, 35))[:3], ["vllm.entrypoints.cli.main", "serve", "m"])
        self.assertEqual(command((0, 35))[-2:], ["--max-model-len", "auto"])
        self.assertEqual(command((0, 35), 16384)[-2:], ["--max-model-len", "16384"])
        self.assertEqual(command((0, 13))[:3], ["vllm.entrypoints.openai.api_server", "--model", "m"])
        self.assertNotIn("--max-model-len", command((0, 13)))
        (Path(self.home) / "config.json").write_text('{"max_position_embeddings": 4096}')
        self.assertEqual(command((0, 35), 16384, self.home)[-1], "4096")

    def test_availability_does_not_need_a_python_command_on_path(self):
        with patch.dict(os.environ, {"PATH": ""}), patch("importlib.util.find_spec", return_value=object()):
            self.assertTrue(vllm.VllmEngine.is_available())


class GgufPlacementTests(unittest.TestCase):
    INFO = gguf.GgufInfo(context=32768, template="", architecture="llama", layers=32, width=4096, heads=32, kv_heads=8)
    GIB = 1024**3

    def test_layers_follow_the_free_gpu_memory(self):
        weights = 4 * self.GIB
        self.assertEqual(gguf.layers_that_fit(self.INFO, weights, 8192, 24 * self.GIB), -1)
        some = gguf.layers_that_fit(self.INFO, weights, 8192, 3 * self.GIB)
        self.assertTrue(0 < some < 32, some)
        # A longer context leaves room for fewer layers.
        self.assertLess(gguf.layers_that_fit(self.INFO, weights, 32768, 3 * self.GIB), some)
        self.assertEqual(gguf.layers_that_fit(self.INFO, weights, 8192, 0), 0)
        self.assertEqual(gguf.layers_that_fit(gguf.GgufInfo(2048, "", ""), weights, 8192, 2 * self.GIB), 0)

    def test_split_models_count_every_part(self):
        with tempfile.TemporaryDirectory() as folder:
            for number in (1, 2, 3):
                (Path(folder) / f"m-0000{number}-of-00003.gguf").write_bytes(b"x" * number)
            self.assertEqual(gguf.weights_bytes(f"{folder}/m-00001-of-00003.gguf"), 6)

    def test_falls_back_to_the_processor_when_the_gpu_cannot_hold_it(self):
        engine = LlamaCppEngine("m.gguf", fit_gpu=True)
        engine.n_gpu_layers = 12
        tried = []

        def factory(n_gpu_layers, **options):
            tried.append(n_gpu_layers)
            if n_gpu_layers:
                raise ValueError("Failed to create llama_context")
            return "model"
        self.assertEqual(engine._create(factory, "m.gguf"), "model")
        self.assertEqual((tried, engine.n_gpu_layers), ([12, 0], 0))
        with self.assertRaisesRegex(RuntimeError, "8,192-token context.*Context size"):
            engine._create(lambda **options: (_ for _ in ()).throw(ValueError("no")), "m.gguf")


class ContextHelpersTests(unittest.TestCase):
    def test_nested_text_configs_are_read(self):
        nested = SimpleNamespace(max_position_embeddings=131072)
        gemma = SimpleNamespace(get_text_config=lambda decoder=None: nested)
        self.assertEqual(trained_context(gemma), 131072)
        self.assertEqual(trained_context(SimpleNamespace(max_position_embeddings=40960)), 40960)
        self.assertEqual(trained_context({"text_config": {"max_position_embeddings": 8192}}), 8192)
        self.assertIsNone(trained_context({"model_type": "x"}))

    def test_real_gemma_config(self):
        try:
            from transformers import Gemma3Config
        except ImportError:
            self.skipTest("transformers is not installed")
        self.assertEqual(trained_context(Gemma3Config()), 131072)

    def test_estimates_are_close_for_english_and_never_a_byte_count(self):
        english = "The quick brown fox jumps over the lazy dog, then rests in the shade. " * 20
        self.assertTrue(len(english) / 5 < estimate_tokens(english) < len(english) / 3)
        hindi = "भारत एक विशाल देश है " * 30
        self.assertLess(estimate_tokens(hindi), len(hindi.encode()) / 1.5)
        self.assertEqual(estimate_tokens(""), 0)

    def test_server_messages(self):
        self.assertEqual(server_message(b'{"error": "a"}'), "a")
        self.assertEqual(server_message(b'{"error": {"message": "b"}}'), "b")
        self.assertEqual(server_message(b'{"object": "error", "message": "c"}'), "c")
        for body in (b"<html>", b"[]", b'{"error": null}', b"{}"):
            self.assertEqual(server_message(body), "")


class RouteTests(unittest.IsolatedAsyncioTestCase):
    asyncSetUp = fixtures.ApiTests.asyncSetUp
    asyncTearDown = fixtures.ApiTests.asyncTearDown

    class CutOff(fixtures.FakeEngine):
        async def chat_stream(self, messages, **kwargs):
            yield "half an"
            self.finish_reason = "length"

    async def test_a_cut_off_reply_says_so_in_both_response_shapes(self):
        self.sup._engine = self.CutOff("test")
        body = {"messages": [{"role": "user", "content": "x"}], "max_tokens": 8}
        reply = await self.client.post("/inference/chat", json={**body, "stream": False})
        self.assertEqual(reply.json()["choices"][0]["finish_reason"], "length")
        reply = await self.client.post("/inference/chat", json=body)
        self.assertIn('"done": true, "finish_reason": "length"', reply.text)
        self.sup._engine = fixtures.FakeEngine("test")   # An engine that does not say: a normal end.
        reply = await self.client.post("/inference/chat", json={**body, "stream": False})
        self.assertEqual(reply.json()["choices"][0]["finish_reason"], "stop")

    async def test_context_size_setting_reaches_every_engine_that_reserves_it(self):
        reply = await self.client.post("/inference/settings", json={"context_size": 16384})
        self.assertEqual(reply.json(), {"engine_override": 0, "context_size": 16384, "use_gpu": True})
        self.assertEqual(self.sup.make_engine("llamacpp", "m.gguf").n_ctx, 16384)
        self.assertEqual(self.sup.make_engine("ollama", "m").requested_context, 16384)
        self.assertEqual(self.sup.make_engine("vllm", "m").requested_context, 16384)
        # An older client that does not send it changes nothing.
        reply = await self.client.post("/inference/settings", json={"engine_override": 2})
        self.assertEqual(reply.json()["context_size"], 16384)
        await self.client.post("/inference/settings", json={"context_size": 0})
        self.assertEqual(self.sup.make_engine("llamacpp", "m.gguf").n_ctx, 8192)
        for bad in (-1, 100, 10**9, "x"):
            self.assertEqual((await self.client.post("/inference/settings", json={"context_size": bad})).status_code, 422)


if __name__ == "__main__":
    unittest.main()

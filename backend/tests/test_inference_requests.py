"""Inference request handling: loads keep the current model, the context meter race, bad characters and empty prompts."""
import json
import os
import tempfile
import threading
import time
import unittest
from pathlib import Path
from unittest.mock import MagicMock, patch

import test_regressions as fixtures

from backend.adapters.schemas import AdapterRecord
from backend.adapters.store import AdapterStore
from backend.inference.engines.base import EngineUnloaded
from backend.inference.engines.llamacpp import LlamaCppEngine
from backend.inference.engines.torch import TorchPeftEngine

from backend.routes import training as training_routes
from backend.training.datasets import DatasetStore
import asyncio



class Finding4LoadKeepsModel(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.sup = fixtures.supervisor()
        self.old = fixtures.FakeEngine("A")
        self.old.load()
        self.sup._engine, self.sup.model_ref = self.old, "A"
        self.built = []

    def tearDown(self):
        self.temp.cleanup()

    def make_engine(self, bad=None):
        def make(name, ref):
            self.built.append(ref)
            engine = fixtures.FakeEngine(ref)
            if ref == bad:
                engine.load = MagicMock(side_effect=RuntimeError("boom"))
            return engine
        return patch.object(self.sup, "make_engine", side_effect=make)

    def test_guarded_mutations_require_current_selection_and_library_id(self):
        from backend.inference.schemas import ExpectedSelection
        from backend.inference.supervisor import ModelChanged

        expected = ExpectedSelection(loaded_model="A", engine="torch", active_adapter_id="changed")
        with self.assertRaises(ModelChanged):
            self.sup.unload(expected)
        with self.assertRaises(ModelChanged):
            self.sup.load_model("local:a", expected=expected)
        expected.active_adapter_id = None
        with self.assertRaisesRegex(ValueError, "Library"):
            self.sup.load_model("org/unknown", expected=expected)
        self.assertTrue(self.old.loaded)
        self.sup.unload(expected)
        self.assertIsNone(self.sup.status().loaded_model)

    def test_missing_path_keeps_the_old_model(self):
        with self.assertRaisesRegex(ValueError, "not found"):
            self.sup.load_model("/nonexistent/x.gguf", "llamacpp")
        self.assertIs(self.sup._engine, self.old)
        self.assertTrue(self.old.loaded)
        self.assertEqual(self.sup.status().loaded_model, "A")

    def test_bad_gguf_files_are_rejected_before_unloading(self):
        for name, content in (("empty.gguf", b""), ("text.gguf", b"this is not a model")):
            path = os.path.join(self.temp.name, name)
            with open(path, "wb") as f:
                f.write(content)
            with self.assertRaisesRegex(ValueError, "GGUF"):
                self.sup.load_model(path, "llamacpp")
            self.assertIs(self.sup._engine, self.old, name)

    def test_real_gguf_header_is_accepted(self):
        path = os.path.join(self.temp.name, "ok.gguf")
        with open(path, "wb") as f:
            f.write(b"GGUF" + b"\x00" * 16)
        with self.make_engine():
            self.sup.load_model(path, "llamacpp")
        self.assertEqual(self.sup._engine.model_ref, path)

    def test_load_failure_restores_the_previous_model(self):
        with self.make_engine(bad="B"):
            with self.assertRaisesRegex(RuntimeError, "boom"):
                self.sup.load_model("B", "torch")
        self.assertEqual(self.sup.status().loaded_model, "A")
        self.assertEqual(self.sup._engine.model_ref, "A")
        self.assertTrue(self.sup._engine.loaded)
        self.assertEqual(self.built, ["B", "A"])

    def test_failed_load_with_nothing_loaded_stays_empty(self):
        self.sup._engine = None
        with self.make_engine(bad="B"):
            with self.assertRaisesRegex(RuntimeError, "boom"):
                self.sup.load_model("B", "torch")
        self.assertIsNone(self.sup._engine)
        self.assertEqual(self.built, ["B"])

    def adapter(self):
        rec = AdapterRecord(id="ad", name="ad", base_model=self.temp.name, path=self.temp.name, status="ready")  # a local dir: resolves offline
        store = AdapterStore(os.path.join(self.temp.name, "adapters.db"))
        store.upsert(rec)
        self.sup.set_adapter_store(store)
        return rec

    def test_adapter_load_failure_restores_the_previous_model(self):
        self.adapter()
        def torch_engine(ref, adapter=None):
            engine = fixtures.FakeEngine(ref)
            if adapter:
                engine.load = MagicMock(side_effect=RuntimeError("adapter boom"))
            return engine
        with patch("backend.inference.supervisor.TorchPeftEngine", side_effect=torch_engine), self.make_engine():
            with self.assertRaisesRegex(RuntimeError, "adapter boom"):
                self.sup.activate_adapter("ad")
        self.assertEqual(self.sup._engine.model_ref, "A")
        self.assertIsNone(self.sup.active_adapter)

    def test_failed_load_while_an_adapter_is_active_restores_the_adapter(self):
        rec = self.adapter()
        self.sup.active_adapter, self.sup.model_ref = rec, "base"
        adapter_calls = []
        def torch_engine(ref, adapter=None):
            adapter_calls.append((ref, adapter))
            return fixtures.FakeEngine(ref)
        with patch("backend.inference.supervisor.TorchPeftEngine", side_effect=torch_engine), self.make_engine(bad="B"):
            with self.assertRaisesRegex(RuntimeError, "boom"):
                self.sup.load_model("B", "torch")
        self.assertIs(self.sup.active_adapter, rec)
        self.assertEqual(adapter_calls, [("base", rec.path)])
        self.assertEqual(self.sup.model_ref, "base")


class Finding9MeterRace(unittest.IsolatedAsyncioTestCase):
    asyncSetUp = fixtures.ApiTests.asyncSetUp
    asyncTearDown = fixtures.ApiTests.asyncTearDown

    class FakeLlm:
        def tokenize(self, data):
            time.sleep(0.001)
            return list(data)

    def test_llamacpp_count_after_unload_is_engine_unloaded(self):
        engine = LlamaCppEngine("x")
        engine._llm = self.FakeLlm()
        self.assertEqual(engine.count_tokens("abc"), 3)
        engine.unload()
        with self.assertRaises(EngineUnloaded):
            engine.count_tokens("abc")

    def test_torch_count_after_unload_is_engine_unloaded(self):
        engine = TorchPeftEngine("x")
        with self.assertRaises(EngineUnloaded):
            engine.count_tokens("abc")
        with self.assertRaises(EngineUnloaded):
            engine.context_size()

    def test_counting_while_unloading_never_raises_attribute_error(self):
        engine = LlamaCppEngine("x")
        engine._llm = self.FakeLlm()
        stop, outcomes = threading.Event(), set()

        def count():
            while not stop.is_set():
                try:
                    engine.count_tokens("hello")
                    outcomes.add("ok")
                except EngineUnloaded:
                    outcomes.add("unloaded")
                except Exception as exc:  # AttributeError before the fix
                    outcomes.add(type(exc).__name__)
        threads = [threading.Thread(target=count) for _ in range(4)]
        for t in threads:
            t.start()
        for _ in range(150):
            engine.unload()
            time.sleep(0.0005)
            engine._llm = self.FakeLlm()   # a fresh load
            time.sleep(0.0005)
        stop.set()
        for t in threads:
            t.join()
        self.assertLessEqual(outcomes, {"ok", "unloaded"}, outcomes)

    async def test_route_answers_409_when_the_engine_is_gone_mid_count(self):
        self.sup._engine.count_messages = MagicMock(side_effect=EngineUnloaded("The model was unloaded"))
        response = await self.client.post("/inference/context-usage", json={
            "messages": [{"role": "user", "content": "hi"}], "max_tokens": 16})
        self.assertEqual(response.status_code, 409)
        self.assertIn("unloaded", response.json()["detail"])


class Finding10BadCharacters(unittest.IsolatedAsyncioTestCase):
    asyncSetUp = fixtures.ApiTests.asyncSetUp
    asyncTearDown = fixtures.ApiTests.asyncTearDown

    def raw(self, body):
        # httpx's json= cannot encode a lone surrogate; the JSON escape \\ud800 is what a client sends.
        return dict(content=json.dumps(body), headers={"content-type": "application/json"})

    def dataset_files(self):
        return sorted(p.name for p in (self.root / "datasets").iterdir() if p.suffix in (".jsonl", ".tmp"))

    def test_dataset_store_rejects_a_lone_surrogate_and_leaves_no_file(self):
        store = DatasetStore(str(self.root / "datasets"), str(self.root / "datasets.db"))
        for fmt, content in (("text", "a\ud800b"), ("jsonl", '{"text": "a\\ud800b"}')):
            with self.assertRaisesRegex(ValueError, "invalid character"):
                store.ingest_content("s", content, fmt=fmt)
        self.assertEqual(self.dataset_files(), [])
        record = store.ingest_content("ok", "fine line", fmt="text")
        self.assertEqual(self.dataset_files(), [Path(record.path).name])

    async def test_dataset_route_is_400_with_no_orphan_file(self):
        training_routes._training_setup()
        try:
            response = await self.client.post("/datasets/ingest", **self.raw({"name": "s", "format": "text", "content": "a\ud800b"}))
        finally:
            training_routes._get_manager().shutdown()
        self.assertEqual(response.status_code, 400)
        self.assertIn("invalid character", response.json()["detail"])
        self.assertEqual(self.dataset_files(), [])

    async def test_rag_route_names_the_problem_and_never_embeds(self):
        with patch("backend.routes.rag.embeddings.is_available", return_value=True), \
                patch("backend.routes.rag.embeddings.embed_documents", side_effect=AssertionError("must not embed")):
            response = await self.client.post("/rag/documents", **self.raw({"name": "s.txt", "kind": "txt", "content": "a\ud800b"}))
        self.assertEqual(response.status_code, 400, response.text)
        self.assertIn("invalid character", response.json()["detail"])


class Finding11EmptyPrompt(unittest.IsolatedAsyncioTestCase):
    asyncSetUp = fixtures.ApiTests.asyncSetUp
    asyncTearDown = fixtures.ApiTests.asyncTearDown

    async def test_busy_before_streaming(self):
        with self.sup.operation():
            for path, body in (("load", {"model": "test"}), ("adapter", {"adapter_id": "test"}),
                               ("unload", {}), ("completion", {"prompt": "hi"}), ("compact", {"messages": []}),
                               ("chat", {"messages": [{"role": "user", "content": "hi"}]})):
                with self.subTest(path=path):
                    response = await self.client.post("/inference/" + path, json=body)
                    self.assertEqual(response.status_code, 409)
                    self.assertEqual(response.json()["code"], "busy")

    async def test_unexpected_engine_failure_is_not_busy(self):
        with patch.object(self.sup, "current_engine", side_effect=RuntimeError("unexpected")):
            response = await self.client.post("/inference/completion", json={"prompt": "hi"})
            self.assertEqual(response.status_code, 500)
        with patch.object(self.sup, "load_model", side_effect=RuntimeError("unexpected")):
            response = await self.client.post("/inference/load", json={"model": "test"})
            self.assertEqual(response.status_code, 500)

    async def test_empty_and_blank_prompts_are_400_with_a_message(self):
        for prompt in ("", "   ", "\n\t"):
            response = await self.client.post("/inference/completion", json={"prompt": prompt, "stream": False})
            self.assertEqual(response.status_code, 400, (prompt, response.text))
            self.assertEqual(response.json()["detail"], "prompt must not be empty")

    async def test_a_real_prompt_still_completes(self):
        response = await self.client.post("/inference/completion", json={"prompt": "hello", "stream": False})
        self.assertEqual(response.status_code, 200, response.text)



class DisconnectTests(unittest.IsolatedAsyncioTestCase):
    async def test_disconnect_after_first_token_closes_and_releases(self):
        from backend.routes.inference import _response
        sup = fixtures.supervisor()
        closed = asyncio.Event()
        class Engine(fixtures.FakeEngine):
            async def complete_stream(self, *args, **kwargs):
                try:
                    yield 'first'
                    await asyncio.sleep(10)
                    yield 'unreachable'
                finally: closed.set()
        sup._engine = Engine('test')
        started = time.monotonic()
        class Request:
            async def is_disconnected(self): return time.monotonic()-started > .05
        result = await asyncio.wait_for(_response(sup.complete_stream('hi'), False, 'test', request=Request()), 2)
        self.assertEqual(result.status_code,499)
        self.assertTrue(closed.is_set())
        sup.unload()


class HttpDisconnectTests(unittest.TestCase):
    def test_dropped_nonstreaming_http_connection_releases_generation(self):
        import socket
        import uvicorn
        from fastapi import FastAPI
        from backend.routes import inference
        entered, closed = threading.Event(), threading.Event()
        class Engine(fixtures.FakeEngine):
            async def complete_stream(self, *args, **kwargs):
                try:
                    entered.set()
                    yield 'first'
                    await asyncio.sleep(10)
                    yield 'unreachable'
                finally: closed.set()
        sup = fixtures.supervisor()
        sup._engine = Engine('test')
        sup.model_ref = 'test'
        app = FastAPI()
        app.include_router(inference.router)
        listener = socket.socket()
        listener.bind(('127.0.0.1', 0))
        listener.listen()
        port = listener.getsockname()[1]
        server = uvicorn.Server(uvicorn.Config(app, log_level='error', lifespan='off'))
        worker = threading.Thread(target=server.run, kwargs={'sockets':[listener]}, daemon=True)
        with patch.object(inference, 'get_supervisor', return_value=sup):
            worker.start()
            try:
                deadline = time.monotonic()+5
                while not server.started and time.monotonic()<deadline: time.sleep(.01)
                self.assertTrue(server.started)
                body = json.dumps({'prompt':'hello', 'stream':False}).encode()
                with socket.create_connection(('127.0.0.1',port),timeout=5) as client:
                    client.sendall(b'POST /inference/completion HTTP/1.1\r\nHost: localhost\r\nContent-Type: application/json\r\nContent-Length: '+str(len(body)).encode()+b'\r\n\r\n'+body)
                    self.assertTrue(entered.wait(5))
                self.assertTrue(closed.wait(3), 'generation continued after the HTTP client disconnected')
                sup.unload()
            finally:
                server.should_exit = True
                worker.join(5)
                listener.close()
            self.assertFalse(worker.is_alive())


if __name__ == "__main__":
    unittest.main()


class LocalAdapterTests(unittest.TestCase):
    def test_offline_adapter_accepts_registered_bin_without_changing_blueprints(self):
        torch, transformers, peft = MagicMock(), MagicMock(), MagicMock()
        with patch.dict("sys.modules", torch=torch, transformers=transformers, peft=peft):
            engine = TorchPeftEngine("/registered", "/adapter", offline_only=True)
            engine.load()
            options = transformers.AutoModelForCausalLM.from_pretrained.call_args.kwargs
            self.assertTrue(options["local_files_only"])
            self.assertNotIn("use_safetensors", options)
            self.assertTrue(peft.PeftModel.from_pretrained.call_args.kwargs["local_files_only"])
            TorchPeftEngine("/blueprint", offline_only=True).load()
            self.assertTrue(transformers.AutoModelForCausalLM.from_pretrained.call_args.kwargs["use_safetensors"])

    def test_restore_registered_desktop_bin_offline(self):
        sup = fixtures.supervisor()
        sup.model_ref = "/registered"
        sup._engine = TorchPeftEngine(sup.model_ref)
        sup._engine.loaded_revision = "registered"
        previous = sup._snapshot()
        with patch.object(TorchPeftEngine, "load"):
            sup._restore(previous, offline=True)
        self.assertTrue(sup._engine.offline_only)
        self.assertFalse(sup._engine.safetensors_only)

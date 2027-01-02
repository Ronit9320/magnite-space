"""GGUF checkpoints in Blueprint Model and Reasoning nodes."""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

from threading import Event

from backend.adapters.schemas import AdapterRecord
from backend.blueprints.bindings import BindingResolver
from backend.blueprints.graph import Graph
from backend.blueprints.schemas import (
    AdapterSnapshot, Bindings, ModelNode, ModelSnapshot, Problems, ReasoningNode,
)
from backend.models.resolution import gguf_file


def write(path: Path, size: int) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(b"x" * size)
    return path


class Registry:
    def __init__(self, path: Path):
        self.record = SimpleNamespace(id="local:tiny", ref="tiny", name="Tiny", status="ready", source="local",
                                      path=str(path))

    def get_model(self, model_id):
        return self.record if model_id == self.record.id else None

    def list_synced(self, source):
        return [self.record] if source == self.record.source else []


def resolver(path: Path) -> BindingResolver:
    return BindingResolver(Registry(path), adapters=None, datasets=None)


class GgufResolutionTests(unittest.TestCase):
    def test_gguf_file_picks_smallest_and_skips_projectors(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            write(root / "b.gguf", 10)
            write(root / "a-mmproj.gguf", 1)
            write(root / "nested" / "c.gguf", 20)
            self.assertEqual(gguf_file(root), root / "b.gguf")
            self.assertEqual(gguf_file(root / "nested" / "c.gguf"), root / "nested" / "c.gguf")
            self.assertIsNone(gguf_file(root / "missing"))
            empty = root / "empty"
            empty.mkdir()
            self.assertIsNone(gguf_file(empty))

    def test_gguf_adapters_are_refused(self):
        record = AdapterRecord(id="a", name="a", base_model="tiny", path="/a", meta={"format": "gguf", "file": "x.gguf"})
        bindings = BindingResolver(Registry(Path("/x")), adapters=SimpleNamespace(get=lambda _: record), datasets=None)
        with self.assertRaisesRegex(ValueError, "^GGUF adapters work in Chat only.$"):
            bindings.adapter("a")

    def test_resolver_snapshots_gguf_models(self):
        with tempfile.TemporaryDirectory() as folder:
            weights = write(Path(folder) / "tiny-q4.gguf", 10)
            snapshot = resolver(Path(folder)).model("local:tiny")
            self.assertEqual(snapshot.format, "gguf")
            self.assertEqual(Path(snapshot.path), weights.resolve())

    def test_resolver_prefers_transformers_weights(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "config.json").write_text("{}")
            write(root / "model.safetensors", 10)
            write(root / "tiny.gguf", 10)
            snapshot = resolver(root).model("local:tiny")
            self.assertEqual(snapshot.format, "transformers")
            self.assertEqual(Path(snapshot.path), root.resolve())

    def test_resolver_names_both_formats_when_weights_are_missing(self):
        with tempfile.TemporaryDirectory() as folder:
            with self.assertRaisesRegex(ValueError, "Transformers or GGUF"):
                resolver(Path(folder)).model("local:tiny")


class GgufCheckpointRouteTests(unittest.TestCase):
    def routes(self, folder: Path, template: str):
        from backend.blueprints.runtime import GgufInfo
        from backend.routes import blueprints as routes

        runner = SimpleNamespace(resolver=resolver(folder))
        info = GgufInfo(context=4096, template=template, architecture="llama")
        self.enterContext(patch.object(routes, "blueprint_runner", return_value=runner))
        self.enterContext(patch.object(routes, "gguf_info", return_value=info))
        return routes

    def test_checkpoint_list_marks_gguf_and_thinking(self):
        with tempfile.TemporaryDirectory() as folder:
            write(Path(folder) / "tiny.gguf", 10)
            routes = self.routes(Path(folder), "{% if enable_thinking %}<think>{% endif %}")
            self.assertEqual(routes.blueprint_checkpoints(),
                             [{"id": "local:tiny", "name": "Tiny", "thinking": True, "format": "gguf",
                               "generates": True}])

    def test_checkpoint_detail_for_gguf_has_no_adapters(self):
        with tempfile.TemporaryDirectory() as folder:
            write(Path(folder) / "tiny.gguf", 10)
            routes = self.routes(Path(folder), "{{ messages }}")
            self.assertEqual(routes.blueprint_checkpoint("local:tiny"),
                             {"format": "gguf", "adapters": [], "reasoning": False, "context_tokens": 4096})



THINKING = "{% for m in messages %}{{ m.content }}{% endfor %}{% if enable_thinking %}<think>{% endif %}"
PLAIN = "{% for m in messages %}{{ m.content }}{% endfor %}"


class FakeLlama:
    """Stands in for llama_cpp.Llama: records completions and returns a fixed reply."""
    reply = ""
    template = PLAIN
    calls: list = []

    def __init__(self, model_path, **options):
        self.options = options
        self.metadata = {"general.architecture": "llama", "llama.context_length": "4096",
                         "tokenizer.chat_template": FakeLlama.template}
        self._model = SimpleNamespace(token_get_text=lambda token: "")

    def token_eos(self):
        return -1

    def token_bos(self):
        return -1

    def tokenize(self, data, *args, **kwargs):
        return list(data)

    def create_completion(self, **kwargs):
        FakeLlama.calls.append(kwargs)
        yield {"choices": [{"text": FakeLlama.reply}]}

    def close(self):
        pass


def model_node(kind="model", **fields):
    cls, operation = (ModelNode, "generate") if kind == "model" else (ReasoningNode, "reason")
    return cls(id="ask", kind=kind, operation=operation, inputs={"prompt": {"type": "string"}},
               outputs={"value": {"type": "object"}}, binding={"model_id": "local:tiny"}, **fields)


def gguf_bindings(node, path="/models/tiny.gguf", adapter=None):
    bindings = Bindings(models={node.id: ModelSnapshot(id="local:tiny", ref="tiny", path=path, format="gguf")})
    if adapter:
        bindings.adapters[node.id] = AdapterSnapshot(id="lora", base_model="tiny", path="/a", training_job_id="j")
    return bindings


class GgufRuntimeTests(unittest.TestCase):
    def setUp(self):
        FakeLlama.calls = []
        FakeLlama.reply = ""
        FakeLlama.template = PLAIN
        self.enterContext(patch("llama_cpp.Llama", FakeLlama))
        self.folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.weights = write(self.folder / "tiny.gguf", 10)

    def check(self, node, adapter=None):
        from backend.blueprints.runtime import check_runtime

        graph = Graph({node.id: node}, [node.id], {node.id: {}})
        return check_runtime(graph, gguf_bindings(node, str(self.weights), adapter))

    def generate(self, node):
        from backend.blueprints.runtime import LlamaBlueprintSession

        session = LlamaBlueprintSession()
        try:
            return session.generate(node, {"prompt": "Route this"}, gguf_bindings(node, str(self.weights)), Event())
        finally:
            session.close()

    def test_gguf_node_rejects_adapters(self):
        with self.assertRaises(Problems) as raised:
            self.check(model_node(), adapter=True)
        issue = raised.exception.issues[0]
        self.assertEqual((issue.code, issue.path), ("unsupported_checkpoint", "binding.adapter_id"))
        self.assertIn("LoRA adapters need a Transformers checkpoint", issue.message)

    def test_gguf_reasoning_requires_thinking_template(self):
        with self.assertRaises(Problems) as raised:
            self.check(model_node("reasoning"))
        self.assertEqual(raised.exception.issues[0].code, "unsupported_checkpoint")
        self.assertIn("thinking", raised.exception.issues[0].message)

    def test_gguf_estimate_counts_the_kv_cache(self):
        from backend.blueprints import runtime

        # 32 layers, 4096 wide, no grouped-query attention: 2 × 32 × 4096 × 2 bytes = 512 KiB per token.
        info = runtime.GgufInfo(context=8192, template=PLAIN, architecture="llama", layers=32, width=4096,
                                heads=32, kv_heads=32)
        self.assertEqual(info.kv_bytes(8192), 8192 * 512 * 1024)
        with patch.object(runtime, "gguf_info", return_value=info), \
                patch.object(runtime, "graphics_memory", return_value=0), \
                patch("psutil.virtual_memory", return_value=SimpleNamespace(available=2 * 1024**3)):
            with self.assertRaises(Problems) as raised:
                self.check(model_node())
        self.assertIn("MiB is needed", raised.exception.issues[0].message)

    def supervised(self, has_gpu=True, use_gpu=True, free=6 * 1024**3):
        """Blueprints with this graphics card and Settings switch."""
        from backend.blueprints import runtime
        from backend.inference import gguf

        supervisor = runtime.get_supervisor()
        for target, name, value in ((supervisor, "has_gpu", has_gpu), (supervisor, "use_gpu", use_gpu),
                                    (supervisor, "llamacpp_ok", True)):
            self.enterContext(patch.object(target, name, value))
        self.enterContext(patch("llama_cpp.llama_supports_gpu_offload", return_value=True))
        self.enterContext(patch("sys.platform", "linux"))
        for module in (gguf, runtime):
            self.enterContext(patch.object(module, "free_gpu_bytes", return_value=free))
        return runtime

    def loaded(self):
        """How a Model step loads its file: (layers on the card, the other options)."""
        made = []

        class Recorded(FakeLlama):
            def __init__(self, model_path, **options):
                super().__init__(model_path, **options)
                if not options.get("vocab_only"):
                    made.append(options)

        FakeLlama.reply = '{"n":1}'
        with patch("llama_cpp.Llama", Recorded):
            self.generate(model_node())
        self.assertEqual(len(made), 1)
        return made[0]["n_gpu_layers"], made[0]

    def test_gguf_steps_use_the_graphics_card(self):
        self.supervised()
        self.assertEqual(self.loaded()[0], -1)

    def test_gguf_steps_follow_the_graphics_card_switch(self):
        self.supervised(use_gpu=False)
        layers, options = self.loaded()
        self.assertEqual(layers, 0)
        self.assertIs(options["op_offload"], False)
        self.assertIs(options["offload_kqv"], False)

    def test_the_memory_check_counts_the_card_only_when_it_is_used(self):
        from backend.inference.gguf import GPU_RESERVE_BYTES

        for has_gpu, use_gpu, expected in ((True, True, 6 * 1024**3 - GPU_RESERVE_BYTES), (True, False, 0),
                                           (False, True, 0)):
            with self.subTest(has_gpu=has_gpu, use_gpu=use_gpu):
                self.assertEqual(self.supervised(has_gpu, use_gpu).graphics_memory(), expected)
        self.assertEqual(self.supervised(free=0).graphics_memory(), 0)

    def test_gguf_runtime_reports_its_engine(self):
        report = self.check(model_node())
        self.assertEqual(report["nodes"]["ask"]["engine"], "llamacpp")
        self.assertEqual(report["nodes"]["ask"]["context_tokens"], 4096)

    def test_gguf_generation_is_greedy_and_typed(self):
        FakeLlama.reply = '{"queue":"finance"}'
        self.assertEqual(self.generate(model_node()), {"value": {"queue": "finance"}})
        self.assertEqual(FakeLlama.calls[-1]["temperature"], 0)
        self.assertIn("Route this", FakeLlama.calls[-1]["prompt"])

    def test_gguf_json_replies_use_a_grammar(self):
        FakeLlama.reply = '{"queue":"finance"}'
        self.generate(model_node())
        self.assertIsNotNone(FakeLlama.calls[-1].get("grammar"))
        FakeLlama.reply = "plain"
        text = ModelNode(id="ask", kind="model", operation="generate", inputs={"prompt": {"type": "string"}},
                         outputs={"value": {"type": "string"}}, binding={"model_id": "local:tiny"}, response="text")
        self.generate(text)
        self.assertIsNone(FakeLlama.calls[-1].get("grammar"))

    def test_gguf_reasoning_strips_thinking(self):
        FakeLlama.template = THINKING
        FakeLlama.reply = '<think>x</think>{"n":3}'
        self.assertEqual(self.generate(model_node("reasoning")), {"value": {"n": 3}})
        self.assertTrue(FakeLlama.calls[-1]["prompt"].endswith("<think>"))
        FakeLlama.reply = "<think>still going"
        with self.assertRaises(Problems) as raised:
            self.generate(model_node("reasoning"))
        self.assertIn("did not finish its thinking", raised.exception.issues[0].message)

    def test_a_call_can_bring_its_own_schema(self):
        from types import SimpleNamespace

        from backend.blueprints import runtime

        seen = []

        class Engine:
            def __init__(self, model_ref, *_args, **_options):
                self.model_ref = model_ref

            def load(self):
                pass

            def unload(self):
                pass

            def generate_blueprint(self, _messages, *, schema, **_options):
                seen.append(schema)
                return '{"use": "input"}'

        self.enterContext(patch.object(runtime, "TorchPeftEngine", Engine))
        self.enterContext(patch.object(runtime, "device_memory", lambda: ("cpu", 0)))
        self.enterContext(patch.object(runtime, "read_checkpoint",
                                       lambda _model: SimpleNamespace(check=lambda *_args: 0)))
        self.enterContext(patch.object(runtime, "gguf_info", lambda _path: None))
        self.enterContext(patch.object(runtime, "gguf_context", lambda _info: 4096))
        self.enterContext(patch.object(runtime.get_supervisor(), "llamacpp_engine", Engine))
        node = model_node()
        own = {"type": "object", "properties": {"use": {"type": "string", "enum": ["input"]}}}
        torch = Bindings(models={"ask": ModelSnapshot(id="m", ref="m", path="/m")})
        session = runtime.BlueprintSession()
        for bindings in (torch, gguf_bindings(node)):
            self.assertEqual(session.generate(node, {"prompt": "x"}, bindings, Event(), schema=own),
                             {"value": {"use": "input"}})
            session.generate(node, {"prompt": "x"}, bindings, Event())
        session.close()
        self.assertEqual(seen, [own, runtime.answer_schema(node)] * 2)

    def test_router_unloads_previous_engine(self):
        from backend.blueprints import runtime

        events = []

        def fake(name):
            class Session:
                def generate(self, node, inputs, bindings, stop, feedback=(), schema=None):
                    events.append(f"{name} generate")
                    return {"value": {}}

                def close(self):
                    events.append(f"{name} close")
            return Session

        self.enterContext(patch.object(runtime, "TorchBlueprintSession", fake("torch")))
        self.enterContext(patch.object(runtime, "LlamaBlueprintSession", fake("llama")))
        node = model_node()
        torch = Bindings(models={"ask": ModelSnapshot(id="m", ref="m", path="/m")})
        gguf = gguf_bindings(node)
        router = runtime.BlueprintSession()
        for bindings in (torch, gguf, gguf, torch):
            router.generate(node, {}, bindings, Event())
        router.close()
        self.assertEqual(events, ["torch generate", "torch close", "llama generate", "llama generate",
                                  "llama close", "torch generate", "torch close"])


TINY_GGUF = Path.home() / ".cache/huggingface/hub/models--aladar--tiny-random-LlamaForCausalLM-GGUF"


@unittest.skipUnless(TINY_GGUF.is_dir(), "tiny GGUF model not cached")
class TinyGgufTests(unittest.TestCase):
    def test_tiny_gguf_text_node_runs(self):
        # This toy model has no chat template, so the step uses the plain prompt fallback.
        from backend.blueprints.runtime import LlamaBlueprintSession

        node = ModelNode(id="ask", kind="model", operation="generate", inputs={"prompt": {"type": "string"}},
                         outputs={"value": {"type": "string"}}, binding={"model_id": "local:tiny"},
                         response="text", max_tokens=8)
        session = LlamaBlueprintSession()
        try:
            result = session.generate(node, {"prompt": "Hello"}, gguf_bindings(node, str(gguf_file(TINY_GGUF))),
                                      Event())
        except Problems as exc:
            if "nonempty" in exc.issues[0].message or "Could not read" in exc.issues[0].message:
                self.skipTest("the toy model produced only whitespace")
            raise
        finally:
            session.close()
        self.assertIsInstance(result["value"], str)


if __name__ == "__main__":
    unittest.main()

"""GGUF adapters: whether one fits a model, and running it with llama.cpp."""
import asyncio
import os
from pathlib import Path
import shutil
import struct
import tempfile
import threading
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import zipfile

from fastapi.testclient import TestClient

from backend.adapters.convert import converted_copy
from backend.adapters.gguf_fit import check_adapter_file, misfit, read_tensors
from backend.adapters.schemas import AdapterRecord
from backend.adapters.store import AdapterStore
from backend.inference.engines.llamacpp import GraphicsLoadError, LlamaCppEngine
from backend.models.registry import ModelRegistry
from backend.models.schemas import ModelRecord
from backend.models.store import ModelStore
from backend.routes import adapters as adapter_routes
from backend.routes import inference as inference_routes
from backend.routes import models as model_routes
from backend.server import app
from gguf_files import text, write_adapter, write_gguf, write_model
from test_convert_adapters import START, write_peft
from test_regressions import FakeEngine, supervisor

EMBEDDING = "token_embd.weight"


class Folder(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()


class Fit(Folder):
    def setUp(self):
        super().setUp()
        self.model = write_model(self.root / "model.gguf")

    def adapter(self, **options) -> Path:
        self.count = getattr(self, "count", 0) + 1
        return write_adapter(self.root / f"adapter-{self.count}.gguf", **options)

    def test_a_matching_adapter_fits(self):
        self.assertEqual(misfit(self.adapter(), self.model), "")

    def test_each_mismatch_has_its_own_reason(self):
        missing = {"blk.90.attn_q.weight.lora_a": (4, 2), "blk.90.attn_q.weight.lora_b": (2, 8)}
        for adapter, reason in (
                (self.adapter(arch="qwen3"), "This adapter is for qwen3 models. Tiny is a llama model."),
                (self.adapter(width=4), "This adapter was made for a model of a different size than Tiny."),
                # A wrong size anywhere says more than a missing part.
                (self.adapter(width=4, extra=missing),
                 "This adapter was made for a model of a different size than Tiny."),
                (self.adapter(block=90), "This adapter changes parts that Tiny does not have."),
                (self.adapter(missing="lora_b"), "This adapter file is damaged or incomplete.")):
            self.assertEqual(misfit(adapter, self.model, "Tiny"), reason)

    def test_token_embeddings_are_compared_the_other_way_round(self):
        def with_embedding(a, b):
            return self.adapter(extra={EMBEDDING + ".lora_a": a, EMBEDDING + ".lora_b": b})
        # The model's is (width 8, vocabulary 16). As in llama-adapter.cpp: model[0] == b[1] and model[1] == a[1].
        self.assertEqual(misfit(with_embedding((2, 16), (2, 8)), self.model), "")
        self.assertIn("different size", misfit(with_embedding((2, 16), (2, 4)), self.model))
        self.assertIn("damaged", misfit(with_embedding((8, 2), (2, 16)), self.model))

    def test_embeddings_that_are_also_the_output_layer_are_refused(self):
        # llama.cpp loads such an adapter, then aborts the whole process at the first message.
        tied = write_model(self.root / "tied.gguf", tied=True)
        adapter = self.adapter(extra={EMBEDDING + ".lora_a": (2, 16), EMBEDDING + ".lora_b": (2, 8)})
        self.assertEqual(misfit(adapter, self.model), "")
        self.assertEqual(misfit(adapter, tied, "Tied"),
                         "This adapter also changes the word embeddings, which does not work with Tied.")
        self.assertEqual(misfit(self.adapter(), tied), "")

    def test_expert_layers_need_one_adapter_per_expert(self):
        name = "blk.0.ffn_up_exps.weight"
        model = write_gguf(self.root / "moe.gguf", {"general.architecture": "llama"},
                           {"blk.0.attn_q.weight": (8, 16), name: (8, 16, 4)})
        for experts, fits in ((4, True), (1, False), (2, False)):
            adapter = self.adapter(extra={name + ".lora_a": (8, 2, experts), name + ".lora_b": (2, 16, experts)})
            self.assertEqual(misfit(adapter, model) == "", fits, experts)

    def test_norm_tensors_do_not_matter(self):
        self.assertEqual(misfit(self.adapter(extra={"blk.77.attn_norm.weight": (3,)}), self.model), "")

    def test_a_split_model_is_read_from_all_its_parts(self):
        name = "big-{:05d}-of-00002.gguf"
        first = write_gguf(self.root / name.format(1), {"general.architecture": "llama", "general.type": "model"},
                           {"token_embd.weight": (8, 16)})
        self.assertIn("could not be read", misfit(self.adapter(), first))   # a part is missing
        write_gguf(self.root / name.format(2), {}, {"blk.0.attn_q.weight": (8, 16)})
        self.assertEqual(misfit(self.adapter(), first), "")
        self.assertEqual(set(read_tensors(first).shapes), {"token_embd.weight", "blk.0.attn_q.weight"})

    def test_the_rank_is_not_the_vocabulary(self):
        adapter = self.adapter(extra={EMBEDDING + ".lora_a": (2, 16), EMBEDDING + ".lora_b": (2, 8)})
        self.assertEqual(read_tensors(adapter).rank, 2)


class AdapterFile(Folder):
    def refused(self, path: Path, reason: str) -> None:
        with self.assertRaises(ValueError) as caught:
            check_adapter_file(path)
        self.assertEqual(str(caught.exception), reason)

    def test_trigger_phrase_and_non_lora_adapters_are_refused(self):
        self.refused(write_adapter(self.root / "a.gguf", metadata={"adapter.alora.invocation_tokens": [1, 2]}),
                     "This adapter only works after a trigger phrase, which is not supported.")
        self.refused(write_adapter(self.root / "b.gguf", kind="control_vector"), "Only LoRA adapters are supported.")

    def test_a_model_is_not_an_adapter(self):
        self.refused(write_model(self.root / "m.gguf"), "This file is not an adapter.")

    def test_damaged_files_are_refused(self):
        damaged = "This adapter file is damaged or incomplete."
        name = "blk.1.attn_q.weight"
        good = write_adapter(self.root / "good.gguf").read_bytes()
        for label, data in {"empty": b"", "not gguf": b"PK\3\4" * 40, "cut header": good[:90],
                            "cut weights": good[:-8]}.items():
            with self.subTest(label):
                path = self.root / f"{label}.gguf"
                path.write_bytes(data)
                self.refused(path, damaged)
        self.refused(write_adapter(self.root / "x.gguf", extra={"strange": (2, 2)}), damaged)
        self.refused(write_adapter(self.root / "y.gguf", extra={name + ".lora_a": (8, 2), name + ".lora_b": (3, 16)}),
                     damaged)
        # llama.cpp loads each of these, then crashes at the first message.
        part = "blk.0.attn_q.weight"
        self.refused(write_adapter(self.root / "e.gguf", extra={EMBEDDING + ".lora_a": (3, 16),
                                                                EMBEDDING + ".lora_b": (2, 8)}), damaged)
        self.refused(write_adapter(self.root / "r.gguf", rank=0), damaged)
        self.refused(write_gguf(self.root / "i.gguf", {"general.architecture": "llama", "general.type": "adapter",
                                                       "adapter.type": "lora"},
                                {part + ".lora_a": (8, 2), part + ".lora_b": (2, 16)}, kind=26), damaged)   # I32
        self.refused(write_gguf(self.root / "z.gguf", {"general.architecture": "llama", "general.type": "adapter",
                                                       "adapter.type": "lora"}, {}), damaged)

    def test_an_oversized_header_is_refused_without_a_large_read(self):
        start = b"GGUF" + struct.pack("<IQQ", 3, 1, 1) + text("k")
        for label, data in {"string": struct.pack("<IQ", 8, 2**40), "array": struct.pack("<IIQ", 9, 4, 2**60),
                            "strings": struct.pack("<IIQ", 9, 8, 2**60),
                            "tensors": b""}.items():
            with self.subTest(label):
                path = self.root / f"{label}.gguf"
                path.write_bytes((b"GGUF" + struct.pack("<IQQ", 3, 2**60, 0) if not data else start + data) + b"\0" * 64)
                self.refused(path, "This adapter file is damaged or incomplete.")


class FakeLlama:
    """Stands in for llama_cpp.Llama. `refuse` is what llama.cpp does with an adapter it cannot apply:
    the constructor succeeds and leaves a null pointer behind."""
    made: list = []
    refuse = False
    short_of_memory = False

    def __init__(self, **options):
        self.options, self.closed = options, False
        self.metadata = {"general.architecture": "llama", "llama.context_length": "4096"}
        if options.get("vocab_only"):
            return
        type(self).made.append(self)
        if type(self).short_of_memory and options["n_gpu_layers"]:
            raise ValueError("Failed to create llama_context")
        self._lora_adapter = (None if not options.get("lora_path") else 0 if type(self).refuse else 1)

    def close(self):
        self.closed = True


class Engine(Folder):
    def setUp(self):
        super().setUp()
        self.model = write_model(self.root / "Tiny.gguf")
        self.lora = write_adapter(self.root / "lora.gguf")
        self.llama = type("Fake", (FakeLlama,), {"made": []})
        module = SimpleNamespace(Llama=self.llama, llama_supports_gpu_offload=lambda: True)
        self.enterContext(patch.dict("sys.modules", llama_cpp=module))

    def engine(self, **options):
        return LlamaCppEngine(str(self.model), lora_path=str(self.lora), **options)

    def test_the_adapter_is_loaded_with_the_model(self):
        self.engine().load()
        self.assertEqual(self.llama.made[0].options["lora_path"], str(self.lora))
        self.llama.made.clear()
        LlamaCppEngine(str(self.model)).load()
        self.assertNotIn("lora_path", self.llama.made[0].options)   # it would turn off memory mapping

    def test_a_refused_adapter_is_an_error_and_never_generates(self):
        self.llama.refuse = True
        engine = self.engine()
        with self.assertRaisesRegex(RuntimeError, "This adapter could not be applied to Tiny.gguf."):
            engine.load()
        self.assertTrue(self.llama.made[0].closed)
        self.assertIsNone(engine._llm)

    def test_the_processor_retry_keeps_the_adapter(self):
        self.llama.short_of_memory = True
        with patch("backend.inference.gguf.free_gpu_bytes", return_value=2**40):
            self.engine(fit_gpu=True).load()
        self.assertEqual([(m.options["n_gpu_layers"], m.options["lora_path"]) for m in self.llama.made],
                         [(-1, str(self.lora)), (0, str(self.lora))])

    def test_an_adapter_the_card_has_no_room_for_is_tried_on_the_processor(self):
        self.llama.refuse = True   # llama.cpp reports a full card the same way as a wrong adapter
        with patch("backend.inference.gguf.free_gpu_bytes", return_value=2**40), \
                self.assertRaisesRegex(RuntimeError, "could not be applied") as caught:
            self.engine(fit_gpu=True).load()
        self.assertNotIsInstance(caught.exception, GraphicsLoadError)
        self.assertEqual([m.options["n_gpu_layers"] for m in self.llama.made], [-1, 0])
        self.assertTrue(all(m.closed for m in self.llama.made))

    def test_the_fit_counts_the_adapter(self):
        with patch("backend.inference.gguf.free_gpu_bytes", return_value=2**40), \
                patch("backend.inference.gguf.layers_that_fit", return_value=-1) as fit:
            self.engine(fit_gpu=True).load()
        self.assertEqual(fit.call_args.args[1], self.model.stat().st_size + self.lora.stat().st_size)


class ServiceFixture(Folder):
    """The supervisor and the routes, with real files and stand-in engines."""

    def setUp(self):
        super().setUp()
        self.enterContext(patch.dict(os.environ, {"MAGNITE_HOME": str(self.root / "home")}))
        self.models = ModelStore(str(self.root / "home" / "models.db"))
        self.registry = ModelRegistry(self.models, str(self.root / "hub"))
        self.addCleanup(self.registry.shutdown)
        self.store = AdapterStore(str(self.root / "home" / "adapters.db"))
        self.sup = supervisor()
        self.sup.set_adapter_store(self.store)
        self.sup.torch_peft_ok = False   # GGUF adapters must not need PyTorch
        self.working = self.sup._engine = FakeEngine("working")
        self.sup.model_ref = "working"
        self.built = []
        self.enterContext(patch.object(model_routes, "_registry", self.registry))
        self.enterContext(patch.object(adapter_routes, "_store", self.store))
        self.enterContext(patch.object(adapter_routes, "get_supervisor", return_value=self.sup))
        self.enterContext(patch.object(inference_routes, "get_supervisor", return_value=self.sup))
        self.fails = lambda options: False

        def build(ref, **options):
            engine = FakeEngine(ref)
            engine.name, engine.options = "llamacpp", options
            if self.fails(options):
                def load():
                    raise RuntimeError("no memory")
                engine.load = load
            self.built.append(engine)
            return engine
        self.enterContext(patch("backend.inference.supervisor.LlamaCppEngine", side_effect=build))
        self.client = TestClient(app)
        self.model = self.add_model("Tiny", ref="quants/Base-GGUF")
        self.adapter = self.add_adapter("lora")

    def add_model(self, name, *, ref="", **options):
        path = write_model(self.root / "models" / f"{name}.gguf", **options)
        record = ModelRecord(id=f"local:{name}", name=name, source="local", ref=ref or path.name, path=str(path),
                             size_mb=4)
        self.models.upsert(record)
        return record

    def add_adapter(self, identifier, *, base="org/Base", meta=None, **options):
        folder = self.root / "home" / "adapters" / "hub" / identifier
        write_adapter(folder / "x.gguf", **options)
        record = AdapterRecord(id=identifier, name=identifier, base_model=base, path=str(folder),
                               meta={"format": "gguf", "file": "x.gguf", "hub": {"repo": "a/x"}, **(meta or {})})
        self.store.upsert(record)
        return record

    def use(self, adapter="lora", **body):
        return self.client.post("/inference/adapter", json={"adapter_id": adapter, **body})

    def choices(self, adapter="lora"):
        reply = self.client.get(f"/adapters/{adapter}/models")
        self.assertEqual(reply.status_code, 200, reply.text)
        return reply.json()


class Service(ServiceFixture):
    def test_a_gguf_adapter_runs_with_llama_cpp_on_the_chosen_model(self):
        reply = self.use(model="local:Tiny")
        self.assertEqual(reply.status_code, 200, reply.text)
        self.assertEqual(reply.json()["active_adapter_id"], "lora")
        self.assertEqual(self.built[0].model_ref, self.model.path)
        self.assertEqual(self.built[0].options["lora_path"], str(Path(self.adapter.path) / "x.gguf"))
        self.assertEqual(self.store.get("lora").meta["model"], "local:Tiny")
        self.assertEqual(self.sup.model_ref, self.model.path)

    def test_the_last_model_is_remembered_and_a_missing_one_is_asked_for(self):
        reply = self.use()
        self.assertEqual((reply.status_code, reply.json()["detail"]), (400, "Choose a model for this adapter."))
        self.use(model="local:Tiny")
        self.assertEqual(self.use().status_code, 200)
        self.models.delete("local:Tiny")
        reply = self.use()
        self.assertEqual((reply.status_code, reply.json()["detail"]), (400, "Choose a model for this adapter."))
        self.assertEqual(self.use(model="local:Gone").status_code, 400)

    def test_a_wrong_model_is_refused_while_the_working_one_stays(self):
        self.add_model("Other", arch="qwen3")
        reply = self.use(model="local:Other")
        self.assertEqual((reply.status_code, reply.json()["detail"]),
                         (400, "This adapter is for llama models. Other is a qwen3 model."))
        (Path(self.adapter.path) / "x.gguf").unlink()
        self.assertEqual(self.use(model="local:Tiny").status_code, 400)
        self.assertIs(self.sup._engine, self.working)
        self.assertEqual(self.built, [])
        self.assertNotIn("model", self.store.get("lora").meta)

    def test_a_failed_load_brings_back_the_model_and_its_adapter(self):
        self.use(model="local:Tiny")
        self.add_adapter("second")
        self.fails = lambda options: "second" in options.get("lora_path", "")
        self.assertGreaterEqual(self.use("second", model="local:Tiny").status_code, 400)
        self.assertEqual(self.sup.active_adapter.id, "lora")
        self.assertIn(str(Path("lora") / "x.gguf"), self.sup._engine.options["lora_path"])
        self.assertNotIn("model", self.store.get("second").meta)

    def test_a_standard_adapter_still_starts_torch_and_is_brought_back(self):
        self.sup.torch_peft_ok = True
        folder = self.root / "peft"
        folder.mkdir()
        self.store.upsert(AdapterRecord(id="peft", name="peft", base_model="b", path=str(folder)))
        with patch("backend.inference.supervisor.TorchPeftEngine", side_effect=lambda *a: FakeEngine(a[0])) as torch, \
                patch("backend.inference.supervisor.resolve_base_offline", return_value=str(folder)):
            self.assertEqual(self.use("peft").status_code, 200)
            self.fails = lambda options: True
            self.assertGreaterEqual(self.use(model="local:Tiny").status_code, 400)
        self.assertEqual([call.args for call in torch.call_args_list], [(str(folder), str(folder))] * 2)
        self.assertEqual(self.sup.active_adapter.id, "peft")

    def test_a_plain_model_clears_the_adapter(self):
        self.use(model="local:Tiny")
        self.sup.load_model("local:Tiny")
        self.assertIsNone(self.sup.active_adapter)
        self.assertNotIn("lora_path", self.built[-1].options)

    def test_deleting_the_active_adapter_unloads_it(self):
        self.use(model="local:Tiny")
        self.assertEqual(self.client.delete("/adapters/lora").status_code, 204)
        self.assertIsNone(self.sup._engine)
        self.assertFalse(Path(self.adapter.path).exists())
        self.assertTrue(Path(self.model.path).exists())

    def test_the_models_an_adapter_can_be_used_with(self):
        self.add_model("Another")
        self.add_model("Wrong", arch="qwen3")
        self.models.upsert(ModelRecord(id="ollama:x", name="x", source="ollama", ref="x", path="x"))
        self.models.upsert(ModelRecord(id="local:gone", name="gone", source="local", ref="g", path="/gone.gguf"))
        data = self.choices()
        self.assertEqual(data["models"], [{"id": "local:Tiny", "name": "Tiny", "size_mb": 4.0, "same_base": True},
                                          {"id": "local:Another", "name": "Another", "size_mb": 4.0,
                                           "same_base": False}])
        self.assertEqual((data["others"], data["selected"]), (1, ""))
        self.assertEqual(data["reason"], "This adapter is for llama models. Wrong is a qwen3 model.")
        self.use(model="local:Another")
        self.assertEqual(self.choices()["selected"], "local:Another")
        self.models.delete("local:Another")
        self.assertEqual(self.choices()["selected"], "")

    def test_the_same_model_is_recognised_by_its_repository_and_file_name(self):
        for name, ref, same in (("a", "org/base", True), ("b", "quants/Base-GGUF", True),
                                ("c", "quants/org_Base-i1-GGUF", True), ("d", "Base-Q4_K_M.gguf", True),
                                ("e", "a/x", True), ("f", "quants/Base-abliterated-GGUF", False),
                                ("g", "quants/Other-GGUF", False)):
            # A fine-tune names the model it was derived from in its header. That does not make it that model.
            self.add_model(name, ref=ref, base="org/Base")
            found = {m["id"]: m["same_base"] for m in self.choices()["models"]}
            self.assertEqual(found[f"local:{name}"], same, ref)

    def test_a_model_imported_through_a_link_counts(self):
        # Hugging Face's cache links snapshots to files without an extension; importing keeps the real path.
        blob = write_model(self.root / "blobs" / "0a1b2c")
        wrong = write_model(self.root / "blobs" / "9f8e7d", arch="qwen3")
        lora = write_adapter(self.root / "blobs" / "555555")
        for name, path in (("Linked", blob), ("Wrong", wrong), ("Lora", lora)):
            self.models.upsert(ModelRecord(id=f"local:{name}", name=name, source="local", ref=name, path=str(path)))
        self.assertIn("local:Linked", [m["id"] for m in self.choices()["models"]])
        self.assertEqual(self.choices()["others"], 1)
        self.assertEqual(self.use(model="local:Linked").status_code, 200)
        self.assertEqual(self.use(model="local:Wrong").json()["detail"],
                         "This adapter is for llama models. Wrong is a qwen3 model.")

    def test_an_unknown_adapter_has_no_models(self):
        self.assertEqual(self.client.get("/adapters/none/models").status_code, 404)


class StandardService(ServiceFixture):
    """The same for standard adapters, which get a GGUF copy."""

    def add_standard(self, identifier="std", *, base="org/Base", architecture="LlamaForCausalLM", meta=None, **options):
        folder = write_peft(self.root / "home" / "adapters" / identifier.replace(":", "-"), **options)
        record = AdapterRecord(id=identifier, name=identifier, base_model=base, architecture=architecture,
                               path=str(folder), meta=meta or {})
        self.store.upsert(record)
        return record

    def original(self, ref="org/Base", weights=True):
        folder = self.root / "original"
        folder.mkdir(exist_ok=True)
        (folder / "config.json").write_text('{"model_type": "llama"}')
        if weights:
            (folder / "model.safetensors").write_bytes(b"x")
        self.models.upsert(ModelRecord(id="huggingface:" + ref.replace("/", "--"), name=ref, source="huggingface",
                                       ref=ref, path=str(folder)))
        return folder

    def offered(self, adapter="std"):
        return [model["id"] for model in self.choices(adapter)["models"]]

    def test_a_trained_adapter_fits_every_model_of_its_family(self):
        self.add_model("Tuned", ref="else/Tuned-GGUF")
        self.add_model("Wide", width=16)
        self.add_model("Qwen", arch="qwen3")
        self.add_standard()
        data = self.choices("std")
        self.assertEqual([(m["id"], m["same_base"]) for m in data["models"]],
                         [("local:Tiny", True), ("local:Tuned", False)])
        self.assertEqual((data["others"], data["convertible"], data["original"]), (2, True, "no_weights"))

    def test_a_downloaded_adapter_is_only_offered_its_own_model(self):
        # Its family is not recorded, and a Qwen2 and a Qwen3 model can have the same sizes.
        self.models.delete("local:Tiny")
        self.add_model("Other", arch="qwen3", ref="quants/Other-GGUF")
        self.add_standard(architecture="", meta={"hub": {"repo": "a/std"}})
        data = self.choices("std")
        self.assertEqual((data["models"], data["reason"]), ([], "This adapter was made for org/Base."))
        self.add_model("Mine", arch="qwen2", ref="quants/Base-GGUF")
        self.assertEqual(self.offered(), ["local:Mine"])
        self.add_model("Phi", arch="gpt2", ref="more/Base-GGUF")   # the right name, but no supported family
        self.assertEqual(self.offered(), ["local:Mine"])

    def test_original_identity_and_guarded_conversion(self):
        from backend.models.schemas import selection_revision
        self.add_standard(base="huggingface:org--Base", meta={"model": self.model.id})
        self.sup.torch_peft_ok = True
        folder = self.original()
        choices = self.choices("std")
        self.assertEqual(choices["original_path"], str(folder))
        self.sup.unload()
        empty = dict(loaded_model=None, engine=None, active_adapter_id=None)
        reply = self.use("std", model="original", expected_revision="wrong", expected_selection=empty)
        self.assertEqual(reply.status_code, 409)
        with patch("backend.inference.supervisor.TorchPeftEngine.load"):
            reply = self.use("std", model="original", expected_revision=choices["original_revision"],
                             expected_selection=empty)
            self.assertEqual(reply.status_code, 200, reply.text)
            self.assertEqual(reply.json()["loaded_model"], str(folder))
            self.assertTrue(self.sup._engine.offline_only)
        self.sup.unload()
        reply = self.use("std", model=self.model.id, expected_revision=selection_revision(self.model),
                         expected_selection=empty)
        self.assertEqual(reply.status_code, 200, reply.text)
        self.assertEqual(reply.json()["loaded_revision"], selection_revision(self.model))

    def test_the_original_model_is_reported(self):
        self.add_standard(base="huggingface:org--Base")
        self.assertEqual(self.choices("std")["original"], "no_weights")
        self.original(weights=False)   # only its small files were downloaded
        self.assertEqual(self.choices("std")["original"], "no_weights")
        self.original()
        self.assertEqual(self.choices("std")["original"], "no_pytorch")
        self.sup.torch_peft_ok = True
        self.assertEqual(self.choices("std")["original"], "ready")
        self.assertEqual(self.choices("lora")["original"], "")

    def test_registry_ids_are_read_as_repositories(self):
        self.models.upsert(ModelRecord(id="local:abc", name="Mine", source="local", ref="org/Base", path="/gone"))
        for base in ("huggingface:org--Base", "hf|org/Base", "local:abc", "org/Base"):
            with self.subTest(base):
                self.add_standard(base=base)
                data = self.choices("std")
                self.assertEqual((data["base"], data["models"][0]["same_base"]), ("org/Base", True))

    def test_an_adapter_that_cannot_be_converted_says_why(self):
        for options, reason in (({"use_dora": True}, "it uses DoRA."),
                                ({"architecture": "GPT2LMHeadModel"}, "GPT2LMHeadModel models are not supported yet.")):
            self.add_standard(**options)
            data = self.choices("std")
            self.assertEqual((data["models"], data["convertible"], data["reason"]), ([], False, START + reason))
        shutil.rmtree(self.store.get("std").path)
        self.add_standard(use_dora=False)
        self.assertTrue(self.choices("std")["convertible"])
        self.assertTrue(self.choices("lora")["convertible"])

    def copies(self):
        root = self.root / "home" / "adapters" / "converted"
        return sorted(path for path in root.rglob("*") if path.is_file()) if root.exists() else []

    def test_a_standard_adapter_runs_on_a_gguf_model_without_pytorch(self):
        self.add_standard("adapter:12ab")   # a trained adapter's ID holds a character Windows forbids in names
        reply = self.use("adapter:12ab", model="local:Tiny")
        self.assertEqual(reply.status_code, 200, reply.text)
        self.assertEqual(reply.json()["active_adapter_id"], "adapter:12ab")
        [copy] = self.copies()
        self.assertNotIn(":", str(copy.relative_to(self.root)))
        self.assertEqual((self.built[0].model_ref, self.built[0].options["lora_path"]), (self.model.path, str(copy)))
        self.assertEqual(misfit(copy, Path(self.model.path)), "")
        self.assertEqual(self.store.get("adapter:12ab").meta["model"], "local:Tiny")

    def test_the_copy_is_reused_and_replaced_when_the_adapter_changes(self):
        self.add_model("Again")
        self.add_standard()
        self.use("std", model="local:Tiny")
        [first] = self.copies()
        written = first.stat().st_mtime_ns
        self.assertEqual(self.use("std", model="local:Again").status_code, 200)
        self.assertEqual([(path, path.stat().st_mtime_ns) for path in self.copies()], [(first, written)])
        self.add_standard(rank=4)
        self.assertEqual(self.use("std", model="local:Tiny").status_code, 200)
        [second] = self.copies()
        self.assertNotEqual(second, first)
        self.assertEqual(check_adapter_file(second).rank, 4)
        self.add_standard(rank=4, use_rslora=True)   # only the settings changed
        self.use("std", model="local:Tiny")
        self.assertEqual([check_adapter_file(path).alpha for path in self.copies()], [8.0])

    def test_a_damaged_copy_is_made_again(self):
        self.add_standard()
        self.use("std", model="local:Tiny")
        [copy] = self.copies()
        whole = copy.read_bytes()
        copy.write_bytes(whole[:-40])
        self.assertEqual(self.use("std", model="local:Tiny").status_code, 200)
        self.assertEqual(copy.read_bytes(), whole)

    def test_an_unconvertible_adapter_leaves_the_working_model(self):
        self.add_model("Other", arch="qwen3")
        self.add_standard("dora", use_dora=True)
        self.add_standard("std")
        for adapter, model, reason in (
                ("dora", "local:Tiny", START + "it uses DoRA."),
                ("std", "local:Other", "This adapter is for llama models. Other is a qwen3 model."),
                ("std", "local:Gone", "Model is no longer registered: local:Gone")):
            reply = self.use(adapter, model=model)
            self.assertEqual((reply.status_code, reply.json()["detail"]), (400, reason))
        self.assertIs(self.sup._engine, self.working)
        self.assertEqual((self.built, self.copies()), ([], []))

    def test_a_failed_conversion_leaves_no_file(self):
        self.add_standard()
        with patch("backend.adapters.convert._values", side_effect=OSError("No space left on device")):
            self.assertGreaterEqual(self.use("std", model="local:Tiny").status_code, 400)
        self.assertEqual(self.copies(), [])
        self.assertIs(self.sup._engine, self.working)
        self.use("std", model="local:Tiny")
        [copy] = self.copies()
        (copy.parent / "leftover.tmp").write_bytes(b"x")   # the service was stopped while writing
        self.use("std", model="local:Tiny")
        self.assertEqual(self.copies(), [copy])

    def test_a_failed_load_brings_back_the_same_copy(self):
        self.add_standard()
        self.use("std", model="local:Tiny")
        before = self.sup._engine.options["lora_path"]
        self.add_standard(rank=4)   # downloaded again meanwhile
        self.fails = lambda options: options.get("lora_path") != before
        self.assertGreaterEqual(self.use("std", model="local:Tiny").status_code, 400)
        self.assertEqual((self.sup.active_adapter.id, self.sup._engine.options["lora_path"]), ("std", before))
        self.assertGreaterEqual(self.use("lora", model="local:Tiny").status_code, 400)
        self.assertEqual((self.sup.active_adapter.id, self.sup._engine.options["lora_path"]), ("std", before))

    def test_original_is_used_when_asked_or_when_nothing_is_remembered(self):
        folder = self.original()
        self.add_standard()
        self.sup.torch_peft_ok = True
        path = self.store.get("std").path
        with patch("backend.inference.supervisor.TorchPeftEngine", side_effect=lambda *a: FakeEngine(a)), \
                patch("backend.inference.supervisor.resolve_base_offline", return_value=str(folder)):
            self.assertEqual(self.use("std").status_code, 200)
            self.assertEqual(self.sup._engine.model_ref, (str(folder), path))
            self.assertEqual(self.choices("std")["selected"], "original")
            self.use("std", model="local:Tiny")
            self.assertEqual(self.choices("std")["selected"], "local:Tiny")
            self.use("std")   # the last choice
            self.assertEqual(self.sup._engine.name, "llamacpp")
            self.use("std", model="original")
            self.assertEqual(self.sup._engine.model_ref, (str(folder), path))
            self.fails = lambda options: True   # and it is what comes back
            self.use("std", model="local:Tiny")
            self.assertEqual(self.sup._engine.model_ref, (str(folder), path))
        self.assertEqual(self.use("lora", model="original").status_code, 400)

    def test_a_remembered_model_that_is_gone_is_asked_for(self):
        self.add_standard()
        self.use("std", model="local:Tiny")
        self.models.delete("local:Tiny")
        self.assertEqual(self.use("std").json()["detail"], "Choose a model for this adapter.")

    def test_cancelling_before_the_load_keeps_the_working_model(self):
        self.add_standard()
        cancelled = threading.Event()
        cancelled.set()
        with self.assertRaisesRegex(RuntimeError, "cancelled"):
            self.sup.activate_adapter("std", cancelled, "local:Tiny")
        self.assertIs(self.sup._engine, self.working)

    def test_deleting_removes_the_copies(self):
        self.add_standard("own")
        linked = write_peft(self.root / "users")
        self.store.upsert(AdapterRecord(id="lnk-1", name="l", base_model="org/Base", architecture="LlamaForCausalLM",
                                        path=str(linked), meta={"linked": True}))
        before = {path.name: path.read_bytes() for path in linked.iterdir()}
        self.use("own", model="local:Tiny")
        self.use("lnk-1", model="local:Tiny")
        self.assertEqual(len(self.copies()), 2)
        self.store.delete("lnk-1")   # how a scan removes one
        self.assertEqual(len(self.copies()), 1)
        self.assertEqual({path.name: path.read_bytes() for path in linked.iterdir()}, before)
        self.assertEqual(self.client.delete("/adapters/own").status_code, 204)
        self.assertEqual(self.copies(), [])

    def test_a_model_with_the_adapter_merged_in_is_not_its_base(self):
        # A fine-tune's repository often holds the adapter and a GGUF of the finished model.
        self.add_model("Merged", ref="me/finetune")
        hub = {"hub": {"repo": "me/finetune"}}
        self.add_standard(architecture="", meta=hub)
        self.assertEqual(self.offered(), ["local:Tiny"])
        self.assertEqual(self.use("std", model="local:Merged").json()["detail"], "This adapter was made for org/Base.")
        self.add_standard("trained", meta=hub)
        self.assertEqual({m["id"]: m["same_base"] for m in self.choices("trained")["models"]},
                         {"local:Tiny": True, "local:Merged": False})

    def test_an_old_copy_that_cannot_be_removed_does_not_matter(self):
        self.add_standard()
        self.use("std", model="local:Tiny")
        [old] = self.copies()
        (old.parent / "leftover.tmp").write_bytes(b"x")
        self.add_standard(rank=4)
        real = Path.unlink

        def unlink(path, *args, **options):
            if path.name in (old.name, "leftover.tmp"):   # open in another program, on Windows
                raise PermissionError(13, "Permission denied")
            real(path, *args, **options)
        with patch.object(Path, "unlink", unlink):
            reply = self.use("std", model="local:Tiny")
        self.assertEqual((reply.status_code, reply.json().get("active_adapter_id")), (200, "std"), reply.text)
        self.assertNotEqual(self.sup._engine.options["lora_path"], str(old))

    def test_new_weights_of_the_same_size_are_converted_again(self):
        record = self.add_standard()
        self.use("std", model="local:Tiny")
        [old] = self.copies()
        weights = Path(record.path) / "adapter_model.safetensors"
        data, before = weights.read_bytes(), weights.stat().st_mtime_ns
        weights.write_bytes(data[:-4] + struct.pack("<f", 9.0))
        os.utime(weights, ns=(before + 10**9, before + 10**9))
        self.use("std", model="local:Tiny")
        [new] = self.copies()
        self.assertNotEqual((new, new.read_bytes()), (old, b""))
        self.assertIn(struct.pack("<f", 9.0), new.read_bytes())

    def test_odd_metadata_from_an_archive_is_harmless(self):
        self.add_standard(meta={"hub": "x"})
        self.assertEqual(self.offered(), ["local:Tiny"])
        self.assertEqual(self.use("std", model="local:Tiny").status_code, 200)
        self.assertEqual(self.client.get("/adapters").status_code, 200)

    def test_a_download_that_finishes_during_the_load_is_kept(self):
        self.add_standard()

        def fails(options):   # called while the engine is built
            self.store.upsert(self.store.get("std").model_copy(update={"rank": 99, "meta": {"hub": {"revision": "new"}}}))
            return False
        self.fails = fails
        self.use("std", model="local:Tiny")
        record = self.store.get("std")
        self.assertEqual((record.rank, record.meta), (99, {"hub": {"revision": "new"}, "model": "local:Tiny"}))

    def test_without_llama_cpp_only_the_original_is_offered(self):
        self.original()
        self.add_standard(base="huggingface:org--Base")
        self.sup.torch_peft_ok, self.sup.llamacpp_ok = True, False
        data = self.choices("std")
        self.assertEqual((data["models"], data["original"]), ([], "ready"))
        self.assertEqual(self.use("std", model="local:Tiny").json()["detail"],
                         "Using an adapter with a GGUF model needs llama.cpp, which is not installed.")

    def test_the_list_says_when_a_missing_base_cannot_be_replaced(self):
        hub = {"hub": {"repo": "a/x"}}
        self.add_standard("good", architecture="", meta=hub)
        self.add_standard("dora", architecture="", meta=hub, use_dora=True)
        found = {item["id"]: item["meta"].get("convertible") for item in self.client.get("/adapters").json()}
        self.assertEqual((found["good"], found["dora"]), (True, False))
        self.assertNotIn("convertible", self.store.get("dora").meta)

    def test_an_export_has_no_copy(self):
        self.add_standard()
        self.use("std", model="local:Tiny")
        made = self.client.post("/adapters/export/std").json()["download_path"]
        with zipfile.ZipFile(self.root / "home" / "adapters" / "exports" / made.rsplit("/", 1)[-1]) as archive:
            self.assertEqual(sorted(archive.namelist()),
                             ["record.json", "weights/adapter_config.json", "weights/adapter_model.safetensors"])


def tiny_model() -> Path | None:
    """A tiny real GGUF model, if this computer already has it. Never downloaded here."""
    from huggingface_hub import scan_cache_dir
    try:
        for repo in scan_cache_dir().repos:
            if repo.repo_id == "aladar/tiny-random-LlamaForCausalLM-GGUF":
                return next(iter(sorted(repo.repo_path.rglob("*.gguf"))), None)
    except Exception:  # noqa: BLE001 -- no cache
        pass
    return None


class RealLlama(Folder):
    """What llama.cpp really does with adapters that fit and ones that do not."""

    def setUp(self):
        super().setUp()
        if not LlamaCppEngine.is_available():
            self.skipTest("llama.cpp is not installed")
        self.model = tiny_model()
        if self.model is None:
            self.skipTest("the tiny GGUF model is not in the cache")
        self.name = "blk.0.attn_q.weight"
        self.shape = read_tensors(self.model).shapes[self.name]

    def adapter(self, name="", shape=None, arch="llama", **metadata):
        name, (width, out) = name or self.name, shape or self.shape
        count = getattr(self, "count", 0)
        self.count = count + 1

        def fill(tensor, size):
            return struct.pack(f"<{size}f", *((0.5 if i % 3 else -0.7) for i in range(size)))
        return write_gguf(self.root / f"{count}.gguf",
                          {"general.architecture": arch, "general.type": "adapter", "adapter.type": "lora",
                           "adapter.lora.alpha": 64.0, **metadata},
                          {name + ".lora_a": (width, 2), name + ".lora_b": (2, out)}, fill=fill)

    def reply(self, lora=""):
        engine = LlamaCppEngine(str(self.model), n_ctx=256, lora_path=str(lora))
        engine.load()

        async def run():
            stream = engine.complete_stream("Once upon a time", max_tokens=12, temperature=0)
            return "".join([part async for part in stream])
        try:
            return asyncio.run(run())
        finally:
            engine.unload()

    def test_a_fitting_adapter_changes_the_reply(self):
        adapter = self.adapter()
        self.assertEqual(misfit(adapter, self.model), "")
        plain = self.reply()
        self.assertEqual(self.reply(), plain)
        self.assertNotEqual(self.reply(adapter), plain)

    def test_a_converted_adapter_changes_the_reply(self):
        width, out = self.shape
        folder = write_peft(self.root / "peft", width=width, out=out, lora_alpha=4000)
        copy = converted_copy(self.root / "copies", "peft", folder, "llama", self.model)
        plain = self.reply()
        self.assertNotEqual(self.reply(copy), plain)
        self.assertEqual(self.reply(), plain)

    def test_our_check_and_llama_cpp_agree_on_what_does_not_fit(self):
        width, out = self.shape
        embedding = read_tensors(self.model).shapes["token_embd.weight"]
        damaged = self.root / "cut.gguf"
        damaged.write_bytes(self.adapter().read_bytes()[:-16])
        for label, adapter in {
                "architecture": self.adapter(arch="qwen3"), "size": self.adapter(shape=(width * 2, out)),
                "part": self.adapter(name="blk.90.attn_q.weight"), "cut": damaged,
                "embedding": self.adapter(name="token_embd.weight", shape=embedding),
                "suffix": write_gguf(self.root / "s.gguf", {"general.architecture": "llama", "general.type": "adapter",
                                                            "adapter.type": "lora"}, {"x.weight": (2, 2)})}.items():
            with self.subTest(label):
                self.assertNotEqual(misfit(adapter, self.model), "")
                with self.assertRaisesRegex(RuntimeError, "could not be applied"):
                    self.reply(adapter)

    def test_an_adapter_for_the_embeddings_fits_the_way_llama_cpp_wants_it(self):
        width, vocabulary = read_tensors(self.model).shapes["token_embd.weight"]
        name = "token_embd.weight"
        adapter = write_gguf(self.root / "e.gguf", {"general.architecture": "llama", "general.type": "adapter",
                                                    "adapter.type": "lora", "adapter.lora.alpha": 1.0},
                             {name + ".lora_a": (2, vocabulary), name + ".lora_b": (2, width)})
        self.assertEqual(misfit(adapter, self.model), "")
        self.reply(adapter)


if __name__ == "__main__":
    unittest.main()


class GuardedAdapters(ServiceFixture):
    def current(self):
        return dict(loaded_model=self.sup.model_ref, engine=self.sup._engine.name,
                    loaded_revision=getattr(self.sup._engine, "loaded_revision", None),
                    active_adapter_id=self.sup.active_adapter.id if self.sup.active_adapter else None)

    def test_stale_activate_clear_and_remove(self):
        from backend.models.schemas import selection_revision
        old = self.current()
        stale = self.use(model=self.model.id, expected_selection=old, expected_revision="stale")
        self.assertEqual(stale.status_code, 409)
        self.assertIs(self.sup._engine, self.working)
        rev = selection_revision(self.model)
        reply = self.use(model=self.model.id, expected_selection=old, expected_revision=rev)
        self.assertEqual(reply.status_code, 200, reply.text)
        self.assertEqual(reply.json()["loaded_revision"], rev)
        for adapter in ("", "lora"):
            response = self.use(adapter, model=self.model.id, expected_selection=old, expected_revision=rev)
            self.assertEqual(response.json()["code"], "model_changed")
        self.assertEqual(self.client.delete("/adapters/lora?require_inactive=true").status_code, 409)
        self.assertEqual(self.sup.active_adapter.id, "lora")
        self.assertEqual(self.use("", expected_selection=self.current()).status_code, 200)
        self.assertIsNone(self.sup._engine)

    def test_exact_variant_for_fit_and_load(self):
        from backend.models.schemas import selection_revision
        other = self.add_model("Other")
        folder = Path(other.path).parent
        with open(other.path, "ab") as stream:
            stream.write(b"extra")
        rec = self.model.model_copy(update={"path": str(folder), "meta": {"gguf_file": "Other.gguf"}})
        self.models.upsert(rec)
        reply = self.use(model=rec.id, expected_selection=self.current(), expected_revision=selection_revision(rec))
        self.assertEqual(reply.status_code, 200, reply.text)
        self.assertEqual(self.built[-1].model_ref, other.path)
        self.assertEqual(reply.json()["loaded_model"], str(folder))
        Path(other.path).unlink()
        self.assertNotIn(rec.id, [m["id"] for m in self.choices()["models"]])
        self.assertGreaterEqual(self.use(model=rec.id).status_code, 400)

    def test_reimported_adapter_is_not_the_confirmed_copy(self):
        from backend.models.schemas import selection_revision
        previous = self.choices()["adapter_revision"]
        replacement = self.add_adapter("second")
        self.store.upsert(replacement.model_copy(update={"id": "lora"}))
        reply = self.use("lora", model=self.model.id, expected_revision=selection_revision(self.model),
                         expected_selection=self.current(), expected_adapter_revision=previous)
        self.assertEqual(reply.status_code, 409, reply.text)
        self.assertIs(self.sup._engine, self.working)

    def test_live_revision_does_not_follow_the_library(self):
        first = self.choices()["adapter_revision"]
        reply = self.use(model=self.model.id)
        self.assertEqual(reply.json()["active_adapter_revision"], first)
        replacement = self.add_adapter("second")
        self.store.upsert(replacement.model_copy(update={"id": "lora"}))
        new = self.choices()["adapter_revision"]
        self.assertNotEqual(first, new)
        self.assertEqual(self.sup.status().active_adapter_revision, first)
        stale = dict(self.current(), active_adapter_revision=new)
        self.assertEqual(self.use("", expected_selection=stale).status_code, 409)
        self.assertEqual(self.sup.active_adapter.id, "lora")

"""Linked models and adapters: used where they are; removing them from the library keeps the files."""
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from fastapi.testclient import TestClient

from backend.adapters.linking import link_adapter
from backend.adapters.store import AdapterStore
from backend.models.registry import ModelRegistry
from backend.models.store import ModelStore
from backend.routes import adapters as adapter_routes
from backend.routes import models as model_routes
from backend.server import app


def gguf(path: Path) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(b"GGUF" + b"\0" * 64)
    return path


def transformers_dir(path: Path) -> Path:
    path.mkdir(parents=True, exist_ok=True)
    (path / "config.json").write_text(json.dumps({"architectures": ["LlamaForCausalLM"]}))
    (path / "model.safetensors").write_bytes(b"w" * 2048)
    return path


def adapter_dir(path: Path, base: str = "org/base") -> Path:
    path.mkdir(parents=True, exist_ok=True)
    (path / "adapter_config.json").write_text(json.dumps(
        {"base_model_name_or_path": base, "r": 8, "lora_alpha": 16, "target_modules": ["q_proj", "v_proj"]}))
    (path / "adapter_model.safetensors").write_bytes(b"a" * 4096)
    return path


class LinkedModels(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.home = self.root / "home"
        self.home.mkdir()
        self.outside = self.root / "Downloads"
        self.registry = ModelRegistry(ModelStore(str(self.home / "models.db")), str(self.root / "hub"))
        self.adapters = AdapterStore(str(self.home / "adapters.db"))
        patches = [patch.object(model_routes, "_registry", self.registry),
                   patch.object(adapter_routes, "_store", self.adapters),
                   patch.dict(os.environ, {"MAGNITE_HOME": str(self.home)})]
        for p in patches:
            p.start()
            self.addCleanup(p.stop)
        self.client = TestClient(app)

    def test_link_gguf_and_folder(self):
        file_rec = self.registry.link_local(gguf(self.outside / "tiny.gguf"), "downloads")
        self.assertEqual(file_rec.source, "local")
        self.assertEqual(file_rec.architecture, "GGUF")
        self.assertEqual(file_rec.meta, {"linked": True, "found_in": "downloads"})
        folder = transformers_dir(self.outside / "llama")
        dir_rec = self.registry.link_local(folder, "user:/x")
        self.assertEqual(dir_rec.architecture, "LlamaForCausalLM")
        self.assertEqual(dir_rec.path, str(folder))
        self.assertTrue(dir_rec.meta["linked"])
        self.assertEqual(self.registry.link_local(folder, "user:/x").id, dir_rec.id)

    def test_link_names_a_hub_snapshot_after_its_repo(self):
        snapshot = transformers_dir(self.outside / "cache" / "models--HuggingFaceTB--SmolLM2-135M" / "snapshots" / "12fd25f7")
        rec = self.registry.link_local(snapshot, "user:/x")
        self.assertEqual((rec.name, rec.ref), ("SmolLM2-135M", "HuggingFaceTB/SmolLM2-135M"))

    def test_link_keeps_projector(self):
        rec = self.registry.link_local(gguf(self.outside / "v.gguf"), "downloads",
                                       projector=str(self.outside / "mmproj-v.gguf"))
        self.assertEqual(rec.meta["projector"], str(self.outside / "mmproj-v.gguf"))

    def test_link_does_not_override_import(self):
        path = gguf(self.outside / "tiny.gguf")
        imported = self.registry.import_gguf(str(path))
        linked = self.registry.link_local(path, "downloads")
        self.assertEqual(linked.id, imported.id)
        self.assertNotIn("linked", linked.meta)

    def test_delete_linked_model_keeps_file(self):
        folder = transformers_dir(self.outside / "llama")
        rec = self.registry.link_local(folder, "downloads")
        response = self.client.delete(f"/models/{rec.id}")
        self.assertEqual(response.status_code, 204, response.text)
        self.assertTrue((folder / "model.safetensors").exists())
        self.assertIsNone(self.registry.get_model(rec.id))

    def test_linked_adapter_delete_keeps_dir(self):
        folder = adapter_dir(self.outside / "Robin_LoRA" / "general_adapter")
        rec = link_adapter(self.adapters, folder, "user:/x", "org/base")
        self.assertEqual((rec.rank, rec.alpha, rec.target_modules), (8, 16, "q_proj,v_proj"))
        self.assertTrue(rec.meta["linked"])
        self.assertEqual(link_adapter(self.adapters, folder, "user:/x", "org/base").id, rec.id)
        response = self.client.delete(f"/adapters/{rec.id}")
        self.assertEqual(response.status_code, 204, response.text)
        self.assertTrue((folder / "adapter_model.safetensors").exists())
        self.assertIsNone(self.adapters.get(rec.id))

    def test_missing_flags(self):
        model = self.registry.link_local(gguf(self.outside / "tiny.gguf"), "downloads")
        adapter = link_adapter(self.adapters, adapter_dir(self.outside / "ad"), "downloads", "org/base")
        listed = {m["id"]: m for m in self.client.get("/models").json()}
        self.assertFalse(listed[model.id]["missing"])
        (self.outside / "tiny.gguf").unlink()
        (self.outside / "ad" / "adapter_model.safetensors").unlink()
        listed = {m["id"]: m for m in self.client.get("/models").json()}
        self.assertTrue(listed[model.id]["missing"])
        adapters = {a["id"]: a for a in self.client.get("/adapters").json()}
        self.assertTrue(adapters[adapter.id]["missing"])

    def test_adapter_base_available(self):
        adapter = link_adapter(self.adapters, adapter_dir(self.outside / "ad", base="org/llama"), "downloads",
                               "org/llama")
        self.assertFalse(self.client.get(f"/adapters/{adapter.id}").json()["meta"]["base_available"])
        transformers_dir(self.root / "hub-model")
        from backend.models.schemas import ModelRecord
        self.registry._store.upsert(ModelRecord(id="huggingface:org--llama", name="llama", source="huggingface",
                                                ref="org/llama", path=str(self.root / "hub-model")))
        self.assertTrue(self.client.get(f"/adapters/{adapter.id}").json()["meta"]["base_available"])


if __name__ == "__main__":
    unittest.main()

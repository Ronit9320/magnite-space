"""Hugging Face adapters: listed for a model, downloaded into the adapter store, used and deleted."""
import os
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import httpx
from fastapi.testclient import TestClient

from backend.adapters import hub
from backend.adapters.schemas import AdapterRecord
from backend.adapters.store import AdapterStore
from backend.models.registry import ModelRegistry
from backend.models.schemas import ModelRecord, model_id
from backend.models.store import ModelStore
from backend.routes import adapters as adapter_routes
from backend.routes import models as model_routes
from backend.server import app

BASE = "org/base"
PEFT = ["adapter_config.json", "adapter_model.safetensors", "optimizer.pt", "README.md"]
MERGED = ["config.json", "model.safetensors"]


def files(names, sizes=None):
    return [SimpleNamespace(rfilename=n, size=(sizes or {}).get(n, 10)) for n in names]


def repo(repo_id, names, base=BASE, **extra):
    return SimpleNamespace(id=repo_id, siblings=files(names), tags=[f"base_model:adapter:{base}", "lora"],
                           downloads=7, likes=3, gated=False, last_modified=None, **extra)


class FakeHubApi:
    def __init__(self):
        self.repos = []
        self.infos = {}
        self.queries = []

    def list_models(self, **kwargs):
        self.queries.append(kwargs)
        return iter(self.repos[:kwargs["limit"]])

    def model_info(self, repo_id, **_):
        found = self.infos.get(repo_id)
        if isinstance(found, Exception):
            raise found
        if found is not None:
            return found
        listed = next((r for r in self.repos if r.id == repo_id), None)
        if listed is not None:
            return SimpleNamespace(siblings=files([s.rfilename for s in listed.siblings], {
                "adapter_model.safetensors": 5000, "optimizer.pt": 900000}), tags=listed.tags)
        return SimpleNamespace(siblings=[], tags=[])


class HubFixture(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.home = self.root / "home"
        self.home.mkdir()
        self.cache = self.root / "hub"
        self.cache.mkdir()
        self.models = ModelStore(str(self.home / "models.db"))
        self.registry = ModelRegistry(self.models, str(self.cache))
        self.api = self.registry._api = FakeHubApi()
        self.store = AdapterStore(str(self.home / "adapters.db"))
        for p in (patch.object(model_routes, "_registry", self.registry),
                  patch.object(adapter_routes, "_store", self.store),
                  patch.dict(os.environ, {"MAGNITE_HOME": str(self.home)})):
            p.start()
            self.addCleanup(p.stop)
        self.client = TestClient(app)

    def get(self, name=BASE, **params):
        reply = self.client.get("/adapters/hub", params={"repo": name, **params})
        self.assertEqual(reply.status_code, 200, reply.text)
        return reply.json()

    def base_model(self, weights="model.safetensors"):
        """The base model in the Hub cache and the Library."""
        snap = self.cache / "models--org--base" / "snapshots" / "rev"
        snap.mkdir(parents=True)
        (snap / "config.json").write_text("{}")
        (snap / weights).write_bytes(b"w" * 32)
        self.models.upsert(ModelRecord(id=model_id("huggingface", BASE), name="base", source="huggingface",
                                       ref=BASE, path=str(snap)))
        return snap


class Listing(HubFixture):
    def test_only_adapters_are_listed_in_hub_order(self):
        self.api.repos = [repo("a/merged", MERGED), repo("a/peft", PEFT), repo("a/quants", ["x-Q4_K_M.gguf"]),
                          repo("a/gguf", ["x-lora-f16.gguf"]), repo("a/pickle", ["adapter_config.json", "adapter_model.bin"])]
        data = self.get()
        self.assertEqual([(a["repo_id"], a["kind"]) for a in data["adapters"]],
                         [("a/peft", "peft"), ("a/gguf", "gguf"), ("a/pickle", "pickle")])
        self.assertIsNone(data["next_offset"])
        self.assertEqual(self.api.queries[0]["filter"], f"base_model:adapter:{BASE}")
        self.assertEqual(self.api.queries[0]["sort"], "downloads")

    def test_paging_counts_hub_results(self):
        self.api.repos = [repo(f"a/{i}", PEFT if i % 2 else MERGED) for i in range(10)]
        first = self.get(limit=2)
        self.assertEqual([a["repo_id"] for a in first["adapters"]], ["a/1", "a/3"])
        self.assertEqual(first["next_offset"], 4)
        self.assertEqual([a["repo_id"] for a in self.get(limit=2, offset=4)["adapters"]], ["a/5", "a/7"])

    def test_a_run_of_merged_models_is_bounded(self):
        self.api.repos = [repo(f"a/{i}", MERGED) for i in range(50)]
        data = self.get(limit=4)
        self.assertEqual(data["adapters"], [])
        self.assertEqual(data["next_offset"], 12)

    def test_size_is_the_adapter_weights_only_and_may_be_unknown(self):
        self.api.repos = [repo("a/peft", PEFT), repo("a/broken", PEFT)]
        self.api.infos["a/broken"] = httpx.ConnectError("offline")
        sizes = {a["repo_id"]: a["size_bytes"] for a in self.get()["adapters"]}
        self.assertEqual(sizes, {"a/peft": 5000, "a/broken": None})

    def test_a_quantized_repository_lists_its_original_models_adapters(self):
        self.api.infos["q/base-GGUF"] = SimpleNamespace(
            tags=[f"base_model:{BASE}", f"base_model:quantized:{BASE}"],
            siblings=files(["m-Q4_K_M.gguf", "lora/x-lora.gguf"], {"lora/x-lora.gguf": 200}))
        data = self.get("q/base-GGUF")
        self.assertEqual(data["base"], BASE)
        self.assertEqual(data["in_repo"], [{"path": "lora/x-lora.gguf", "size_bytes": 200, "kind": "gguf"}])
        self.assertEqual(self.api.queries[0]["filter"], f"base_model:adapter:{BASE}")

    def test_downloaded_adapters_and_base_are_marked(self):
        self.api.repos = [repo("a/Peft", PEFT)]
        self.assertFalse(self.get()["base_downloaded"])
        self.base_model()
        self.store.upsert(AdapterRecord(id=hub.hub_adapter_id("a/peft"), name="p", base_model=BASE, path="/x"))
        data = self.get()
        self.assertTrue(data["base_downloaded"])
        self.assertTrue(data["adapters"][0]["downloaded"])
        self.assertEqual(data["adapters"][0]["adapter_id"], hub.hub_adapter_id("a/Peft"))

    def test_errors(self):
        self.api.infos[BASE] = httpx.ConnectError("offline")
        self.assertEqual(self.client.get("/adapters/hub", params={"repo": BASE}).status_code, 502)
        self.assertEqual(self.client.get("/adapters/hub", params={"repo": "a/b/c"}).status_code, 400)


if __name__ == "__main__":
    unittest.main()

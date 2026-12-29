"""Hugging Face adapters: listed for a model, downloaded into the adapter store, used and deleted."""
import os
from pathlib import Path
import sys
import tempfile
import textwrap
import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import httpx
from fastapi import HTTPException
from fastapi.testclient import TestClient
from huggingface_hub.errors import RepositoryNotFoundError

from backend.adapters import hub
from backend.adapters.schemas import AdapterRecord, gguf_path, is_gguf
from backend.adapters.store import AdapterStore
from backend.models.registry import ModelRegistry
from backend.models.schemas import ModelRecord, model_id
from backend.models.store import ModelStore
from backend.routes import adapters as adapter_routes
from backend.routes import models as model_routes
from backend.server import app
from gguf_files import write_adapter, write_model
from test_convert_adapters import write_peft
from test_regressions import FakeEngine, supervisor

# Lays out a real Hub cache for one adapter repository; the repository's name picks what is in it.
FAKE_WORKER = textwrap.dedent(r"""
    import json, os, struct, sys, time
    from pathlib import Path
    repo, cache = sys.argv[1], Path(sys.argv[2])
    mode = repo.rsplit("/", 1)[-1]
    def emit(**kw):
        print(json.dumps(kw), flush=True)
    header = json.dumps({"lora_A": {"dtype": "F32", "shape": [1], "data_offsets": [0, 4]}}).encode()
    weights = struct.pack("<Q", len(header)) + header + b"\0" * 4
    config = {"peft_type": "LORA", "r": 8, "lora_alpha": 16, "target_modules": ["q_proj"],
              "base_model_name_or_path": "/home/someone/qwen"}
    if mode == "infinite":
        config["lora_alpha"] = float("inf")
    if mode == "hugerank":
        config["r"] = 2**70
    if mode == "megatron":
        config.update(megatron_config={}, megatron_core="os")
    files = {"adapter_config.json": json.dumps(config).encode(), "adapter_model.safetensors": weights}
    if mode == "pickle":
        files["adapter_model.bin"] = files.pop("adapter_model.safetensors")
    if mode == "noconfig":
        del files["adapter_config.json"]
    if len(sys.argv) > 3 and sys.argv[3].endswith(".gguf"):   # a GGUF adapter: the test left it in <root>/gguf
        made = cache.parent.parent.parent / "gguf" / sys.argv[3]
        files = {"README.md": b"hello", **({sys.argv[3]: made.read_bytes()} if made.exists() else {})}
    if mode == "twice" and "adapter_model.safetensors" in files and (cache.parent.parent.parent / "broken").exists():
        files["adapter_model.safetensors"] = b"junk"
    folder = cache / ("models--" + repo.replace("/", "--"))
    snap = folder / "snapshots" / "rev9"
    (folder / "blobs").mkdir(parents=True, exist_ok=True); snap.mkdir(parents=True, exist_ok=True)
    for i, (name, data) in enumerate(files.items()):
        blob = folder / "blobs" / f"b{i}"
        blob.write_bytes(data)
        (snap / name).parent.mkdir(parents=True, exist_ok=True)
        if (snap / name).is_symlink(): (snap / name).unlink()
        (snap / name).symlink_to(os.path.relpath(blob, (snap / name).parent))
    emit(total=100); emit(done=50, total=100)
    if mode == "slow":
        (folder / "started").write_text("1"); time.sleep(60)
    emit(done=100, total=100); emit(result="ok", path=str(snap))
""")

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
        script = self.root / "worker.py"
        script.write_text(FAKE_WORKER)
        self.registry = ModelRegistry(
            self.models, str(self.cache), retry_delays=(),
            pull_command=lambda repo, cache, *file: [sys.executable, str(script), repo, cache, *file])
        self.addCleanup(self.registry.shutdown)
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

    def test_paging_ends_at_the_largest_offset_the_route_accepts(self):
        self.api.repos = [repo(f"a/{i}", MERGED) for i in range(1100)]
        self.assertEqual(self.get(limit=1, offset=990)["next_offset"], 993)
        self.assertIsNone(self.get(limit=1, offset=999)["next_offset"])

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
        self.assertEqual(data["in_repo"], [{"path": "lora/x-lora.gguf", "size_bytes": 200, "kind": "gguf",
                                            "downloaded": False, "adapter_id": ""}])
        self.assertEqual(self.api.queries[0]["filter"], f"base_model:adapter:{BASE}")

    def test_every_gguf_adapter_file_is_listed_with_its_size(self):
        many = [f"step-{i:02d}/x-lora-f16.gguf" for i in range(22)]
        self.api.repos = [repo("a/both", [*PEFT, "x-lora-f16.gguf", "x-Q4_K_M.gguf", "mmproj-lora.gguf",
                                            "../x-lora.gguf"]),
                          repo("a/many", many), repo("a/peft", PEFT)]
        both, several, peft = self.get()["adapters"]
        self.assertEqual((both["kind"], both["size_bytes"]), ("peft", 5000))
        self.assertEqual(both["files"], [{"path": "x-lora-f16.gguf", "size_bytes": 10, "downloaded": False,
                                          "adapter_id": ""}])
        self.assertEqual([f["path"] for f in several["files"]], many)
        self.assertEqual(peft["files"], [])
        detail = self.client.get("/models/hub-detail", params={"repo": "a/both"}).json()
        self.assertEqual(detail["adapter_files"], both["files"])

    def test_the_two_formats_of_a_repository_are_marked_separately(self):
        self.api.repos = [repo("a/both", [*PEFT, "x-lora-f16.gguf"])]
        gguf = hub.hub_adapter_id("A/both", "x-lora-f16.gguf")
        self.assertNotEqual(gguf, hub.hub_adapter_id("a/both"))
        self.store.upsert(AdapterRecord(id=gguf, name="p", base_model=BASE, path="/x"))
        row = self.get()["adapters"][0]
        self.assertFalse(row["downloaded"])
        self.assertEqual((row["files"][0]["downloaded"], row["files"][0]["adapter_id"]), (True, gguf))

    def test_a_gguf_version_of_the_model_is_recognised(self):
        self.api.repos = [repo("a/peft", PEFT)]
        self.assertFalse(self.get()["base_gguf"])
        path = write_model(self.root / "m.gguf", base=BASE)   # what it was derived from, not what it is
        self.models.upsert(ModelRecord(id="local:m", name="m", source="local", ref="Other-Q4_K_M.gguf", path=str(path)))
        self.assertFalse(self.get()["base_gguf"])
        self.models.upsert(ModelRecord(id="local:m", name="m", source="local", ref="quants/Base-GGUF", path=str(path)))
        data = self.get()
        self.assertEqual((data["base_gguf"], data["base_gguf_converts"], data["base_downloaded"]), (True, True, False))
        write_model(path, arch="gpt2")   # no standard adapter can be converted for it
        data = self.get()
        self.assertEqual((data["base_gguf"], data["base_gguf_converts"]), (True, False))

    def test_a_second_standard_download_remembers_the_chosen_model(self):
        record = AdapterRecord(id=hub.hub_adapter_id("a/twice"), name="p", base_model=BASE, path="/x", meta={"model": "local:m"})
        self.store.upsert(record)
        snapshot = write_peft(self.root / "snapshot")
        hub.install_adapter(self.store, self.root / "installed", snapshot, "a/twice", BASE)
        self.assertEqual(self.store.get(record.id).meta["model"], "local:m")

    def test_downloaded_adapters_and_base_are_marked(self):
        self.api.repos = [repo("a/Peft", PEFT)]
        self.assertFalse(self.get()["base_downloaded"])
        self.base_model()
        self.store.upsert(AdapterRecord(id=hub.hub_adapter_id("a/peft"), name="p", base_model=BASE, path="/x"))
        data = self.get()
        self.assertTrue(data["base_downloaded"])
        self.assertTrue(data["adapters"][0]["downloaded"])
        self.assertEqual(data["adapters"][0]["adapter_id"], hub.hub_adapter_id("a/Peft"))

    def test_an_adapters_own_page_says_whether_it_is_downloaded(self):
        self.api.repos = [repo("a/peft", PEFT)]
        detail = lambda: self.client.get("/models/hub-detail", params={"repo": "a/peft"}).json()  # noqa: E731
        self.assertEqual((detail()["adapter_for"], detail()["downloaded"]), (BASE, False))
        self.store.upsert(AdapterRecord(id=hub.hub_adapter_id("a/peft"), name="p", base_model=BASE, path="/x"))
        self.assertTrue(detail()["downloaded"])

    def test_errors(self):
        self.api.infos[BASE] = httpx.ConnectError("offline")
        self.assertEqual(self.client.get("/adapters/hub", params={"repo": BASE}).status_code, 502)
        self.assertEqual(self.client.get("/adapters/hub", params={"repo": "a/b/c"}).status_code, 400)

    def test_a_repository_that_is_gone_says_so(self):
        response = httpx.Response(401, request=httpx.Request("GET", "https://huggingface.co/api/models/x"))
        self.api.infos[BASE] = RepositoryNotFoundError("401 Client Error. (Request ID: 1)", response=response)
        for path in ("/adapters/hub", "/models/hub-detail"):
            reply = self.client.get(path, params={"repo": BASE})
            self.assertEqual(reply.status_code, 404, path)
            self.assertIn("wasn't found on Hugging Face", reply.json()["detail"])
            self.assertNotIn("Client Error", reply.json()["detail"])


class PullFixture(HubFixture):
    def pull(self, name, base=BASE, **extra):
        reply = self.client.post("/adapters/pull", json={"repo": name, "base_model": base, **extra})
        self.assertEqual(reply.status_code, 202, reply.text)
        return reply.json()["id"]

    def finished(self, job):
        deadline = time.monotonic() + 15
        while time.monotonic() < deadline:
            status = self.client.get(f"/models/pull/{job}").json()
            if status["status"] not in ("queued", "running"):
                return status
            time.sleep(0.02)
        self.fail("the download did not finish")

    def folder(self, name, file=""):
        return self.home / "adapters" / "hub" / hub.hub_adapter_id(name, file)

    def leftovers(self):
        """Everything under the managed hub folder and the private cache that belongs to no adapter."""
        root = self.home / "adapters"
        kept = [p.name for p in (root / "hub").glob("*")] if (root / "hub").exists() else []
        return [n for n in kept if self.store.get(n) is None], list((root / ".hub-cache").glob("models--*"))


class Downloading(PullFixture):
    def test_an_adapter_lands_in_the_adapter_store(self):
        status = self.finished(self.pull("a/good"))
        self.assertEqual((status["status"], status["progress"]), ("done", 100.0), status)
        record = self.store.get(hub.hub_adapter_id("a/good"))
        self.assertEqual((record.name, record.base_model, record.rank, record.alpha), ("good", BASE, 8, 16))
        self.assertEqual(record.meta["hub"], {"repo": "a/good", "revision": "rev9", "config_base": "/home/someone/qwen"})
        self.assertEqual(Path(record.path), self.folder("a/good"))
        self.assertEqual(sorted(p.name for p in self.folder("a/good").iterdir()),
                         ["adapter_config.json", "adapter_model.safetensors"])
        self.assertFalse(any(p.is_symlink() for p in self.folder("a/good").iterdir()))
        self.assertEqual(self.leftovers(), ([], []))
        self.assertEqual(list(self.cache.iterdir()), [], "the shared Hub cache is not touched")
        self.assertEqual(self.models.list(), [])

    def test_unusable_adapters_fail_and_leave_nothing(self):
        for name in ("a/pickle", "a/noconfig", "a/megatron", "a/infinite", "a/hugerank"):
            status = self.finished(self.pull(name))
            self.assertEqual(status["status"], "error", name)
            self.assertIn("Invalid adapter files", status["error"])
            self.assertIsNone(self.store.get(hub.hub_adapter_id(name)))
            self.assertEqual(self.leftovers(), ([], []), name)

    def test_a_failed_second_download_keeps_the_working_copy(self):
        self.finished(self.pull("a/twice"))
        before = (self.folder("a/twice") / "adapter_model.safetensors").read_bytes()
        self.assertEqual(self.finished(self.pull("a/twice"))["status"], "done")
        (self.root / "broken").write_text("1")
        self.assertEqual(self.finished(self.pull("a/twice"))["status"], "error")
        self.assertEqual((self.folder("a/twice") / "adapter_model.safetensors").read_bytes(), before)
        self.assertIsNotNone(self.store.get(hub.hub_adapter_id("a/twice")))
        self.assertEqual(self.leftovers(), ([], []))

    def test_a_copy_that_cannot_be_registered_does_not_replace_the_working_one(self):
        self.finished(self.pull("a/good"))
        marker = self.folder("a/good") / "marker"
        marker.write_text("first copy")
        with patch.object(self.store, "upsert", side_effect=OSError("disk full")):
            self.assertEqual(self.finished(self.pull("a/good"))["status"], "error")
        self.assertTrue(marker.exists())
        self.assertEqual(self.leftovers(), ([], []))

    def test_cancelling_leaves_nothing(self):
        job = self.pull("a/slow")
        started = self.home / "adapters" / ".hub-cache" / "models--a--slow" / "started"
        deadline = time.monotonic() + 10
        while not started.exists() and time.monotonic() < deadline:
            time.sleep(0.02)
        other = self.client.post("/adapters/pull", json={"repo": "a/good", "base_model": BASE})
        self.assertEqual(other.status_code, 409)
        self.client.post(f"/models/pull/{job}/cancel")
        self.assertEqual(self.finished(job)["status"], "cancelled")
        self.assertEqual(self.store.list(), [])
        self.assertEqual(self.leftovers(), ([], []))

    def test_invalid_ids_are_refused(self):
        for body in ({"repo": "a/b/c", "base_model": BASE}, {"repo": "a/b", "base_model": "../x/y"}):
            self.assertEqual(self.client.post("/adapters/pull", json=body).status_code, 400)

    def test_an_adapter_repository_is_never_registered_as_a_model(self):
        self.api.infos["a/good"] = SimpleNamespace(tags=[f"base_model:adapter:{BASE}"], siblings=[], cardData={})
        status = self.finished(self.registry.pull_hf("a/good"))
        self.assertEqual(status["status"], "error")
        self.assertEqual(status["error"], f"This repository is an adapter for {BASE}. "
                                          "Download it from that model's Adapters tab.")
        self.assertEqual(self.models.list(), [])
        self.assertFalse((self.cache / "models--a--good").exists())

    def test_the_private_cache_is_emptied_at_startup(self):
        stale = self.home / "adapters" / ".hub-cache" / "models--a--old"
        stale.mkdir(parents=True)
        adapter_routes._adapter_setup()
        self.assertFalse(stale.exists())


class DownloadingGguf(PullFixture):
    FILE = "lora/Tuned-lora-f16.gguf"

    def setUp(self):
        super().setUp()
        self.api.repos = [repo("a/both", [*PEFT, self.FILE, "x-Q4_K_M.gguf"])]
        self.source = write_adapter(self.root / "gguf" / self.FILE)
        self.id = hub.hub_adapter_id("a/both", self.FILE)

    def test_it_lands_in_the_adapter_store(self):
        status = self.finished(self.pull("a/both", file=self.FILE))
        self.assertEqual(status["status"], "done", status)
        record = self.store.get(self.id)
        self.assertEqual((record.name, record.base_model, record.architecture), ("Tuned-lora-f16", BASE, "llama"))
        self.assertEqual((record.rank, record.alpha, record.target_modules), (2, 4, "attn_q"))
        self.assertEqual(record.meta, {"format": "gguf", "file": "Tuned-lora-f16.gguf",
                                       "hub": {"repo": "a/both", "revision": "rev9", "file": self.FILE}})
        self.assertTrue(is_gguf(record))
        self.assertEqual(gguf_path(record).read_bytes(), self.source.read_bytes())
        self.assertEqual(sorted(p.name for p in Path(record.path).iterdir()), ["README.md", "Tuned-lora-f16.gguf"])
        self.assertEqual(self.leftovers(), ([], []))
        self.assertEqual(self.models.list(), [])

    def test_a_generic_file_name_takes_the_repositorys_name(self):
        self.assertEqual(hub.gguf_name("a/Pirate", "ggml-adapter-model-f16.gguf"), "Pirate")
        self.assertEqual(hub.gguf_name("a/Pirate", "x/Pirate-v2-lora-Q8_0.gguf"), "Pirate-v2-lora-Q8_0")

    def test_only_an_adapter_file_of_the_repository_can_be_asked_for(self):
        for file in ("x-Q4_K_M.gguf", "other-lora.gguf", "../x-lora.gguf", "adapter_config.json", ""):
            reply = self.client.post("/adapters/pull", json={"repo": "a/both", "base_model": BASE, "file": file})
            self.assertEqual(reply.status_code, 400, file)

    def test_a_file_that_is_no_usable_adapter_is_not_kept(self):
        write_model(self.root / "gguf" / self.FILE)
        status = self.finished(self.pull("a/both", file=self.FILE))
        self.assertEqual((status["status"], status["error"]), ("error", "This file is not an adapter."))
        self.source.unlink()
        self.assertEqual(self.finished(self.pull("a/both", file=self.FILE))["status"], "error")
        self.assertIsNone(self.store.get(self.id))
        self.assertEqual(self.leftovers(), ([], []))

    def test_a_failed_second_download_keeps_the_working_copy(self):
        self.finished(self.pull("a/both", file=self.FILE))
        before = self.source.read_bytes()
        self.source.write_bytes(b"junk")
        self.assertEqual(self.finished(self.pull("a/both", file=self.FILE))["status"], "error")
        self.assertEqual(gguf_path(self.store.get(self.id)).read_bytes(), before)

    def test_a_second_download_remembers_the_chosen_model(self):
        self.finished(self.pull("a/both", file=self.FILE))
        record = self.store.get(self.id)
        self.store.upsert(record.model_copy(update={"name": "Mine", "meta": {**record.meta, "model": "local:x"}}))
        self.finished(self.pull("a/both", file=self.FILE))
        self.assertEqual((self.store.get(self.id).name, self.store.get(self.id).meta["model"]), ("Mine", "local:x"))

    def test_deleting_one_format_keeps_the_other(self):
        self.finished(self.pull("a/both"))
        self.finished(self.pull("a/both", file=self.FILE))
        self.assertEqual(len(self.store.list()), 2)
        with patch.object(adapter_routes, "get_supervisor", return_value=supervisor()):
            self.assertEqual(self.client.delete(f"/adapters/{self.id}").status_code, 204)
        self.assertFalse(self.folder("a/both", self.FILE).exists())
        self.assertTrue((self.folder("a/both") / "adapter_model.safetensors").exists())
        self.assertIsNotNone(self.store.get(hub.hub_adapter_id("a/both")))

    def test_missing_files_and_export(self):
        self.finished(self.pull("a/both", file=self.FILE))
        shown = self.client.get(f"/adapters/{self.id}").json()
        self.assertFalse(shown["missing"])
        self.assertNotIn("base_available", shown["meta"], "any fitting GGUF model will do")
        reply = self.client.post(f"/adapters/export/{self.id}")
        self.assertEqual((reply.status_code, reply.json()["detail"]),
                         (400, "GGUF adapters cannot be exported. Copy the file from its folder instead."))
        gguf_path(self.store.get(self.id)).unlink()
        self.assertTrue(self.client.get(f"/adapters/{self.id}").json()["missing"])


class Using(PullFixture):
    def setUp(self):
        super().setUp()
        self.finished(self.pull("a/good"))
        self.id = hub.hub_adapter_id("a/good")
        self.sup = supervisor()
        self.sup.set_adapter_store(self.store)
        self.engine = self.sup._engine = FakeEngine("working")
        self.sup.model_ref = "working"

    def test_a_missing_or_gguf_only_base_is_reported_and_never_fetched(self):
        for weights in (None, "m-Q4_K_M.gguf"):
            if weights:
                self.base_model(weights)
            self.assertFalse(hub.base_is_downloaded(self.registry, BASE))
            self.assertFalse(self.client.get(f"/adapters/{self.id}").json()["meta"]["base_available"])
            with patch("backend.models.resolution.snapshot_download") as fetch, \
                    self.assertRaisesRegex(ValueError, f"Adapter base model is not downloaded: {BASE}"):
                self.sup.activate_adapter(self.id)
            fetch.assert_not_called()
            self.assertIs(self.sup._engine, self.engine)

    def test_it_runs_on_the_registered_base(self):
        snap = self.base_model()
        self.assertTrue(self.client.get(f"/adapters/{self.id}").json()["meta"]["base_available"])
        with patch("backend.inference.supervisor.TorchPeftEngine") as engine:
            self.sup.activate_adapter(self.id)
        engine.assert_called_once_with(str(snap), str(self.folder("a/good")))

    def test_deleting_removes_its_files_and_keeps_the_base(self):
        snap = self.base_model()
        with patch.object(adapter_routes, "get_supervisor", return_value=self.sup):
            self.assertEqual(self.client.delete(f"/adapters/{self.id}").status_code, 204)
        self.assertFalse(self.folder("a/good").exists())
        self.assertIsNone(self.store.get(self.id))
        self.assertTrue(snap.exists())

    def test_the_shared_folder_itself_is_never_removed(self):
        with self.assertRaises(HTTPException):
            adapter_routes._remove_local(AdapterRecord(id="x", name="x", base_model="b",
                                                       path=str(self.home / "adapters" / "hub")))
        self.assertTrue(self.folder("a/good").exists())


if __name__ == "__main__":
    unittest.main()

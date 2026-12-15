"""Device scan service and /storage routes over temp places: linking, needs-setup, ignoring,
folder removal, deletion refusals and leftovers. The real home and caches are never touched."""
import json
import os
from pathlib import Path
import tempfile
import time
import unittest
from unittest.mock import patch

from fastapi.testclient import TestClient

from backend.adapters.store import AdapterStore
from backend.models.registry import ModelRegistry
from backend.models.schemas import PullJob
from backend.models.store import ModelStore
from backend.routes import adapters as adapter_routes
from backend.routes import models as model_routes
from backend.routes import storage as storage_routes
from backend.routes import training as training_routes
from backend.server import app
from backend.storage.places import Place
from backend.storage.scanner import DeviceScanner
from backend.storage.scanstate import ScanState
from backend.training.datasets import DatasetStore


def write(path: Path, data: bytes) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return path


def pairs_jsonl(path: Path, minimum: int = 1_000_100) -> Path:
    row = json.dumps({"prompt": "What is two plus two?", "response": "Four."}) + "\n"
    return write(path, (row * (minimum // len(row) + 1)).encode())


def bank_csv(path: Path) -> Path:
    row = "2026-12-01,-42.50,Corner Grocery Store\n"
    return write(path, ("date,amount,payee\n" + row * (2_000_000 // len(row) + 1)).encode())


def adapter(path: Path) -> Path:
    write(path / "adapter_config.json", b'{"base_model_name_or_path": "org/base", "r": 8}')
    write(path / "adapter_model.safetensors", b"a" * 256)
    return path


class Scan(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.home = self.root / "magnite"
        self.hub = self.root / "hf" / "hub"
        self.hf_datasets = self.root / "hf" / "datasets"
        self.downloads = self.root / "Downloads"
        self.ollama = self.root / "ollama"
        for folder in (self.home, self.hub, self.hf_datasets, self.downloads, self.ollama):
            folder.mkdir(parents=True)
        self.registry = ModelRegistry(ModelStore(str(self.home / "models.db")), str(self.hub))
        self.datasets = DatasetStore(str(self.home / "datasets"), str(self.home / "datasets.db"))
        self.adapters = AdapterStore(str(self.home / "adapters.db"))
        self.scanner = DeviceScanner(
            self.registry, self.datasets, self.adapters, ScanState(str(self.home / "device_scan.json")),
            places=lambda: self.places(), hub_cache=str(self.hub), datasets_cache=str(self.hf_datasets),
            app_home=str(self.home), recent_seconds=0)
        patches = [patch.object(model_routes, "_registry", self.registry),
                   patch.object(adapter_routes, "_store", self.adapters),
                   patch.object(training_routes, "_datasets", self.datasets),
                   patch.object(storage_routes, "_scanner", self.scanner),
                   patch.dict(os.environ, {"MAGNITE_HOME": str(self.home)})]
        for p in patches:
            p.start()
            self.addCleanup(p.stop)
        self.client = TestClient(app)

    def places(self):
        return [Place("hf_hub", self.hub, "huggingface", False, "Hugging Face model cache"),
                Place("hf_datasets", self.hf_datasets, "huggingface", False, "Hugging Face datasets cache"),
                Place("ollama", self.ollama, "ollama", True, "Ollama"),
                Place("downloads", self.downloads, "user", False, "Downloads")]

    def results(self):
        response = self.client.get("/storage/scan")
        self.assertEqual(response.status_code, 200, response.text)
        return response.json()

    def test_scan_links_and_reports(self):
        gguf = write(self.downloads / "tiny.gguf", b"GGUF" + b"\0" * 64)
        pairs = pairs_jsonl(self.downloads / "pairs.jsonl")
        bank = bank_csv(self.downloads / "bank.csv")
        self.scanner.run(include_user=False)
        result = self.results()
        linked = {(i["kind"], i["path"]) for i in result["linked"]}
        self.assertIn(("model", str(gguf)), linked)
        self.assertIn(("dataset", str(pairs)), linked)
        self.assertEqual([i["path"] for i in result["needs_setup"]], [str(bank)])
        listed = [d["path"] for d in self.client.get("/datasets").json()]
        self.assertNotIn(str(bank), listed)
        self.assertIn(str(pairs), listed)
        place = {p["key"]: p for p in result["places"]}
        self.assertEqual(place["downloads"]["linked"], 2)
        self.assertTrue(place["ollama"]["read_only"])
        self.assertIn("downloads", result["last_scan"])
        self.assertFalse(result["running"])

    def test_same_file_once(self):
        write(self.downloads / "tiny.gguf", b"GGUF" + b"\0" * 64)
        self.scanner.state.add_folder(str(self.root))   # contains Downloads, the caches and the app home
        self.scanner.run(include_user=True)
        self.scanner.run(include_user=True)
        models = [m for m in self.client.get("/models").json() if m["source"] == "local"]
        self.assertEqual(len(models), 1)
        self.assertEqual(models[0]["meta"]["found_in"], "downloads")

    def test_user_folder_containing_app_home_and_caches(self):
        write(self.home / "datasets" / "own.jsonl", b"x" * 1_000_100)
        write(self.hub / "models--org--m" / "snapshots" / "r" / "config.json", b'{"architectures":["T"]}')
        write(self.hub / "models--org--m" / "snapshots" / "r" / "model.safetensors", b"w" * 64)
        self.scanner.state.add_folder(str(self.root))
        self.scanner.run(include_user=True)
        paths = [i["path"] for i in self.results()["linked"]]
        self.assertFalse(any(Path(p).is_relative_to(self.home) or Path(p).is_relative_to(self.hub) for p in paths))

    def test_forget_and_restore(self):
        pairs = pairs_jsonl(self.downloads / "pairs.jsonl")
        self.scanner.run(include_user=False)
        dataset_id = next(i["id"] for i in self.results()["linked"] if i["kind"] == "dataset")
        self.assertEqual(self.client.delete(f"/datasets/{dataset_id}").status_code, 204)
        self.assertTrue(pairs.exists())
        self.scanner.run(include_user=False)
        result = self.results()
        self.assertEqual([i for i in result["linked"] if i["kind"] == "dataset"], [])
        self.assertEqual(result["ignored"], [str(pairs)])
        response = self.client.post("/storage/ignored/restore", json={"path": str(pairs)})
        self.assertEqual(response.status_code, 200, response.text)
        self.scanner.run(include_user=False)
        self.assertEqual([i["path"] for i in self.results()["linked"] if i["kind"] == "dataset"], [str(pairs)])

    def test_remove_folder_removes_links(self):
        projects = self.root / "Projects"
        folder = adapter(projects / "Robin_LoRA" / "general_adapter")
        added = self.client.post("/storage/folders", json={"path": str(projects)})
        self.assertEqual(added.status_code, 201, added.text)
        self.assertEqual(self.client.get("/storage/folders").json(), [str(projects)])
        self.scanner.run(include_user=True)
        self.assertEqual(len(self.client.get("/adapters").json()), 1)
        response = self.client.delete("/storage/folders", params={"path": str(projects)})
        self.assertEqual(response.json(), {"links_removed": 1})
        self.assertTrue((folder / "adapter_model.safetensors").exists())
        self.assertEqual(self.client.get("/adapters").json(), [])
        self.assertEqual(self.client.get("/storage/folders").json(), [])

    def test_add_folder_rejects_bad_paths(self):
        self.assertEqual(self.client.post("/storage/folders", json={"path": "relative"}).status_code, 400)
        missing = self.client.post("/storage/folders", json={"path": str(self.root / "nope")})
        self.assertEqual(missing.status_code, 400)

    def test_link_needs_setup_with_mapping(self):
        bank = bank_csv(self.downloads / "bank.csv")
        self.scanner.run(include_user=False)
        mapping = {"kind": "prompt_response", "prompt": "payee", "response": "amount"}
        response = self.client.post("/storage/link", json={"path": str(bank), "mapping": mapping})
        self.assertEqual(response.status_code, 201, response.text)
        self.assertIn(str(bank), [d["path"] for d in self.client.get("/datasets").json()])
        self.assertEqual(self.results()["needs_setup"], [])
        stranger = self.client.post("/storage/link", json={"path": str(self.root / "x.csv"), "mapping": mapping})
        self.assertEqual(stranger.status_code, 404)

    def test_delete_file_refusals(self):
        lmstudio = self.root / "lmstudio"
        studio_model = write(lmstudio / "org" / "model.gguf", b"GGUF" + b"\0" * 64)
        ollama_blob = write(self.ollama / "blobs" / "sha256-x", b"GGUF" + b"\0" * 64)
        downloaded = write(self.downloads / "tiny.gguf", b"GGUF" + b"\0" * 1000)
        self.places = lambda: [Place("ollama", self.ollama, "ollama", True, "Ollama"),
                               Place("lmstudio", lmstudio, "lmstudio", True, "LM Studio"),
                               Place("downloads", self.downloads, "user", False, "Downloads")]
        self.scanner.run(include_user=False)
        by_path = {i["path"]: i for i in self.results()["linked"]}
        self.assertNotIn(str(ollama_blob), by_path)   # Ollama's own store is never linked
        refused = self.client.delete("/storage/file", params={"kind": "model", "id": by_path[str(studio_model)]["id"]})
        self.assertEqual(refused.status_code, 403)
        self.assertTrue(studio_model.exists())
        allowed = self.client.delete("/storage/file", params={"kind": "model", "id": by_path[str(downloaded)]["id"]})
        self.assertEqual(allowed.status_code, 200, allowed.text)
        self.assertGreaterEqual(allowed.json()["bytes_freed"], 1004)
        self.assertFalse(downloaded.exists())
        self.assertIsNone(self.registry.get_model(by_path[str(downloaded)]["id"]))
        self.assertNotIn(str(downloaded), self.scanner.state.ignored())

    def test_leftovers_listed_and_deleted(self):
        folder = self.hub / "models--org--stub"
        write(folder / "blobs" / "c", b'{"architectures":["T"]}')
        os.makedirs(folder / "snapshots" / "r")
        os.symlink("../../blobs/c", folder / "snapshots" / "r" / "config.json")
        self.scanner.run(include_user=False)
        leftovers = self.results()["leftovers"]
        self.assertEqual([(i["kind"], i["repo"]) for i in leftovers], [("no_weights", "org/stub")])
        response = self.client.delete("/storage/leftovers", params={"id": leftovers[0]["id"]})
        self.assertEqual(response.status_code, 200, response.text)
        self.assertFalse(folder.exists())
        self.assertEqual(self.results()["leftovers"], [])
        self.assertEqual(self.client.delete("/storage/leftovers", params={"id": "nope"}).status_code, 404)

    def test_scan_skips_active_download(self):
        folder = self.hub / "models--org--busy"
        write(folder / "snapshots" / "r" / "config.json", b"{}")
        self.registry._jobs["j"] = PullJob(id="j", ref="org/busy", source="huggingface", status="running")
        self.scanner.run(include_user=False)
        self.assertEqual(self.results()["leftovers"], [])

    def test_other_data_and_hf_dataset_splits(self):
        entry = self.hf_datasets / "org___set" / "default" / "0.0.0" / "abc"
        write(entry / "dataset_info.json", b'{"splits": {"train": {}}}')
        write(self.ollama / "blobs" / "sha256-1", b"o" * 300)
        self.scanner.run(include_user=False)
        result = self.results()
        other = {o["owner"]: o for o in result["other"]}
        self.assertEqual(other["ollama"]["bytes"], 300)
        self.assertFalse(other["ollama"]["deletable"])

    def test_post_scan_starts_in_background(self):
        response = self.client.post("/storage/scan", json={"places": "all"})
        self.assertEqual(response.status_code, 202)
        deadline = time.time() + 5
        while self.results()["running"] and time.time() < deadline:
            time.sleep(0.05)
        self.assertFalse(self.results()["running"])
        self.assertEqual(self.client.post("/storage/scan", json={"places": "nope"}).status_code, 422)

    def test_stop_ends_a_running_scan(self):
        for i in range(300):
            write(self.downloads / f"d{i}" / "x.txt", b"x")
        slow_link = self.scanner._link

        def slow(*args):
            time.sleep(0.05)
            return slow_link(*args)

        for i in range(40):
            write(self.downloads / f"m{i}.gguf", b"GGUF" + b"\0" * 8)
        with patch.object(self.scanner, "_link", side_effect=slow):
            self.assertTrue(self.scanner.start(include_user=False))
            time.sleep(0.1)
            started = time.time()
            self.scanner.stop(timeout=5)
            self.assertLess(time.time() - started, 1.0)
        self.assertFalse(self.results()["running"])
        self.assertLess(len([m for m in self.registry.list_models() if m.source == "local"]), 40)

    def test_delete_plain_file_in_datasets_cache_deletes_only_that_file(self):
        loose = pairs_jsonl(self.hf_datasets / "loose.jsonl")
        keep = write(self.hf_datasets / "org___set" / "default" / "0.0.0" / "abc" / "dataset_info.json", b"{}")
        hub_file = write(self.hub / "keep.txt", b"k")
        self.scanner.run(include_user=False)
        item = next(i for i in self.results()["linked"] if i["path"] == str(loose))
        response = self.client.delete("/storage/file", params={"kind": "dataset", "id": item["id"]})
        self.assertEqual(response.status_code, 200, response.text)
        self.assertFalse(loose.exists())
        self.assertTrue(keep.exists() and hub_file.exists() and self.hf_datasets.exists())

    def test_datasets_cache_downloads_folder_is_not_walked(self):
        pairs_jsonl(self.hf_datasets / "downloads" / "extracted" / "h" / "train.jsonl")
        self.scanner.run(include_user=False)
        self.assertEqual(self.results()["linked"], [])

    def test_leftover_delete_refused_once_its_repo_is_downloading(self):
        folder = self.hub / "models--org--stub"
        write(folder / "snapshots" / "r" / "config.json", b"{}")
        self.scanner.run(include_user=False)
        leftover = self.results()["leftovers"][0]
        self.registry._jobs["j"] = PullJob(id="j", ref="org/stub", source="huggingface", status="running")
        response = self.client.delete("/storage/leftovers", params={"id": leftover["id"]})
        self.assertEqual(response.status_code, 409, response.text)
        self.assertTrue(folder.exists())

    def test_delete_file_refused_while_the_model_is_loaded(self):
        gguf = write(self.downloads / "tiny.gguf", b"GGUF" + b"\0" * 64)
        self.scanner.run(include_user=False)
        item = next(i for i in self.results()["linked"] if i["path"] == str(gguf))
        from backend.inference.supervisor import get_supervisor
        sup = get_supervisor()
        with patch.object(sup, "_engine", object()), patch.object(sup, "model_ref", item["id"]):
            response = self.client.delete("/storage/file", params={"kind": "model", "id": item["id"]})
        self.assertEqual(response.status_code, 409, response.text)
        self.assertTrue(gguf.exists())
        self.assertIsNotNone(self.registry.get_model(item["id"]))

    def test_delete_file_keeps_the_record_when_files_cannot_be_removed(self):
        gguf = write(self.downloads / "tiny.gguf", b"GGUF" + b"\0" * 64)
        self.scanner.run(include_user=False)
        item = next(i for i in self.results()["linked"] if i["path"] == str(gguf))
        with patch("pathlib.Path.unlink", side_effect=OSError("locked")):
            response = self.client.delete("/storage/file", params={"kind": "model", "id": item["id"]})
        self.assertNotEqual(response.status_code, 200)
        self.assertIsNotNone(self.registry.get_model(item["id"]))

    def test_symlinked_downloads_and_its_target_link_once(self):
        real = self.root / "mnt" / "Downloads"
        pairs_jsonl(real / "pairs.jsonl")
        os.rmdir(self.downloads)
        os.symlink(real, self.downloads)
        self.scanner.state.add_folder(str(self.root / "mnt"))
        self.scanner.run(include_user=True)
        self.assertEqual(len([d for d in self.client.get("/datasets").json()]), 1)

    def test_folder_inside_the_app_home_or_hub_is_refused(self):
        (self.home / "datasets").mkdir(exist_ok=True)
        for folder in (self.home / "datasets", self.hub):
            response = self.client.post("/storage/folders", json={"path": str(folder)})
            self.assertEqual(response.status_code, 400, response.text)

    def test_app_datasets_are_never_linked(self):
        source = pairs_jsonl(self.root / "elsewhere" / "pairs.jsonl")
        owned = self.datasets.ingest_path(str(source))
        self.scanner.state.add_folder(str(Path(owned.path).parent.parent.parent))   # contains the app home
        self.scanner.run(include_user=True)
        linked = [i["path"] for i in self.results()["linked"]]
        self.assertNotIn(owned.path, linked)

    def test_remove_folder_refused_while_scanning(self):
        projects = self.root / "Projects"
        projects.mkdir()
        self.scanner.state.add_folder(str(projects))
        with patch.object(self.scanner, "_running", True):
            response = self.client.delete("/storage/folders", params={"path": str(projects)})
        self.assertEqual(response.status_code, 409, response.text)
        self.assertEqual(self.scanner.state.folders(), [str(projects)])

    def test_delete_all_needs_the_scan_the_user_saw(self):
        folder = self.hub / "models--org--stub"
        write(folder / "snapshots" / "r" / "config.json", b"{}")
        self.scanner.run(include_user=False)
        seen = self.results()["generation"]
        self.scanner.run(include_user=False)
        stale = self.client.delete("/storage/leftovers", params={"all": "true", "generation": seen})
        self.assertEqual(stale.status_code, 409, stale.text)
        self.assertTrue(folder.exists())
        current = self.client.delete("/storage/leftovers", params={"all": "true", "generation": self.results()["generation"]})
        self.assertEqual(current.status_code, 200, current.text)
        self.assertFalse(folder.exists())


class StartupScan(unittest.TestCase):
    def test_startup_scan_can_be_switched_off(self):
        with tempfile.TemporaryDirectory() as home, \
                patch.dict(os.environ, {"MAGNITE_HOME": home, "MAGNITE_STARTUP_SCAN": "0"}), \
                patch.object(DeviceScanner, "start") as start, \
                patch("backend.routes.models._get_registry"), patch("backend.routes.adapters._get_store"), \
                patch("backend.routes.training._get_datasets"), patch.object(storage_routes, "_scanner", None):
            storage_routes._storage_setup()
            start.assert_not_called()
            self.assertIsNotNone(storage_routes._scanner)


if __name__ == "__main__":
    unittest.main()

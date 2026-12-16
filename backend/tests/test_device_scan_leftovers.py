"""Device scan leftovers: unfinished downloads, weightless repos, unused blobs, duplicate original/
weights and unfinished dataset builds — found and deleted in a temp Hugging Face cache only."""
import os
from pathlib import Path
import tempfile
import time
import unittest

from backend.models.registry import ModelRegistry
from backend.models.store import ModelStore
from backend.storage.leftovers import Leftover, delete_leftover, find_leftovers


def write(path: Path, data: bytes = b"x") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return path


def link(snapshot: Path, name: str, blob: Path) -> Path:
    target = snapshot / name
    target.parent.mkdir(parents=True, exist_ok=True)
    target.symlink_to(os.path.relpath(blob, target.parent))
    return target


class Leftovers(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.hub = self.root / "hub"
        self.datasets = self.root / "datasets"
        self.hub.mkdir()
        self.datasets.mkdir()
        self.registry = ModelRegistry(ModelStore(str(self.root / "models.db")), str(self.hub))

    def repo(self, repo_id: str) -> Path:
        return self.hub / ("models--" + repo_id.replace("/", "--"))

    def find(self, library=(), active=(), partials=(), recent_guard=False):
        return find_leftovers(self.hub, self.datasets, set(library), set(active), list(partials),
                              recent_seconds=3600 if recent_guard else 0)

    def test_no_weights_folder(self):
        folder = self.repo("Qwen/Qwen3.5-2B")
        blob = write(folder / "blobs" / "c1", b'{"architectures":["Q"]}')
        snap = folder / "snapshots" / "r1"
        link(snap, "config.json", blob)
        write(self.hub / ".locks" / folder.name / "c1.lock", b"")
        found = self.find()
        self.assertEqual([(i.kind, i.repo) for i in found], [("no_weights", "Qwen/Qwen3.5-2B")])
        self.assertEqual(self.find(library=[snap]), [])
        freed = delete_leftover(found[0], self.hub, self.datasets, registry=self.registry)
        self.assertGreater(freed, 0)
        self.assertFalse(folder.exists())
        self.assertFalse((self.hub / ".locks" / folder.name).exists())

    def test_unused_root_blob(self):
        shared = self.hub / "blobs" / "66"
        blob = write(shared / "66bd", b"z" * 500)
        write(shared / "66bd.lock", b"")
        write(shared / "66bd.refs", b"models--org--gone/blobs/abc\n")
        old = time.time() - 7200
        for path in shared.iterdir():
            os.utime(path, (old, old))
        found = self.find()
        self.assertEqual([(i.kind, i.size) for i in found], [("unused_file", 500)])
        self.assertEqual(delete_leftover(found[0], self.hub, self.datasets, registry=self.registry), 500)
        self.assertFalse(shared.exists())   # the emptied shard folder goes too
        self.assertFalse(blob.exists())

    def test_cache_marker_files_are_not_leftovers(self):
        marker = write(self.hub / "blobs" / ".huggingface-shared-blobs", b"1")
        old = time.time() - 7200
        os.utime(marker, (old, old))
        self.assertEqual(self.find(), [])

    def test_root_blob_still_referenced_or_recent_is_kept(self):
        shared = self.hub / "blobs" / "66"
        write(shared / "66bd", b"z" * 500)
        write(self.repo("org/live") / "blobs" / "abc", b"z")
        write(shared / "66bd.refs", b"models--org--live/blobs/abc\n")
        old = time.time() - 7200
        os.utime(shared / "66bd", (old, old))
        self.assertEqual([i for i in self.find() if i.kind == "unused_file"], [])
        (shared / "66bd.refs").write_bytes(b"models--org--gone/blobs/abc\n")   # fresh mtime: may be arriving
        self.assertEqual([i for i in self.find(recent_guard=True) if i.kind == "unused_file"], [])

    def test_unused_repo_blob(self):
        folder = self.repo("org/m")
        weights = write(folder / "blobs" / "w", b"w" * 50)
        config = write(folder / "blobs" / "c", b'{"architectures":["T"]}')
        write(folder / "blobs" / "stale", b"s" * 70)
        snap = folder / "snapshots" / "r1"
        link(snap, "config.json", config)
        link(snap, "model.safetensors", weights)
        found = self.find(library=[snap])
        self.assertEqual([(i.kind, i.size) for i in found], [("unused_file", 70)])

    def test_original_weights(self):
        folder = self.repo("meta-llama/Llama-3.2-1B-Instruct")
        config = write(folder / "blobs" / "c", b'{"architectures":["LlamaForCausalLM"]}')
        weights = write(folder / "blobs" / "w", b"w" * 100)
        pth = write(folder / "blobs" / "p", b"p" * 300)
        params = write(folder / "blobs" / "q", b"{}")
        snap = folder / "snapshots" / "r1"
        link(snap, "config.json", config)
        link(snap, "model.safetensors", weights)
        link(snap, "original/consolidated.00.pth", pth)
        link(snap, "original/params.json", params)
        found = self.find(library=[snap])
        self.assertEqual([(i.kind, i.size) for i in found], [("original_weights", 302)])
        delete_leftover(found[0], self.hub, self.datasets, registry=self.registry)
        self.assertFalse((snap / "original").exists())
        self.assertFalse(pth.exists())
        self.assertTrue(weights.exists())
        self.assertTrue(ModelRegistry._has_model_weights(snap))

    def test_original_only_repo_is_not_a_leftover(self):
        folder = self.repo("org/raw")
        pth = write(folder / "blobs" / "p", b"p")
        link(folder / "snapshots" / "r1", "original/consolidated.00.pth", pth)
        self.assertNotIn("original_weights", [i.kind for i in self.find()])

    def test_full_models_in_other_layouts_are_not_leftovers(self):
        for repo, files in {"org/diffusers": ["transformer/diffusion_pytorch_model.safetensors", "model_index.json"],
                            "org/whisper": ["ggml-base.bin"], "org/onnx": ["onnx/model.onnx", "config.json"],
                            "org/big": ["weights.data"]}.items():
            folder = self.repo(repo)
            for name in files:
                size = 60_000_000 if name == "weights.data" else 64
                blob = write(folder / "blobs" / name.replace("/", "_"), b"w" * size)
                link(folder / "snapshots" / "r1", name, blob)
        self.assertEqual([i for i in self.find() if i.kind == "no_weights"], [])

    def test_recently_changed_repo_folders_are_not_leftovers(self):
        folder = self.repo("org/arriving")
        link(folder / "snapshots" / "r1", "config.json", write(folder / "blobs" / "c"))
        write(folder / "blobs" / "unused", b"u")
        self.assertEqual(self.find(recent_guard=True), [])

    def test_datasets_downloads_folder_is_not_a_dataset(self):
        write(self.datasets / "downloads" / "extracted" / "abc" / "train.jsonl", b"{}")
        self.assertEqual(self.find(), [])

    def test_unfinished_dataset(self):
        top = self.datasets / "HuggingFaceH4___ultrachat_200k"
        entry = top / "default" / "0.0.0" / "8049"
        entry.mkdir(parents=True)
        write(entry.parent / "8049.incomplete_info.lock", b"")
        write(entry / "partial.arrow", b"a" * 40)
        write(self.datasets / "_lockfile_ultrachat.lock", b"")
        found = self.find()
        self.assertEqual([(i.kind, i.path) for i in found], [("unfinished_dataset", top)])
        delete_leftover(found[0], self.hub, self.datasets, registry=self.registry)
        self.assertFalse(top.exists())

    def test_finished_dataset_is_not_a_leftover(self):
        entry = self.datasets / "org___set" / "default" / "0.0.0" / "abc"
        write(entry / "dataset_info.json", b'{"splits": {"train": {}}}')
        write(entry / "set-train.arrow")
        self.assertEqual(self.find(), [])

    def test_unfinished_download_from_partials(self):
        folder = self.repo("org/part")
        write(folder / "blobs" / "b.incomplete", b"i" * 80)
        partials = self.registry.list_partial_downloads()
        found = self.find(partials=partials)
        self.assertEqual([(i.kind, i.repo, i.size) for i in found], [("unfinished", "org/part", 80)])
        delete_leftover(found[0], self.hub, self.datasets, registry=self.registry)
        self.assertFalse(folder.exists())

    def test_active_repo_skipped(self):
        folder = self.repo("org/busy")
        link(folder / "snapshots" / "r1", "config.json", write(folder / "blobs" / "c"))
        self.assertEqual(self.find(active=["org/busy"]), [])

    def test_delete_outside_refused(self):
        outside = write(self.root / "elsewhere" / "file", b"keep")
        item = Leftover(id="x", kind="unused_file", path=outside, size=4, repo="", label="file")
        with self.assertRaises(ValueError):
            delete_leftover(item, self.hub, self.datasets, registry=self.registry)
        self.assertTrue(outside.exists())

    def test_ids_are_stable(self):
        folder = self.repo("org/x")
        link(folder / "snapshots" / "r1", "config.json", write(folder / "blobs" / "c"))
        self.assertEqual([i.id for i in self.find()], [i.id for i in self.find()])


if __name__ == "__main__":
    unittest.main()

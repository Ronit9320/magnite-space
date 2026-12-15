"""Device scan: known places, the saved folder list, and classifying files on disk.

Every tree is built in a temp directory; nothing outside it is read.
"""
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

from backend.storage.places import Place, known_places
from backend.storage.scanstate import ScanState
from backend.storage.walker import hf_dataset_splits, walk


def write(path: Path, data: bytes = b"x") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return path


def model_dir(path: Path) -> Path:
    write(path / "config.json", b'{"architectures":["LlamaForCausalLM"]}')
    write(path / "model.safetensors", b"w" * 64)
    return path


def user_place(path: Path) -> Place:
    return Place(key=f"user:{path}", path=path, owner="user", read_only=False, label=str(path))


class TempCase(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()


class KnownPlaces(TempCase):
    def test_known_places_only_existing(self):
        home = self.root / "home"
        (home / ".ollama" / "models").mkdir(parents=True)
        # Only Linux reads XDG_DOWNLOAD_DIR; macOS and Windows use ~/Downloads.
        downloads = home / ("Dl" if sys.platform.startswith("linux") else "Downloads")
        downloads.mkdir()
        write(home / ".config" / "user-dirs.dirs", b'XDG_DOWNLOAD_DIR="$HOME/Dl"\n')
        env = {"HF_HOME": str(home / ".cache" / "huggingface")}
        places = {p.key: p for p in known_places(home=home, env=env)}
        self.assertEqual(set(places), {"ollama", "downloads"})
        self.assertEqual(places["downloads"].path, downloads)
        self.assertTrue(places["ollama"].read_only)
        self.assertFalse(places["downloads"].read_only)

        (home / ".cache" / "huggingface" / "hub").mkdir(parents=True)
        (home / ".cache" / "huggingface" / "datasets").mkdir(parents=True)
        keys = {p.key for p in known_places(home=home, env=env)}
        self.assertIn("hf_hub", keys)
        self.assertIn("hf_datasets", keys)


class DownloadsPointingAtHome(TempCase):
    def test_xdg_download_dir_set_to_home_falls_back_to_downloads(self):
        home = self.root / "home"
        (home / "Downloads").mkdir(parents=True)
        write(home / ".config" / "user-dirs.dirs", b'XDG_DOWNLOAD_DIR="$HOME/"\n')
        places = {p.key: p for p in known_places(home=home, env={})}
        self.assertEqual(places["downloads"].path, home / "Downloads")

    def test_no_downloads_place_when_only_home_is_named(self):
        home = self.root / "home"
        home.mkdir()
        write(home / ".config" / "user-dirs.dirs", b'XDG_DOWNLOAD_DIR="$HOME"\n')
        self.assertNotIn("downloads", {p.key for p in known_places(home=home, env={})})


class State(TempCase):
    def test_scan_state_roundtrip_and_corrupt(self):
        path = self.root / "device_scan.json"
        folder = self.root / "projects"
        folder.mkdir()
        state = ScanState(str(path))
        self.assertEqual(state.add_folder(str(folder)), str(folder))
        state.ignore(str(folder / "a.gguf"))
        state.set_last_scan("downloads", "2026-12-15T00:00:00Z")
        again = ScanState(str(path))
        self.assertEqual(again.folders(), [str(folder)])
        self.assertEqual(again.ignored(), [str(folder / "a.gguf")])
        self.assertEqual(again.last_scan(), {"downloads": "2026-12-15T00:00:00Z"})
        again.restore(str(folder / "a.gguf"))
        again.remove_folder(str(folder))
        third = ScanState(str(path))
        self.assertEqual((third.folders(), third.ignored()), ([], []))

        path.write_text("{")
        broken = ScanState(str(path))
        self.assertEqual(broken.folders(), [])
        with self.assertRaises(ValueError):
            broken.add_folder("relative/path")
        with self.assertRaises(ValueError):
            broken.add_folder(str(self.root / "missing"))

    def test_drop_ignored_under(self):
        state = ScanState(str(self.root / "s.json"))
        state.ignore(str(self.root / "a" / "x.gguf"))
        state.ignore(str(self.root / "b" / "y.gguf"))
        state.drop_ignored_under(str(self.root / "a"))
        self.assertEqual(state.ignored(), [str(self.root / "b" / "y.gguf")])


class Walker(TempCase):
    def test_walk_classifies(self):
        top = self.root / "top"
        model_dir(top / "m")
        write(top / "x.gguf", b"GGUF" + b"\0" * 32)
        write(top / "mmproj-x.gguf", b"GGUF" + b"\0" * 32)
        write(top / "fake.gguf", b"NOPE" + b"\0" * 32)
        write(top / "a" / "adapter_config.json", b'{"base_model_name_or_path":"org/base"}')
        write(top / "a" / "adapter_model.safetensors", b"a" * 32)
        write(top / "d.jsonl", b"{}\n" * 333_334)   # 1,000,002 bytes
        write(top / "small.csv", b"a,b\n1,2\n")
        finds, limit = walk(user_place(top), skip=[])
        self.assertFalse(limit)
        by_path = {f.path: f for f in finds}
        self.assertEqual(by_path[top / "m"].kind, "model_dir")
        self.assertEqual(by_path[top / "x.gguf"].kind, "gguf")
        self.assertEqual(by_path[top / "x.gguf"].extra.get("projector"), str(top / "mmproj-x.gguf"))
        self.assertEqual(by_path[top / "a"].kind, "adapter")
        self.assertEqual(by_path[top / "a"].extra["base_model"], "org/base")
        self.assertEqual(by_path[top / "d.jsonl"].kind, "dataset_file")
        self.assertEqual(by_path[top / "d.jsonl"].extra["format"], "jsonl")
        for absent in ("fake.gguf", "small.csv", "mmproj-x.gguf"):
            self.assertNotIn(top / absent, by_path)
        self.assertTrue(all(f.place == f"user:{top}" for f in finds))
        self.assertGreater(by_path[top / "m"].size, 0)

    def test_walk_skips(self):
        top = self.root / "top"
        model_dir(top / ".git" / "m")
        model_dir(top / "node_modules" / "m")
        write(top / "env" / "pyvenv.cfg", b"home = /usr\n")
        model_dir(top / "env" / "m")
        model_dir(self.root / "elsewhere" / "m")
        os.symlink(self.root / "elsewhere", top / "link")
        model_dir(top / "skipme" / "m")
        model_dir(top / "keep")
        model_dir(top / "keep" / "checkpoint-1")
        finds, _ = walk(user_place(top), skip=[top / "skipme"])
        self.assertEqual([f.path for f in finds], [top / "keep"])

    def test_walk_limit(self):
        top = self.root / "top"
        for i in range(20):
            write(top / f"f{i}.txt")
        _, limit = walk(user_place(top), skip=[], max_entries=5)
        self.assertTrue(limit)

    def test_hf_dataset_splits(self):
        entry = self.root / "HuggingFaceH4___ultrachat_200k" / "default" / "0.0.0" / "abc"
        write(entry / "dataset_info.json",
              json.dumps({"splits": {"train_sft": {}, "test_sft": {}}}).encode())
        write(entry / "ultrachat_200k-train_sft-00000-of-00002.arrow")
        write(entry / "ultrachat_200k-train_sft-00001-of-00002.arrow")
        write(entry / "ultrachat_200k-test_sft.arrow")
        finds = hf_dataset_splits(entry, place="hf_datasets")
        splits = {f.extra["split"]: f for f in finds}
        self.assertEqual(set(splits), {"train_sft", "test_sft"})
        self.assertEqual(len(splits["train_sft"].extra["files"]), 2)
        self.assertTrue(all(f.kind == "hf_dataset_split" for f in finds))

        unfinished = self.root / "other" / "default" / "0.0.0" / "def"
        write(unfinished.parent / "def.incomplete_info.lock", b"")
        unfinished.mkdir(parents=True)
        self.assertEqual(hf_dataset_splits(unfinished, place="hf_datasets"), [])

    def test_walk_finds_hf_dataset_splits_in_datasets_cache(self):
        cache = self.root / "datasets"
        entry = cache / "org___set" / "default" / "0.0.0" / "abc"
        write(entry / "dataset_info.json", b'{"splits": {"train": {}}}')
        write(entry / "set-train.arrow")
        place = Place(key="hf_datasets", path=cache, owner="huggingface", read_only=False, label="HF datasets")
        finds, _ = walk(place, skip=[])
        self.assertEqual([(f.kind, f.extra["split"]) for f in finds], [("hf_dataset_split", "train")])


if __name__ == "__main__":
    unittest.main()

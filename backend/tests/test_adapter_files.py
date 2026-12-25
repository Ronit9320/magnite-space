"""Telling adapters from models: by file name before a download, by GGUF header once on disk."""
import os
from pathlib import Path
import struct
import tempfile
import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from backend.inference.engines.llamacpp import LlamaCppEngine
from backend.inference.supervisor import InferenceSupervisor
from backend.models.adapterfiles import (
    ADAPTER_NOT_MODEL, is_adapter_gguf, is_adapter_name, is_adapter_only, read_gguf_header, repo_adapter_kind,
)
from backend.models.registry import ModelRegistry
from backend.models.resolution import gguf_file
from backend.models.schemas import ModelRecord, model_id
from backend.models.store import ModelStore
from backend.storage.places import user_place
from backend.storage.walker import walk
from test_regressions import FakeEngine, supervisor


def _string(text: str) -> bytes:
    data = text.encode()
    return struct.pack("<Q", len(data)) + data


def write_gguf(path: Path, *, padding: int = 0, arrays: bool = False, **keys) -> Path:
    """A GGUF v3 header with string keys ("general__type" is general.type), then `padding` bytes."""
    path.parent.mkdir(parents=True, exist_ok=True)
    body = b""
    count = len(keys)
    if arrays:   # arrays before the keys we want must be skipped correctly
        body += _string("a.strings") + struct.pack("<IIQ", 9, 8, 2) + _string("x") + _string("yy")
        body += _string("a.floats") + struct.pack("<IIQ", 9, 6, 3) + b"\0" * 12
        body += _string("a.number") + struct.pack("<IQ", 10, 7)
        count += 3
    for key, value in keys.items():
        body += _string(key.replace("__", ".")) + struct.pack("<I", 8) + _string(value)
    path.write_bytes(b"GGUF" + struct.pack("<IQQ", 3, 0, count) + body + b"\0" * padding)
    return path


def adapter_gguf(path: Path) -> Path:
    return write_gguf(path, general__architecture="qwen4exp", general__type="adapter", adapter__type="lora")


def model_gguf(path: Path, architecture: str = "llama", padding: int = 4096) -> Path:
    return write_gguf(path, padding=padding, general__architecture=architecture, general__type="model")


class Folder(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()


class NameRule(unittest.TestCase):
    def test_adapter_names(self):
        for name in ("v2/lora/Qwen4-Heretic-v2-LoRA.gguf", "adapter.gguf", "x-lora-f16.gguf",
                     "x-LoRA-unmerged-f16.gguf", "adapters/x.gguf"):
            self.assertTrue(is_adapter_name(name), name)

    def test_model_names(self):
        for name in ("m-Q4_K_M.gguf", "foo-lora-Q4_K_M.gguf", "foo-lora-IQ3_S.gguf", "foo-lora-merged-f16.gguf",
                     "Explorah-f16.gguf", "Qwen4-35B-BF16.gguf"):
            self.assertFalse(is_adapter_name(name), name)

    def test_repository_kinds(self):
        peft = ["adapter_config.json", "adapter_model.safetensors"]
        self.assertEqual(repo_adapter_kind([*peft, "x-Q4_K_M.gguf"]), "peft")
        self.assertEqual(repo_adapter_kind(["adapter_config.json", "adapter_model.bin"]), "pickle")
        self.assertEqual(repo_adapter_kind(["x-lora-f16.gguf", "mmproj-x.gguf", "README.md"]), "gguf")
        self.assertEqual(repo_adapter_kind(["x-Q4_K_M.gguf", "lora/x-lora.gguf"]), "")
        self.assertEqual(repo_adapter_kind(["config.json", "model.safetensors", *peft]), "")
        self.assertEqual(repo_adapter_kind(["config.json", "model.safetensors.index.json", *peft]), "")
        self.assertEqual(repo_adapter_kind([]), "")


class Header(Folder):
    def test_reads_the_kind_and_architecture(self):
        header = read_gguf_header(adapter_gguf(self.root / "a.gguf"))
        self.assertEqual((header.architecture, header.type, header.adapter_type), ("qwen4exp", "adapter", "lora"))
        self.assertTrue(is_adapter_gguf(self.root / "a.gguf"))
        self.assertFalse(is_adapter_gguf(model_gguf(self.root / "m.gguf")))

    def test_skips_other_metadata(self):
        path = write_gguf(self.root / "a.gguf", arrays=True, general__type="adapter")
        self.assertTrue(is_adapter_gguf(path))

    def test_damaged_headers_are_unknown_and_quick(self):
        good = adapter_gguf(self.root / "good.gguf").read_bytes()
        huge = 2**60
        cases = {
            "empty": b"", "not gguf": b"PK\3\4" + b"\0" * 64, "zeros": b"GGUF" + b"\0" * 64, "cut": good[:60],
            "huge count": b"GGUF" + struct.pack("<IQQ", 3, 0, huge),
            "huge string": b"GGUF" + struct.pack("<IQQ", 3, 0, 1) + struct.pack("<Q", huge),
            "huge array": b"GGUF" + struct.pack("<IQQ", 3, 0, 1) + _string("a") + struct.pack("<IIQ", 9, 8, huge),
            "bad type": b"GGUF" + struct.pack("<IQQ", 3, 0, 1) + _string("a") + struct.pack("<I", 99),
        }
        started = time.monotonic()
        for name, data in cases.items():
            path = self.root / "bad.gguf"
            path.write_bytes(data)
            self.assertIsNone(read_gguf_header(path), name)
        self.assertIsNone(read_gguf_header(self.root / "missing.gguf"))
        self.assertLess(time.monotonic() - started, 2)


class Choosing(Folder):
    def test_the_model_is_loaded_even_when_a_lora_is_smaller(self):
        adapter_gguf(self.root / "lora" / "a.gguf")
        model = model_gguf(self.root / "m.gguf")
        self.assertEqual(gguf_file(self.root), model)
        self.assertFalse(is_adapter_only(self.root))

    def test_a_folder_with_only_an_adapter_has_no_model(self):
        path = adapter_gguf(self.root / "lora" / "a.gguf")
        self.assertIsNone(gguf_file(self.root))
        self.assertIsNone(gguf_file(path))
        self.assertTrue(is_adapter_only(self.root))
        self.assertTrue(is_adapter_only(path))

    def test_a_peft_folder_is_adapter_only(self):
        (self.root / "adapter_config.json").write_text("{}")
        (self.root / "adapter_model.safetensors").write_bytes(b"w")
        self.assertTrue(is_adapter_only(self.root))
        self.assertFalse(is_adapter_only(self.root / "missing"))


class Library(Folder):
    def setUp(self):
        super().setUp()
        self.cache = self.root / "hub"
        self.cache.mkdir()
        self.store = ModelStore(str(self.root / "models.db"))
        self.registry = ModelRegistry(self.store, str(self.cache))

    def snapshot(self) -> Path:
        repo = self.cache / "models--org--qwen"
        snap = repo / "snapshots" / "abc"
        adapter_gguf(repo / "blobs" / "b0")
        (snap / "lora").mkdir(parents=True)
        (snap / "lora" / "a.gguf").symlink_to(os.path.relpath(repo / "blobs" / "b0", snap / "lora"))
        (repo / "refs").mkdir()
        (repo / "refs" / "main").write_text("abc")
        return snap

    def test_adapters_cannot_be_imported_or_linked(self):
        path = adapter_gguf(self.root / "a.gguf")
        with self.assertRaisesRegex(ValueError, ADAPTER_NOT_MODEL):
            self.registry.import_gguf(str(path))
        with self.assertRaisesRegex(ValueError, ADAPTER_NOT_MODEL):
            self.registry.link_local(path, "downloads")
        self.assertEqual(self.store.list(), [])

    def test_a_cached_adapter_is_not_added(self):
        self.snapshot()
        self.assertEqual(self.registry.list_synced(source="huggingface"), [])

    def test_an_adapter_already_listed_is_marked_and_can_be_deleted(self):
        snap = self.snapshot()
        identifier = model_id("huggingface", "org/qwen")
        self.store.upsert(ModelRecord(id=identifier, name="qwen", source="huggingface", ref="org/qwen", path=str(snap)))
        [record] = self.registry.list_synced(source="huggingface")
        self.assertTrue(record.adapter_only)
        self.assertEqual(self.registry._downloaded_hub_repos(), set(), "the Hub does not call it a downloaded model")
        self.assertTrue(self.registry.delete_model(identifier))
        self.assertFalse(snap.exists())

    def test_a_storage_scan_skips_adapter_ggufs(self):
        adapter_gguf(self.root / "files" / "a.gguf")
        model_gguf(self.root / "files" / "m.gguf")
        place = user_place(str(self.root / "files"))
        finds, _ = walk(place, skip=[])
        self.assertEqual([f.path.name for f in finds if f.kind == "gguf"], ["m.gguf"])


class Loading(Folder):
    def test_a_safetensors_model_with_a_lora_gguf_uses_its_own_weights(self):
        (self.root / "config.json").write_text("{}")
        (self.root / "model.safetensors").write_bytes(b"w")
        adapter_gguf(self.root / "x-lora.gguf")
        self.assertEqual(supervisor()._resolve_engine(None, str(self.root))[0], "torch")
        model_gguf(self.root / "m.gguf")
        self.assertEqual(supervisor()._resolve_engine(None, str(self.root))[0], "llamacpp")

    def test_an_adapter_is_refused_before_the_working_model_is_unloaded(self):
        path = adapter_gguf(self.root / "repo" / "lora" / "a.gguf")
        for ref in (path, self.root / "repo"):
            with self.assertRaisesRegex(ValueError, ADAPTER_NOT_MODEL):
                InferenceSupervisor._validate_ref("llamacpp", str(ref))
        sup = supervisor()
        engine = sup._engine = FakeEngine("working")
        sup.model_ref = "working"
        with self.assertRaisesRegex(ValueError, ADAPTER_NOT_MODEL):
            sup.load_model(str(path), "llamacpp")
        self.assertIs(sup._engine, engine)
        self.assertEqual(sup.model_ref, "working")

    def test_an_unsupported_architecture_is_named(self):
        path = model_gguf(self.root / "m.gguf", architecture="qwen4exp")

        def fail(**_):
            raise ValueError("Failed to load model from file")
        with patch.dict("sys.modules", {"llama_cpp": SimpleNamespace(Llama=fail)}):
            with self.assertRaisesRegex(RuntimeError, "qwen4exp"):
                LlamaCppEngine(str(path)).load()


if __name__ == "__main__":
    unittest.main()

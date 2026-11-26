"""GGUF checkpoints in Blueprint Model and Reasoning nodes."""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

from backend.blueprints.bindings import BindingResolver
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
                             [{"id": "local:tiny", "name": "Tiny", "thinking": True, "format": "gguf"}])

    def test_checkpoint_detail_for_gguf_has_no_adapters(self):
        with tempfile.TemporaryDirectory() as folder:
            write(Path(folder) / "tiny.gguf", 10)
            routes = self.routes(Path(folder), "{{ messages }}")
            self.assertEqual(routes.blueprint_checkpoint("local:tiny"),
                             {"format": "gguf", "adapters": [], "reasoning": False, "context_tokens": 4096})


if __name__ == "__main__":
    unittest.main()

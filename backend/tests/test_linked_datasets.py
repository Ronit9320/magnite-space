"""Linked datasets: used where the file is, never written to, converted only for a training job."""
import importlib.util
import json
from pathlib import Path
import tempfile
import time
import unittest
from unittest.mock import MagicMock, patch

from backend.training.datasets import DatasetStore, RowError, parse_linked
from backend.training.jobs import TrainingJobManager
from backend.training.schemas import DatasetMapping, TrainingConfig


def jsonl(path: Path, rows: list[dict]) -> Path:
    path.write_text("".join(json.dumps(r) + "\n" for r in rows), encoding="utf-8")
    return path


PAIRS = [{"prompt": f"q{i}", "response": f"a{i}"} for i in range(5)]


class LinkedDatasets(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.data = self.root / "home" / "datasets"
        self.store = DatasetStore(str(self.data), str(self.root / "home" / "datasets.db"))
        self.outside = self.root / "outside"
        self.outside.mkdir()

    def owned_files(self) -> list[str]:
        return sorted(p.name for p in self.data.iterdir() if p.is_file())

    def test_link_jsonl_in_place(self):
        source = jsonl(self.outside / "pairs.jsonl", PAIRS)
        rec = self.store.link(str(source), fmt="jsonl", name="pairs")
        self.assertEqual(rec.path, str(source))
        self.assertTrue(rec.source.startswith("linked:"))
        self.assertEqual(parse_linked(rec.source).path, str(source))
        self.assertEqual(rec.rows, 5)
        self.assertEqual(self.owned_files(), [])
        again = self.store.link(str(source), fmt="jsonl", name="pairs")
        self.assertEqual(again.id, rec.id)
        self.assertEqual(len(self.store.list()), 1)
        self.assertTrue(self.store.is_linked(rec))

    def test_generic_file_names_get_their_folder(self):
        folder = self.outside / "Robin_LoRA"
        folder.mkdir()
        rec = self.store.link(str(jsonl(folder / "train.jsonl", PAIRS)), fmt="jsonl", name="")
        self.assertEqual(rec.name, "Robin_LoRA · train")
        named = self.store.link(str(jsonl(folder / "recipes.jsonl", PAIRS)), fmt="jsonl", name="")
        self.assertEqual(named.name, "recipes")

    def test_link_unrecognised_raises(self):
        source = self.outside / "bank.csv"
        source.write_text("a,b\nhello,world\nfoo,bar\n", encoding="utf-8")
        with self.assertRaises(ValueError):
            self.store.link(str(source), fmt="csv", name="bank")
        self.assertEqual(self.store.list(), [])
        mapping = DatasetMapping(kind="prompt_response", prompt="a", response="b")
        rec = self.store.link(str(source), fmt="csv", name="bank", mapping=mapping)
        linked = parse_linked(rec.source)
        self.assertEqual((linked.mapping.prompt, linked.mapping.response), ("a", "b"))
        preview = self.store.preview(rec.id)
        self.assertEqual(preview["total"], 2)
        self.assertEqual(preview["kind"], "chat")

    def test_delete_keeps_file(self):
        source = jsonl(self.outside / "pairs.jsonl", PAIRS)
        rec = self.store.link(str(source), fmt="jsonl", name="pairs")
        self.assertTrue(self.store.delete(rec.id))
        self.assertIsNone(self.store.get(rec.id))
        self.assertTrue(source.exists())

    def test_append_refuses_linked(self):
        source = jsonl(self.outside / "pairs.jsonl", PAIRS)
        before = source.read_bytes()
        rec = self.store.link(str(source), fmt="jsonl", name="pairs")
        with self.assertRaises(RowError) as caught:
            self.store.append_rows([{"prompt": "x", "response": "y"}], dataset_id=rec.id)
        self.assertIn("read-only", str(caught.exception))
        created, added = self.store.append_rows([{"prompt": "x", "response": "y"}], name="pairs")
        self.assertNotEqual(created.id, rec.id)
        self.assertFalse(self.store.is_linked(created))
        self.assertEqual(added, 1)
        self.assertEqual(source.read_bytes(), before)

    def test_missing_flag(self):
        source = jsonl(self.outside / "pairs.jsonl", PAIRS)
        rec = self.store.link(str(source), fmt="jsonl", name="pairs")
        self.assertFalse(self.store.get(rec.id).missing)
        source.unlink()
        self.assertTrue(self.store.get(rec.id).missing)
        self.assertTrue(self.store.list()[0].missing)
        manager = TrainingJobManager(str(self.root / "home"), MagicMock(), self.store)
        self.addCleanup(manager.shutdown)
        with self.assertRaises(ValueError) as caught:
            manager._validate(TrainingConfig(base_model="org/m", dataset_id=rec.id))
        self.assertIn("missing", str(caught.exception))

    def test_materialize_matches_ingest(self):
        source = jsonl(self.outside / "pairs.jsonl", PAIRS)
        rec = self.store.link(str(source), fmt="jsonl", name="pairs")
        out = self.root / "out.jsonl"
        self.store.materialize(rec, str(out))
        owned = self.store.ingest_path(str(source))
        self.assertEqual(out.read_text(encoding="utf-8"), Path(owned.path).read_text(encoding="utf-8"))

    def _run_job(self, rec, seen: list):
        manager = TrainingJobManager(str(self.root / "home"), MagicMock(), self.store)
        self.addCleanup(manager.shutdown)

        def fake_training(job, cfg, path, *args):
            seen.append((path, Path(path).read_text(encoding="utf-8")))
            job.status = "done"

        with patch("backend.training.jobs.run_training", side_effect=fake_training), \
             patch("backend.models.trainability.base_model_problem", return_value=""):
            job = manager.start(TrainingConfig(base_model="org/m", dataset_id=rec.id))
            deadline = time.time() + 5
            while manager.get(job.id).status in ("queued", "running") and time.time() < deadline:
                time.sleep(0.02)
        return manager.get(job.id)

    def test_training_uses_temp_copy_and_removes_it(self):
        source = jsonl(self.outside / "pairs.jsonl", PAIRS)
        rec = self.store.link(str(source), fmt="jsonl", name="pairs")
        seen: list = []
        job = self._run_job(rec, seen)
        self.assertEqual(job.status, "done")
        path, content = seen[0]
        self.assertEqual(Path(path).parent, self.data / ".linked")
        self.assertEqual(content.count("\n"), 5)
        self.assertFalse(Path(path).exists())

    def test_training_fails_cleanly_when_file_vanishes(self):
        source = jsonl(self.outside / "pairs.jsonl", PAIRS)
        rec = self.store.link(str(source), fmt="jsonl", name="pairs")
        real = self.store.materialize

        def vanish_then_materialize(record, out):
            source.unlink()
            return real(record, out)

        seen: list = []
        with patch.object(self.store, "materialize", side_effect=vanish_then_materialize):
            job = self._run_job(rec, seen)
        self.assertEqual(job.status, "error")
        self.assertIn("missing", job.error)
        self.assertEqual(seen, [])
        linked_dir = self.data / ".linked"
        self.assertEqual(list(linked_dir.iterdir()) if linked_dir.exists() else [], [])

    @unittest.skipUnless(importlib.util.find_spec("pyarrow"), "pyarrow not installed")
    def test_arrow_split(self):
        import pyarrow as pa
        entry = self.outside / "org___set" / "default" / "0.0.0" / "abc"
        entry.mkdir(parents=True)
        (entry / "dataset_info.json").write_text('{"splits": {"train_sft": {}}}')
        schema = pa.schema([("prompt", pa.string()), ("response", pa.string())])
        for index, rows in enumerate((PAIRS[:3], PAIRS[3:])):
            table = pa.Table.from_pylist(rows, schema=schema)
            with pa.OSFile(str(entry / f"set-train_sft-0000{index}-of-00002.arrow"), "wb") as sink:
                with pa.ipc.new_stream(sink, schema) as writer:
                    writer.write_table(table)
        rec = self.store.link(str(entry), fmt="arrow", name="set · train_sft", split="train_sft")
        self.assertEqual(rec.rows, 5)
        self.assertEqual(parse_linked(rec.source).split, "train_sft")
        self.assertEqual(self.store.preview(rec.id)["total"], 5)
        out = self.root / "arrow.jsonl"
        self.store.materialize(rec, str(out))
        self.assertEqual(out.read_text(encoding="utf-8").count("\n"), 5)


if __name__ == "__main__":
    unittest.main()

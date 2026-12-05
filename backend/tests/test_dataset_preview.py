"""A dataset preview shows what training will read: its kind and a few short samples (item 19)."""
import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from fastapi import HTTPException

from backend.routes import training as training_routes
from backend.training.datasets import DatasetStore


class DatasetPreviewTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        root = Path(self.directory.name)
        self.store = DatasetStore(data_dir=str(root / "datasets"), db_path=str(root / "datasets.db"))

    def ingest(self, rows, fmt="jsonl"):
        content = "\n".join(json.dumps(row) for row in rows) if fmt == "jsonl" else rows
        return self.store.ingest_content("sample", content, fmt)

    def test_chat_rows_preview_as_messages(self):
        rec = self.ingest([{"instruction": f"Question {i}", "output": f"Answer {i}"} for i in range(5)])
        preview = self.store.preview(rec.id)
        self.assertEqual(preview["kind"], "chat")
        self.assertEqual(preview["total"], 5)
        self.assertEqual(len(preview["rows"]), 3)
        self.assertEqual(preview["rows"][0]["messages"][0], {"role": "user", "content": "Question 0"})
        self.assertEqual(preview["rows"][0]["messages"][1], {"role": "assistant", "content": "Answer 0"})

    def test_text_rows_preview_as_text(self):
        rec = self.ingest([{"text": "first"}, {"text": "second"}])
        preview = self.store.preview(rec.id)
        self.assertEqual(preview["kind"], "text")
        self.assertEqual([row["text"] for row in preview["rows"]], ["first", "second"])

    def test_mixed_rows_are_reported_as_mixed(self):
        rec = self.ingest([{"text": "plain"}, {"prompt": "Hi", "response": "Hello"}])
        self.assertEqual(self.store.preview(rec.id)["kind"], "mixed")

    def test_long_samples_are_shortened(self):
        rec = self.ingest([{"text": "x" * 1000}])
        text = self.store.preview(rec.id)["rows"][0]["text"]
        self.assertLessEqual(len(text), 241)
        self.assertTrue(text.endswith("…"))

    def test_limit_is_bounded(self):
        rec = self.ingest([{"text": f"row {i}"} for i in range(20)])
        self.assertEqual(len(self.store.preview(rec.id, limit=50)["rows"]), 10)
        self.assertEqual(len(self.store.preview(rec.id, limit=0)["rows"]), 1)

    def test_unknown_dataset_is_none(self):
        self.assertIsNone(self.store.preview("missing"))

    def test_route_returns_preview_or_404(self):
        rec = self.ingest([{"text": "first"}])
        with patch.object(training_routes, "_datasets", self.store):
            self.assertEqual(training_routes.dataset_preview(rec.id)["rows"], [{"text": "first"}])
            with self.assertRaises(HTTPException) as missing:
                training_routes.dataset_preview("missing")
        self.assertEqual(missing.exception.status_code, 404)


if __name__ == "__main__":
    unittest.main()

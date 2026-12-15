"""Dataset import: Parquet, JSON arrays, ShareGPT, column mapping, row caps, inspect and warnings."""
import importlib.util
import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from fastapi import HTTPException

from backend.routes import training as training_routes
from backend.training.datasets import DatasetStore
from backend.training.schemas import DatasetInspectRequest, DatasetMapping


needs_pyarrow = unittest.skipUnless(importlib.util.find_spec("pyarrow"), "pyarrow is not installed (ml extra)")


def _read(path):
    with open(path, encoding="utf-8") as handle:
        return [json.loads(line) for line in handle if line.strip()]


class DatasetMappingTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        self.store = DatasetStore(data_dir=str(self.root / "datasets"), db_path=str(self.root / "datasets.db"))

    def write(self, name, text):
        path = self.root / name
        path.write_text(text, encoding="utf-8")
        return str(path)

    def parquet(self, name, columns):
        import pyarrow as pa
        import pyarrow.parquet as pq
        path = self.root / name
        pq.write_table(pa.table(columns), str(path))
        return str(path)

    @needs_pyarrow
    def test_parquet_ingest(self):
        path = self.parquet("alpaca.parquet", {"instruction": ["a", "b", "c"], "input": ["", "", ""],
                                               "output": ["x", "y", "z"]})
        rec = self.store.ingest_path(path)
        self.assertEqual(rec.format, "parquet")
        self.assertEqual(rec.rows, 3)
        self.assertEqual(_read(rec.path)[1]["messages"][1], {"role": "assistant", "content": "y"})

    def test_mapping_prompt_response(self):
        path = self.write("qa.csv", "question,answer,notes\nWhat?,That.,n1\nWhy?,Because.,n2\n")
        mapping = DatasetMapping(kind="prompt_response", prompt="question", response="answer")
        rec = self.store.ingest_path(path, mapping=mapping)
        self.assertEqual(rec.rows, 2)
        self.assertEqual(_read(rec.path)[0]["messages"],
                         [{"role": "user", "content": "What?"}, {"role": "assistant", "content": "That."}])

    def test_mapping_system_column(self):
        path = self.write("qa.jsonl", json.dumps({"sys": "Be brief", "q": "Hi", "a": "Hello"}) + "\n")
        mapping = DatasetMapping(kind="prompt_response", prompt="q", response="a", system="sys")
        rec = self.store.ingest_path(path, mapping=mapping)
        self.assertEqual(_read(rec.path)[0]["messages"][0], {"role": "system", "content": "Be brief"})

    def test_mapping_skips_empty(self):
        path = self.write("qa.csv", "q,a\nOne,1\nTwo,\nThree,3\n")
        rec = self.store.ingest_path(path, mapping=DatasetMapping(kind="prompt_response", prompt="q", response="a"))
        self.assertEqual(rec.rows, 2)
        self.assertEqual(rec.skipped, 1)

    def test_mapping_unknown_column(self):
        path = self.write("qa.csv", "q,a\nOne,1\n")
        with self.assertRaisesRegex(ValueError, "answer"):
            self.store.ingest_path(path, mapping=DatasetMapping(kind="prompt_response", prompt="q", response="answer"))
        self.assertEqual(self.store.list(), [])

    def test_mapping_text_column(self):
        path = self.write("t.csv", "id,body\n1,hello world\n2,second\n")
        rec = self.store.ingest_path(path, mapping=DatasetMapping(kind="text", text="body"))
        self.assertEqual(_read(rec.path), [{"text": "hello world"}, {"text": "second"}])

    def test_mapping_messages_column(self):
        row = {"chat": [{"role": "user", "content": "Hi"}, {"role": "assistant", "content": "Yo"}]}
        path = self.write("c.jsonl", json.dumps(row) + "\n")
        rec = self.store.ingest_path(path, mapping=DatasetMapping(kind="messages", messages="chat"))
        self.assertEqual(_read(rec.path)[0]["messages"][1]["content"], "Yo")

    def test_max_rows(self):
        path = self.write("t.jsonl", "".join(json.dumps({"text": f"row {i}"}) + "\n" for i in range(50)))
        rec = self.store.ingest_path(path, max_rows=7)
        self.assertEqual(rec.rows, 7)
        self.assertEqual(len(_read(rec.path)), 7)

    def test_sharegpt_auto(self):
        row = {"conversations": [{"from": "system", "value": "S"}, {"from": "human", "value": "Q"},
                                 {"from": "gpt", "value": "A"}]}
        path = self.write("s.jsonl", json.dumps(row) + "\n")
        rec = self.store.ingest_path(path)
        self.assertEqual([m["role"] for m in _read(rec.path)[0]["messages"]], ["system", "user", "assistant"])

    def test_json_array(self):
        path = self.write("a.json", json.dumps([{"prompt": "P", "response": "R"}, {"text": "T"}]))
        rec = self.store.ingest_path(path)
        self.assertEqual(rec.rows, 2)

    def test_jsonl_with_json_extension_still_works(self):
        path = self.write("a.json", json.dumps({"text": "one"}) + "\n" + json.dumps({"text": "two"}) + "\n")
        self.assertEqual(self.store.ingest_path(path).rows, 2)

    def test_inspect_needs_mapping(self):
        path = self.write("qa.csv", "q,a\nOne,1\nTwo,2\n")
        info = self.store.inspect(path)
        self.assertEqual(info["format"], "csv")
        self.assertEqual(info["columns"], ["q", "a"])
        self.assertTrue(info["needs_mapping"])
        self.assertEqual(len(info["rows"]), 2)

    def test_inspect_detects_alpaca(self):
        path = self.write("a.jsonl", json.dumps({"instruction": "I", "input": "", "output": "O"}) + "\n")
        info = self.store.inspect(path)
        self.assertFalse(info["needs_mapping"])
        self.assertEqual(info["detected"]["kind"], "auto")
        self.assertEqual(info["samples"][0]["messages"][0]["content"], "I")

    def test_inspect_with_mapping_previews_samples(self):
        path = self.write("qa.csv", "q,a\nOne,1\n")
        info = self.store.inspect(path, DatasetMapping(kind="prompt_response", prompt="q", response="a"))
        self.assertEqual(info["samples"][0]["messages"][1]["content"], "1")
        self.assertEqual(info["error"], "")

    def test_inspect_reports_mapping_error(self):
        path = self.write("qa.csv", "q,a\nOne,1\n")
        info = self.store.inspect(path, DatasetMapping(kind="text", text="missing"))
        self.assertIn("missing", info["error"])

    def test_preview_warnings_duplicates(self):
        rec = self.store.ingest_content("d", "\n".join(json.dumps({"text": "same"}) for _ in range(5)), "jsonl")
        warnings = self.store.preview(rec.id)["warnings"]
        self.assertTrue(any("duplicate" in w for w in warnings), warnings)

    def test_inspect_route(self):
        path = self.write("qa.csv", "q,a\nOne,1\n")
        with patch.object(training_routes, "_datasets", self.store):
            info = training_routes.inspect_dataset(DatasetInspectRequest(path=path))
            self.assertEqual(info["columns"], ["q", "a"])
            with self.assertRaises(HTTPException) as ctx:
                training_routes.inspect_dataset(DatasetInspectRequest(path=str(self.root / "nope.csv")))
            self.assertEqual(ctx.exception.status_code, 400)


if __name__ == "__main__":
    unittest.main()

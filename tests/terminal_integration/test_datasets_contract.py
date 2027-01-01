import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import httpx
from backend.routes import training
from backend.server import app
from backend.training.datasets import DatasetStore
from magnite_terminal.datasets import Datasets
from magnite_terminal.output import Failure
from test_models_contract import LocalAPI


class DatasetContract(unittest.IsolatedAsyncioTestCase):
    async def test_mapped_files(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        store = DatasetStore(str(root / "data"), str(root / "db"))
        with patch.object(training, "_datasets", store):
            async with httpx.AsyncClient(
                transport=httpx.ASGITransport(app=app), base_url="http://test"
            ) as http:
                ops = Datasets(LocalAPI(http))
                path = root / "support.csv"
                path.write_text(
                    "question,answer,context\nWhy?,Because.,Be brief\n,blank,\n"
                )
                with self.assertRaises(Failure):
                    await ops.ingest(path)
                self.assertEqual(await ops.list(), [])
                mapping = {
                    "kind": "prompt_response",
                    "prompt": "question",
                    "response": "answer",
                    "system": "context",
                }
                record = await ops.ingest(path, mapping)
                self.assertEqual((record["rows"], record["skipped"]), (1, 1))
                key = record["id"]
                preview = await ops.preview(key, 10)
                self.assertEqual(
                    preview["rows"][0]["messages"],
                    [
                        {"role": "system", "content": "Be brief"},
                        {"role": "user", "content": "Why?"},
                        {"role": "assistant", "content": "Because."},
                    ],
                )
                for limit in (0, 11):
                    with self.assertRaises(Failure):
                        await ops.preview(key, limit)
                store.acquire(key)
                try:
                    with self.assertRaises(Failure) as failure:
                        await ops.remove(key)
                    self.assertEqual(failure.exception.status, 6)
                finally:
                    store.release(key)
                await ops.remove(key)
                for name, content, mapping in [
                    ("data.txt", "sample", {"kind": "text", "text": "text"}),
                    (
                        "data.jsonl",
                        '{"turns":[{"role":"user","content":"Hello"}]}',
                        {"kind": "messages", "messages": "turns"},
                    ),
                    (
                        "auto.jsonl",
                        '{"messages":[{"role":"assistant","content":"Hi"}]}',
                        None,
                    ),
                ]:
                    path = root / name
                    path.write_text(content)
                    self.assertEqual((await ops.ingest(path, mapping))["rows"], 1)

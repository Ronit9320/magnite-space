"""Hugging Face dataset search, splits, preview and download, against a mocked Hub."""
import importlib.util
import io
import json
import os
import tempfile
import threading
import time
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

import httpx
from fastapi import HTTPException

from backend.routes import training as training_routes
from backend.training.datasets import DatasetStore
from backend.training.hubdatasets import HubDatasetError, HubDatasets
from backend.training.schemas import DatasetHubPullRequest, DatasetMapping

REPO = "org/qa"
SHARD = "https://huggingface.co/datasets/org/qa/resolve/refs%2Fconvert%2Fparquet/default/train/{:04d}.parquet"


HAS_PYARROW = importlib.util.find_spec("pyarrow") is not None
needs_pyarrow = unittest.skipUnless(HAS_PYARROW, "pyarrow is not installed (ml extra)")


def _parquet(rows):
    if not HAS_PYARROW:   # search, details and routes only need the bytes to exist
        return b"PAR1" + json.dumps(rows).encode() + b"PAR1"
    import pyarrow as pa
    import pyarrow.parquet as pq
    buffer = io.BytesIO()
    pq.write_table(pa.Table.from_pylist(rows), buffer)
    return buffer.getvalue()


class FakeHub:
    def __init__(self, shards=2, rows_per_shard=4, gated=False, splits=True):
        self.shards = [_parquet([{"question": f"Q{s}-{i}", "answer": f"A{s}-{i}"} for i in range(rows_per_shard)])
                       for s in range(shards)]
        self.rows_per_shard = rows_per_shard
        self.gated = gated
        self.splits = splits
        self.downloaded = []
        self.hold = None   # an Event the shard download waits on, to test cancelling mid-download

    def handler(self, request: httpx.Request) -> httpx.Response:
        url = str(request.url)
        if request.url.host == "datasets-server.huggingface.co":
            if self.gated:
                return httpx.Response(401, json={"error": "gated"})
            path = request.url.path
            if path == "/size":
                splits = [{"config": "default", "split": "train", "num_rows": self.rows_per_shard * len(self.shards),
                           "num_bytes_parquet_files": sum(len(s) for s in self.shards)}] if self.splits else []
                return httpx.Response(200, json={"size": {"splits": splits}})
            if path == "/splits":
                return httpx.Response(200, json={"splits": []})
            if path == "/parquet":
                return httpx.Response(200, json={"parquet_files": [
                    {"config": "default", "split": "train", "url": SHARD.format(i), "size": len(s)}
                    for i, s in enumerate(self.shards)]})
            if path == "/first-rows":
                return httpx.Response(200, json={
                    "features": [{"name": "question", "type": {"dtype": "string", "_type": "Value"}},
                                 {"name": "answer", "type": {"dtype": "string", "_type": "Value"}}],
                    "rows": [{"row": {"question": "Q0", "answer": "A0"}}, {"row": {"question": "Q1", "answer": ""}}]})
        if url.endswith("/raw/main/README.md"):
            return httpx.Response(200, text="---\nlicense: mit\n---\n# QA pairs\n\nHand-written.\n")
        for index, data in enumerate(self.shards):
            if url == SHARD.format(index):
                self.downloaded.append(index)
                if self.hold is not None:
                    def stream():
                        yield data[:10]
                        self.hold.wait(5)
                        yield data[10:]
                    return httpx.Response(200, content=stream())
                return httpx.Response(200, content=data)
        return httpx.Response(404)


class HubDatasetTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        root = Path(self.directory.name)
        self.work = root / "downloads"
        self.store = DatasetStore(data_dir=str(root / "datasets"), db_path=str(root / "datasets.db"))
        self.fake = FakeHub()
        self.hub = HubDatasets(self.store, str(self.work),
                               client_factory=lambda: httpx.Client(transport=httpx.MockTransport(self.fake.handler)))

    def wait(self, job_id, states=("done", "failed", "cancelled")):
        deadline = time.time() + 10
        while time.time() < deadline:
            job = self.hub.status(job_id)
            if job["state"] in states:
                return job
            time.sleep(0.02)
        self.fail(f"job stuck: {self.hub.status(job_id)}")

    def test_info_lists_splits(self):
        info = self.hub.info(REPO)
        self.assertEqual(info["splits"], [{"config": "default", "split": "train", "rows": 8,
                                           "bytes": sum(len(s) for s in self.fake.shards)}])

    def test_info_without_parquet(self):
        self.fake.splits = False
        with self.assertRaises(HubDatasetError) as ctx:
            self.hub.info(REPO)
        self.assertEqual(ctx.exception.kind, "not_available")

    def test_preview_maps_rows(self):
        preview = self.hub.preview(REPO, "default", "train")
        self.assertTrue(preview["needs_mapping"])
        self.assertEqual(preview["suggested"]["prompt"], "question")
        mapped = self.hub.preview(REPO, "default", "train",
                                  DatasetMapping(kind="prompt_response", prompt="question", response="answer"))
        self.assertEqual(mapped["samples"][0]["messages"][1]["content"], "A0")
        self.assertEqual(mapped["skipped"], 1)

    @needs_pyarrow
    def test_pull_downloads_and_ingests(self):
        mapping = DatasetMapping(kind="prompt_response", prompt="question", response="answer")
        job = self.wait(self.hub.pull(REPO, "default", "train", mapping, max_rows=3))
        self.assertEqual(job["state"], "done", job)
        self.assertEqual(self.fake.downloaded, [0])   # the cap was met by the first shard
        self.assertEqual(job["dataset"]["rows"], 3)
        self.assertEqual(job["dataset"]["source"], "hf:org/qa/default/train")
        self.assertEqual(job["dataset"]["name"], "qa")
        self.assertEqual(job["bytes_done"], len(self.fake.shards[0]))
        self.assertFalse(any(self.work.iterdir()))

    @needs_pyarrow
    def test_pull_whole_split(self):
        mapping = DatasetMapping(kind="prompt_response", prompt="question", response="answer")
        job = self.wait(self.hub.pull(REPO, "default", "train", mapping))
        self.assertEqual(job["dataset"]["rows"], 8)
        self.assertEqual(self.fake.downloaded, [0, 1])

    @needs_pyarrow
    def test_pull_needing_a_mapping_fails_clearly(self):
        job = self.wait(self.hub.pull(REPO, "default", "train"))
        self.assertEqual(job["state"], "failed")
        self.assertEqual(job["error_kind"], "invalid")
        self.assertEqual(self.store.list(), [])

    @needs_pyarrow
    def test_pull_gated(self):
        self.fake.gated = True
        job = self.wait(self.hub.pull(REPO, "default", "train"))
        self.assertEqual(job["error_kind"], "access_required")
        self.assertEqual(job["error_url"], "https://huggingface.co/datasets/org/qa")

    @needs_pyarrow
    def test_cancel_cleans_up(self):
        self.fake.hold = threading.Event()
        job_id = self.hub.pull(REPO, "default", "train",
                               DatasetMapping(kind="prompt_response", prompt="question", response="answer"))
        deadline = time.time() + 5
        while not self.hub.status(job_id)["bytes_done"] and time.time() < deadline:
            time.sleep(0.01)
        self.hub.cancel(job_id)
        self.fake.hold.set()
        job = self.wait(job_id)
        self.assertEqual(job["state"], "cancelled")
        self.assertEqual(self.store.list(), [])
        self.assertFalse(os.path.exists(self.work / job_id))

    def test_search_reads_tags(self):
        hub = HubDatasets(self.store, str(self.work), api_factory=lambda: self.api())
        found = hub.search("qa")
        self.assertEqual(len(found), 1)
        self.assertEqual({k: found[0][k] for k in ("repo", "downloads", "likes", "gated", "license", "size_category",
                                                   "tasks", "languages", "pretty_name", "author")},
                         {"repo": "org/qa", "downloads": 5, "likes": 2, "gated": True, "license": "mit",
                          "size_category": "1K<n<10K", "tasks": ["text-generation"], "languages": ["en"],
                          "pretty_name": "QA pairs", "author": "org"})
        self.assertEqual(found[0]["summary"], "Short questions with answers, written by hand.")
        self.assertEqual(found[0]["last_modified"], "2024-05-01T00:00:00")

    def test_suggestions_leave_out_pretraining_corpora_but_a_search_finds_them(self):
        def info(repo, size):
            return SimpleNamespace(id=repo, author="org", downloads=1, likes=0, gated=False, last_modified=None,
                                   card_data={}, description="", tags=[f"size_categories:{size}"])
        listed = [info("big/web", "1B<n<10B"), info("org/chat", "10K<n<100K"), info("huge/crawl", "n>1T")]
        api = SimpleNamespace(list_datasets=lambda **kw: iter(listed))
        hub = HubDatasets(self.store, str(self.work), api_factory=lambda: api)
        self.assertEqual([d["repo"] for d in hub.search("")], ["org/chat"])
        self.assertEqual([d["repo"] for d in hub.search("web")], ["big/web", "org/chat", "huge/crawl"])

    def test_card_numbers_come_from_the_default_subset_only(self):
        def described(card):
            info = SimpleNamespace(id="org/x", author="org", downloads=1, likes=0, gated=False, last_modified=None,
                                   card_data=card, description="", tags=[])
            api = SimpleNamespace(list_datasets=lambda **kw: iter([info]))
            return HubDatasets(self.store, str(self.work), api_factory=lambda: api).search("x")[0]
        chat = {"config_name": "default", "download_size": 2048,
                "features": [{"name": "messages", "list": [{"name": "role", "dtype": "string"}]}],
                "splits": [{"name": "train", "num_examples": 900}, {"name": "test", "num_examples": 100}]}
        found = described({"dataset_info": chat})
        self.assertEqual({k: found[k] for k in ("row_count", "row_count_split", "download_bytes", "format")},
                         {"row_count": 900, "row_count_split": "train", "download_bytes": 2048, "format": "chat"})
        # One subset per language and none marked default: no single subset's numbers stand for it.
        languages = [{"config_name": code, "download_size": 10, "features": [{"name": "text"}],
                      "splits": [{"name": "train", "num_examples": 5}]} for code in ("ab", "en")]
        unmarked = described({"dataset_info": languages})
        self.assertEqual((unmarked["row_count"], unmarked["download_bytes"], unmarked["format"]), (0, 0, "text"))
        marked = described({"dataset_info": languages, "configs": [{"config_name": "en", "default": True}]})
        self.assertEqual((marked["row_count"], marked["format"]), (5, "text"))
        self.assertEqual(described({"pretty_name": "🥂 FineWeb 2"})["pretty_name"], "FineWeb 2")

    def api(self, missing=False):
        def dataset_info(repo):
            if missing:
                raise httpx.HTTPStatusError("missing", request=httpx.Request("GET", "https://hub"),
                                            response=httpx.Response(404))
            return self.info
        return SimpleNamespace(list_datasets=lambda **kw: iter([self.info]), dataset_info=dataset_info)

    @property
    def info(self):
        from datetime import datetime
        return SimpleNamespace(
            id="org/qa", author="org", downloads=5, likes=2, gated="auto", last_modified=datetime(2024, 5, 1),
            created_at=datetime(2023, 1, 2), used_storage=4096, siblings=[1, 2, 3],
            card_data={"pretty_name": "QA pairs"},
            description="\n\tDataset Card for QA pairs\n\tDataset Summary\n Short questions with answers,\n written by hand.",
            tags=["license:mit", "size_categories:1K<n<10K", "task_categories:text-generation", "language:en"])

    def test_detail_collects_card_splits_columns_and_rows(self):
        hub = HubDatasets(self.store, str(self.work), api_factory=lambda: self.api(),
                          client_factory=lambda: httpx.Client(transport=httpx.MockTransport(self.fake.handler)))
        detail = hub.detail(REPO)
        self.assertEqual(detail["readme"], "# QA pairs\n\nHand-written.")
        self.assertEqual(detail["file_count"], 3)
        self.assertEqual(detail["splits"][0]["rows"], 8)
        self.assertEqual(detail["columns"], [{"name": "question", "type": "string"}, {"name": "answer", "type": "string"}])
        self.assertEqual(detail["rows"][0], {"question": "Q0", "answer": "A0"})
        self.assertTrue(detail["needs_mapping"])
        self.assertEqual(detail["suggested"]["response"], "answer")
        self.assertEqual(detail["preview_split"], {"config": "default", "split": "train"})
        # Exact numbers from the viewer, the format from the columns, and what the suggested columns make.
        self.assertEqual((detail["row_count"], detail["row_count_split"], detail["format"]), (8, "train", "instruction"))
        self.assertEqual(detail["samples"], [{"messages": [{"role": "user", "content": "Q0"},
                                                           {"role": "assistant", "content": "A0"}]}])
        self.assertEqual(detail["examples"][0], [{"name": "question", "kind": "text", "text": "Q0"},
                                                 {"name": "answer", "kind": "text", "text": "A0"}])

    def test_detail_without_viewer_still_describes_the_card(self):
        self.fake.splits = False
        hub = HubDatasets(self.store, str(self.work), api_factory=lambda: self.api(),
                          client_factory=lambda: httpx.Client(transport=httpx.MockTransport(self.fake.handler)))
        detail = hub.detail(REPO)
        self.assertEqual(detail["splits"], [])
        self.assertIn("not prepared", detail["viewer_error"])
        self.assertEqual(detail["pretty_name"], "QA pairs")

    def test_detail_is_kept_for_a_second_visit(self):
        calls = []
        api = self.api()
        counting = SimpleNamespace(list_datasets=api.list_datasets,
                                   dataset_info=lambda repo: calls.append(repo) or api.dataset_info(repo))
        hub = HubDatasets(self.store, str(self.work), api_factory=lambda: counting,
                          client_factory=lambda: httpx.Client(transport=httpx.MockTransport(self.fake.handler)))
        self.assertEqual(hub.detail(REPO), hub.detail(REPO))
        self.assertEqual(calls, [REPO])

    def test_detail_of_a_missing_dataset(self):
        hub = HubDatasets(self.store, str(self.work), api_factory=lambda: self.api(missing=True))
        with self.assertRaises(HubDatasetError) as ctx:
            hub.detail(REPO)
        self.assertEqual(ctx.exception.kind, "not_found")

    def test_routes_validate_repo_and_report_errors(self):
        with patch.object(training_routes, "_hub_datasets", self.hub):
            with self.assertRaises(HTTPException) as ctx:
                training_routes.hub_dataset_info(repo="not a repo!")
            self.assertEqual(ctx.exception.status_code, 400)
            self.fake.gated = True
            with self.assertRaises(HTTPException) as ctx:
                training_routes.hub_dataset_info(repo=REPO)
            self.assertEqual(ctx.exception.status_code, 403)
            self.assertEqual(ctx.exception.detail["kind"], "access_required")
            self.fake.gated = False
            if HAS_PYARROW:
                job = training_routes.hub_dataset_pull(DatasetHubPullRequest(
                    repo=REPO, config="default", split="train", max_rows=2,
                    mapping=DatasetMapping(kind="prompt_response", prompt="question", response="answer")))
                done = self.wait(job["id"])
                self.assertEqual(training_routes.hub_dataset_pull_status(job["id"])["state"], done["state"])
            with self.assertRaises(HTTPException) as ctx:
                training_routes.hub_dataset_pull_status("missing")
            self.assertEqual(ctx.exception.status_code, 404)
            preview = training_routes.hub_dataset_preview(repo=REPO, config="default", split="train",
                                                          kind="prompt_response", prompt="question", response="answer")
            self.assertEqual(json.loads(json.dumps(preview))["samples"][0]["messages"][0]["content"], "Q0")

    def test_pull_without_parquet_packages_says_what_to_install(self):
        with patch.object(training_routes, "_hub_datasets", self.hub), \
                patch("importlib.util.find_spec", lambda name, *args: None):
            with self.assertRaises(HTTPException) as ctx:
                training_routes.hub_dataset_pull(DatasetHubPullRequest(repo=REPO, config="default", split="train"))
        self.assertEqual(ctx.exception.detail["kind"], "missing_packages")
        self.assertIn("training packages", ctx.exception.detail["message"])


if __name__ == "__main__":
    unittest.main()

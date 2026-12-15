"""Backend startup tolerance, /health notices and prompt shutdown (break report 2026-11-10, findings 1 and 12)."""
import asyncio
import glob
import os
import signal
import sqlite3
import tempfile
import time
import unittest
from pathlib import Path
from unittest.mock import MagicMock, patch

import test_regressions as fixtures

from backend import database
from backend.adapters.store import AdapterStore
from backend.database import connection
from backend.models.store import ModelStore
import uvicorn

from backend import main as backend_main
from backend.inference.engines import streaming
from backend.rag.store import RagStore
from backend.training.datasets import DatasetStore
from backend.training.jobs import TrainingJobManager

from backend.training.schemas import TrainingJob


class Finding1TolerantStartup(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.home = self.temp.name
        database.NOTICES.clear()

    def tearDown(self):
        database.NOTICES.clear()
        self.temp.cleanup()

    def path(self, name):
        return os.path.join(self.home, name)

    def test_garbage_models_db_is_quarantined(self):
        db = self.path("models.db")
        with open(db, "wb") as f:
            f.write(b"this is not sqlite")
        with open(db + "-wal", "wb") as f:
            f.write(b"stale journal")
        store = ModelStore(db)
        self.assertEqual(store.list(), [])
        quarantined = glob.glob(db + ".corrupt-*")
        self.assertTrue(any(Path(p).read_bytes() == b"this is not sqlite" for p in quarantined), quarantined)
        self.assertFalse(os.path.exists(db + "-wal"), "stale -wal must move with the corrupt database")
        self.assertEqual(len(database.NOTICES), 1)
        self.assertIn("models.db", database.NOTICES[0])
        self.assertNotIn(self.home, database.NOTICES[0], "notices carry file names, never full paths")

    def test_every_store_survives_a_garbage_database(self):
        for name, build in (
            ("adapters.db", lambda p: AdapterStore(p)),
            ("datasets.db", lambda p: DatasetStore(self.path("datasets"), p)),
            ("rag.db", lambda p: RagStore(self.home)),
        ):
            with open(self.path(name), "wb") as f:
                f.write(b"this is not sqlite")
            build(self.path(name))
            self.assertTrue(glob.glob(self.path(name) + ".corrupt-*"), name)

    def test_bad_job_row_is_quarantined_not_dropped(self):
        db = self.path("training_jobs.db")
        good = TrainingJob(id="good", name="good", status="done", base_model="b", dataset_id="d")
        with connection(db) as conn:
            conn.execute("CREATE TABLE jobs (id TEXT PRIMARY KEY, record TEXT NOT NULL)")
            conn.execute("INSERT INTO jobs VALUES (?, ?)", ("good", good.model_dump_json()))
            conn.execute("INSERT INTO jobs VALUES (?, ?)", ("x", "{not json"))
        manager = TrainingJobManager(self.home, MagicMock(), MagicMock())
        try:
            self.assertEqual([j.id for j in manager.list()], ["good"])
        finally:
            manager.shutdown()
        with connection(db) as conn:
            rows = conn.execute("SELECT id, record, error FROM jobs_quarantine").fetchall()
        self.assertEqual([(r["id"], r["record"]) for r in rows], [("x", "{not json")])
        self.assertTrue(rows[0]["error"])
        self.assertEqual(len(database.NOTICES), 1)

    def test_garbage_jobs_db_is_quarantined(self):
        db = self.path("training_jobs.db")
        with open(db, "wb") as f:
            f.write(b"this is not sqlite")
        manager = TrainingJobManager(self.home, MagicMock(), MagicMock())
        try:
            self.assertEqual(manager.list(), [])
        finally:
            manager.shutdown()
        self.assertTrue(glob.glob(db + ".corrupt-*"))

    def test_transient_errors_are_not_treated_as_corruption(self):
        db = self.path("models.db")
        ModelStore(db)  # a healthy database now exists

        def locked(conn):
            raise sqlite3.OperationalError("database is locked")

        with self.assertRaises(sqlite3.OperationalError):
            database.open_or_quarantine(db, locked)
        self.assertEqual(glob.glob(db + ".corrupt-*"), [])
        self.assertTrue(os.path.exists(db))

    # ---- deferred minor #2: only real corruption is quarantined ----

    def healthy_db(self):
        db = self.path("models.db")
        ModelStore(db)
        database.NOTICES.clear()
        return db

    @staticmethod
    def failing(error):
        def init(conn):
            raise error
        return init

    @staticmethod
    def failing_once(error):
        calls = []
        def init(conn):
            calls.append(1)
            if len(calls) == 1:
                raise error
        return init

    @staticmethod
    def with_code(message, code):
        error = sqlite3.DatabaseError(message)
        error.sqlite_errorcode = code
        return error

    def assert_left_alone(self, db):
        self.assertEqual(glob.glob(db + ".corrupt-*"), [])
        self.assertTrue(os.path.exists(db))
        self.assertEqual(database.NOTICES, [])

    def test_integrity_error_is_not_corruption(self):
        db = self.healthy_db()
        with self.assertRaises(sqlite3.IntegrityError):
            database.open_or_quarantine(db, self.failing(sqlite3.IntegrityError("UNIQUE constraint failed: t.x")))
        self.assert_left_alone(db)

    def test_programming_error_is_not_corruption(self):
        db = self.healthy_db()
        with self.assertRaises(sqlite3.ProgrammingError):
            database.open_or_quarantine(db, self.failing(sqlite3.ProgrammingError("Cannot operate on a closed database.")))
        self.assert_left_alone(db)

    def test_error_code_beats_message(self):
        db = self.healthy_db()
        constraint = self.with_code("database disk image is malformed", 19)   # SQLITE_CONSTRAINT
        with self.assertRaises(sqlite3.DatabaseError):
            database.open_or_quarantine(db, self.failing(constraint))
        self.assert_left_alone(db)

    def test_message_only_corruption_is_quarantined(self):
        # Python 3.10 has no sqlite_errorcode: the two known corruption messages must still be recognized.
        for message in ("database disk image is malformed", "file is not a database"):
            db = self.healthy_db()
            before = len(glob.glob(db + ".corrupt-*"))
            database.open_or_quarantine(db, self.failing_once(sqlite3.DatabaseError(message)))
            self.assertEqual(len(glob.glob(db + ".corrupt-*")), before + 1, message)
            self.assertEqual(len(database.NOTICES), 1)
            os.remove(db)

    def test_corruption_error_codes_are_quarantined_including_extended_ones(self):
        for code in (11, 26, 267):   # SQLITE_CORRUPT, SQLITE_NOTADB, SQLITE_CORRUPT_VTAB (extended)
            db = self.healthy_db()
            before = len(glob.glob(db + ".corrupt-*"))
            database.open_or_quarantine(db, self.failing_once(self.with_code("unrelated text", code)))
            self.assertEqual(len(glob.glob(db + ".corrupt-*")), before + 1, code)
            os.remove(db)

    def test_healthy_database_is_untouched(self):
        db = self.path("models.db")
        ModelStore(db)
        ModelStore(db)
        self.assertEqual(glob.glob(db + ".corrupt-*"), [])
        self.assertEqual(database.NOTICES, [])


class Finding1HealthNotices(unittest.IsolatedAsyncioTestCase):
    asyncSetUp = fixtures.ApiTests.asyncSetUp
    asyncTearDown = fixtures.ApiTests.asyncTearDown

    async def test_health_reports_notices(self):
        database.NOTICES.clear()
        db = os.path.join(self.temp.name, "side.db")
        with open(db, "wb") as f:
            f.write(b"this is not sqlite")
        ModelStore(db)
        try:
            response = await self.client.get("/health")
            self.assertEqual(response.status_code, 200)
            body = response.json()
            self.assertEqual(body["status"], "ok")
            self.assertEqual(len(body["notices"]), 1)
            self.assertIn("side.db", body["notices"][0])
        finally:
            database.NOTICES.clear()

    async def test_health_has_empty_notices_when_clean(self):
        database.NOTICES.clear()
        self.assertEqual((await self.client.get("/health")).json()["notices"], [])


class Finding12FastShutdown(unittest.IsolatedAsyncioTestCase):
    @staticmethod
    def slow_producer(stop):
        for i in range(200):          # 10 s of "generation", one token per 50 ms
            time.sleep(0.05)
            yield f"t{i} "

    async def test_abort_all_streams_ends_an_active_stream_quickly(self):
        received = []
        started = time.time()
        async def consume():
            async for text in streaming.threaded_stream(self.slow_producer):
                received.append(text)
        task = asyncio.create_task(consume())
        while not received:
            await asyncio.sleep(0.02)
        self.assertEqual(streaming.abort_all_streams(), 1)
        await asyncio.wait_for(task, timeout=2)
        self.assertLess(time.time() - started, 2.0)
        self.assertLess(len(received), 100)

    async def test_finished_streams_are_forgotten(self):
        def two_tokens(stop):
            yield "a"
            yield "b"
        async for _ in streaming.threaded_stream(two_tokens):
            pass
        self.assertEqual(streaming.abort_all_streams(), 0)

    def test_sigterm_handler_aborts_streams_then_requests_exit(self):
        server = backend_main.MagniteServer(uvicorn.Config(app=lambda *a: None, port=0))
        order = []
        with patch.object(backend_main, "abort_all_streams", side_effect=lambda: order.append("abort") or 1):
            with patch.object(uvicorn.Server, "handle_exit", side_effect=lambda *a: order.append("exit")):
                server.handle_exit(signal.SIGTERM, None)
        self.assertEqual(order, ["abort", "exit"])

    def test_desktop_shutdown_path_aborts_streams_too(self):
        server = backend_main.MagniteServer(uvicorn.Config(app=lambda *a: None, port=0))
        with patch.object(backend_main, "abort_all_streams", return_value=1) as abort:
            server.request_exit()
        abort.assert_called_once()
        self.assertTrue(server.should_exit)



class BaseStartupTests(unittest.TestCase):
    def test_startup_and_missing_ml_errors_without_optional_packages(self):
        import os
        import subprocess
        import sys
        code = '''
import importlib.abc, importlib.util, sys, time
class MissingML(importlib.abc.MetaPathFinder):
    def find_spec(self, fullname, path=None, target=None):
        if fullname.split('.')[0] in {'torch', 'transformers', 'peft', 'bitsandbytes',
                'sentence_transformers', 'datasets', 'vllm', 'llama_cpp'}:
            raise ImportError('ML dependency intentionally unavailable')
sys.meta_path.insert(0, MissingML())
# An absent package makes find_spec return None; an actual import raises.
# vLLM probes via find_spec rather than importing the package.
original_find_spec = importlib.util.find_spec
importlib.util.find_spec = lambda name, *args: None if name == 'vllm' else original_find_spec(name, *args)
from fastapi.testclient import TestClient
from backend.server import app
with TestClient(app) as client:
    assert client.get('/health').status_code == 200
    assert client.get('/inference/status').json()['loaded_model'] is None
    assert client.get('/rag/status').json()['engine_ready'] is False
    assert client.post('/rag/documents', json={'name':'x', 'content':'hello'}).status_code == 503
    dataset = client.post('/datasets/ingest', json={'name':'x', 'content':'hello'}).json()
    response = client.post('/training/start', json={'base_model':'test/base', 'dataset_id':dataset['id']})
    assert response.status_code == 202, response.text
    job = response.json()
    deadline = time.monotonic() + 5
    while job['status'] in ('queued', 'running') and time.monotonic() < deadline:
        time.sleep(.01)
        job = client.get('/training/status/' + job['id']).json()
    assert job['status'] == 'error', job
    assert 'ML extras' in job['error'], job
print('PASS')
'''
        with tempfile.TemporaryDirectory() as root:
            env = {**os.environ, 'MAGNITE_HOME': root, 'HF_HUB_CACHE': str(Path(root) / 'hub'), 'MAGNITE_STARTUP_SCAN': '0',
                   'PYTHONPATH': str(Path(__file__).resolve().parents[1] / 'src')}
            result = subprocess.run([sys.executable, '-c', code], env=env,
                                    text=True, capture_output=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('PASS', result.stdout)


if __name__ == "__main__":
    unittest.main()

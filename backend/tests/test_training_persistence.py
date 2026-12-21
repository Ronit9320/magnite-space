from contextlib import contextmanager
import json
from pathlib import Path
import tempfile
import threading
import unittest
from unittest.mock import MagicMock, patch

from backend.database import connection
from backend.training.jobs import TrainingJobManager
from backend.training.schemas import TrainingJob


class TrainingPersistenceTests(unittest.TestCase):
    def test_older_shutdown_snapshot_cannot_overwrite_completed_history(self):
        with tempfile.TemporaryDirectory() as directory:
            manager = TrainingJobManager(directory, MagicMock(), MagicMock())
            job = TrainingJob(id="job", name="job", status="running", base_model="test", dataset_id="test")
            old_snapshot = threading.Event()
            release_old = threading.Event()
            done_finished = threading.Event()
            errors = []

            @contextmanager
            def delayed_connection(path):
                with connection(path) as conn:
                    class Proxy:
                        def execute(self, sql, params):
                            if json.loads(params[1])["status"] == "running":
                                old_snapshot.set()
                                if not release_old.wait(10):
                                    raise TimeoutError("stale snapshot was not released")
                            return conn.execute(sql, params)
                    yield Proxy()

            def persist(completed=False):
                try:
                    manager._persist(job)
                    if completed:
                        done_finished.set()
                except BaseException as exc:
                    errors.append(exc)

            threads = []
            try:
                with patch("backend.training.jobs.connection", side_effect=delayed_connection):
                    old = threading.Thread(target=persist)
                    threads.append(old)
                    old.start()
                    self.assertTrue(old_snapshot.wait(5))
                    job.status = "done"
                    completed = threading.Thread(target=persist, args=(True,))
                    threads.append(completed)
                    completed.start()
                    # Without serialization the done commit can finish first,
                    # after which releasing the stale write loses completion.
                    done_finished.wait(1)
                    release_old.set()
                    for thread in threads:
                        thread.join(10)
                        self.assertFalse(thread.is_alive())
                self.assertEqual(errors, [])
                with connection(Path(directory) / "training_jobs.db") as conn:
                    saved = conn.execute("SELECT record FROM jobs WHERE id='job'").fetchone()[0]
                self.assertEqual(json.loads(saved)["status"], "done")
            finally:
                release_old.set()
                for thread in threads:
                    thread.join(10)
                manager.shutdown()


class TrainingJobDeleteTests(unittest.TestCase):
    """Deleting a run removes its record from the history; its adapter stays in the library."""

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.directory = temp.name
        self.adapters = MagicMock()
        self.manager = self.open_manager()

    def open_manager(self):
        manager = TrainingJobManager(self.directory, self.adapters, MagicMock())
        self.addCleanup(manager.shutdown)
        return manager

    def add(self, job_id, status):
        job = TrainingJob(id=job_id, name=job_id, status=status, base_model="test", dataset_id="test", adapter_id="adapter-" + job_id)
        self.manager._jobs[job_id] = job
        self.manager._persist(job)
        return job

    def test_a_finished_run_is_deleted_from_the_list_and_the_database(self):
        for status in ("done", "error", "cancelled"):
            self.add(status, status)
        for status in ("done", "error", "cancelled"):
            self.assertEqual(self.manager.delete(status), "deleted")
        self.assertEqual(self.manager.list(), [])
        self.assertEqual(self.open_manager().list(), [])   # gone after a restart too
        self.adapters.delete.assert_not_called()

    def test_a_queued_or_running_run_is_refused(self):
        for status in ("queued", "running"):
            self.add(status, status)
            self.assertEqual(self.manager.delete(status), "active")
            self.assertIsNotNone(self.manager.get(status))

    def test_an_unknown_run_is_missing(self):
        self.assertEqual(self.manager.delete("nope"), "missing")

    def test_route_answers_204_404_and_409(self):
        from fastapi.testclient import TestClient

        from backend.routes import training
        from backend.server import app
        self.add("old", "done")
        self.add("live", "running")
        with patch.object(training, "_manager", self.manager):
            client = TestClient(app)   # no context manager: startup events would open the real app home
            self.assertEqual(client.delete("/training/jobs/old").status_code, 204)
            self.assertEqual(client.delete("/training/jobs/old").status_code, 404)
            refused = client.delete("/training/jobs/live")
            self.assertEqual(refused.status_code, 409)
            self.assertIn("Stop", refused.json()["detail"])
        self.assertEqual([job.id for job in self.manager.list()], ["live"])

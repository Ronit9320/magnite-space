import tempfile
import threading
import unittest
from pathlib import Path
from unittest.mock import patch

import httpx
from backend.adapters.store import AdapterStore
from backend.models.schemas import ModelRecord, selection_revision
from backend.routes import training
from backend.server import app
from backend.training.datasets import DatasetStore
from backend.training.jobs import TrainingJobManager
from magnite_terminal.client import Client
from magnite_terminal.experiment import TrainingConfig
from magnite_terminal.jobs import Jobs
from magnite_terminal.output import Failure


class TrainingContract(unittest.IsolatedAsyncioTestCase):
    async def test_guarded_admission(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            store = DatasetStore(str(root / "datasets"), str(root / "d.db"))
            dataset = store.ingest_content("example", "one\ntwo")
            manager = TrainingJobManager(tmp, AdapterStore(str(root / "a.db")), store)
            record = ModelRecord(
                id="local:a", name="A", source="local", ref="A", path=tmp
            )
            (root / "config.json").write_text('{"architectures":["TestForCausalLM"]}')
            cfg = TrainingConfig(base_model="A", dataset_id=dataset.id)
            body = dict(cfg.payload(record.id), expected_revision="stale")
            try:
                with (
                    patch.object(training, "_manager", manager),
                    patch.object(training, "_datasets", store),
                    patch("backend.routes.models._get_registry") as registry,
                    patch("backend.training.jobs.run_training") as work,
                    patch("backend.training.trainer.require_ml_installed"),
                    patch.object(training, "require_ml_installed"),
                    patch.object(
                        training, "quantization_support", return_value=(False, "test")
                    ),
                ):
                    registry.return_value.get_model.return_value = record
                    started = threading.Event()
                    work.side_effect = lambda *args: started.set()
                    async with httpx.AsyncClient(
                        transport=httpx.ASGITransport(app=app), base_url="http://test"
                    ) as http:
                        for route in ("estimate", "start"):
                            response = await http.post("/training/" + route, json=body)
                            self.assertEqual(response.status_code, 409, response.text)
                            self.assertEqual(response.json()["code"], "model_changed")
                        body["expected_revision"] = selection_revision(record)
                        self.assertEqual(
                            (await http.post("/training/start", json=body)).status_code,
                            400,
                        )
                        self.assertEqual(manager.list(), [])
                        (root / "model.safetensors").write_bytes(b"fixture")
                        registry.return_value.get_model.reset_mock()
                        self.assertEqual(
                            (
                                await http.post("/training/estimate", json=body)
                            ).status_code,
                            200,
                        )
                        registry.return_value.get_model.assert_called_once_with(
                            record.id
                        )
                        path = Path(dataset.path)
                        original = path.read_bytes()
                        path.unlink()
                        for route in ("estimate", "start"):
                            missing = await http.post("/training/" + route, json=body)
                            self.assertEqual(missing.status_code, 404)
                        path.write_bytes(original)
                    record.revision = selection_revision(record)
                    registry.return_value.list_synced.return_value = [record]
                    owner = {
                        "url": "http://127.0.0.1:1234",
                        "token": "dummy",
                        "mode": "serve",
                        "version": "test",
                    }
                    factory = httpx.AsyncClient
                    requests = []

                    async def lose_receipt(response):
                        if response.request.url.path == "/training/start":
                            requests.append(response.status_code)
                            raise httpx.ReadError("lost after admission")

                    with (
                        patch("magnite_terminal.client.discover", return_value=owner),
                        patch(
                            "httpx.AsyncClient",
                            side_effect=lambda **kw: factory(
                                transport=httpx.ASGITransport(app=app),
                                event_hooks={"response": [lose_receipt]},
                                **kw,
                            ),
                        ),
                    ):
                        async with Client(root) as client:
                            jobs = Jobs(client, warn=lambda _: None)
                            self.assertEqual(
                                (await jobs.estimate(cfg))["base_model"], record.id
                            )
                            self.assertEqual(manager.list(), [])
                            with self.assertRaises(Failure) as lost:
                                await jobs.start(cfg)
                            self.assertEqual(lost.exception.code, "unknown_outcome")
                            self.assertEqual(requests, [202])
                        async with Client(root) as client:
                            jobs = Jobs(client)
                            [job] = await jobs.list()
                            self.assertIn(job["id"], str(lost.exception))
                            self.assertEqual(
                                (await jobs.status(job["id"])).id, job["id"]
                            )
                            self.assertNotIn("expected_revision", job["config"])
                    self.assertTrue(started.wait(3))
                    work.assert_called_once()
            finally:
                manager.shutdown()

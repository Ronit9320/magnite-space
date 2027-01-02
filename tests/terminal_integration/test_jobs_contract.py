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
from magnite_terminal.experiment import TrainingConfig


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
                        self.assertEqual(
                            (
                                await http.post("/training/estimate", json=body)
                            ).status_code,
                            200,
                        )
                        response = await http.post("/training/start", json=body)
                        self.assertEqual(response.status_code, 202, response.text)
                        self.assertNotIn("expected_revision", response.json()["config"])
                        self.assertTrue(started.wait(3))
                        work.assert_called_once()
            finally:
                manager.shutdown()

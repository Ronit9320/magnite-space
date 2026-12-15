"""Which local models can be LoRA fine-tuned: embedding and GGUF models cannot."""
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import MagicMock, patch

from fastapi.testclient import TestClient

from backend.models.registry import ModelRegistry
from backend.models.store import ModelStore
from backend.routes import models, training
from backend.server import app
from backend.training.jobs import TrainingJobManager
from backend.training.schemas import TrainingConfig


class _Cache:
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.cache = self.root / "hub"
        self.cache.mkdir()
        self.registry = ModelRegistry(ModelStore(str(self.root / "models.db")), str(self.cache))
        network = patch.object(self.registry._api, "model_info", side_effect=AssertionError("Network used"))
        network.start()
        self.addCleanup(network.stop)

    def snapshot(self, repo, files):
        repo_path = self.cache / ("models--" + repo.replace("/", "--"))
        path = repo_path / "snapshots" / "abc123"
        path.mkdir(parents=True)
        for name, content in files.items():
            (path / name).write_text(content)
        refs = repo_path / "refs" / "main"
        refs.parent.mkdir(parents=True)
        refs.write_text("abc123")
        return path

    def record(self, repo):
        return next(r for r in self.registry.list_synced() if r.ref == repo)


class TrainabilityTests(_Cache, unittest.TestCase):
    def test_causal_lm_trainable(self):
        self.snapshot("org/chat", {"config.json": '{"architectures":["LlamaForCausalLM"]}',
                                   "model.safetensors": "weights"})
        record = self.record("org/chat")
        self.assertTrue(record.trainable)
        self.assertEqual(record.trainable_reason, "")

    def test_gpt2_lm_head_trainable(self):
        self.snapshot("org/gpt", {"config.json": '{"architectures":["GPT2LMHeadModel"]}',
                                  "model.safetensors": "weights"})
        self.assertTrue(self.record("org/gpt").trainable)

    def test_embedding_record_not_trainable(self):
        self.snapshot("org/embed", {"config.json": '{"architectures":["XLMRobertaModel"]}',
                                    "config_sentence_transformers.json": "{}",
                                    "model.safetensors": "weights"})
        record = self.record("org/embed")
        self.assertFalse(record.trainable)
        self.assertIn("Embedding", record.trainable_reason)

    def test_bare_encoder_not_trainable(self):
        self.snapshot("org/bert", {"config.json": '{"architectures":["BertModel"]}',
                                   "model.safetensors": "weights"})
        record = self.record("org/bert")
        self.assertFalse(record.trainable)
        self.assertIn("Embedding", record.trainable_reason)

    def test_classifier_not_trainable(self):
        self.snapshot("org/cls", {"config.json": '{"architectures":["BertForSequenceClassification"]}',
                                  "model.safetensors": "weights"})
        record = self.record("org/cls")
        self.assertFalse(record.trainable)
        self.assertIn("text-generation", record.trainable_reason)

    def test_gguf_record_not_trainable(self):
        self.snapshot("org/model-GGUF", {"model-Q4_K_M.gguf": "GGUF"})
        record = self.record("org/model-GGUF")
        self.assertFalse(record.trainable)
        self.assertIn("GGUF", record.trainable_reason)

    def test_imported_gguf_not_trainable(self):
        weights = self.root / "local.gguf"
        weights.write_bytes(b"GGUF" + b"\0" * 16)
        self.registry.import_gguf(str(weights))
        record = next(r for r in self.registry.list_synced() if r.source == "local")
        self.assertFalse(record.trainable)
        self.assertIn("GGUF", record.trainable_reason)


class StartRefusalTests(_Cache, unittest.TestCase):
    """The backend refuses the job itself, so the UI is not the only guard."""

    def setUp(self):
        super().setUp()
        datasets = MagicMock()
        datasets.get.return_value = MagicMock(rows=10, missing=False)
        self.manager = TrainingJobManager(str(self.root), MagicMock(), datasets)
        worker_queue, self.manager._queue = self.manager._queue, MagicMock()
        self.addCleanup(worker_queue.put, None)   # an accepted job is never actually trained here
        for module, name, value in ((models, "_registry", self.registry), (training, "_manager", self.manager)):
            patcher = patch.object(module, name, value)
            patcher.start()
            self.addCleanup(patcher.stop)

    def start(self, base_model):
        # No context manager: startup events would open the real app home.
        return TestClient(app).post("/training/start", json={"base_model": base_model, "dataset_id": "d"})

    def test_start_refuses_embedding_model(self):
        self.snapshot("org/embed", {"config.json": '{"architectures":["XLMRobertaModel"]}',
                                    "config_sentence_transformers.json": "{}",
                                    "model.safetensors": "weights"})
        response = self.start(self.record("org/embed").id)
        self.assertEqual(response.status_code, 400)
        self.assertIn("Embedding", response.json()["detail"])

    def test_start_refuses_gguf_model(self):
        self.snapshot("org/model-GGUF", {"model-Q4_K_M.gguf": "GGUF"})
        response = self.start(self.record("org/model-GGUF").id)
        self.assertEqual(response.status_code, 400)
        self.assertIn("GGUF", response.json()["detail"])

    def test_start_refuses_cached_embedding_repo_id(self):
        self.snapshot("org/embed", {"config.json": '{"architectures":["BertModel"]}',
                                    "model.safetensors": "weights"})
        with patch.dict(os.environ, {"HF_HUB_CACHE": str(self.cache)}):
            response = self.start("org/embed")
        self.assertEqual(response.status_code, 400)
        self.assertIn("Embedding", response.json()["detail"])

    def test_validate_accepts_causal_lm(self):
        self.snapshot("org/chat", {"config.json": '{"architectures":["LlamaForCausalLM"]}',
                                   "model.safetensors": "weights"})
        self.manager._validate(TrainingConfig(base_model=self.record("org/chat").id, dataset_id="d"))


if __name__ == "__main__":
    unittest.main()

import json
import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import httpx
import numpy as np
from backend.adapters.schemas import AdapterRecord
from backend.adapters.store import AdapterStore
from backend.inference.supervisor import InferenceSupervisor
from backend.routes import adapters, inference, models
from backend.server import app
from magnite_terminal.adapters import Adapters
from magnite_terminal.client import Client
from magnite_terminal.output import Failure
from safetensors.numpy import save_file


class AdapterContract(unittest.IsolatedAsyncioTestCase):
    async def test_original_export_import(self):
        with (
            tempfile.TemporaryDirectory() as tmp,
            patch.dict(os.environ, {"MAGNITE_HOME": tmp}),
        ):
            root = Path(tmp)
            store = AdapterStore(str(root / "adapters.db"))
            folder = root / "adapters" / "test"
            folder.mkdir(parents=True)
            (root / "config.json").write_text("{}")
            (root / "model.safetensors").write_bytes(b"fixture")
            (folder / "adapter_config.json").write_text(
                json.dumps(
                    {
                        "peft_type": "LORA",
                        "r": 2,
                        "lora_alpha": 4,
                        "target_modules": ["q_proj"],
                    }
                )
            )
            weights = folder / "adapter_model.safetensors"
            store.upsert(
                AdapterRecord(
                    id="trial",
                    name="trial",
                    base_model=tmp,
                    path=str(folder),
                    meta={"model": "local:remembered"},
                )
            )
            sup = InferenceSupervisor()
            sup.set_adapter_store(store)
            sup.torch_peft_ok = True
            transport = httpx.ASGITransport(app=app)
            owner = {
                "url": "http://127.0.0.1:1111",
                "token": "dummy-secret",
                "mode": "serve",
                "version": "test",
            }
            factory = httpx.AsyncClient
            with (
                patch.object(adapters, "_store", store),
                patch.object(models, "_registry") as registry,
                patch.object(inference, "get_supervisor", return_value=sup),
                patch.object(adapters, "get_supervisor", return_value=sup),
                patch("backend.inference.supervisor.TorchPeftEngine.load"),
                patch("magnite_terminal.client.discover", return_value=owner),
                patch(
                    "httpx.AsyncClient",
                    side_effect=lambda **kw: factory(transport=transport, **kw),
                ),
            ):
                registry.list_models.return_value = []
                async with Client(root) as client:
                    ops = Adapters(client)
                    out = root / "export.zip"
                    weights.write_bytes(b"bad")
                    with self.assertRaises(Failure):
                        await ops.export("trial", out)
                    self.assertFalse(out.exists())
                    save_file({"a": np.ones(2)}, str(weights))
                    result = await ops.activate("trial")
                    self.assertEqual(result["loaded_model"], tmp)
                    self.assertEqual(result["engine"], "torch")
                    await ops.clear()
                    await ops.export("trial", out)
                    with self.assertRaises(Failure) as duplicate:
                        await ops.import_zip(out)
                    self.assertEqual(duplicate.exception.status, 6)
                    await ops.remove("trial")
                    self.assertEqual((await ops.import_zip(out))["id"], "trial")

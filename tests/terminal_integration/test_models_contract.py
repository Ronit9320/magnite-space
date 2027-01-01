"""Round trip real terminal operations through the installed backend, without network weights."""

import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import httpx
from backend.inference.engines.llamacpp import LlamaCppEngine
from backend.inference.supervisor import InferenceSupervisor
from backend.models.registry import ModelRegistry
from backend.models.schemas import ModelRecord
from backend.models.store import ModelStore
from backend.routes import models
from backend.server import app
from magnite_terminal.client import response_data
from magnite_terminal.models import Models
from magnite_terminal.output import Failure, sanitize


class LocalAPI:
    def __init__(self, http):
        self.http = http
        self.calls = []

    display = staticmethod(sanitize)

    async def request(self, method, path, *, body=None, exact=False):
        self.calls.append((method, path, body))
        return response_data(
            await self.http.request(method, path, json=body), exact=exact
        )


class ModelContract(unittest.IsolatedAsyncioTestCase):
    async def test_registered_load_and_stale_unload(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            path = root / "example.gguf"
            path.write_bytes(b"GGUF" + bytes(24))
            store = ModelStore(str(root / "models.db"))
            registry = ModelRegistry(store, str(root / "hub"))
            with (
                patch.object(models, "_registry", registry),
                patch.object(registry, "_record_ollama_models"),
                patch(
                    "backend.inference.supervisor.detect_gpu",
                    return_value=(False, "fixture"),
                ),
                patch(
                    "backend.inference.supervisor.ollama_running", return_value=False
                ),
                patch.object(LlamaCppEngine, "load", autospec=True) as load,
                patch(
                    "huggingface_hub.hf_hub_download",
                    side_effect=AssertionError("implicit download"),
                ),
                patch(
                    "huggingface_hub.list_repo_files",
                    side_effect=AssertionError("implicit lookup"),
                ),
            ):
                supervisor = InferenceSupervisor()
                with patch(
                    "backend.routes.inference.get_supervisor", return_value=supervisor
                ):
                    async with httpx.AsyncClient(
                        transport=httpx.ASGITransport(app=app), base_url="http://test"
                    ) as http:
                        api = LocalAPI(http)
                        ops = Models(api)
                        rec = await ops.import_gguf(path)
                        with self.assertRaises(Failure):
                            await ops.load("unknown/new")
                        load.assert_not_called()
                        await ops.load("example", "llamacpp")
                        self.assertTrue(load.call_args.args[0].offline_only)
                        body = next(
                            b for _, p, b in api.calls if p == "/inference/load"
                        )
                        self.assertEqual(body["model"], rec["id"])
                        stale = await http.post(
                            "/inference/unload",
                            json={"expected_selection": body["expected_selection"]},
                        )
                        self.assertEqual(stale.status_code, 409)
                        self.assertEqual(stale.json()["code"], "model_changed")
                        await ops.unload()
                        stale_target = await http.post(
                            "/inference/load",
                            json={**body, "expected_revision": "wrong"},
                        )
                        self.assertEqual(stale_target.status_code, 409)
                        self.assertIsNone(supervisor.status().loaded_model)
                        load.assert_called_once()

                        # A variant switch can reuse the same Library ID and directory.
                        for variant in ("q4.gguf", "q8.gguf"):
                            (root / variant).write_bytes(path.read_bytes())
                            store.upsert(
                                ModelRecord(
                                    id="huggingface:org--model",
                                    name="Model",
                                    ref="org/model",
                                    source="huggingface",
                                    path=str(root),
                                    meta={"gguf_file": variant},
                                )
                            )
                            if variant == "q8.gguf":
                                with self.assertRaises(Failure) as changed:
                                    await ops.load("org/model")
                                self.assertEqual(
                                    changed.exception.code, "switch_required"
                                )
                            await ops.load("org/model", switch=True)
                            self.assertEqual(
                                load.call_args.args[0].model_ref, str(root / variant)
                            )
                            self.assertEqual(
                                supervisor.status().loaded_model, str(root)
                            )
                        await ops.unload()
                        with patch.object(
                            registry,
                            "pull_hf",
                            side_effect=RuntimeError("fixture busy"),
                        ) as pull:
                            api.status = await api.request("GET", "/inference/status")
                            with self.assertRaises(Failure) as failure:
                                await ops.pull("org/test", "sub/a.gguf")
                            self.assertEqual(failure.exception.status, 6)
                            pull.assert_called_once_with(
                                "org/test", file="sub/a.gguf", replace=False
                            )

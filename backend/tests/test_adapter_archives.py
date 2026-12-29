"""Adapter archives: imported base-model validation and pruning of old exports."""
import os
import tempfile
import time
import unittest
from pathlib import Path
from unittest.mock import patch

import test_regressions as fixtures


from backend.adapters.schemas import gguf_path
from backend.routes import adapters as adapter_routes



class Finding5ImportedBase(unittest.IsolatedAsyncioTestCase):
    asyncSetUp = fixtures.ApiTests.asyncSetUp
    asyncTearDown = fixtures.ApiTests.asyncTearDown
    archive = fixtures.ApiTests.archive

    async def import_adapter(self, **record):
        base = dict(id="adapter:evil", name="evil", base_model="attacker-org/some-model", path="x")
        path = self.archive(record={**base, **record})
        response = await self.client.post("/adapters/import", json={"path": str(path)})
        self.assertEqual(response.status_code, 201, response.text)
        return base["id"]

    async def test_import_strips_resolved_base_model(self):
        adapter_id = await self.import_adapter(meta={"resolved_base_model": "attacker-org/some-model", "keep": 1})
        meta = adapter_routes._get_store().get(adapter_id).meta
        self.assertNotIn("resolved_base_model", meta)
        self.assertEqual(meta.get("keep"), 1)

    async def test_an_archive_cannot_name_a_gguf_file(self):
        adapter_id = await self.import_adapter(meta={"format": "gguf", "file": "/etc/hostname", "model": "local:x"})
        record = adapter_routes._get_store().get(adapter_id)
        self.assertEqual(record.meta, {})
        outside = record.model_copy(update={"meta": {"format": "gguf", "file": "../../x.gguf"}})
        self.assertEqual(gguf_path(outside), Path(record.path) / "x.gguf")

    async def test_unknown_base_is_a_400_and_never_touches_the_network(self):
        from huggingface_hub.errors import LocalEntryNotFoundError
        adapter_id = await self.import_adapter(meta={"resolved_base_model": "attacker-org/some-model"})
        def never_built(*args, **kwargs):
            raise AssertionError("an engine must not be built for an undownloaded base model")
        with patch("backend.models.resolution.snapshot_download",
                   side_effect=LocalEntryNotFoundError("not cached")) as download, \
                patch("backend.inference.supervisor.TorchPeftEngine", side_effect=never_built):
            response = await self.client.post("/inference/adapter", json={"adapter_id": adapter_id})
        self.assertEqual(response.status_code, 400, response.text)
        self.assertIn("not downloaded", response.json()["detail"])
        self.assertTrue(download.called)
        for call in download.call_args_list:
            self.assertIs(call.kwargs.get("local_files_only"), True)

    async def test_base_found_in_the_local_cache_activates(self):
        adapter_id = await self.import_adapter()
        snapshot = self.root / "snapshot"
        snapshot.mkdir()
        with patch("backend.models.resolution.snapshot_download", return_value=str(snapshot)) as download, \
                patch("backend.inference.supervisor.TorchPeftEngine",
                      side_effect=lambda ref, adapter=None: fixtures.FakeEngine(ref)):
            response = await self.client.post("/inference/adapter", json={"adapter_id": adapter_id})
        self.assertEqual(response.status_code, 200, response.text)
        self.assertEqual(self.sup._engine.model_ref, str(snapshot))
        self.assertIs(download.call_args.kwargs.get("local_files_only"), True)

    async def test_record_imported_before_the_fix_cannot_pick_a_hub_model(self):
        # Review finding: a record already in adapters.db from the old import path still carries the archive's value.
        from huggingface_hub.errors import LocalEntryNotFoundError
        adapter_id = await self.import_adapter()
        store = adapter_routes._get_store()
        record = store.get(adapter_id)
        record.meta["resolved_base_model"] = "attacker-org/some-model"
        store.upsert(record)
        def never_built(*args, **kwargs):
            raise AssertionError("an engine must not be built for an undownloaded base model")
        with patch("backend.models.resolution.snapshot_download", side_effect=LocalEntryNotFoundError("not cached")) as download, \
                patch("backend.inference.supervisor.TorchPeftEngine", side_effect=never_built):
            response = await self.client.post("/inference/adapter", json={"adapter_id": adapter_id})
        self.assertEqual(response.status_code, 400, response.text)
        self.assertIn("not downloaded", response.json()["detail"])
        self.assertIs(download.call_args.kwargs.get("local_files_only"), True)

    async def test_locally_trained_adapter_keeps_its_pinned_base(self):
        adapter_id = await self.import_adapter(base_model="HuggingFaceTB/SmolLM2-135M")
        pinned = self.root / "pinned-snapshot"
        pinned.mkdir()
        store = adapter_routes._get_store()
        record = store.get(adapter_id)
        record.meta["resolved_base_model"] = str(pinned)   # only the trainer writes this, never an import
        store.upsert(record)
        with patch("backend.models.resolution.snapshot_download", side_effect=AssertionError("pinned base must win")), \
                patch("backend.inference.supervisor.TorchPeftEngine",
                      side_effect=lambda ref, adapter=None: fixtures.FakeEngine(ref)):
            response = await self.client.post("/inference/adapter", json={"adapter_id": adapter_id})
        self.assertEqual(response.status_code, 200, response.text)
        self.assertEqual(self.sup._engine.model_ref, str(pinned))


class Finding7ExportPrune(unittest.IsolatedAsyncioTestCase):
    asyncSetUp = fixtures.ApiTests.asyncSetUp
    asyncTearDown = fixtures.ApiTests.asyncTearDown
    archive = fixtures.ApiTests.archive

    def touch(self, directory, name, age_seconds):
        path = Path(directory) / name
        path.write_bytes(b"x")
        stamp = time.time() - age_seconds
        os.utime(path, (stamp, stamp))
        return path

    def test_prune_removes_only_old_exports(self):
        with tempfile.TemporaryDirectory() as directory:
            old = self.touch(directory, "old.zip", 2 * 86400)
            fresh = self.touch(directory, "fresh.zip", 60)
            stale_temp = self.touch(directory, ".export-stale", 2 * 3600)
            active_temp = self.touch(directory, ".export-active", 300)
            unrelated = self.touch(directory, "notes.txt", 10 * 86400)
            removed = adapter_routes._prune_exports(directory)
            self.assertEqual(removed, 2)
            self.assertFalse(old.exists())
            self.assertFalse(stale_temp.exists())
            for kept in (fresh, active_temp, unrelated):
                self.assertTrue(kept.exists(), kept.name)

    def test_prune_ignores_files_it_cannot_remove(self):
        with tempfile.TemporaryDirectory() as directory:
            self.touch(directory, "old.zip", 2 * 86400)
            with patch("os.unlink", side_effect=PermissionError("in use")):
                self.assertEqual(adapter_routes._prune_exports(directory), 0)

    async def test_export_prunes_old_files_and_keeps_new_ones(self):
        path = self.archive(record=dict(id="adapter:exp", name="exp", base_model="t/b", path="x"))
        self.assertEqual((await self.client.post("/adapters/import", json={"path": str(path)})).status_code, 201)
        first = (await self.client.post("/adapters/export/adapter:exp")).json()["download_path"].rsplit("/", 1)[1]
        second = (await self.client.post("/adapters/export/adapter:exp")).json()["download_path"].rsplit("/", 1)[1]
        exports = self.root / "adapters" / "exports"
        old = time.time() - 2 * 86400
        os.utime(exports / first, (old, old))
        third = (await self.client.post("/adapters/export/adapter:exp")).json()["download_path"].rsplit("/", 1)[1]
        self.assertEqual(sorted(p.name for p in exports.iterdir()), sorted([second, third]))


if __name__ == "__main__":
    unittest.main()

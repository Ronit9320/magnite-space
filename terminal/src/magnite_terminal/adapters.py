"""Adapter choices are explicit, even if the desktop remembers a previous base."""

import os
from pathlib import Path

from .client import segment
from .files import host_file
from .models import Models, require_consent, selection
from .output import Failure, safe_text


class Adapters:
    def __init__(self, client):
        self.client = client

    async def list(self):
        return await self.client.request("GET", "/adapters")

    async def info(self, adapter_id):
        path = "/adapters/" + segment(adapter_id)
        rec = await self.client.request("GET", path, exact=True)
        targets = await self.client.request("GET", path + "/models", exact=True)
        if targets.get("reason"):
            targets = {**targets, "reason": safe_text(targets["reason"])}
        return {**rec, "targets": targets}

    async def import_zip(self, path):
        return await self.client.request("POST", "/adapters/import", body={"path": str(host_file(path))})

    async def _selection(self):
        status = await self.client.request("GET", "/inference/status", exact=True)
        if status.get("adapter_guards") is not True:
            raise Failure(1, "unsupported", "Update Magnite for guarded adapter operations.")
        return selection(status)

    async def remove(self, adapter_id):
        if (await self._selection())["active_adapter_id"] == adapter_id:
            raise Failure(6, "active_adapter", "Clear the active adapter before removal.")
        await self.client.request("DELETE", "/adapters/" + segment(adapter_id) + "?require_inactive=true")
        return {"id": adapter_id, "status": "removed"}

    async def _target(self, adapter_id, model):
        rec = await self.info(adapter_id)
        if rec.get("missing") or rec.get("status") != "ready":
            raise Failure(3, "unavailable", "Adapter weights unavailable.")
        targets = rec["targets"]
        adapter_revision = targets.get("adapter_revision")
        choices = [m["id"] for m in targets["models"]]
        if model is not None:
            base = await Models(self.client).resolve(model)
            if base["id"] not in choices:
                raise Failure(
                    2, "incompatible", self.client.display(targets.get("reason") or "Incompatible GGUF base.")
                )
            return base["id"], base["path"], base.get("revision"), "llamacpp", adapter_revision
        if rec.get("meta", {}).get("format") == "gguf":
            raise Failure(
                2,
                "target_required",
                self.client.display("Choose --model from: " + (", ".join(choices) or "no compatible models")),
            )
        if targets.get("original") == "no_pytorch":
            raise Failure(1, "runtime_required", "Original base requires PyTorch. Run magnite doctor.")
        if targets.get("original") != "ready":
            raise Failure(
                3, "not_found", "Original weights unavailable. Check adapters info for GGUF choices."
            )
        return (
            "original",
            targets.get("original_path"),
            targets.get("original_revision"),
            "torch",
            adapter_revision,
        )

    async def activate(self, adapter_id, model=None, *, switch=False, confirm=None):
        if not adapter_id.strip() or adapter_id != adapter_id.strip():
            raise Failure(2, "usage", "Expected an adapter ID.")
        before = await self._selection()
        target = await self._target(adapter_id, model)
        chosen, path, revision, engine, adapter_revision = target
        if not path or not revision or not adapter_revision:
            raise Failure(1, "unsupported", "Missing target identity.")
        expected = {
            "active_adapter_id": adapter_id,
            "active_adapter_revision": adapter_revision,
            "loaded_model": path,
            "loaded_revision": revision,
            "engine": engine,
        }
        if before != expected:
            if before["loaded_model"] or before["active_adapter_id"]:
                require_consent(
                    switch,
                    confirm,
                    self.client.display(
                        f"Replace {before['loaded_model']} (adapter {before['active_adapter_id']}) with {adapter_id} on {path}?"
                    ),
                    "switch_required",
                    "--switch",
                )
            if target != await self._target(adapter_id, model) or before != await self._selection():
                raise Failure(6, "model_changed", "Adapter target or shared selection changed.")
            await self.client.request(
                "POST",
                "/inference/adapter",
                body={
                    "adapter_id": adapter_id,
                    "model": chosen,
                    "expected_selection": before,
                    "expected_revision": revision,
                    "expected_adapter_revision": adapter_revision,
                },
            )
        return await self._verify(expected)

    async def _verify(self, expected):
        actual = await self._selection()
        if expected != actual:
            raise Failure(6, "model_changed", "Unexpected shared selection. Check magnite status.")
        return self.client.display(actual)

    async def clear(self):
        before = await self._selection()
        if not before["active_adapter_id"]:
            return self.client.display(before)
        await self.client.request(
            "POST", "/inference/adapter", body={"adapter_id": "", "expected_selection": before}
        )
        return await self._verify(dict.fromkeys(before))

    async def export(self, adapter_id, out: Path):
        out = out.expanduser()
        if os.path.lexists(out) or not out.parent.is_dir():
            raise Failure(2, "destination", "Choose an unused output path in an existing directory.")
        receipt = await self.client.request("POST", "/adapters/export/" + segment(adapter_id), exact=True)
        if not isinstance(receipt, dict) or receipt.get("id") != adapter_id:
            raise Failure(1, "invalid_response", "Unexpected adapter export receipt.")
        await self.client.download(receipt.get("download_path"), out, receipt.get("size_bytes"))
        return out

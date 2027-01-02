"""Library operations shared by terminal commands and workspace views."""

from pathlib import Path

from .client import Client, segment
from .files import host_file
from .output import Failure, safe_text


def local_reference(ref):
    if "@" in ref or ref.startswith("server:"):
        raise Failure(2, "server_unsupported", "Server models are not available in this build.")
    if not ref.strip() or ref != ref.strip():
        raise Failure(2, "usage", "Expected a model reference.")


def selection(status):
    location = status.get("location", {"kind": "local"})
    if not isinstance(location, dict) or location.get("kind") != "local":
        raise Failure(6, "remote_selection", "Cannot change a non-local selection.")
    if status.get("resource_guards") is not True:
        raise Failure(1, "unsupported", "Update the backend to support guarded model changes.")
    return {
        "loaded_model": status.get("loaded_model"),
        "loaded_revision": status.get("loaded_revision"),
        "engine": (status.get("engine") or {}).get("name"),
        "active_adapter_id": status.get("active_adapter_id"),
        "active_adapter_revision": status.get("active_adapter_revision"),
    }


def identity(record):
    return record["ref"] if record["source"] == "ollama" else record["path"]


def require_consent(allowed, confirm, message, code, flag):
    if not allowed and not (confirm and confirm(message)):
        raise Failure(6, code, f"{message} Confirm with {flag}.")


def _pull_job(job: dict) -> dict:
    """PullJob can carry worker diagnostics even on HTTP 200 or 202."""
    result = job.copy()
    for field in ("message", "error", "error_detail", "error_kind", "error_url"):
        if isinstance(job.get(field), str):
            result[field] = safe_text(job[field])
    return result


class Models:
    def __init__(self, client: Client):
        self.client = client

    async def list(self):
        return await self.client.request("GET", "/models", exact=True)

    async def resolve(self, ref: str):
        local_reference(ref)
        records = await self.list()
        matches = [m for m in records if m["id"] == ref] or [
            m for m in records if ref in (m["name"], m["ref"])
        ]
        if len(matches) > 1:
            raise Failure(6, "ambiguous", "Multiple models match. Use an exact Library ID.")
        if not matches:
            raise Failure(3, "not_found", "Model not found in the Library. Import or pull it explicitly.")
        record = matches[0]
        if (
            record.get("status") != "ready"
            or record.get("missing")
            or record.get("adapter_only")
            or record["source"] not in ("local", "huggingface", "ollama")
            or not record["id"].startswith(record["source"] + ":")
            or not identity(record)
        ):
            raise Failure(3, "unavailable", "This Library entry is not an available base model.")
        return record

    async def import_gguf(self, path: Path):
        return await self.client.request("POST", "/models/import", body={"path": str(host_file(path))})

    async def pull(self, ref: str, file: str | None = None, *, replace=False, confirm=None):
        local_reference(ref)
        body = {"ref": ref, "source": "huggingface"}
        if file is not None:
            if (
                not file.lower().endswith(".gguf")
                or len(file) > 300
                or ":" in file
                or "\\" in file
                or any(part in ("", ".", "..") for part in file.split("/"))
            ):
                raise Failure(2, "usage", "Choose a repository-relative GGUF file.")
            if self.client.status.get("resource_guards") is not True:
                raise Failure(1, "unsupported", "Update the backend for protected variant downloads.")
            for record in await self.list():
                if (
                    record["source"] == "huggingface"
                    and record["ref"].casefold() == ref.casefold()
                    and record.get("meta", {}).get("gguf_file") != file
                ):
                    require_consent(
                        replace,
                        confirm,
                        self.client.display(f"Replace cached variants of {record['id']} with {file}?"),
                        "replace_required",
                        "--replace",
                    )
                    replace = True
            body.update(file=file, replace=replace)
        return _pull_job(await self.client.request("POST", "/models/pull", body=body))

    async def progress(self, job_id):
        return _pull_job(await self.client.request("GET", f"/models/pull/{segment(job_id)}"))

    async def cancel(self, job_id):
        return _pull_job(await self.client.request("POST", f"/models/pull/{segment(job_id)}/cancel"))

    async def remove(self, model_id):
        local_reference(model_id)
        if not model_id.startswith(("local:", "huggingface:", "ollama:")):
            raise Failure(2, "usage", "Use a registered Library ID.")
        await self.client.request("DELETE", f"/models/{segment(model_id)}")
        return {"id": model_id, "status": "removed"}

    async def _status(self):
        return await self.client.request("GET", "/inference/status", exact=True)

    async def load(self, ref: str, engine: str | None = None, *, switch=False, confirm=None):
        record = await self.resolve(ref)
        if engine and (engine == "ollama") != (record["source"] == "ollama"):
            raise Failure(2, "usage", "Only Ollama models can use the Ollama engine and vice versa.")
        before = selection(await self._status())
        target = identity(record)
        revision = record.get("revision")
        if (
            before["loaded_model"] == target
            and (
                before["loaded_revision"] == revision
                or (not before["loaded_revision"] and not record.get("meta", {}).get("gguf_file"))
            )
            and not before["active_adapter_id"]
            and (not engine or before["engine"] == engine)
        ):
            return await self._verified(target, engine, before["loaded_revision"])
        if before["loaded_model"] or before["active_adapter_id"]:
            require_consent(
                switch,
                confirm,
                self.client.display(
                    f"Replace {before['loaded_model']} ({before['engine']}, adapter "
                    f"{before['active_adapter_id'] or 'none'}) with {record['id']} "
                    f"({engine or 'auto'}, no adapter)?"
                ),
                "switch_required",
                "--switch",
            )
        fresh = await self.resolve(ref)
        if (
            fresh["id"] != record["id"]
            or identity(fresh) != target
            or fresh.get("revision") != revision
            or fresh.get("meta", {}).get("gguf_file") != record.get("meta", {}).get("gguf_file")
            or selection(await self._status()) != before
        ):
            raise Failure(6, "model_changed", "The Library or active selection changed. Check status.")
        body = {"model": record["id"], "expected_selection": before, "expected_revision": revision}
        if engine:
            body["engine"] = engine
        await self.client.request("POST", "/inference/load", body=body)
        return await self._verified(target, engine, revision)

    async def unload(self):
        before = selection(await self._status())
        await self.client.request("POST", "/inference/unload", body={"expected_selection": before})
        return await self._verified(None, None)

    async def _verified(self, target, engine, revision=None):
        status = await self._status()
        actual = selection(status)
        if (
            actual["loaded_model"] != target
            or actual["loaded_revision"] != revision
            or actual["active_adapter_id"]
            or (engine and actual["engine"] != engine)
        ):
            raise Failure(6, "model_changed", "The shared model changed. Check status.")
        return status

from __future__ import annotations

import os
import re
from pathlib import PurePosixPath
from typing import Annotated, Optional

import httpx
from pydantic import StringConstraints

from fastapi import APIRouter, HTTPException, Query, Response

from backend.models.adapterfiles import is_adapter_name
from backend.models.registry import ModelRegistry
from backend.models.schemas import HubSearchResult, ImportModelRequest, ModelRecord, PullJob, PullRequest
from backend.paths import app_home

router = APIRouter(prefix="/models", tags=["models"])

# Assigned at app startup (see server.py). Kept module-level so it is shared
# between the registry and any future routers that need it.
_registry: ModelRegistry | None = None


def _get_registry() -> ModelRegistry:
    if _registry is None:
        raise HTTPException(status_code=503, detail="Registry not initialized")
    return _registry


def _registry_setup() -> None:
    """Called once from server startup."""
    global _registry

    db_path = os.path.join(app_home(), "models.db")

    from backend.models.store import ModelStore

    store = ModelStore(db_path)
    _registry = ModelRegistry(store)


@router.get("", response_model=list[ModelRecord])
def list_models(
    source: str | None = Query(default=None, description="Filter by source"),
    q: str = Query(default="", description="Name/ref substring filter"),
):
    return _get_registry().list_synced(source=source, q=q)


@router.post("/import", response_model=ModelRecord, status_code=201)
def import_local_model(body: ImportModelRequest):
    try:
        return _get_registry().import_gguf(body.path)
    except (ValueError, OSError, RuntimeError) as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc


@router.get("/search", response_model=list[HubSearchResult])
def search_hub(
    q: str = Query(..., description="Search query"),
    limit: int = Query(default=20, ge=1, le=100, description="Page size"),
    offset: int = Query(default=0, ge=0, le=1000, description="Results to skip, for paging"),
):
    if not q.strip():
        return []
    try:
        return _get_registry().search_hub(q.strip(), limit=limit, offset=offset)
    except (httpx.HTTPError, OSError) as exc:  # includes huggingface_hub's HfHubHTTPError
        raise HTTPException(status_code=502, detail=f"Could not reach the Hugging Face Hub: {exc}") from exc


@router.get("/discover", response_model=list[HubSearchResult])
def discover_hub(
    q: str = Query(default="", max_length=200),
    limit: int = Query(default=30, ge=1, le=100),
    offset: int = Query(default=0, ge=0, le=1000),
    task: str = Query(default="", max_length=64, pattern=r"^[a-z0-9-]*$",
                      description="A Hub pipeline tag such as text-generation; empty for all tasks"),
):
    try:
        return _get_registry().search_hub(q.strip(), limit=limit, offset=offset, discover=True, task=task)
    except (httpx.HTTPError, OSError) as exc:
        raise HTTPException(status_code=502, detail=f"Could not reach the Hugging Face Hub: {exc}") from exc


def hub_failure(exc: Exception, action: str) -> HTTPException:
    """What to tell the user when the Hub refused or could not be reached."""
    from huggingface_hub.errors import GatedRepoError, RepositoryNotFoundError
    if isinstance(exc, RepositoryNotFoundError) and not isinstance(exc, GatedRepoError):
        return HTTPException(status_code=404, detail="This repository wasn't found on Hugging Face. It may have been "
                                                     "renamed or removed, or be private.")
    return HTTPException(status_code=502, detail=f"{action}: {exc}")


@router.get("/hub-detail")
def hub_detail(repo: str = Query(min_length=1, max_length=200)):
    from huggingface_hub.utils import HFValidationError, validate_repo_id
    try:
        validate_repo_id(repo)
    except HFValidationError as exc:
        raise HTTPException(status_code=400, detail="Invalid Hub repository ID") from exc
    registry = _get_registry()
    try:
        details = registry.hub_details(repo)
        if details["adapter_for"]:
            from backend.adapters.hub import gguf_files, hub_adapter_id
            from backend.routes.adapters import _get_store
            store = _get_store()
            record = store.get(hub_adapter_id(repo))
            details["adapter_files"] = gguf_files(
                store, repo, {file["path"]: file["size_bytes"] for file in details["files"]})
            details["downloaded"] = record is not None
            details["adapter_id"] = record.id if record else ""
        return details
    except (httpx.HTTPError, OSError) as exc:
        raise hub_failure(exc, "Could not read model metadata") from exc


@router.get("/sizes", response_model=dict[str, Optional[int]])
def hub_sizes(
    repo: list[Annotated[str, StringConstraints(min_length=1, max_length=200)]] = Query(
        ..., min_length=1, max_length=100,
        description="Hub repo ids; repeat the parameter. Returns exact download bytes, or null if unknown."),
):
    """Download sizes for search results. Never fails because the Hub does: a size
    that cannot be found is null."""
    return _get_registry().repo_sizes(repo)


@router.get("/partials")
def list_partial_downloads():
    """Unfinished Hub downloads in the model cache (interrupted or failed pulls)."""
    try:
        return _get_registry().list_partial_downloads()
    except OSError as exc:
        raise HTTPException(status_code=502, detail=f"Cannot scan the model cache: {exc}") from exc


@router.delete("/partials")
def delete_partial_download(repo: Annotated[str, Query(min_length=3, max_length=200)]):
    try:
        return _get_registry().delete_partial_download(repo)
    except FileNotFoundError as exc:
        raise HTTPException(status_code=404, detail=f"No partial download for '{repo}'") from exc
    except RuntimeError as exc:
        raise HTTPException(status_code=409, detail=str(exc)) from exc
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc
    except OSError as exc:
        raise HTTPException(status_code=502, detail=f"Could not remove partial files: {exc}") from exc


@router.get("/{model_id}", response_model=ModelRecord)
def get_model(model_id: str):
    rec = _get_registry().list_synced()
    for m in rec:
        if m.id == model_id:
            return m
    raise HTTPException(status_code=404, detail=f"Model '{model_id}' not found")


_SHARD = re.compile(r"-\d{5}-of-\d{5}")


def _variant_file_error(file: str) -> str:
    """Why `file` cannot be downloaded as a single GGUF variant ("" when it can)."""
    parts = PurePosixPath(file).parts
    if not file or "\\" in file or ":" in file or file.startswith("/") or ".." in parts:
        return "The variant must be a file path inside the repository."
    if not file.lower().endswith(".gguf"):
        return "Only a single .gguf file can be downloaded on its own."
    name = parts[-1].lower()
    if "mmproj" in name or _SHARD.search(name):
        return "That file is not a complete model variant."
    if is_adapter_name(file):
        return "That file is an adapter for a model, not a model."
    return ""


@router.post("/pull", response_model=PullJob, status_code=202)
def pull_model(body: PullRequest):
    reg = _get_registry()
    if body.source not in ("huggingface", "ollama"):
        raise HTTPException(status_code=400, detail=f"Unknown source '{body.source}'")
    if body.file is not None:
        if body.source != "huggingface":
            raise HTTPException(status_code=400, detail="Only Hugging Face downloads can choose a file.")
        if error := _variant_file_error(body.file):
            raise HTTPException(status_code=400, detail=error)
    try:
        if body.source == "ollama":
            job_id = reg.pull_ollama(body.ref)
        elif body.file is not None and body.replace is not None:
            job_id = reg.pull_hf(body.ref, file=body.file, replace=body.replace)
        elif body.file is not None:
            job_id = reg.pull_hf(body.ref, file=body.file)
        else:
            job_id = reg.pull_hf(body.ref)
    except RuntimeError as exc:
        raise HTTPException(status_code=409, detail=str(exc)) from exc
    job = reg.job_status(job_id)
    if job is None:
        raise HTTPException(status_code=500, detail="Job lost")
    return job


@router.get("/pull/{job_id}", response_model=PullJob)
def pull_status(job_id: str):
    job = _get_registry().job_status(job_id)
    if job is None:
        raise HTTPException(status_code=404, detail=f"No pull job '{job_id}'")
    return job


@router.post("/pull/{job_id}/cancel", response_model=PullJob, status_code=202)
def cancel_pull(job_id: str, response: Response):
    """Stop a download and remove its partial files. 202 while it is being cancelled;
    200 with the unchanged job if it had already finished."""
    reg = _get_registry()
    before = reg.job_status(job_id)
    if before is None:
        raise HTTPException(status_code=404, detail=f"No pull job '{job_id}'")
    job = reg.cancel_pull(job_id)
    if before.status not in ("queued", "running"):
        response.status_code = 200
    return job


@router.delete("/{model_id}", status_code=204)
def delete_model(model_id: str):
    from backend.inference.supervisor import get_supervisor
    from backend.routes.training import _manager
    try:
        registry = _get_registry()
        record = registry.get_model(model_id)
        if record is None:
            raise HTTPException(status_code=404, detail=f"Model '{model_id}' not found")
        references = {model_id, record.path, record.ref}
        sup = get_supervisor()
        with sup.operation():
            if sup._engine is not None and sup.model_ref in references:
                raise HTTPException(status_code=409, detail="Unload this model before deleting it")
            if _manager and any(j.status in ("queued", "running") and j.base_model in references
                                for j in _manager.list()):
                raise HTTPException(status_code=409, detail="Cancel training jobs using this model before deleting it")
            registry.delete_model(model_id)
        if record.meta.get("linked"):
            from backend.routes.storage import forget_linked
            forget_linked(record.path)   # removed from the library: later scans leave the file alone
    except RuntimeError as exc:
        raise HTTPException(status_code=409, detail=str(exc)) from exc
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc
    except (httpx.HTTPError, OSError) as exc:
        raise HTTPException(status_code=502, detail=f"Deletion failed; model remains registered: {exc}") from exc

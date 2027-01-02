from __future__ import annotations

import os
import uuid
import shutil
import zipfile
import json
import re
import stat
import tempfile
import threading
import time
from pathlib import Path, PurePosixPath

import httpx
from fastapi import APIRouter, HTTPException, Query
from fastapi.responses import FileResponse
from pydantic import BaseModel, Field, ValidationError

from backend.adapters.hub import (MAX_OFFSET, base_is_downloaded, gguf_files, install_adapter,
                                  install_gguf_adapter, list_hub_adapters, repo_files)
from backend.adapters.gguf_models import is_convertible, models_for
from backend.adapters.schemas import AdapterRecord, adapter_revision, gguf_path, is_gguf
from backend.adapters.validation import validate_weights
from backend.adapters.store import AdapterStore
from backend.inference.supervisor import get_supervisor
from backend.models.schemas import PullJob
from backend.paths import app_home

router = APIRouter(prefix="/adapters", tags=["adapters"])

# Assigned at app startup (see server.py).
_store: AdapterStore | None = None
_import_lock = threading.Lock()


class AdapterImportRequest(BaseModel):
    path: str = ""


class AdapterExportResult(BaseModel):
    id: str
    download_path: str
    size_bytes: int


def _get_store() -> AdapterStore:
    if _store is None:
        raise HTTPException(status_code=503, detail="Adapter store not initialized")
    return _store


def _adapter_setup() -> AdapterStore:
    global _store
    _store = AdapterStore(os.path.join(app_home(), "adapters.db"))
    shutil.rmtree(_hub_cache(), ignore_errors=True)   # partial adapter downloads of an earlier run
    return _store


def _hub_dir() -> Path:
    return Path(app_home()) / "adapters" / "hub"


def _hub_cache() -> Path:
    return Path(app_home()) / "adapters" / ".hub-cache"


def _exports_dir() -> str:
    exports = os.path.join(app_home(), "adapters", "exports")
    os.makedirs(exports, exist_ok=True)
    return exports


def _imports_dir() -> str:
    imports = os.path.join(app_home(), "adapters", "imports")
    os.makedirs(imports, exist_ok=True)
    return imports


def _prune_exports(exports: str, max_age_s: float = 86400.0, now: float | None = None) -> int:
    """Delete export zips older than ``max_age_s`` and abandoned ``.export-*`` temp files (> 1 h).

    Exports stay unique and immutable within the window (an earlier download link keeps working
    for a day), so this ages them out instead of reusing one file per adapter. Files that vanish or
    cannot be removed (open on Windows) are skipped. Returns how many were deleted.
    """
    now = time.time() if now is None else now
    removed = 0
    try:
        entries = list(os.scandir(exports))
    except OSError:
        return 0
    for entry in entries:
        if entry.name.endswith(".zip"):
            limit = max_age_s
        elif entry.name.startswith(".export-"):
            limit = 3600.0
        else:
            continue
        try:
            if entry.is_file(follow_symlinks=False) and now - entry.stat().st_mtime > limit:
                os.unlink(entry.path)
                removed += 1
        except OSError:
            continue
    return removed


def _with_status(rec: AdapterRecord) -> AdapterRecord:
    """Linked and Hub adapters: whether their files are still there and their base model is in the library."""
    if not (rec.meta.get("linked") or rec.meta.get("hub")):
        return rec
    if is_gguf(rec):   # it runs on any GGUF model it fits: GET /adapters/{id}/models says which
        return rec.model_copy(update={"missing": not gguf_path(rec).is_file()})
    missing = not os.path.isdir(rec.path) or not any(
        os.path.isfile(os.path.join(rec.path, n)) for n in ("adapter_model.safetensors", "adapter_model.bin"))
    from backend.routes.models import _registry
    base = rec.base_model.lower()
    if rec.meta.get("hub"):
        available = _registry is not None and base_is_downloaded(_registry, base)
    else:
        available = _registry is not None and any(
            base in (m.id.lower(), m.ref.lower()) for m in _registry.list_models())
    extra = {} if available or missing else {"convertible": is_convertible(rec)}   # else it can only run as a GGUF copy
    return rec.model_copy(update={"missing": missing, "meta": {**rec.meta, "base_available": available, **extra}})


@router.get("", response_model=list[AdapterRecord])
def list_adapters(q: str = "", base_model: str = ""):
    recs = [_with_status(r) for r in _get_store().list()]
    if q:
        recs = [r for r in recs if q.lower() in r.name.lower()]
    if base_model:
        recs = [r for r in recs if r.base_model == base_model]
    return recs


def _valid_repo(repo: str) -> str:
    from huggingface_hub.utils import HFValidationError, validate_repo_id
    try:
        validate_repo_id(repo)
    except HFValidationError as exc:
        raise HTTPException(status_code=400, detail="Invalid Hub repository ID") from exc
    return repo


@router.get("/hub")
def hub_adapters(
    repo: str = Query(min_length=1, max_length=200, description="The model whose adapters to list"),
    limit: int = Query(default=12, ge=1, le=50),
    offset: int = Query(default=0, ge=0, le=MAX_OFFSET, description="next_offset of the previous page"),
):
    """Adapters published on the Hub for a model, and the adapter files inside its own repository."""
    from backend.routes.models import _get_registry, hub_failure
    _valid_repo(repo)
    try:
        return list_hub_adapters(_get_registry(), _get_store(), repo, limit, offset)
    except (httpx.HTTPError, OSError) as exc:
        raise hub_failure(exc, "Could not reach the Hugging Face Hub") from exc


class AdapterPullRequest(BaseModel):
    repo: str = Field(min_length=1, max_length=200, description="The adapter's Hub repository")
    base_model: str = Field(min_length=1, max_length=200, description="The model it was opened from")
    file: str | None = Field(default=None, max_length=500, description="One GGUF adapter file; left out: PEFT files")


def _gguf_adapter_file(registry, store, repo: str, file: str) -> str:
    """The file, if the repository really lists it as a GGUF adapter: the name becomes part of a path."""
    from backend.routes.models import hub_failure
    try:
        files = repo_files(registry.hub_api.model_info(repo, files_metadata=False, timeout=12))
    except (httpx.HTTPError, OSError) as exc:
        raise hub_failure(exc, "Could not reach the Hugging Face Hub") from exc
    if file not in {found["path"] for found in gguf_files(store, repo, files)}:
        raise HTTPException(status_code=400, detail="That file is not a GGUF adapter in this repository.")
    return file


@router.post("/pull", response_model=PullJob, status_code=202)
def pull_adapter(body: AdapterPullRequest):
    """Download a PEFT adapter, or one GGUF adapter file. Follow or cancel the job through /models/pull/{job_id}."""
    from backend.routes.models import _get_registry
    repo, base = _valid_repo(body.repo), _valid_repo(body.base_model)
    registry, store, folder = _get_registry(), _get_store(), _hub_dir()
    try:
        if body.file is None:
            job_id = registry.pull_adapter(
                repo, str(_hub_cache()), lambda snapshot: install_adapter(store, folder, snapshot, repo, base).name)
        else:
            file = _gguf_adapter_file(registry, store, repo, body.file)
            job_id = registry.pull_adapter(
                repo, str(_hub_cache()),
                lambda snapshot: install_gguf_adapter(store, folder, snapshot, repo, file, base).name, file)
    except RuntimeError as exc:
        raise HTTPException(status_code=409, detail=str(exc)) from exc
    return registry.job_status(job_id)


@router.post("/export/{adapter_id}", response_model=AdapterExportResult)
def export_adapter(adapter_id: str):
    """Package an adapter record + weights into a zip under adapters/exports."""
    rec = _get_store().get(adapter_id)
    if rec is None:
        raise HTTPException(status_code=404, detail=f"No adapter '{adapter_id}'")
    if is_gguf(rec):
        raise HTTPException(status_code=400,
                            detail="GGUF adapters cannot be exported. Copy the file from its folder instead.")
    # Each result is immutable, including repeated exports of the same adapter.
    filename = f"{uuid.uuid4().hex}.zip"
    exports = _exports_dir()
    _prune_exports(exports)
    zip_path = os.path.join(exports, filename)
    temporary = None
    try:
        validate_weights(rec.path)
        fd, temporary = tempfile.mkstemp(prefix=".export-", dir=exports)
        os.close(fd)
        with zipfile.ZipFile(temporary, "w", zipfile.ZIP_DEFLATED) as zf:
            zf.writestr("record.json", rec.model_dump_json(indent=2))
            for root, _dirs, files in os.walk(rec.path):
                for name in files:
                    full = os.path.join(root, name)
                    rel = os.path.relpath(full, rec.path)
                    zf.write(full, os.path.join("weights", rel))
            if not {"weights/adapter_config.json", "weights/adapter_model.safetensors"}.issubset(zf.namelist()):
                raise ValueError("Adapter files disappeared during export")
        os.replace(temporary, zip_path)
    except (ValueError, OSError) as exc:
        raise HTTPException(status_code=400, detail=f"Cannot export adapter: {exc}") from exc
    finally:
        if temporary and os.path.exists(temporary):
            os.unlink(temporary)
    return AdapterExportResult(
        id=rec.id,
        download_path=f"/adapters/export/{filename}",
        size_bytes=os.path.getsize(zip_path),
    )


@router.get("/export/{filename}")
def export_download(filename: str):
    """Stream a previously exported adapter zip."""
    safe = os.path.basename(filename)
    path = os.path.join(_exports_dir(), safe)
    if not os.path.isfile(path):
        raise HTTPException(status_code=404, detail="No such export")
    return FileResponse(path, media_type="application/zip", filename=safe)


@router.post("/import", response_model=AdapterRecord, status_code=201)
def import_adapter(body: AdapterImportRequest):
    # Serialize duplicate checks and registration to avoid overwriting an import.
    with _import_lock:
        return _import_adapter(body)


def _import_adapter(body: AdapterImportRequest):
    """Ingest a Magnite Space adapter export zip and register the adapter."""
    src = (body.path or "").strip()
    if not src or not os.path.isfile(src):
        raise HTTPException(
            status_code=400, detail="'path' must point to an existing export zip"
        )
    dest = None
    try:
        with zipfile.ZipFile(src) as zf:
            if "record.json" not in zf.namelist():
                raise HTTPException(
                    status_code=400,
                    detail="Not a Magnite Space adapter export (missing record.json)",
                )
            if zf.getinfo("record.json").file_size > 1024 * 1024:
                raise ValueError("Adapter metadata exceeds 1 MiB")
            rec = AdapterRecord.model_validate_json(zf.read("record.json"))
            # Only this machine's trainer may pin a base-model snapshot; an archive must not.
            # Nor may it claim to be a GGUF adapter, which names a file to open: archives hold PEFT weights.
            for key in ("resolved_base_model", "format", "file", "model"):
                rec.meta.pop(key, None)
            if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_:\-]{0,127}", rec.id):
                raise ValueError("Invalid adapter id")
            if _get_store().get(rec.id) is not None:
                raise HTTPException(status_code=409, detail=f"Adapter '{rec.id}' already exists")
            members = []
            total = 0
            seen = set()
            for entry in zf.infolist():
                # ZipInfo normalizes backslashes on Windows. Validate the raw
                # archive name before that platform-dependent normalization.
                name = entry.orig_filename
                path = PurePosixPath(name)
                if (path.is_absolute() or ".." in path.parts or "\\" in name or "\0" in name
                        or ":" in name or stat.S_ISLNK(entry.external_attr >> 16)):
                    raise ValueError("Unsafe archive member")
                if name in seen:
                    raise ValueError("Duplicate archive member")
                seen.add(name)
                total += entry.file_size
                if total > 8 * 1024**3 or len(seen) > 10000:
                    raise ValueError("Adapter archive exceeds import limits")
                if name.startswith("weights/") and not entry.is_dir():
                    members.append(entry)
            names = {e.filename for e in members}
            if "weights/adapter_config.json" not in names or not names.intersection(
                {"weights/adapter_model.safetensors", "weights/adapter_model.bin"}
            ):
                raise ValueError("Archive must contain PEFT configuration and adapter weights")
            if zf.getinfo("weights/adapter_config.json").file_size > 1024 * 1024:
                raise ValueError("Adapter configuration exceeds 1 MiB")
            config = json.loads(zf.read("weights/adapter_config.json"))
            if not isinstance(config, dict) or not config.get("peft_type"):
                raise ValueError("Invalid adapter configuration")
            if any(e.file_size == 0 for e in members if e.filename in
                   ("weights/adapter_model.safetensors", "weights/adapter_model.bin")):
                raise ValueError("Adapter weights are empty")
            dest = Path(tempfile.mkdtemp(prefix="adapter-", dir=_imports_dir()))
            for entry in members:
                target = (dest / entry.filename[len("weights/"):]).resolve()
                if not target.is_relative_to(dest.resolve()):
                    raise ValueError("Unsafe archive destination")
                target.parent.mkdir(parents=True, exist_ok=True)
                with zf.open(entry) as fsrc, target.open("xb") as fdest:
                    shutil.copyfileobj(fsrc, fdest)
            validate_weights(dest)
            rec.path = str(dest)
            rec.status = "ready"
            _get_store().upsert(rec)
            return rec
    except (zipfile.BadZipFile, ValidationError, ValueError, KeyError, OSError, RuntimeError) as exc:
        if dest is not None:
            shutil.rmtree(dest, ignore_errors=True)
        raise HTTPException(status_code=400, detail=f"Invalid adapter archive: {exc}") from exc


@router.get("/{adapter_id}", response_model=AdapterRecord)
def get_adapter(adapter_id: str):
    rec = _get_store().get(adapter_id)
    if rec is None:
        raise HTTPException(status_code=404, detail=f"No adapter '{adapter_id}'")
    return _with_status(rec)


@router.get("/{adapter_id}/models")
def adapter_models(adapter_id: str):
    """The GGUF models in the Library an adapter can be used with, the ones it was made for first. For a standard
    adapter, `original` says whether the model it was trained on can run: ready, no_pytorch or no_weights."""
    rec = _get_store().get(adapter_id)
    if rec is None:
        raise HTTPException(status_code=404, detail=f"No adapter '{adapter_id}'")
    from backend.routes.models import _get_registry
    if is_gguf(rec):
        return {**models_for(_get_registry().list_models(), rec), "adapter_revision": adapter_revision(rec)}
    sup = get_supervisor()
    state, path, revision = sup.original_identity(rec)
    return {**models_for(_get_registry().list_models(), rec, state, sup.llamacpp_ok),
            "adapter_revision": adapter_revision(rec), "original_path": path, "original_revision": revision}


def _remove_local(rec: AdapterRecord) -> None:
    if rec.path and os.path.isdir(rec.path):
        path = Path(rec.path).resolve()
        root = (Path(app_home()) / "adapters").resolve()
        if path == root or not path.is_relative_to(root):
            raise HTTPException(status_code=400, detail="Adapter path is outside the managed store")
        if path in (root / "imports", root / "exports", root / "hub", root / "converted"):
            raise HTTPException(status_code=400, detail="Refusing to remove a shared adapter directory")
        shutil.rmtree(path)


@router.delete("/{adapter_id}", status_code=204)
def delete_adapter(adapter_id: str, require_inactive: bool = False):
    store = _get_store()
    rec = store.get(adapter_id)
    if rec is None:
        raise HTTPException(status_code=404, detail=f"No adapter '{adapter_id}'")
    sup = get_supervisor()
    try:
        with sup.operation():
            if sup.active_adapter is not None and sup.active_adapter.id == adapter_id:
                if require_inactive:
                    raise HTTPException(status_code=409, detail="Clear the active adapter before removal.")
                sup._unload()
            if not rec.meta.get("linked"):   # a linked adapter's folder is the user's: only the link goes
                _remove_local(rec)
            store.delete(adapter_id)
        if rec.meta.get("linked"):
            from backend.routes.storage import forget_linked
            forget_linked(rec.path)
    except RuntimeError as exc:
        raise HTTPException(status_code=409, detail=str(exc)) from exc

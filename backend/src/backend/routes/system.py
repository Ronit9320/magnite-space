"""Local settings information and the Hugging Face sign-in. Never import an ML runtime to inspect it."""
from __future__ import annotations

import importlib.metadata
import os
from pathlib import Path
import platform
import re
import stat
import sys
import time

from fastapi import APIRouter, HTTPException
from pydantic import BaseModel, Field

from backend import hub_account
from backend._features import BLUEPRINTS_AND_TOOLS
from backend._version import RELEASE_VERSION
from backend.paths import app_home

router = APIRouter(prefix="/system", tags=["system"])


def package_version(name: str) -> str | None:
    try:
        return importlib.metadata.version(name)
    except importlib.metadata.PackageNotFoundError:
        return None


@router.get("/info")
def system_info():
    from backend.training.telemetry import device_telemetry
    return {"version": RELEASE_VERSION, "system": platform.system(),
            "architecture": platform.machine(), "python": platform.python_version(),
            "engines": {name: package_version(distribution) for name, distribution in
                        (("llama.cpp", "llama-cpp-python"), ("vLLM", "vllm"),
                         ("torch", "torch"), ("PEFT", "peft"))},
            "device": device_telemetry()}


@router.get("/gpu")
def gpu_info():
    """The graphics card, and what GGUF models use when the switch is on.

    Only ``use_gpu`` follows the switch: the app combines the rest with its own, so no answer is ever out of date."""
    from backend.gpu import devices, llama_libs
    from backend.inference.supervisor import get_supervisor

    use_gpu, selected = get_supervisor().use_gpu, llama_libs.selected()
    card, llama = None, "cpu"
    if sys.platform == "darwin":
        if platform.machine().lower() in ("arm64", "aarch64"):
            from backend.training.telemetry import chip_name
            card, llama = {"name": chip_name(), "vendor": "apple", "total_bytes": None}, "metal"
    elif devices.llama_devices() is not None:   # a package: llama.cpp was asked at start
        found = devices.llama_gpu()
        if found is not None:
            card = {"name": found.name, "vendor": found.vendor, "total_bytes": found.total_bytes}
            llama = "vulkan" if selected == "vulkan" else "cpu"
    elif cards := devices.nvidia_cards():
        card = {"name": cards[0].name, "vendor": "nvidia", "total_bytes": cards[0].total_bytes}
        try:
            import llama_cpp
            llama = "cuda" if llama_cpp.llama_supports_gpu_offload() else "cpu"
        except ImportError:
            pass
    return {"card": card, "llama": llama, "use_gpu": use_gpu, "restart_needed": selected == "off", "training": None}


@router.get("/capabilities")
def capabilities():
    from huggingface_hub.constants import HF_HUB_CACHE
    from backend.capabilities import report

    home, cache = Path(app_home()), Path(HF_HUB_CACHE)
    data_disk, cache_disk = _disk_usage(home), _disk_usage(cache)
    volume = _volume_id(home)
    return report({"appHomeFreeBytes": data_disk["free"], "appHomeTotalBytes": data_disk["total"],
                   "cacheFreeBytes": cache_disk["free"], "cacheTotalBytes": cache_disk["total"],
                   "cacheOnDataVolume": volume is not None and volume == _volume_id(cache)})


@router.get("/packages")
def runtime_packages():
    from backend import runtime_packages as catalogue
    return {"packages": catalogue.status()}


@router.post("/packages/{package_id}/install", status_code=202)
def install_package(package_id: str):
    from backend import runtime_packages as catalogue
    try:
        catalogue.get_manager().start(package_id)
    except catalogue.InstallRefused as exc:
        raise HTTPException(status_code=exc.status_code, detail=exc.detail) from exc
    return catalogue.get_manager().status()


@router.get("/packages/install")
def install_status():
    from backend import runtime_packages as catalogue
    return catalogue.get_manager().status()


@router.post("/packages/install/cancel")
def install_cancel():
    from backend import runtime_packages as catalogue
    return {"cancelled": catalogue.get_manager().cancel()}


def directory_size(root: Path, *, exclude: Path | None = None,
                   budget_seconds: float = 1.0, max_entries: int = 30000) -> dict:
    """Bounded scan; never follow links or present an incomplete scan as exact."""
    total = entries = 0
    complete = True
    deadline = time.monotonic() + budget_seconds
    pending = [root]
    while pending:
        if time.monotonic() > deadline:
            return {"bytes": total, "complete": False}
        directory = pending.pop()
        if exclude is not None and directory == exclude:
            continue
        try:
            with os.scandir(directory) as children:
                for entry in children:
                    entries += 1
                    if entries > max_entries or time.monotonic() > deadline:
                        return {"bytes": total, "complete": False}
                    if entry.is_symlink():
                        continue
                    if entry.is_dir(follow_symlinks=False):
                        pending.append(Path(entry.path))
                    elif entry.is_file(follow_symlinks=False):
                        total += entry.stat(follow_symlinks=False).st_size
        except FileNotFoundError:
            # A missing root is an empty location; disappearance mid-scan is partial.
            if directory != root:
                complete = False
        except OSError:
            complete = False
    return {"bytes": total, "complete": complete}


def _existing_ancestor(path: Path) -> Path:
    while not path.exists() and path != path.parent:
        path = path.parent
    return path


def _volume_id(path: Path) -> int | None:
    try:
        return os.stat(_existing_ancestor(path)).st_dev
    except OSError:
        return None


def _disk_usage(path: Path) -> dict:
    import shutil
    try:
        usage = shutil.disk_usage(_existing_ancestor(path))
        return {"total": usage.total, "free": usage.free}
    except OSError:
        return {"total": None, "free": None}


def _earliest(values) -> str | None:
    stamps = sorted(str(v) for v in values if v)
    return stamps[0] if stamps else None


@router.get("/stats")
def usage_stats():
    """Counts of the work kept in this workspace, for the Settings profile.

    Each section is read independently; a store that is unavailable reports null
    instead of failing the whole profile."""
    import logging
    log = logging.getLogger(__name__)
    stats: dict = {}
    starts: list = []

    def section(name, read):
        try:
            stats[name] = read()
        except Exception as exc:  # noqa: BLE001 -- one missing store must not hide the rest
            log.warning("Profile statistics unavailable for %s: %s", name, exc)
            stats[name] = None

    def models():
        from backend.routes.models import _get_registry
        records = _get_registry().list_models()
        starts.extend(r.downloaded_at for r in records)
        return {"total": len(records),
                "downloaded": sum(r.source in ("huggingface", "ollama") for r in records),
                "imported": sum(r.source == "local" for r in records),
                "size_mb": round(sum(r.size_mb or 0 for r in records), 1)}

    def training():
        from backend.routes.training import _get_manager
        jobs = _get_manager().list()
        starts.extend(j.created_at for j in jobs)
        done = [j for j in jobs if j.status == "done"]
        return {"runs": len(jobs), "completed": len(done),
                "failed": sum(j.status == "error" for j in jobs),
                "steps": sum(j.current_step or 0 for j in jobs)}

    def adapters():
        from backend.routes.adapters import _get_store
        records = _get_store().list()
        return {"total": len(records), "trained": sum(bool(r.training_job_id) for r in records)}

    def datasets():
        from backend.routes.training import _get_datasets
        records = _get_datasets().list()
        starts.extend(r.created_at for r in records)
        return {"total": len(records), "rows": sum(r.rows or 0 for r in records)}

    def knowledge():
        from backend.routes.rag import _get_store
        documents = _get_store().list_documents()
        starts.extend(d.created_at for d in documents)
        return {"documents": len(documents), "chunks": sum(d.chunks or 0 for d in documents)}

    def blueprints():
        from backend.routes.blueprints import blueprint_runner
        counts = blueprint_runner().store.counts()
        starts.append(counts.pop("first"))
        return counts

    sections = [("models", models), ("training", training), ("adapters", adapters),
                ("datasets", datasets), ("knowledge", knowledge)]
    if BLUEPRINTS_AND_TOOLS:
        sections.append(("blueprints", blueprints))
    for name, read in sections:
        section(name, read)
    stats["since"] = _earliest(starts)
    return stats


@router.get("/storage")
def storage_info():
    from huggingface_hub.constants import HF_HUB_CACHE
    home, cache = Path(app_home()).resolve(), Path(HF_HUB_CACHE).resolve()
    # Count every location once, including user configurations with nested roots.
    home_size = directory_size(home, exclude=cache if cache != home else None)
    cache_size = ({"bytes": 0, "complete": True} if home == cache else
                  directory_size(cache, exclude=home))
    disk = _disk_usage(home)
    home_volume, cache_volume = _volume_id(home), _volume_id(cache)
    return {"data_directory": str(home), "model_cache": str(cache),
            "workspace": home_size, "models": cache_size,
            "combined_locations": home == cache,
            # Capacity describes the data volume only; the cache may live on another disk.
            "cache_on_data_volume": home == cache or (home_volume is not None and home_volume == cache_volume),
            "disk_total_bytes": disk["total"], "free_bytes": disk["free"]}


def redact_log(text: str) -> str:
    text = re.sub(r"(?i)(bearer\s+)\S+", r"\1[redacted]", text)
    text = re.sub(r"(?i)((?:api[_-]?key|token|password|secret)\s*[=:]\s*)[^\s,;]+",
                  r"\1[redacted]", text)
    return text


@router.get("/logs")
def local_logs():
    # No caller-controlled file paths. Keep reads bounded even for large logs.
    path = Path(app_home()) / "vllm.log"
    if path.is_symlink():
        raise HTTPException(status_code=409, detail="Refusing to read a linked log file")
    try:
        descriptor = os.open(path, os.O_RDONLY | getattr(os, "O_NOFOLLOW", 0) | getattr(os, "O_NONBLOCK", 0))
        with os.fdopen(descriptor, "rb") as file:
            if not stat.S_ISREG(os.fstat(file.fileno()).st_mode):
                raise HTTPException(status_code=409, detail="Runtime log is not a regular file")
            file.seek(0, os.SEEK_END)
            length = file.tell()
            file.seek(max(0, length - 65536))
            text = file.read(65536).decode("utf-8", errors="replace")
    except FileNotFoundError:
        return {"text": "No vLLM runtime log has been created.", "truncated": False}
    except OSError as exc:
        raise HTTPException(status_code=500, detail="Could not read the runtime log") from exc
    return {"text": redact_log(text), "truncated": length > 65536}


class HubToken(BaseModel):
    token: str = Field(max_length=hub_account.MAX_TOKEN_LENGTH)


@router.get("/huggingface")
def huggingface_account():
    """Who downloads run as. The token itself is never returned."""
    return hub_account.account()


@router.put("/huggingface/token")
def huggingface_sign_in(body: HubToken):
    try:
        return hub_account.sign_in(body.token)
    except hub_account.HubAccountError as exc:
        raise HTTPException(status_code=exc.status, detail=exc.detail) from None


@router.delete("/huggingface/token")
def huggingface_sign_out():
    try:
        return hub_account.sign_out()
    except hub_account.HubAccountError as exc:
        raise HTTPException(status_code=exc.status, detail=exc.detail) from None

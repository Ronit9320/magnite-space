"""Files on this device: scan known places and the user's folders, link what is usable,
and delete leftovers or linked files when the user asks."""
from __future__ import annotations

import os
from typing import Literal, Optional

from fastapi import APIRouter, HTTPException, Query
from pydantic import BaseModel, Field

from backend.storage.scanner import DeviceScanner
from backend.training.schemas import DatasetMapping

router = APIRouter(prefix="/storage", tags=["storage"])

_scanner: DeviceScanner | None = None


def get_scanner() -> Optional[DeviceScanner]:
    return _scanner


def _require() -> DeviceScanner:
    if _scanner is None:
        raise HTTPException(status_code=503, detail="Device scan not initialized")
    return _scanner


def _storage_setup() -> None:
    """Called once from server startup, after the model, adapter and dataset stores exist;
    scans the known places in the background."""
    global _scanner
    from backend.paths import app_home
    from backend.routes.adapters import _get_store
    from backend.routes.models import _get_registry
    from backend.routes.training import _get_datasets
    from backend.storage.scanstate import ScanState
    _scanner = DeviceScanner(_get_registry(), _get_datasets(), _get_store(),
                             ScanState(os.path.join(app_home(), "device_scan.json")))
    if os.environ.get("MAGNITE_STARTUP_SCAN", "1") != "0":   # tests that start the app switch it off
        _scanner.start(include_user=False)


def forget_linked(path: str) -> None:
    """A linked item the user removed from a library stays out of later scans."""
    if _scanner is not None and path:
        _scanner.forget(path)


class ScanRequest(BaseModel):
    places: Literal["known", "all"] = "all"


class FolderRequest(BaseModel):
    path: str = Field(min_length=1, max_length=4096)


class LinkRequest(BaseModel):
    path: str = Field(min_length=1, max_length=4096)
    mapping: DatasetMapping


@router.get("/scan")
def scan_results():
    return _require().results()


@router.post("/scan", status_code=202)
def start_scan(body: ScanRequest):
    return {"started": _require().start(include_user=body.places == "all")}


@router.get("/folders")
def list_folders():
    return _require().state.folders()


@router.post("/folders", status_code=201)
def add_folder(body: FolderRequest):
    try:
        return {"path": _require().add_folder(body.path)}
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc


@router.delete("/folders")
def remove_folder(path: str = Query(min_length=1, max_length=4096)):
    try:
        return {"links_removed": _require().remove_folder(path)}
    except KeyError as exc:
        raise HTTPException(status_code=404, detail=f"Not a scanned folder: {path}") from exc
    except RuntimeError as exc:
        raise HTTPException(status_code=409, detail=str(exc)) from exc


@router.post("/ignored/restore")
def restore_ignored(body: FolderRequest):
    _require().restore(body.path)
    return {"path": body.path}


@router.post("/link", status_code=201)
def link_dataset(body: LinkRequest):
    try:
        return _require().link_needs_setup(body.path, body.mapping)
    except KeyError as exc:
        raise HTTPException(status_code=404, detail="That file is not waiting for setup") from exc
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc


def _deleting(action):
    try:
        return {"bytes_freed": action()}
    except KeyError as exc:
        raise HTTPException(status_code=404, detail="Nothing with that id; scan again") from exc
    except PermissionError as exc:
        raise HTTPException(status_code=403, detail=str(exc)) from exc
    except OSError as exc:   # a locked or vanished file: nothing was removed from the library
        raise HTTPException(status_code=409, detail=f"Could not delete it: {exc}") from exc
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc
    except RuntimeError as exc:
        raise HTTPException(status_code=409, detail=str(exc)) from exc


@router.delete("/leftovers")
def delete_leftovers(id: str = Query(default="", max_length=64), all: bool = False, generation: int = -1):
    scanner = _require()
    if all:
        return _deleting(lambda: scanner.delete_all_leftovers(generation))
    return _deleting(lambda: scanner.delete_leftover(id))


@router.delete("/other")
def delete_other(id: str = Query(min_length=1, max_length=512)):
    scanner = _require()
    return _deleting(lambda: scanner.delete_other(id))


@router.delete("/file")
def delete_linked_file(kind: Literal["model", "adapter", "dataset"],
                       id: str = Query(min_length=1, max_length=200)):
    scanner = _require()
    try:
        record = scanner.linked_record(kind, id)
    except KeyError as exc:
        raise HTTPException(status_code=404, detail="Nothing with that id; scan again") from exc
    problem = _in_use(kind, id, record)
    if problem:
        raise HTTPException(status_code=409, detail=problem)
    return _deleting(lambda: scanner.delete_linked_file(kind, id))


def _in_use(kind: str, item_id: str, record) -> str:
    """Why the item's files cannot be deleted now (loaded, training, active), or ""."""
    from backend.inference.supervisor import get_supervisor
    from backend.routes.training import _manager
    sup = get_supervisor()
    if kind == "model":
        references = {item_id, record.path, record.ref}
        if sup._engine is not None and sup.model_ref in references:
            return "Unload this model before deleting its files."
        if _manager and any(j.status in ("queued", "running") and j.base_model in references for j in _manager.list()):
            return "Cancel training jobs using this model before deleting its files."
    elif kind == "adapter":
        if sup.active_adapter is not None and sup.active_adapter.id == item_id:
            return "Switch off this adapter before deleting its files."
    elif record.id in _require().datasets._users:
        return "A training job is reading this dataset; delete it when the job ends."
    return ""


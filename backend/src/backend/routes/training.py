from __future__ import annotations

import os
from typing import Annotated

from fastapi import APIRouter, HTTPException, Query

from backend.inference.supervisor import get_supervisor
from backend.paths import app_home
from backend.textcheck import MAX_CONTENT_CHARS
from backend.training.datasets import DatasetStore
from backend.training.jobs import TrainingJobManager
from backend.training.trainer import quantization_support
from backend.training.schemas import (
    DatasetIngestRequest,
    DatasetInspectRequest,
    DatasetRecord,
    TrainingConfig,
    TrainingJob,
)

training_router = APIRouter(prefix="/training", tags=["training"])
datasets_router = APIRouter(prefix="/datasets", tags=["datasets"])

# Assigned at app startup (see server.py).
_manager: TrainingJobManager | None = None
_datasets: DatasetStore | None = None


def _get_manager() -> TrainingJobManager:
    if _manager is None:
        raise HTTPException(status_code=503, detail="Training not initialized")
    return _manager


def _get_datasets() -> DatasetStore:
    if _datasets is None:
        raise HTTPException(status_code=503, detail="Training not initialized")
    return _datasets


def _training_setup() -> None:
    """Called once from server startup."""
    global _manager, _datasets

    home = app_home()
    from backend.adapters.store import AdapterStore

    adapter_store = AdapterStore(os.path.join(home, "adapters.db"))
    _datasets = DatasetStore(
        data_dir=os.path.join(home, "datasets"),
        db_path=os.path.join(home, "datasets.db"),
    )
    _manager = TrainingJobManager(home, adapter_store, _datasets)


# ---- training endpoints -------------------------------------------------


@training_router.post("/start", response_model=TrainingJob, status_code=202)
def start_training(cfg: TrainingConfig):
    try:
        job = _get_manager().start(cfg)
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc
    except RuntimeError as exc:
        raise HTTPException(status_code=503, detail=str(exc)) from exc
    return job.model_copy(update={"warnings": _start_warnings()})


_MEMORY_WARNING = ("A chat model is loaded and shares memory with training. "
                   "If training is killed, unload the chat model first.")


def _start_warnings() -> list[str]:
    """Training runs in its own process but shares the machine's memory with a loaded chat model."""
    try:
        if get_supervisor().status().loaded_model:
            return [_MEMORY_WARNING]
    except Exception:  # noqa: BLE001 -- a warning must never get in the way of starting
        pass
    return []


@training_router.post("/estimate")
def training_estimate(cfg: TrainingConfig):
    from backend.training.estimates import estimate
    dataset = _get_datasets().get(cfg.dataset_id)
    if dataset is None:
        raise HTTPException(status_code=400, detail="Select an imported dataset")
    return estimate(cfg, dataset.rows, _get_manager().list())


@training_router.get("/telemetry")
def training_telemetry():
    from backend.training.telemetry import device_telemetry
    return device_telemetry()


@training_router.get("/capabilities")
def training_capabilities():
    supported, reason = quantization_support()
    return {"quantization": supported, "quantization_detail": reason}


@training_router.get("/status/{job_id}", response_model=TrainingJob)
def training_status(job_id: str):
    job = _get_manager().get(job_id)
    if job is None:
        raise HTTPException(status_code=404, detail=f"No training job '{job_id}'")
    return job


@training_router.get("/jobs", response_model=list[TrainingJob])
def training_jobs():
    return _get_manager().list()


@training_router.post("/cancel/{job_id}", response_model=TrainingJob)
def cancel_training(job_id: str):
    manager = _get_manager()
    if not manager.cancel(job_id):
        raise HTTPException(status_code=404, detail=f"No cancellable job '{job_id}'")
    job = manager.get(job_id)
    if job is None:
        raise HTTPException(status_code=404, detail=f"No training job '{job_id}'")
    return job


# ---- dataset endpoints --------------------------------------------------


@datasets_router.post("/ingest", response_model=DatasetRecord, status_code=201)
def ingest_dataset(body: DatasetIngestRequest):
    store = _get_datasets()
    try:
        if body.path:
            return store.ingest_path(body.path, name=body.name, fmt=body.format,
                                     mapping=body.mapping, max_rows=body.max_rows)
        if body.content:
            if len(body.content) > MAX_CONTENT_CHARS:
                raise HTTPException(status_code=413, detail=f"Content too long (limit {MAX_CONTENT_CHARS:,} characters)")
            if not body.name.strip():
                raise ValueError("'name' is required when sending raw content")
            return store.ingest_content(body.name.strip(), body.content,
                                        fmt=body.format or "text", source="upload",
                                        mapping=body.mapping, max_rows=body.max_rows)
        raise ValueError("Provide either 'path' or 'content'")
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc


@datasets_router.post("/inspect")
def inspect_dataset(body: DatasetInspectRequest):
    """The first rows of a local file before import: format, columns, whether a column mapping
    is needed, a suggested mapping and the samples it would make."""
    try:
        return _get_datasets().inspect(body.path, body.mapping)
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc


@datasets_router.get("", response_model=list[DatasetRecord])
def list_datasets(q: str = Query(default="", description="Name filter")):
    recs = _get_datasets().list()
    if q:
        recs = [r for r in recs if q.lower() in r.name.lower()]
    return recs


@datasets_router.get("/{dataset_id}", response_model=DatasetRecord)
def get_dataset(dataset_id: str):
    rec = _get_datasets().get(dataset_id)
    if rec is None:
        raise HTTPException(status_code=404, detail=f"No dataset '{dataset_id}'")
    return rec


@datasets_router.get("/{dataset_id}/preview")
def dataset_preview(dataset_id: str, limit: Annotated[int, Query(ge=1, le=10)] = 3):
    preview = _get_datasets().preview(dataset_id, limit)
    if preview is None:
        raise HTTPException(status_code=404, detail=f"No dataset '{dataset_id}'")
    return preview


@datasets_router.delete("/{dataset_id}", status_code=204)
def delete_dataset(dataset_id: str):
    try:
        deleted = _get_datasets().delete(dataset_id)
    except RuntimeError as exc:
        raise HTTPException(status_code=409, detail=str(exc)) from exc
    if not deleted:
        raise HTTPException(status_code=404, detail=f"No dataset '{dataset_id}'")
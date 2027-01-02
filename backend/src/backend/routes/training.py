from __future__ import annotations

import os
import shutil
from typing import Annotated

from fastapi import APIRouter, HTTPException, Query
from fastapi.responses import JSONResponse
from backend.models.trainability import TrainingTargetChanged, guarded_base

from backend.inference.supervisor import get_supervisor
from backend.paths import app_home
from backend.textcheck import MAX_CONTENT_CHARS
from backend.training.datasets import DatasetStore
from backend.training.hubdatasets import HubDatasetError, HubDatasets
from backend.training.jobs import TrainingJobManager
from backend.training.trainer import quantization_support, require_ml_installed
from backend.training.schemas import (
    DatasetHubPullRequest,
    DatasetIngestRequest,
    DatasetMapping,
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
_hub_datasets: HubDatasets | None = None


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
    global _manager, _datasets, _hub_datasets

    home = app_home()
    from backend.adapters.store import AdapterStore

    adapter_store = AdapterStore(os.path.join(home, "adapters.db"))
    _datasets = DatasetStore(
        data_dir=os.path.join(home, "datasets"),
        db_path=os.path.join(home, "datasets.db"),
    )
    _manager = TrainingJobManager(home, adapter_store, _datasets)
    downloads = os.path.join(home, "datasets", ".downloads")
    shutil.rmtree(downloads, ignore_errors=True)   # shards an earlier run left behind
    shutil.rmtree(_datasets.linked_dir, ignore_errors=True)   # training copies of linked datasets
    _hub_datasets = HubDatasets(_datasets, downloads)


# ---- training endpoints -------------------------------------------------


@training_router.post("/start", response_model=TrainingJob, status_code=202)
def start_training(cfg: TrainingConfig):
    if cfg.expected_revision:
        _available_dataset(cfg.dataset_id)
    try:
        job = _get_manager().start(cfg)
    except TrainingTargetChanged as exc:
        return JSONResponse(status_code=409, content={"code": "model_changed", "detail": str(exc)})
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


def _available_dataset(dataset_id: str) -> DatasetRecord:
    dataset = _get_datasets().get(dataset_id)
    if dataset is None or dataset.missing:
        raise HTTPException(status_code=404, detail="Registered dataset unavailable")
    return dataset


@training_router.post("/estimate")
def training_estimate(cfg: TrainingConfig):
    base = None
    if cfg.expected_revision is not None:
        try:
            base = guarded_base(cfg)
        except TrainingTargetChanged as exc:
            return JSONResponse(status_code=409, content={"code": "model_changed", "detail": str(exc)})
        except ValueError as exc:
            raise HTTPException(status_code=400, detail=str(exc)) from exc
    from backend.training.estimates import estimate
    dataset = _available_dataset(cfg.dataset_id) if cfg.expected_revision else _get_datasets().get(cfg.dataset_id)
    if dataset is None:
        raise HTTPException(status_code=400, detail="Select an imported dataset")
    return estimate(cfg, dataset.rows, _get_manager().list(), guarded_path=base)


@training_router.get("/telemetry")
def training_telemetry():
    from backend.training.telemetry import device_telemetry
    return device_telemetry()


@training_router.get("/capabilities")
def training_capabilities():
    supported, reason = quantization_support()
    try:
        require_ml_installed()
        ready = True
    except RuntimeError:
        ready = False
    return {"training_ready": ready, "quantization": supported, "quantization_detail": reason}


@training_router.get("/status/{job_id}", response_model=TrainingJob)
def training_status(job_id: str):
    job = _get_manager().get(job_id)
    if job is None:
        raise HTTPException(status_code=404, detail=f"No training job '{job_id}'")
    return job


@training_router.get("/jobs", response_model=list[TrainingJob])
def training_jobs():
    return _get_manager().list()


@training_router.delete("/jobs/{job_id}", status_code=204)
def delete_training_job(job_id: str):
    """Removes a finished run from the history. Its saved adapter, if any, stays in the library."""
    outcome = _get_manager().delete(job_id)
    if outcome == "missing":
        raise HTTPException(status_code=404, detail=f"No training job '{job_id}'")
    if outcome == "active":
        raise HTTPException(status_code=409, detail="Stop this run before deleting it.")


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


# ---- Hugging Face datasets ------------------------------------------------


def _get_hub_datasets() -> HubDatasets:
    if _hub_datasets is None:
        raise HTTPException(status_code=503, detail="Training not initialized")
    return _hub_datasets


def _hub_error(exc: HubDatasetError) -> HTTPException:
    return HTTPException(status_code=exc.status, detail={"message": exc.detail, "kind": exc.kind, "url": exc.url})


def _check_repo(repo: str) -> str:
    from huggingface_hub.utils import HFValidationError, validate_repo_id
    try:
        validate_repo_id(repo)
    except HFValidationError as exc:
        raise HTTPException(status_code=400, detail="Invalid Hugging Face dataset ID") from exc
    return repo


@datasets_router.get("/hub/search")
def hub_dataset_search(q: Annotated[str, Query(max_length=200)] = "",
                       limit: Annotated[int, Query(ge=1, le=100)] = 20,
                       offset: Annotated[int, Query(ge=0, le=1000)] = 0):
    """Hub datasets by downloads; popular text-generation datasets when q is empty."""
    try:
        return _get_hub_datasets().search(q.strip(), limit=limit, offset=offset)
    except HubDatasetError as exc:
        raise _hub_error(exc) from exc


@datasets_router.get("/hub/info")
def hub_dataset_info(repo: Annotated[str, Query(min_length=3, max_length=200)]):
    try:
        return _get_hub_datasets().info(_check_repo(repo))
    except HubDatasetError as exc:
        raise _hub_error(exc) from exc


@datasets_router.get("/hub/detail")
def hub_dataset_detail(repo: Annotated[str, Query(min_length=3, max_length=200)]):
    """A Hub dataset's page: card facts and text, splits, columns, first rows and their mapping."""
    try:
        return _get_hub_datasets().detail(_check_repo(repo))
    except HubDatasetError as exc:
        raise _hub_error(exc) from exc


@datasets_router.get("/hub/preview")
def hub_dataset_preview(repo: Annotated[str, Query(min_length=3, max_length=200)],
                        config: Annotated[str, Query(min_length=1, max_length=200)],
                        split: Annotated[str, Query(min_length=1, max_length=200)],
                        kind: Annotated[str, Query(pattern="^(|auto|prompt_response|text|messages)$")] = "",
                        prompt: Annotated[str, Query(max_length=200)] = "",
                        response: Annotated[str, Query(max_length=200)] = "",
                        system: Annotated[str, Query(max_length=200)] = "",
                        text: Annotated[str, Query(max_length=200)] = "",
                        messages: Annotated[str, Query(max_length=200)] = ""):
    """The split's first rows, its columns, a suggested mapping and the samples a mapping makes."""
    mapping = DatasetMapping(kind=kind, prompt=prompt, response=response, system=system, text=text,
                             messages=messages) if kind else None
    try:
        return _get_hub_datasets().preview(_check_repo(repo), config, split, mapping)
    except HubDatasetError as exc:
        raise _hub_error(exc) from exc


@datasets_router.post("/hub/pull", status_code=202)
def hub_dataset_pull(body: DatasetHubPullRequest):
    hub = _get_hub_datasets()
    try:
        job_id = hub.pull(_check_repo(body.repo), body.config, body.split, body.mapping, body.max_rows, body.name)
    except HubDatasetError as exc:
        raise _hub_error(exc) from exc
    return hub.status(job_id)


@datasets_router.get("/hub/pulls")
def hub_dataset_pulls():
    """Every Hub dataset download this backend has run, oldest first."""
    return _get_hub_datasets().jobs()


@datasets_router.get("/hub/pull/{job_id}")
def hub_dataset_pull_status(job_id: str):
    job = _get_hub_datasets().status(job_id)
    if job is None:
        raise HTTPException(status_code=404, detail=f"No dataset download '{job_id}'")
    return job


@datasets_router.post("/hub/pull/{job_id}/cancel", status_code=202)
def hub_dataset_pull_cancel(job_id: str):
    job = _get_hub_datasets().cancel(job_id)
    if job is None:
        raise HTTPException(status_code=404, detail=f"No dataset download '{job_id}'")
    return job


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
    store = _get_datasets()
    record = store.get(dataset_id)
    try:
        deleted = store.delete(dataset_id)
    except RuntimeError as exc:
        raise HTTPException(status_code=409, detail=str(exc)) from exc
    if not deleted:
        raise HTTPException(status_code=404, detail=f"No dataset '{dataset_id}'")
    if record is not None and store.is_linked(record):
        from backend.routes.storage import forget_linked
        forget_linked(record.path)   # removed from the list: later scans leave the file alone
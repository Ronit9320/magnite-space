from __future__ import annotations

import asyncio
from datetime import datetime
import json
import logging
import os
from pathlib import Path
import re
import shutil
import sqlite3
import struct
import tempfile
from typing import Annotated, get_args
from uuid import uuid4
import zipfile

from pydantic import BaseModel, ConfigDict, Field, StringConstraints, ValidationError

from fastapi import APIRouter, Header, HTTPException, Query, Request, Response
from fastapi.concurrency import run_in_threadpool
from fastapi.exceptions import RequestValidationError
from fastapi.responses import FileResponse, StreamingResponse
from starlette.background import BackgroundTask
from fastapi.routing import APIRoute

from backend.blueprints.bindings import BindingResolver
from backend.blueprints.graph import graph_for
from backend.blueprints import projects as project_folders
from backend.blueprints.runner import BlueprintRunner, RunnerUnavailable, storage_message
from backend.blueprints.runtime import check_adapter, gguf_info, read_checkpoint
from backend.blueprints.schemas import (
    SQLITE_MAX_INTEGER, Blueprint, BlueprintSummary, Contract, GenerationNode, NodeId, NodeTestRequest, Problems,
    Project, ProjectCreate, ProjectFolder, ProjectPatch, ProjectSummary, RegistryId, Revision, Run, RunRequest,
    RunSummary, RunSurface, Tint, ValidationResult,
)
from backend.blueprints.store import BlueprintStore, RevisionConflict
from backend.blueprints import examples
from backend.blueprints.connections import Unchanged as RepinUnchanged, connections as connection_map, repin
from backend.blueprints.evaluate import EvalCases, EvaluationReport, EvaluationStart, check_cases
from backend.blueprints.triggers import ProjectFolderMissing, Trigger, TriggerSettings, resolve as resolve_trigger
from backend.blueprints.training import NodeAdapterRequest, NodeTrainingRequest, start_node_training
from backend.models.trainability import EMBEDDING_REASON, path_trainability
from backend.paths import app_home
from backend.routes.adapters import _get_store
from backend.routes.models import _get_registry
from backend.routes.training import _get_datasets, _get_manager
from backend.tooling.actions import TrainingHooks
from backend.training.schemas import TrainingConfig, TrainingJob


class _BlueprintRoute(APIRoute):
    def get_route_handler(self):
        handler = super().get_route_handler()

        async def handle(request):
            try:
                return await handler(request)
            except RequestValidationError as exc:
                # FastAPI normally echoes rejected input verbatim. Keep error locations
                # without emitting invalid Unicode or non-finite numbers from the body.
                errors = [{key: item[key] for key in ("loc", "msg", "type")} for item in exc.errors()]
                return Response(json.dumps({"detail": errors}), status_code=422,
                                media_type="application/json")
            except sqlite3.OperationalError as exc:
                return Response(json.dumps({"detail": storage_message(exc)}), status_code=507,
                                media_type="application/json")

        return handle


router = APIRouter(prefix="/blueprints", tags=["blueprints"], route_class=_BlueprintRoute)
_runner: BlueprintRunner | None = None
logger = logging.getLogger(__name__)

RevisionQuery = Annotated[int | None, Query(ge=1, le=SQLITE_MAX_INTEGER)]
Limit = Annotated[int, Query(ge=1, le=100)]
Offset = Annotated[int, Query(ge=0, le=SQLITE_MAX_INTEGER)]
ProjectQuery = Annotated[NodeId | None, Query()]


def make_builtin_folders(workspace: Path) -> None:
    """The built-in projects' folders cannot be moved or located, so a new install must not list them as missing."""
    try:
        (workspace / "examples").mkdir(parents=True, exist_ok=True)
    except OSError:
        logger.warning("Could not create the built-in project folders in %s", workspace)


def blueprint_setup() -> None:
    global _runner
    store = BlueprintStore(os.path.join(app_home(), "blueprints.db"))
    workspace = Path(app_home()).absolute() / "tool-workspace"
    store.ensure_builtin_projects(workspace)
    make_builtin_folders(workspace)
    _runner = BlueprintRunner(store, BindingResolver(_get_registry(), _get_store(), _get_datasets()))
    _runner.scheduler.start()
    TrainingHooks.dataset = lambda dataset_id: _get_datasets().get(dataset_id)
    TrainingHooks.start = _queue_training
    TrainingHooks.model = _training_checkpoint


def _training_checkpoint(model_id: str) -> str:
    model = blueprint_runner().resolver.model(model_id)
    if model.format == "gguf":
        raise ValueError("GGUF files cannot be trained; choose a Transformers checkpoint")
    return model.path


def _queue_training(action, checkpoint: str):
    """A Train adapter step's approved request, queued like a Training panel job."""
    record = _get_datasets().get(action.dataset_id)
    name = action.name.strip() or f"{record.name if record else 'Blueprint'} adapter"
    config = TrainingConfig(name=name, base_model=checkpoint, dataset_id=action.dataset_id,
                            epochs=action.epochs, rank=action.rank, alpha=2 * action.rank,
                            learning_rate=action.learning_rate)
    return _get_manager().start(config)


def blueprint_runner() -> BlueprintRunner:
    if _runner is None:
        raise HTTPException(503, detail="Blueprint runner is unavailable")
    return _runner


def blueprint_busy() -> bool:
    return _runner is not None and _runner.has_active()


def stop_blueprint_runs() -> None:
    if _runner is not None:
        _runner.request_stop()


def shutdown_blueprints() -> None:
    global _runner
    if _runner is not None:
        _runner.shutdown()
        _runner = None


def _revision(blueprint_id: str, revision: int | None = None) -> Revision:
    saved = blueprint_runner().store.revision(blueprint_id, revision)
    if saved is None:
        raise HTTPException(404, detail="Blueprint revision not found")
    return saved


def _invalid(exc: Problems) -> HTTPException:
    return HTTPException(422, detail=[issue.model_dump(exclude_none=True) for issue in exc.issues])


def require_tool_auth(request: Request) -> None:
    if not request.scope.get("magnite_authenticated"):
        raise HTTPException(403, detail="Tool runs require an authenticated Magnite backend launch")


# Steps that can act outside the app: Tool and Files steps, and Workflow steps, whose saved
# children may hold either.
_EXTERNAL_KINDS = ("tool", "files", "workflow", "training")


def _acts_outside_node(node) -> bool:
    return node.kind in _EXTERNAL_KINDS or (node.kind == "dataset" and node.operation == "append-rows")


def _acts_outside(node) -> bool:
    return _acts_outside_node(node)


def _generation_node(revision: Revision, node_id: str) -> GenerationNode:
    for node in revision.blueprint.nodes:
        if node.id == node_id and isinstance(node, GenerationNode):
            return node
    raise HTTPException(404, detail="Model or Reasoning node not found")


@router.get("", response_model=list[BlueprintSummary])
def list_blueprints(limit: Limit = 50, offset: Offset = 0):
    return blueprint_runner().store.revisions(limit, offset)


@router.post("", response_model=Revision, status_code=201, response_model_exclude_none=True)
def create_blueprint(body: Blueprint, project_id: ProjectQuery = None):
    _check_project(project_id)
    try:
        graph_for(body)
    except Problems as exc:
        raise _invalid(exc) from exc
    return blueprint_runner().store.save(body, project_id=project_id)


@router.post("/validate", response_model=ValidationResult, response_model_exclude_none=True)
def validate_blueprint(body: Blueprint):
    try:
        blueprint_runner().validate(body)
    except Problems as exc:
        return ValidationResult(valid=False, issues=exc.issues)
    return ValidationResult(valid=True, issues=[])


@router.post("/capabilities")
def blueprint_capabilities(body: Blueprint):
    try:
        return blueprint_runner().capabilities(body)
    except Problems as exc:
        raise _invalid(exc) from exc


@router.get("/checkpoints")
def blueprint_checkpoints():
    resolver = blueprint_runner().resolver
    models = []
    records = resolver.models.list_synced(source="huggingface") + resolver.models.list_synced(source="local")
    for record in records:
        try:
            model = resolver.model(record.id)
        except (ValueError, OSError):
            continue
        if model.format == "gguf":
            try:
                thinking = gguf_info(model.path).reasoning
            except (ImportError, ValueError, OSError, RuntimeError):
                continue  # llama.cpp is missing or the file is unreadable: it cannot run here.
        else:
            thinking = _template_thinks(record.path)
        # A Knowledge embedding model is a local checkpoint too, but it cannot write text.
        models.append({"id": record.id, "name": record.name, "thinking": thinking, "format": model.format,
                       "generates": path_trainability(model.path)[1] != EMBEDDING_REASON})
    return models


def _template_thinks(path: str) -> bool:
    """Cheap check for a chat template with a thinking switch; the detail route confirms it."""
    root = Path(path)
    for name in ("chat_template.jinja", "tokenizer_config.json"):
        try:
            text = (root / name).read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        if "enable_thinking" in text or "</think>" in text:
            return True
    return False


@router.get("/checkpoints/{model_id}")
def blueprint_checkpoint(model_id: RegistryId):
    resolver = blueprint_runner().resolver
    try:
        model = resolver.model(model_id)
        if model.format == "gguf":
            info = gguf_info(model.path)
            # llama.cpp fixes adapters at load time, so GGUF nodes never switch LoRA weights.
            return {"format": "gguf", "adapters": [], "reasoning": info.reasoning, "context_tokens": info.context}
        checkpoint = read_checkpoint(model)
    except (ValueError, OSError, ImportError, RuntimeError) as exc:
        raise HTTPException(422, detail=str(exc)) from exc
    compatible = []
    for record in resolver.adapters.list():
        try:
            adapter = resolver.adapter(record.id)
            resolver.check_compatible(adapter, model)
            check_adapter(checkpoint, adapter)
        except (ValueError, OSError, ImportError):
            continue
        compatible.append({"id": record.id, "name": record.name})
    return {"format": "transformers", "adapters": compatible, "reasoning": checkpoint.reasoning,
            "context_tokens": checkpoint.context}


@router.post("/import", response_model=Revision, status_code=201, response_model_exclude_none=True)
def import_blueprint(body: Blueprint, project_id: ProjectQuery = None):
    _check_project(project_id)
    runner = blueprint_runner()
    try:
        runner.validate(body)
    except Problems as exc:
        raise _invalid(exc) from exc
    return runner.store.save(body, project_id=project_id)


@router.get("/runs", response_model=list[RunSummary])
def list_runs(blueprint_id: str | None = None, limit: Limit = 50, offset: Offset = 0,
              surface: RunSurface | None = None, active: bool = False, project_id: ProjectQuery = None):
    return blueprint_runner().store.history(blueprint_id, limit, offset, surface, active, project_id=project_id)


@router.get("/runs/{run_id}", response_model=Run, response_model_exclude_none=True)
def get_run(run_id: str):
    runner = blueprint_runner()
    finished = runner.unsaved(run_id)  # Read first: a save in between only makes the stored run current.
    run = runner.store.run(run_id)
    if run is None:
        raise HTTPException(404, detail="Blueprint run not found")
    if finished is not None:
        # The disk cannot take it yet, so the stored run still says "running".
        run = run.model_copy(update={"status": finished.status, "finished_at": finished.finished_at,
                                     "error": finished.error})
    return run


@router.post("/runs/{run_id}/cancel", response_model=RunSummary)
def cancel_run(run_id: str):
    run = blueprint_runner().cancel(run_id)
    if run is None:
        raise HTTPException(404, detail="Blueprint run not found")
    return run


@router.get("/runs/{run_id}/events", response_class=StreamingResponse)
async def run_events(run_id: str, after: Offset = 0,
                     last_event_id: Annotated[str | None, Header()] = None):
    if last_event_id:
        if not re.fullmatch(r"[0-9]{1,19}", last_event_id) or int(last_event_id) > SQLITE_MAX_INTEGER:
            raise HTTPException(422, detail="Invalid Last-Event-ID")
        after = max(after, int(last_event_id))

    runner = blueprint_runner()
    store = runner.store
    if await run_in_threadpool(store.summary, run_id) is None:
        raise HTTPException(404, detail="Blueprint run not found")

    async def stream():
        cursor = after
        loop = asyncio.get_running_loop()
        keepalive_at = loop.time() + 15
        while True:
            events, terminal = await run_in_threadpool(store.events, run_id, cursor)
            for event in events:
                cursor = event["sequence"]
                yield f"id: {cursor}\nevent: {event['kind']}\ndata: {event['payload']}\n\n"
            if terminal or await run_in_threadpool(runner.unsaved, run_id) is not None:
                return  # The app reloads the run when its stream ends.
            if events or keepalive_at <= loop.time():
                if not events:
                    yield ": keep-alive\n\n"
                keepalive_at = loop.time() + 15
            await asyncio.sleep(0.2)

    return StreamingResponse(stream(), media_type="text/event-stream", headers={"Cache-Control": "no-cache"})


# ---- Projects: blueprints grouped with one folder on disk. Declared before /{blueprint_id}. ----

class FolderBody(Contract):
    folder: ProjectFolder


class ProjectMove(Contract):
    project_id: NodeId


class ArchivePath(Contract):
    path: ProjectFolder


def _check_project(project_id: str | None) -> None:
    if project_id is not None and blueprint_runner().store.project(project_id) is None:
        raise HTTPException(404, detail="Project not found")


def _project_row(project_id: str):
    row = blueprint_runner().store.project(project_id)
    if row is None:
        raise HTTPException(404, detail="Project not found")
    return row


def _project_view(row, *, details: bool = False) -> dict:
    store = blueprint_runner().store
    workflows = store.workflows(row["id"])
    runs = store.history(None, 1, 0, project_id=row["id"], tests=False)
    # "Modified" means the project or any of its workflows.
    updated = max([datetime.fromisoformat(row["updated_at"])] + [workflow.updated_at for workflow in workflows])
    view = {"id": row["id"], "name": row["name"], "description": row["description"], "tint": row["tint"],
            "folder": row["folder"], "folder_exists": Path(row["folder"]).is_dir(), "builtin": row["builtin"],
            "workflow_count": len(workflows), "last_run": runs[0] if runs else None, "updated_at": updated}
    if details:
        view["workflows"] = workflows
    return view


def _name_taken(name: str, except_id: str | None = None) -> bool:
    return any(row["name"].lower() == name.lower() and row["id"] != except_id
               for row in blueprint_runner().store.projects())


def _free_name(name: str) -> str:
    """The name, or "name (2)", "name (3)" … when another project has it; at most 80 characters."""
    base = name.strip()[:80] or "Project"
    label, number = base, 2
    while _name_taken(label):
        suffix = f" ({number})"
        label, number = base[:80 - len(suffix)].rstrip() + suffix, number + 1
    return label


def _usable_folder(path: str, project_id: str | None = None) -> Path:
    """A checked folder that neither a built-in project nor another project's manifest claims."""
    store = blueprint_runner().store
    spelled = Path(path.strip()).expanduser() if path else None
    for row in store.projects():
        if (spelled is not None and spelled.is_absolute() and row["builtin"] is not None
                and project_folders.same_folder(row["folder"], spelled)):
            raise HTTPException(409, detail=f"That folder belongs to the project {row['name']}")
    try:
        folder = project_folders.check_folder(path)
    except ValueError as exc:
        raise HTTPException(422, detail=str(exc)) from exc
    manifest = project_folders.read_manifest(folder) if folder.is_dir() else None
    if manifest and manifest["id"] != project_id:
        owner = store.project(manifest["id"])
        if owner is not None:
            raise HTTPException(409, detail=f"That folder belongs to the project {owner['name']}")
    return folder


def _prepare(folder: Path, project_id: str, name: str) -> None:
    try:
        project_folders.prepare_folder(folder, project_id, name)
    except OSError as exc:
        raise HTTPException(422, detail=f"The project folder could not be set up: {exc.strerror or exc}") from exc


_NAME_EXISTS = "A project with that name exists"
_TINTS = get_args(Tint)


@router.get("/projects", response_model=list[ProjectSummary])
def list_projects():
    return [_project_view(row) for row in blueprint_runner().store.projects()]


@router.post("/projects", response_model=Project, status_code=201)
def create_project(body: ProjectCreate):
    runner = blueprint_runner()
    store = runner.store
    if _name_taken(body.name):
        raise HTTPException(409, detail=_NAME_EXISTS)
    if body.template == "ask":
        try:
            examples.check_choices(runner.resolver, body.documents, body.model_id)
        except ValueError as exc:
            raise HTTPException(422, detail=str(exc)) from exc
    if body.folder is not None:
        folder = _usable_folder(body.folder)
    else:
        folder = _usable_folder(str(project_folders.free_folder(project_folders.default_parent(), body.name)))
    try:
        project_id = store.create_project(body.name, body.description, body.tint, str(folder))
    except sqlite3.IntegrityError as exc:
        raise HTTPException(409, detail=_NAME_EXISTS) from exc
    created = []
    try:
        _prepare(folder, project_id, body.name)
        if body.template == "ask":
            created = examples.create_ask_documents(store, body.model_id, body.documents, project_id)
        elif body.template is not None:
            created = examples.create_from_template(store, runner.resolver.models, body.template, project_id, folder)
    except BaseException as exc:
        for blueprint_id in created:
            saved = store.revision(blueprint_id)
            if saved is not None:
                store.delete(blueprint_id, saved.revision)
        store.delete_project(project_id)
        if isinstance(exc, (ValueError, OSError)):
            raise HTTPException(422, detail=f"The template could not be copied: {exc}") from exc
        raise
    return _project_view(store.project(project_id), details=True)


@router.get("/projects/templates")
def project_templates():
    """needs: the ProjectCreate fields a template cannot be created without."""
    return [{"id": key, "name": spec["name"], "workflows": len(spec["keys"]), "needs": spec.get("needs", [])}
            for key, spec in examples.TEMPLATES.items()]


@router.post("/projects/open", response_model=Project)
def open_project(body: FolderBody):
    """Re-link a moved project by its manifest, or make a project for a folder that has none."""
    store = blueprint_runner().store
    try:
        folder = project_folders.check_folder(body.folder)
    except ValueError as exc:
        raise HTTPException(422, detail=str(exc)) from exc
    if not folder.is_dir():
        raise HTTPException(422, detail=f"There is no folder at {folder}")
    manifest = project_folders.read_manifest(folder)
    row = store.project(manifest["id"]) if manifest else None
    copied = (row is not None and not project_folders.same_folder(row["folder"], folder)
              and (project_folders.read_manifest(Path(row["folder"])) or {}).get("id") == row["id"])
    if copied:
        row = None  # The original is still in place, so this is a copy: it becomes a project of its own.
    if row is None:
        # The same folder opened again (or its manifest lost): the project that already points there.
        row = next((item for item in store.projects() if project_folders.same_folder(item["folder"], folder)), None)
    if row is not None:
        if row["builtin"] is None:  # A built-in project's folder follows the data folder and never moves.
            store.update_project(row["id"], folder=str(folder))
            _prepare(folder, row["id"], row["name"])
        return _project_view(store.project(row["id"]), details=True)
    name = _free_name((manifest or {}).get("name", "").strip() or folder.name)
    try:
        project_id = store.create_project(name, "", "orange", str(folder))
    except sqlite3.IntegrityError as exc:
        raise HTTPException(409, detail=_NAME_EXISTS) from exc
    _prepare(folder, project_id, name)
    return _project_view(store.project(project_id), details=True)


@router.post("/projects/import", response_model=Project, status_code=201)
def import_project(body: ArchivePath):
    """A project archive from Export project → a new project with its own folder and fresh workflow ids."""
    store = blueprint_runner().store
    source = Path(body.path).expanduser()
    if not source.is_file():
        raise HTTPException(422, detail=f"There is no file at {source}")
    try:
        with zipfile.ZipFile(source) as archive:
            manifest, graphs, files = project_folders.read_archive(archive)
            fresh = {old: uuid4().hex for old in graphs}
            workflows = {}
            for old, graph in graphs.items():
                nodes = graph.get("nodes")
                for item in nodes if isinstance(nodes, list) else []:
                    # Children pinned inside the archive point at their copies, first revision.
                    if isinstance(item, dict) and item.get("kind") == "workflow" and str(item.get("blueprint_id")) in fresh:
                        item["blueprint_id"], item["revision"] = fresh[str(item["blueprint_id"])], 1
                workflows[old] = Blueprint.model_validate(graph)
                graph_for(workflows[old])
            name = _free_name(str(manifest.get("name") or "").strip() or source.stem)
            description = str(manifest.get("description") or "")[:500]
            tint = manifest.get("tint") if manifest.get("tint") in _TINTS else "orange"
            folder = _usable_folder(str(project_folders.free_folder(project_folders.default_parent(), name)))
            created = False
            project_id = None
            try:
                project_folders.extract_files(archive, files, folder)
                created = True
                project_id = store.create_project(name, description, tint, str(folder))
                project_folders.prepare_folder(folder, project_id, name)
                for old, blueprint in workflows.items():
                    store.save(blueprint, fresh[old], expected_revision=0, project_id=project_id)
            except BaseException:
                if project_id is not None:
                    for new in fresh.values():
                        saved = store.revision(new)
                        if saved is not None:
                            store.delete(new, saved.revision)
                    store.delete_project(project_id)
                if created or folder.exists():
                    shutil.rmtree(folder, ignore_errors=True)
                raise
    except project_folders.ArchiveTooLarge as exc:
        raise HTTPException(413, detail=str(exc)) from exc
    except Problems as exc:
        raise _invalid(exc) from exc
    except RecursionError as exc:
        raise HTTPException(422, detail="The project archive cannot be imported: a workflow in it is nested too "
                                        "deeply") from exc
    except (NotImplementedError, struct.error) as exc:  # From zipfile, for a table of contents it cannot read.
        raise HTTPException(422, detail="The project archive cannot be imported: Magnite cannot read this kind of "
                                        "zip file") from exc
    except (zipfile.BadZipFile, ValidationError, ValueError, KeyError, OSError, UnicodeDecodeError) as exc:
        reason = exc.strerror if isinstance(exc, OSError) and exc.strerror else str(exc)
        raise HTTPException(422, detail=f"The project archive cannot be imported: {reason}") from exc
    except sqlite3.IntegrityError as exc:
        raise HTTPException(409, detail=_NAME_EXISTS) from exc
    return _project_view(store.project(project_id), details=True)


@router.get("/projects/{project_id}/export", response_class=FileResponse)
def export_project(project_id: NodeId):
    """A zip of the manifest, each workflow's latest revision and the folder's files (no symlinks)."""
    store = blueprint_runner().store
    row = _project_row(project_id)
    workflows = {}
    for summary in store.workflows(project_id):
        revision = store.revision(summary.id)
        if revision is not None:
            workflows[summary.id] = revision.blueprint.model_dump_json(exclude_none=True)
    manifest = {"magnite_project": 1, "id": row["id"], "name": row["name"], "description": row["description"],
                "tint": row["tint"]}
    handle, temporary = tempfile.mkstemp(prefix="magnite-project-", suffix=".zip")
    os.close(handle)
    try:
        project_folders.write_archive(Path(temporary), manifest, workflows, Path(row["folder"]))
    except BaseException as exc:
        os.unlink(temporary)
        if isinstance(exc, project_folders.ArchiveTooLarge):
            raise HTTPException(413, detail=str(exc)) from exc
        if isinstance(exc, ValueError):
            raise HTTPException(422, detail=str(exc)) from exc
        if isinstance(exc, OSError):
            raise HTTPException(500, detail=f"The project could not be exported: {exc.strerror or exc}") from exc
        raise
    return FileResponse(temporary, media_type="application/zip",
                        filename=f"{project_folders.slug(row['name'])}.zip",
                        background=BackgroundTask(os.unlink, temporary))


@router.get("/projects/{project_id}", response_model=Project)
def get_project(project_id: NodeId):
    return _project_view(_project_row(project_id), details=True)


@router.put("/projects/{project_id}", response_model=Project)
def update_project(project_id: NodeId, body: ProjectPatch):
    """Rename, describe, tint or re-point a project. A new folder is used as it is: nothing is copied."""
    store = blueprint_runner().store
    row = _project_row(project_id)
    fields = body.model_dump(exclude_none=True)
    name = fields.get("name", row["name"])
    if "name" in fields and _name_taken(name, project_id):
        raise HTTPException(409, detail=_NAME_EXISTS)
    if "folder" in fields:
        if row["builtin"] is not None:
            raise HTTPException(409, detail=f"The folder of {row['name']} cannot change")
        folder = _usable_folder(fields["folder"], project_id)
        _prepare(folder, project_id, name)
        fields["folder"] = str(folder)
    try:
        store.update_project(project_id, **fields)
    except sqlite3.IntegrityError as exc:
        raise HTTPException(409, detail=_NAME_EXISTS) from exc
    if "name" in fields and "folder" not in fields:
        current = Path(row["folder"])
        manifest = project_folders.read_manifest(current)
        if manifest and manifest["id"] == project_id:
            try:
                project_folders.prepare_folder(current, project_id, name)
            except OSError:
                pass  # The database keeps the name; the manifest is refreshed on the next change.
    return _project_view(store.project(project_id), details=True)


@router.delete("/projects/{project_id}", status_code=204)
def delete_project(project_id: NodeId):
    """Forget a project. Its folder and files stay on disk; its workflows move to My workflows."""
    store = blueprint_runner().store
    row = _project_row(project_id)
    if row["builtin"] is not None:
        raise HTTPException(409, detail=f"{row['name']} is built in and cannot be deleted")
    if store.history(None, 1, 0, active=True, project_id=project_id):
        raise HTTPException(409, detail="A run in this project is still going. Stop it, then delete the project.")
    try:
        store.delete_project(project_id)
    except ValueError as exc:
        raise HTTPException(409, detail=str(exc)) from exc
    return Response(status_code=204)


@router.put("/{blueprint_id}/project", response_model=BlueprintSummary)
def move_to_project(blueprint_id: NodeId, body: ProjectMove):
    store = blueprint_runner().store
    revision = _revision(blueprint_id)
    _project_row(body.project_id)
    store.assign(blueprint_id, body.project_id)
    return BlueprintSummary(id=revision.id, revision=revision.revision, updated_at=revision.updated_at,
                            name=revision.blueprint.name, project_id=body.project_id)


@router.get("/connections")
def blueprint_connections():
    """Every saved blueprint and every Run blueprint or For each step between them (latest revisions)."""
    return connection_map(blueprint_runner().store)


class ChildPin(BaseModel):
    model_config = ConfigDict(extra="forbid")
    blueprint_id: Annotated[str, StringConstraints(pattern=r"^[A-Za-z0-9_-]{1,64}$")]
    revision: Annotated[int, Field(ge=1, le=SQLITE_MAX_INTEGER)]


@router.put("/{blueprint_id}/nodes/{node_id}/child", response_model=Revision, response_model_exclude_none=True)
def repin_child(blueprint_id: NodeId, node_id: NodeId, body: ChildPin,
                expected_revision: Annotated[int, Query(ge=1, le=SQLITE_MAX_INTEGER)]):
    """Point one Workflow step at another child revision (re-pin) or another blueprint (replace), saved as a
    new revision of the calling blueprint."""
    store = blueprint_runner().store
    try:
        updated = repin(store, blueprint_id, expected_revision, node_id, body.blueprint_id, body.revision)
        saved = store.save(updated, blueprint_id, expected_revision=expected_revision)
    except RepinUnchanged:
        return _revision(blueprint_id, expected_revision)
    except Problems as exc:
        raise _invalid(exc) from exc
    except RevisionConflict as exc:
        raise HTTPException(409, detail=str(exc)) from exc
    if saved is None:
        raise HTTPException(404, detail="Blueprint not found")
    return saved


@router.post("/examples")
def seed_examples():
    """Save the bundled examples once per data folder (an example deleted later is not brought back)."""
    runner = blueprint_runner()
    workspace = Path(app_home()).absolute() / "tool-workspace"
    try:
        saved = examples.seed(runner.store, runner.resolver.models, workspace)
    except (ValueError, OSError) as exc:
        raise HTTPException(500, detail=f"The examples could not be saved: {exc}") from exc
    return {"saved": saved}


@router.get("/evaluations/{evaluation_id}")
def get_evaluation(evaluation_id: RegistryId):
    report = blueprint_runner().store.evaluation(evaluation_id)
    if report is None:
        raise HTTPException(404, detail="Evaluation not found")
    return _report_view(report)


@router.post("/evaluations/{evaluation_id}/cancel", status_code=204)
def cancel_evaluation(evaluation_id: RegistryId):
    if not blueprint_runner().cancel_evaluation(evaluation_id):
        raise HTTPException(404, detail="This evaluation is not running")
    return Response(status_code=204)


def _report_view(record: str) -> dict:
    report = EvaluationReport.model_validate_json(record)
    return {**report.model_dump(mode="json"), "pass_rate": report.pass_rate}


@router.get("/{blueprint_id}/evaluation-cases", response_model=EvalCases)
def get_cases(blueprint_id: NodeId):
    _revision(blueprint_id, None)
    saved = blueprint_runner().store.cases(blueprint_id)
    return EvalCases.model_validate_json(saved) if saved else EvalCases(cases=[])


@router.put("/{blueprint_id}/evaluation-cases", response_model=EvalCases)
def put_cases(blueprint_id: NodeId, body: EvalCases):
    revision = _revision(blueprint_id, None)
    try:
        check_cases(revision.blueprint, body.cases)
    except Problems as exc:
        raise _invalid(exc) from exc
    blueprint_runner().store.put_cases(blueprint_id, body.model_dump_json())
    return body


@router.get("/{blueprint_id}/evaluations")
def list_evaluations(blueprint_id: NodeId):
    return [_report_view(record) for record in blueprint_runner().store.evaluations(blueprint_id)]


@router.post("/{blueprint_id}/evaluations", status_code=202)
def start_evaluation(blueprint_id: NodeId, body: EvaluationStart):
    runner = blueprint_runner()
    revision = _revision(blueprint_id, body.revision)
    saved = runner.store.cases(blueprint_id)
    cases = EvalCases.model_validate_json(saved).cases if saved else []
    try:
        report = runner.evaluate(revision, cases)
    except Problems as exc:
        raise _invalid(exc) from exc
    except RunnerUnavailable as exc:
        raise HTTPException(503, detail=str(exc)) from exc
    return {**report.model_dump(mode="json"), "pass_rate": report.pass_rate}


@router.get("/{blueprint_id}", response_model=Revision, response_model_exclude_none=True)
def get_blueprint(blueprint_id: str, revision: RevisionQuery = None):
    return _revision(blueprint_id, revision)


@router.put("/{blueprint_id}", response_model=Revision, response_model_exclude_none=True)
def update_blueprint(blueprint_id: NodeId, body: Blueprint,
                     expected_revision: Annotated[int | None, Query(ge=0, le=SQLITE_MAX_INTEGER)] = None,
                     project_id: ProjectQuery = None):
    _check_project(project_id)  # Used only when this save creates the blueprint.
    try:
        graph_for(body)
    except Problems as exc:
        raise _invalid(exc) from exc
    try:
        if expected_revision == 0 and not re.fullmatch(r"[a-f0-9]{32}", blueprint_id):
            raise HTTPException(422, detail="A new blueprint ID must contain 32 hexadecimal characters")
        saved = blueprint_runner().store.save(body, blueprint_id, expected_revision=expected_revision,
                                              project_id=project_id)
    except RevisionConflict as exc:
        raise HTTPException(409, detail=str(exc)) from exc
    if saved is None:
        raise HTTPException(404, detail="Blueprint not found")
    return saved


@router.delete("/{blueprint_id}", status_code=204)
def delete_blueprint(blueprint_id: NodeId, expected_revision: Annotated[int, Query(ge=1, le=SQLITE_MAX_INTEGER)]):
    runner = blueprint_runner()
    try:
        # Its trigger goes too; the lock keeps a trigger check from writing it back.
        with runner.scheduler.lock:
            deleted = runner.store.delete(blueprint_id, expected_revision)
        if not deleted:
            raise HTTPException(404, detail="Blueprint not found")
    except RevisionConflict as exc:
        raise HTTPException(409, detail=str(exc)) from exc
    return Response(status_code=204)


@router.get("/{blueprint_id}/export", response_model=Blueprint, response_model_exclude_none=True)
def export_blueprint(blueprint_id: str, revision: RevisionQuery = None):
    return _revision(blueprint_id, revision).blueprint


def _trigger_view(trigger: Trigger) -> dict:
    return trigger.model_dump(mode="json", exclude={"seen", "settling"})


@router.get("/{blueprint_id}/trigger")
def get_trigger(blueprint_id: NodeId):
    record = blueprint_runner().store.trigger(blueprint_id)
    if record is None:
        raise HTTPException(404, detail="This blueprint has no trigger")
    return _trigger_view(Trigger.model_validate_json(record))


@router.put("/{blueprint_id}/trigger")
def put_trigger(blueprint_id: NodeId, body: TriggerSettings, request: Request):
    # A trigger runs without a person and can carry standing approvals, so it needs the desktop's credential.
    require_tool_auth(request)
    runner = blueprint_runner()
    revision = _revision(blueprint_id, None)
    if not body.enabled:
        # Turning a trigger off must work while its folders are missing, so nothing is resolved again.
        with runner.scheduler.lock:
            record = runner.store.trigger(blueprint_id)
            trigger = Trigger.model_validate_json(record) if record else None
            if trigger is not None and trigger.settings.model_copy(update={"enabled": False}) == body:
                trigger.settings = body
                runner.store.put_trigger(blueprint_id, trigger.model_dump_json())
                return _trigger_view(trigger)
    try:
        default_directory = runner.project_folder(blueprint_id)
    except ProjectFolderMissing as exc:
        raise HTTPException(409, detail=str(exc)) from exc
    with runner.scheduler.lock:
        previous = runner.store.trigger(blueprint_id)
        try:
            trigger = resolve_trigger(blueprint_id, body, graph_for(revision.blueprint), default_directory,
                                      Trigger.model_validate_json(previous) if previous else None,
                                      runner.store.project_of(blueprint_id))
        except Problems as exc:
            raise _invalid(exc) from exc
        runner.store.put_trigger(blueprint_id, trigger.model_dump_json())
    return _trigger_view(trigger)


@router.delete("/{blueprint_id}/trigger", status_code=204)
def delete_trigger(blueprint_id: NodeId, request: Request):
    require_tool_auth(request)
    runner = blueprint_runner()
    with runner.scheduler.lock:
        removed = runner.store.delete_trigger(blueprint_id)
    if not removed:
        raise HTTPException(404, detail="This blueprint has no trigger")
    return Response(status_code=204)


@router.post("/{blueprint_id}/runs", response_model=RunSummary, status_code=202)
def start_run(blueprint_id: str, body: RunRequest, request: Request, surface: RunSurface = "blueprints"):
    revision = _revision(blueprint_id, body.revision)
    if body.mode == "local" and any(_acts_outside(node) for node in revision.blueprint.nodes):
        require_tool_auth(request)
    try:
        return blueprint_runner().start(revision, body, surface=surface)
    except Problems as exc:
        raise _invalid(exc) from exc
    except ProjectFolderMissing as exc:
        raise HTTPException(409, detail=str(exc)) from exc
    except RunnerUnavailable as exc:
        raise HTTPException(503, detail=str(exc)) from exc


@router.post("/{blueprint_id}/node-tests", response_model=RunSummary, status_code=202)
def test_blueprint_node(blueprint_id: NodeId, body: NodeTestRequest, request: Request):
    if _acts_outside(body.node):
        require_tool_auth(request)
    runner = blueprint_runner()
    saved = runner.store.revision(blueprint_id)
    revision = (saved.revision if saved and saved.blueprint.name == body.name
                and body.node in saved.blueprint.nodes else 0)
    try:
        return runner.test_node(blueprint_id, revision, body)
    except Problems as exc:
        raise _invalid(exc) from exc
    except ProjectFolderMissing as exc:
        raise HTTPException(409, detail=str(exc)) from exc
    except RunnerUnavailable as exc:
        raise HTTPException(503, detail=str(exc)) from exc


@router.post("/{blueprint_id}/nodes/{node_id}/training", response_model=TrainingJob, status_code=202)
def train_node(blueprint_id: str, node_id: str, body: NodeTrainingRequest):
    revision = _revision(blueprint_id, body.revision)
    node = _generation_node(revision, node_id)
    try:
        return start_node_training(blueprint_runner().resolver, _get_manager(), revision, node, body)
    except Problems as exc:
        raise _invalid(exc) from exc
    except (ValueError, OSError, ImportError) as exc:
        raise HTTPException(422, detail=str(exc)) from exc
    except RuntimeError as exc:
        raise HTTPException(503, detail=str(exc)) from exc


@router.put("/{blueprint_id}/nodes/{node_id}/adapter", response_model=Revision, response_model_exclude_none=True)
def bind_node_adapter(blueprint_id: str, node_id: str, body: NodeAdapterRequest):
    revision = _revision(blueprint_id)
    if revision.revision != body.revision:
        raise HTTPException(409, detail="The blueprint was edited. Reload its latest revision and retry.")
    node = _generation_node(revision, node_id)
    if "adapter" not in node.inputs and any(
        edge.target.node == node_id and edge.target.port == "adapter" for edge in revision.blueprint.edges
    ):
        raise HTTPException(409, detail="Select the adapter on the connected Adapter node")
    adapter_id = body.adapter_id
    if body.training_job_id:
        job = _get_manager().get(body.training_job_id)
        if job is None:
            raise HTTPException(404, detail="Training job not found")
        origin = job.config.get("blueprint_node") or {}
        if origin.get("blueprint_id") != blueprint_id or origin.get("node_id") != node_id:
            raise HTTPException(422, detail="Training job belongs to a different Blueprint node")
        if job.status != "done" or not job.adapter_id:
            raise HTTPException(409, detail="Training job has no completed adapter")
        original = _generation_node(_revision(blueprint_id, origin["revision"]), node_id)
        contract = ("kind", "inputs", "outputs", "response", "system_prompt")
        if any(getattr(original, field) != getattr(node, field) for field in contract):
            raise HTTPException(409, detail="Node contract changed after training was queued")
        adapter_id = job.adapter_id

    runner = blueprint_runner()
    try:
        model = runner.resolver.model(node.binding.model_id)
        adapter = runner.resolver.adapter(adapter_id)
        runner.resolver.check_compatible(adapter, model)
        check_adapter(read_checkpoint(model), adapter)
        node.binding.adapter_id = adapter_id
        return runner.store.save(revision.blueprint, blueprint_id, expected_revision=body.revision)
    except RevisionConflict as exc:
        raise HTTPException(409, detail=str(exc)) from exc
    except (ValueError, OSError, ImportError) as exc:
        raise HTTPException(422, detail=str(exc)) from exc

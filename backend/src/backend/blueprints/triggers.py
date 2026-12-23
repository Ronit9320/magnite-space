"""Start a blueprint on a schedule or when new files settle in a watched folder.

A trigger is saved beside a blueprint, not in its graph, and always runs the latest revision. It only runs
while the backend runs; a schedule missed while the app was closed runs once at the next start-up. Runs
it starts carry its standing approvals (read the watched folder, write in one output folder), which the
broker applies to exactly those actions; anything else waits for a person.
"""

from __future__ import annotations

from datetime import datetime, time as dtime, timedelta, timezone
from pathlib import Path
import logging
import threading
from typing import Annotated, Literal

from pydantic import BaseModel, Field, StringConstraints, model_validator

from backend.blueprints.schemas import (
    Contract, Issue, NodeId, Problems, RunRequest, StandingApproval, Text, Value,
)

logger = logging.getLogger(__name__)

TICK_S = 15
WATCH_LIMIT = 10_000
Clock = Annotated[str, StringConstraints(pattern=r"^([01][0-9]|2[0-3]):[0-5][0-9]$")]


class ProjectFolderMissing(Exception):
    """The run's project folder was moved or deleted outside the app (not an OSError: it is not wrapped)."""


class Schedule(Contract):
    daily_at: Clock | None = None
    every_minutes: Annotated[int, Field(ge=5, le=1440)] | None = None

    @model_validator(mode="after")
    def one(self):
        if (self.daily_at is None) == (self.every_minutes is None):
            raise ValueError("Choose a daily time or a number of minutes")
        return self


class Watch(Contract):
    folder: Annotated[Text, Field(min_length=1, max_length=4096)]
    pattern: Annotated[Text, Field(min_length=1, max_length=256)] = "*"
    settle_s: Annotated[int, Field(ge=1, le=3600)] = 30


class TriggerSettings(Contract):
    kind: Literal["schedule", "folder"]
    enabled: bool = True
    schedule: Schedule | None = None
    watch: Watch | None = None
    # Folder: the Input that receives the watched folder's path, and the one that receives the new names.
    folder_input: NodeId | None = None
    names_input: NodeId | None = None
    # Values for every other Input.
    inputs: dict[NodeId, Value] = Field(default_factory=dict, max_length=64)
    working_directory: Annotated[Text, Field(min_length=1, max_length=4096)] | None = None
    # Standing approvals: read exactly the watched folder; write files directly inside this folder.
    allow_read: bool = False
    allow_write_in: Annotated[Text, Field(min_length=1, max_length=4096)] | None = None

    @model_validator(mode="after")
    def matches_kind(self):
        if self.kind == "schedule" and (self.schedule is None or self.watch is not None):
            raise ValueError("A schedule trigger needs a schedule")
        if self.kind == "folder" and (self.watch is None or self.schedule is not None or self.folder_input is None):
            raise ValueError("A folder trigger needs a folder and the Input that receives it")
        if self.kind == "schedule" and (self.allow_read or self.names_input is not None):
            raise ValueError("Only folder triggers read a watched folder")
        return self


class Trigger(BaseModel):
    blueprint_id: str
    settings: TriggerSettings
    created_at: datetime
    # Resolved when saved.
    folder: str | None = None
    working_directory: str
    project_id: str | None = None  # The workflow's project when saved.
    standing: list[StandingApproval] = Field(default_factory=list)
    last_run_at: datetime | None = None
    last_run_id: str | None = None
    last_error: str | None = None
    # Folder watch: files already handled (name -> [size, mtime_ns]) and files still settling
    # (name -> [size, mtime_ns, first seen with that size and time]).
    seen: dict[str, list[int]] = Field(default_factory=dict)
    settling: dict[str, list[int]] = Field(default_factory=dict)


def _listing(folder: Path, pattern: str) -> dict[str, list[int]]:
    found = {}
    for path in folder.glob(pattern):
        if path.is_file() and folder in path.resolve().parents:
            info = path.stat()
            found[path.relative_to(folder).as_posix()] = [info.st_size, info.st_mtime_ns]
            if len(found) > WATCH_LIMIT:
                raise ValueError(f"More than {WATCH_LIMIT} files match the watched pattern")
    return found


def _places(settings: TriggerSettings, directory: Path) -> tuple[Path | None, list[StandingApproval]]:
    """The watched folder and the standing approvals, resolved from the folder runs work in."""
    from backend.tooling.actions import _resolve_path

    folder = None
    standing = []
    try:
        if settings.watch is not None:
            folder = _resolve_path(settings.watch.folder, directory)
            if not folder.is_dir():
                raise ValueError("The watched folder does not exist")
            if settings.allow_read:
                standing.append(StandingApproval(kind="read-files", folder=str(folder)))
        if settings.allow_write_in is not None:
            output = _resolve_path(settings.allow_write_in, directory)
            if not output.is_dir():
                raise ValueError("The output folder does not exist")
            if folder is not None and (output == folder or folder in output.parents):
                # Results written there would start new runs and could replace the files being watched.
                raise ValueError("Choose an output folder outside the watched folder")
            standing.append(StandingApproval(kind="write", folder=str(output)))
    except (ValueError, OSError) as exc:
        raise Problems([Issue(code="invalid_trigger", path="watch.folder" if folder is None else "allow_write_in",
                              message=str(exc))]) from exc
    return folder, standing


def resolve(blueprint_id: str, settings: TriggerSettings, graph, default_directory: Path, previous=None,
            project_id: str | None = None) -> Trigger:
    """Check a trigger against the blueprint's Inputs and resolve its folders; raise Problems on mistakes."""
    from backend.tooling.actions import resolve_directory

    issues = []
    inputs = {node.id: node for node in graph.nodes.values() if node.kind == "input"}
    filled = set(settings.inputs)
    for key, path in ((settings.folder_input, "folder_input"), (settings.names_input, "names_input")):
        if key is not None:
            if key not in inputs:
                issues.append(Issue(code="invalid_trigger", path=path, message=f"'{key}' is not an Input"))
            filled.add(key)
    for key in sorted(set(inputs) - filled):
        issues.append(Issue(code="invalid_trigger", path=f"inputs.{key}", node_id=key,
                            message=f"Give a value for the Input '{inputs[key].name or key}'"))
    for key in sorted(set(settings.inputs) - set(inputs)):
        issues.append(Issue(code="invalid_trigger", path=f"inputs.{key}", message=f"'{key}' is not an Input"))
    if settings.folder_input and settings.folder_input in inputs \
            and inputs[settings.folder_input].outputs["value"].type != "string":
        issues.append(Issue(code="invalid_trigger", path="folder_input", message="The folder Input must take text"))
    if settings.names_input and settings.names_input in inputs \
            and inputs[settings.names_input].outputs["value"].type != "array":
        issues.append(Issue(code="invalid_trigger", path="names_input", message="The new-files Input must take a list"))
    if issues:
        raise Problems(issues)
    try:
        if settings.working_directory is None:
            default_directory.mkdir(parents=True, exist_ok=True)
        directory = resolve_directory(settings.working_directory or str(default_directory))
    except (ValueError, OSError) as exc:
        raise Problems([Issue(code="invalid_trigger", path="working_directory", message=str(exc))]) from exc
    folder, standing = _places(settings, directory)
    trigger = Trigger(blueprint_id=blueprint_id, settings=settings, working_directory=str(directory),
                      project_id=project_id, folder=str(folder) if folder else None, standing=standing,
                      created_at=previous.created_at if previous else datetime.now(timezone.utc))
    if previous is not None:
        trigger.last_run_at, trigger.last_run_id = previous.last_run_at, previous.last_run_id
    if folder is not None:
        # Files already in the folder are not new: only files that arrive after saving start a run.
        same = previous is not None and previous.folder == trigger.folder \
            and previous.settings.watch.pattern == settings.watch.pattern
        trigger.seen = previous.seen if same else _listing(folder, settings.watch.pattern)
    return trigger


def follow_project(trigger: Trigger, default_directory: Path, project_id: str | None) -> None:
    """Point a trigger without its own working folder at its project's folder as it is now, which may have
    been relocated since the trigger was saved. Handled files stay handled. A workflow moved to another
    project never takes its standing approvals or its watch to that project's files unasked."""
    from backend.tooling.actions import resolve_directory

    if trigger.settings.working_directory is not None:
        return
    directory = str(resolve_directory(str(default_directory)))
    if directory == trigger.working_directory:
        return
    folder, standing = _places(trigger.settings, Path(directory))
    folder = str(folder) if folder else None
    if project_id != trigger.project_id and (folder, standing) != (trigger.folder, trigger.standing):
        raise ValueError("This workflow moved to another project. Open its schedule and save it again to use "
                         "that project's folders.")
    trigger.working_directory, trigger.folder, trigger.standing = directory, folder, standing
    trigger.project_id = project_id


def due(trigger: Trigger, at: datetime) -> bool:
    """Whether a schedule trigger should run now. A daily time missed while closed runs once."""
    schedule = trigger.settings.schedule
    last = trigger.last_run_at or trigger.created_at
    if schedule.every_minutes is not None:
        return at - last >= timedelta(minutes=schedule.every_minutes)
    hour, minute = map(int, schedule.daily_at.split(":"))
    local_day = at.astimezone().date()
    # A naive local time converts with the system's rules for that date, so DST changes move with it.
    for back in (0, 1):
        latest = datetime.combine(local_day - timedelta(days=back), dtime(hour, minute)).astimezone()
        if latest <= at:
            return last < latest
    return False


def new_files(trigger: Trigger, at: datetime) -> tuple[list[str], dict]:
    """Update the watch state; return the names that have settled since they were last seen, and the
    listing they came from. A folder that is missing (an unmounted drive) keeps its state."""
    folder = Path(trigger.folder)
    if not folder.is_dir():
        raise ValueError("The watched folder is not available")
    listing = _listing(folder, trigger.settings.watch.pattern)
    stamp = int(at.timestamp())
    ready = []
    settling = {}
    for name, (size, mtime) in listing.items():
        if trigger.seen.get(name) == [size, mtime]:
            continue
        earlier = trigger.settling.get(name)
        if earlier is None or earlier[:2] != [size, mtime]:
            settling[name] = [size, mtime, stamp]
        elif stamp - earlier[2] >= trigger.settings.watch.settle_s:
            ready.append(name)
        else:
            settling[name] = earlier
    trigger.settling = settling
    # Forget removed files, so a file that comes back counts as new.
    trigger.seen = {name: value for name, value in trigger.seen.items() if name in listing}
    return sorted(ready), listing


def request_for(trigger: Trigger, names: list[str] | None) -> RunRequest:
    inputs = dict(trigger.settings.inputs)
    if trigger.settings.folder_input is not None:
        inputs[trigger.settings.folder_input] = trigger.folder
    if trigger.settings.names_input is not None:
        inputs[trigger.settings.names_input] = names or []
    return RunRequest(mode="local", inputs=inputs, working_directory=trigger.working_directory)


class Scheduler:
    """Checks every trigger every TICK_S seconds on its own thread while the runner is open."""

    def __init__(self, runner):
        self.runner = runner
        self._stop = threading.Event()
        self._thread: threading.Thread | None = None
        self.lock = threading.Lock()

    def start(self) -> None:
        self._thread = threading.Thread(target=self._loop, name="blueprint-triggers", daemon=True)
        self._thread.start()

    def stop(self) -> None:
        self._stop.set()
        if self._thread is not None:
            self._thread.join(timeout=5)

    def _loop(self) -> None:
        # The first check comes one tick after start-up, once the rest of the backend is ready.
        while not self._stop.wait(TICK_S):
            try:
                self.tick(datetime.now(timezone.utc))
            except Exception:
                logger.exception("Blueprint trigger check failed")

    def _follow(self, trigger: Trigger) -> None:
        if trigger.settings.working_directory is None:
            follow_project(trigger, self.runner.project_folder(trigger.blueprint_id),
                           self.runner.store.project_of(trigger.blueprint_id))

    def tick(self, at: datetime) -> list[str]:
        """Start every due trigger once; returns the run ids started. Saving or removing a trigger takes the
        same lock, so a check never writes back settings that changed while it ran."""
        started = []
        with self.lock:
            for record in self.runner.store.triggers():
                try:
                    trigger = Trigger.model_validate_json(record)
                except ValueError:
                    logger.exception("Skipping an unreadable Blueprint trigger")
                    continue
                if self.runner.store.revision(trigger.blueprint_id) is None:
                    self.runner.store.delete_trigger(trigger.blueprint_id)
                    continue
                if not trigger.settings.enabled:
                    continue
                if trigger.last_run_id and self.runner.is_active(trigger.last_run_id):
                    continue  # One run at a time per trigger; new files wait for the next check.
                names = None
                try:
                    if trigger.settings.kind == "schedule":
                        if not due(trigger, at):
                            continue
                        self._follow(trigger)
                    else:
                        self._follow(trigger)
                        names, listing = new_files(trigger, at)
                        if not names:
                            self.runner.store.put_trigger(trigger.blueprint_id, trigger.model_dump_json())
                            continue
                    run = self.runner.start_triggered(trigger, request_for(trigger, names))
                    trigger.last_run_id, trigger.last_error = run.id, None
                    started.append(run.id)
                    for name in names or ():
                        trigger.seen[name] = listing[name]
                except Problems as exc:
                    trigger.last_error = exc.issues[0].message
                except (ValueError, OSError, RuntimeError, ProjectFolderMissing) as exc:
                    trigger.last_error = str(exc) or "The trigger could not start a run"
                trigger.last_run_at = at
                self.runner.store.put_trigger(trigger.blueprint_id, trigger.model_dump_json())
        return started


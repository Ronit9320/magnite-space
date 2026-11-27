"""Validate an exact local action and dispatch it after the broker claims approval."""

from __future__ import annotations

from dataclasses import dataclass
from datetime import datetime, timezone
import os
from pathlib import Path
import shutil
import signal
import stat
import subprocess
from threading import Event, Thread
from time import monotonic
from typing import Annotated, Literal
from urllib.parse import urlsplit

from pydantic import AfterValidator, BaseModel, ConfigDict, Field, TypeAdapter

from backend.textcheck import ensure_utf8


def _argument(value: str) -> str:
    ensure_utf8(value, "Tool argument")
    if any(ord(ch) < 32 or ord(ch) == 127 for ch in value):
        raise ValueError("Tool arguments must be single-line text")
    return value


Argument = Annotated[str, Field(max_length=4096), AfterValidator(_argument)]
Target = Annotated[Argument, Field(min_length=1)]


class OpenAction(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, frozen=True)
    action: Literal["open"]
    target: Target


class ReadAction(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, frozen=True)
    action: Literal["read"]
    target: Target


class CommandAction(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, frozen=True)
    action: Literal["command"]
    executable: Target
    arguments: list[Argument] = Field(max_length=32)
    # Seconds before the command is stopped. Tool mode keeps the 30 s default; Run command steps set it.
    timeout: Annotated[int, Field(ge=1, le=600)] = 30


class ReadFilesAction(BaseModel):
    """Read the text of every file in one folder that matches a pattern, after one approval."""
    model_config = ConfigDict(extra="forbid", strict=True, frozen=True)
    action: Literal["read-files"]
    target: Target
    pattern: Annotated[Argument, Field(min_length=1, max_length=256)] = "*"
    limit: Annotated[int, Field(ge=1, le=1000)] = 200
    # Read only these names (paths relative to the folder) among the matches; None reads every match.
    names: list[Annotated[Argument, Field(min_length=1, max_length=1024)]] | None = Field(default=None, max_length=1000)


class TrainAction(BaseModel):
    """Queue a LoRA training job. Training takes the GPU for a long time, so a person approves it."""
    model_config = ConfigDict(extra="forbid", strict=True, frozen=True)
    action: Literal["train"]
    dataset_id: Target
    # A registered model id; the server resolves the checkpoint it names, so the card shows what is trained.
    model_id: Target
    epochs: Annotated[int, Field(ge=1, le=100)] = 3
    rank: Annotated[int, Field(ge=1, le=512)] = 8
    learning_rate: Annotated[float, Field(gt=0, le=1)] = 2e-4
    name: Annotated[str, Field(max_length=200)] = ""


class TrainingHooks:
    """Set by the backend at start-up: how to look up a dataset and how to queue a job."""
    dataset = None   # dataset_id -> record with .name and .rows, or None
    model = None     # model_id -> checkpoint folder (str); raises ValueError for a missing or GGUF model
    start = None     # (TrainAction, checkpoint folder) -> job with .id and .name


WRITE_LIMIT = 16 * 1024**2


class WriteAction(BaseModel):
    """Write text to one file. An existing file is replaced only when overwrite is set."""
    model_config = ConfigDict(extra="forbid", strict=True, frozen=True)
    action: Literal["write"]
    target: Target
    content: str
    overwrite: bool = False
    # When the file exists and overwrite is off: save beside it as "name (2).ext" instead of failing.
    keep_both: bool = False


PROPOSAL = TypeAdapter(Annotated[OpenAction | ReadAction | CommandAction | ReadFilesAction | WriteAction
                                 | TrainAction,
                                 Field(discriminator="action")])


@dataclass(frozen=True)
class PathIdentity:
    path: Path
    identity: tuple[int, ...]

    @classmethod
    def read(cls, path: Path):
        info = path.stat()
        stable = (info.st_dev, info.st_ino, info.st_mode)
        if path.is_file():
            stable += (info.st_size, info.st_mtime_ns)
        return cls(path, stable)

    def verify(self) -> None:
        if self.path.resolve(strict=True) != self.path or PathIdentity.read(self.path) != self:
            raise ValueError("An approved path changed before dispatch")


@dataclass(frozen=True)
class PreparedAction:
    action: Literal["open", "read", "command", "read-files", "write", "train"]
    target: str
    arguments: tuple[str, ...]
    directory: Path
    paths: tuple[PathIdentity, ...]
    pattern: str = ""
    # Read files: each file's resolved path (what is read) and its name relative to the folder.
    files: tuple[Path, ...] = ()
    names: tuple[str, ...] = ()
    content: str | None = None
    overwrite: bool = False
    # Write: the file this replaces ({bytes, modified}), or the name it would have taken (keep both).
    replaces: dict | None = None
    renamed_from: str | None = None
    timeout: int = 30
    train: TrainAction | None = None
    train_rows: int = 0
    dataset_name: str = ""

    def display(self) -> dict:
        if self.action == "train":
            return {"action": "train", "dataset": self.dataset_name, "dataset_id": self.target,
                    "rows": self.train_rows, "base_model": self.train.model_id, "checkpoint": self.content,
                    "epochs": self.train.epochs,
                    "rank": self.train.rank, "learning_rate": self.train.learning_rate, "name": self.train.name}
        if self.action in ("open", "read"):
            return {"action": self.action, "target": self.target}
        if self.action == "read-files":
            return {"action": "read-files", "target": self.target, "pattern": self.pattern,
                    "files": len(self.files), "sample": list(self.names[:5])}
        if self.action == "write":
            shown = {"action": "write", "target": self.target, "bytes": len(self.content.encode("utf-8")),
                     "preview": self.content[:400], "overwrite": self.overwrite}
            if self.replaces is not None:
                shown["replaces"] = self.replaces
            if self.renamed_from is not None:
                shown["renamed_from"] = self.renamed_from
            return shown
        return {"action": "command", "executable": self.target, "arguments": list(self.arguments),
                "working_directory": str(self.directory), "timeout_s": self.timeout}


def resolve_directory(value: str) -> Path:
    path = Path(_argument(value)).expanduser()
    if not path.is_absolute():
        raise ValueError("Working directory must be absolute")
    path = path.resolve(strict=True)
    if not path.is_dir():
        raise ValueError("Working directory must be an existing folder")
    return path


def _resolve_path(value: str, directory: Path) -> Path:
    return (directory / Path(value).expanduser()).resolve(strict=True)


# Stop scanning a folder once this many files match, so a broad pattern cannot stall the worker.
MATCH_SCAN_LIMIT = 10_000


def _prepare_read_files(action: ReadFilesAction, directory: Path) -> PreparedAction:
    folder = _resolve_path(action.target, directory)
    if not folder.is_dir():
        raise ValueError("Read files requires a folder")
    if Path(action.pattern).is_absolute() or ".." in Path(action.pattern).parts:
        raise ValueError("The file pattern must stay inside the folder")
    matches: dict[str, Path] = {}
    wanted = set(action.names) if action.names is not None else None
    for path in folder.glob(action.pattern):
        if not path.is_file():
            continue
        if wanted is not None and path.relative_to(folder).as_posix() not in wanted:
            continue
        resolved = path.resolve()
        # A link that leads outside the approved folder is left out: the person approved this folder only.
        if folder not in resolved.parents:
            continue
        matches[path.relative_to(folder).as_posix()] = resolved
        if len(matches) > MATCH_SCAN_LIMIT:
            raise ValueError(f"More than {MATCH_SCAN_LIMIT} files match '{action.pattern}'; "
                             f"the limit is {action.limit}")
    if wanted is not None and (missing := sorted(wanted - matches.keys())):
        # A requested file that is gone or does not match must not pass silently as "nothing to read".
        shown = ", ".join(missing[:5]) + (f" and {len(missing) - 5} more" if len(missing) > 5 else "")
        raise ValueError(f"Not in the folder or not matching '{action.pattern}': {shown}")
    if len(matches) > action.limit:
        raise ValueError(f"{len(matches)} files match '{action.pattern}'; the limit is {action.limit}")
    names = tuple(sorted(matches))
    files = tuple(matches[name] for name in names)
    paths = (PathIdentity.read(folder),) + tuple(PathIdentity.read(path) for path in files)
    return PreparedAction("read-files", str(folder), (), directory, paths, pattern=action.pattern,
                          files=files, names=names)


def _prepare_write(action: WriteAction, directory: Path) -> PreparedAction:
    ensure_utf8(action.content, "File content")
    if len(action.content.encode("utf-8")) > WRITE_LIMIT:
        raise ValueError("Written content is limited to 16 MiB")
    raw = Path(action.target).expanduser()
    try:
        parent = _resolve_path(str(raw.parent), directory)
    except FileNotFoundError as exc:
        raise ValueError("Write requires an existing folder") from exc
    if not parent.is_dir() or raw.name in ("", ".", ".."):
        raise ValueError("Write requires a file name in an existing folder")
    target = parent / raw.name
    paths = (PathIdentity.read(parent),)
    replaces = renamed_from = None
    exists = lambda path: path.exists() or path.is_symlink()  # noqa: E731
    if exists(target) and not action.overwrite and action.keep_both:
        renamed_from = target.name
        stem, suffix = target.stem, target.suffix
        number = 2
        while exists(parent / f"{stem} ({number}){suffix}"):
            number += 1
        target = parent / f"{stem} ({number}){suffix}"
    if exists(target):
        if not action.overwrite:
            raise ValueError(f"'{target.name}' already exists. Turn on Overwrite to replace it, choose Keep both, "
                             "or write to another name.")
        if target.is_symlink() or not target.is_file():
            raise ValueError("Write can only replace a regular file")
        info = target.stat()
        replaces = {"bytes": info.st_size,
                    "modified": datetime.fromtimestamp(info.st_mtime, timezone.utc).isoformat(timespec="seconds")}
        paths += (PathIdentity.read(target),)
    return PreparedAction("write", str(target), (), directory, paths, content=action.content,
                          overwrite=action.overwrite, replaces=replaces, renamed_from=renamed_from)


def _prepare_train(action: TrainAction, directory: Path) -> PreparedAction:
    if TrainingHooks.dataset is None or TrainingHooks.start is None or TrainingHooks.model is None:
        raise ValueError("Training is unavailable in this build")
    checkpoint = TrainingHooks.model(action.model_id)
    record = TrainingHooks.dataset(action.dataset_id)
    if record is None:
        raise ValueError(f"Training dataset '{action.dataset_id}' does not exist")
    if record.rows < 1:
        raise ValueError("The training dataset has no rows")
    return PreparedAction("train", action.dataset_id, (), directory, (), train=action, train_rows=record.rows,
                          dataset_name=record.name, content=checkpoint)


def prepare(proposal, directory: Path) -> PreparedAction:
    action = PROPOSAL.validate_python(proposal)
    if isinstance(action, TrainAction):
        return _prepare_train(action, directory)
    if isinstance(action, ReadFilesAction):
        return _prepare_read_files(action, directory)
    if isinstance(action, WriteAction):
        return _prepare_write(action, directory)
    if isinstance(action, ReadAction):
        path = _resolve_path(action.target, directory)
        if not (path.is_file() or path.is_dir()):
            raise ValueError("Read requires a regular file or folder")
        return PreparedAction("read", str(path), (), directory, (PathIdentity.read(path),))
    if isinstance(action, OpenAction):
        value = action.target
        path = Path(value)
        if not path.is_absolute() and ":" in value.split("/", 1)[0]:
            parsed = urlsplit(value)
            if (parsed.scheme not in ("http", "https") or not parsed.hostname
                    or parsed.username is not None or parsed.password is not None
                    or any(ch.isspace() or ch == "\\" for ch in value)):
                raise ValueError("Open URLs must be HTTP(S) addresses without credentials")
            # Accessing port checks its syntax and range.
            parsed.port
            return PreparedAction("open", value, (), directory, ())
        path = _resolve_path(value, directory)
        if not (path.is_file() or path.is_dir()):
            raise ValueError("Open requires a regular file or folder")
        return PreparedAction("open", str(path), (), directory, (PathIdentity.read(path),))

    raw = Path(action.executable)
    if raw.name == action.executable:
        program = shutil.which(action.executable)
        if program is None:
            raise ValueError("Requested executable is unavailable")
        raw = Path(program).absolute()
    executable = _resolve_path(str(raw), directory)
    if not executable.is_file() or not os.access(executable, os.X_OK):
        raise ValueError("Command requires an executable file")
    if os.name == "nt" and executable.suffix.lower() != ".exe":
        raise ValueError("Commands on Windows require a native .exe")
    paths = (PathIdentity.read(executable), PathIdentity.read(directory))
    return PreparedAction("command", str(executable), tuple(action.arguments), directory, paths,
                          timeout=action.timeout)


def _kill_command(process: subprocess.Popen) -> None:
    if os.name != "nt":
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
    else:
        import psutil

        try:
            for child in psutil.Process(process.pid).children(recursive=True):
                try:
                    child.kill()
                except psutil.NoSuchProcess:
                    pass
        except psutil.NoSuchProcess:
            pass
        process.kill()
    process.wait(timeout=5)


OUTPUT_LIMIT = 16_000


@dataclass(frozen=True)
class ActionResult:
    outcome: str
    exit_code: int | None = None
    output: str | None = None
    # Structured results (Read files rows). Like output, never written to the audit record.
    data: list | dict | None = None


def _collect(stream, chunks: list[bytes]) -> None:
    """Keep the first and last parts of combined output and drain the rest."""
    head = tail = b""
    dropped = 0
    half = OUTPUT_LIMIT // 2
    while block := stream.read(8192):
        if len(head) < half:
            take = half - len(head)
            head, block = head + block[:take], block[take:]
        tail += block
        if len(tail) > half:
            dropped += len(tail) - half
            tail = tail[-half:]
    chunks.extend([head, tail, str(dropped).encode()])


def _decode(chunks: list[bytes]) -> str:
    if not chunks:
        return ""
    head, tail, dropped = chunks
    text = head.decode("utf-8", "replace")
    if int(dropped):
        text += f"\n[... {int(dropped)} bytes omitted ...]\n"
    return text + tail.decode("utf-8", "replace")


LIST_LIMIT = 500


def _read(path: Path) -> str:
    if path.is_dir():
        entries = sorted(path.iterdir(), key=lambda item: (not item.is_dir(), item.name.lower()))
        lines = [item.name + ("/" if item.is_dir() else f"  ({item.stat().st_size} bytes)")
                 for item in entries[:LIST_LIMIT]]
        if len(entries) > LIST_LIMIT:
            lines.append(f"[... {len(entries) - LIST_LIMIT} more entries ...]")
        return "\n".join(lines) or "(empty folder)"
    with path.open("rb") as handle:
        data = handle.read(OUTPUT_LIMIT + 1)
    if b"\0" in data[:4096]:
        return f"(binary file, {path.stat().st_size} bytes)"
    text = data[:OUTPUT_LIMIT].decode("utf-8", "replace")
    return text + (f"\n[... truncated at {OUTPUT_LIMIT} bytes ...]" if len(data) > OUTPUT_LIMIT else "")


# Half the 32 MiB run trace, so the rows can still pass on to the next step, which records them again.
READ_FILES_LIMIT = 8 * 1024**2
_EXTRACTED = ("pdf", "html", "htm")


def _read_files(action: PreparedAction, stop: Event) -> ActionResult:
    from backend.rag.chunking import extract_text

    rows, total = [], 0
    for path, name in zip(action.files, action.names):
        if stop.is_set():
            return ActionResult("cancelled")
        # Read the pinned, resolved file, never a link that may have been retargeted since approval.
        row = {"path": str(Path(action.target) / name), "name": name}
        with path.open("rb") as handle:
            head = handle.read(4096)
        suffix = path.suffix.lower().lstrip(".")
        if suffix in _EXTRACTED:
            # PDF and HTML go through the Knowledge extractors; other files keep their own text.
            try:
                row["text"] = extract_text(str(path), "html" if suffix == "htm" else suffix)
            except Exception as exc:  # A scanned, damaged or unsupported document is one row, not a failed step.
                row.update(text="", skipped="unreadable", error=str(exc) or type(exc).__name__)
        elif b"\0" in head:
            row.update(text="", skipped="binary")
        else:
            row["text"] = path.read_bytes().decode("utf-8", "replace")
        total += len(row["text"].encode("utf-8"))
        if total > READ_FILES_LIMIT:
            raise ValueError(f"The matching files hold more than {READ_FILES_LIMIT // 1024**2} MiB of text together")
        rows.append(row)
    return ActionResult("completed", output=f"Read {len(rows)} files", data=rows)


def _write(action: PreparedAction) -> ActionResult:
    target = Path(action.target)
    if not action.overwrite and (target.exists() or target.is_symlink()):
        raise ValueError("The file appeared after approval")
    data = action.content.encode("utf-8")
    import tempfile

    descriptor, name = tempfile.mkstemp(dir=target.parent, prefix=f".{target.name}.", suffix=".part")
    temporary = Path(name)
    try:
        with os.fdopen(descriptor, "wb") as handle:
            handle.write(data)
            handle.flush()
            os.fsync(handle.fileno())
        if action.overwrite and target.exists():
            os.chmod(temporary, stat.S_IMODE(target.stat().st_mode))  # A replaced file keeps its permissions.
            os.replace(temporary, target)
        else:
            os.chmod(temporary, 0o666 & ~_UMASK)
            # Never replace: a hard link fails if a file appeared since approval. Without hard links
            # (some removable drives), exclusive creation does the same.
            try:
                os.link(temporary, target)
            except FileExistsError as exc:
                raise ValueError("The file appeared after approval") from exc
            except OSError:
                _create_exclusively(target, data)
            temporary.unlink()
    except BaseException:
        temporary.unlink(missing_ok=True)  # Only the temp file this call created.
        raise
    return ActionResult("completed", output=f"Wrote {len(data)} bytes")


def _create_exclusively(target: Path, data: bytes) -> None:
    """Write a new file where hard links are unavailable, never replacing one and never leaving half of it."""
    try:
        handle = open(target, "xb")
    except FileExistsError as exc:
        raise ValueError("The file appeared after approval") from exc
    try:
        with handle:
            handle.write(data)
            handle.flush()
            os.fsync(handle.fileno())
    except BaseException:
        target.unlink(missing_ok=True)  # This call created it, so a partial file is ours to remove.
        raise


def _read_umask() -> int:
    # Read once at import, while the process is single-threaded: os.umask changes a process-wide setting.
    current = os.umask(0)
    os.umask(current)
    return current


_UMASK = _read_umask()


def execute(action: PreparedAction, stop: Event) -> ActionResult:
    """Dispatch an approved action. Command output goes only to the caller, not to audit records."""
    for identity in action.paths:
        identity.verify()
    if stop.is_set():
        return ActionResult("cancelled")
    if action.action == "read-files":
        return _read_files(action, stop)
    if action.action == "train":
        record = TrainingHooks.dataset(action.target)
        if record is None or record.rows != action.train_rows:
            # Rows added after approval were never shown to the person.
            raise ValueError("The training dataset changed after it was approved; run the step again")
        job = TrainingHooks.start(action.train, action.content)
        return ActionResult("completed", data={"job_id": job.id, "adapter_name": job.name})
    if action.action == "write":
        return _write(action)
    if action.action == "read":
        return ActionResult("completed", output=_read(Path(action.target)))
    if action.action == "open":
        if os.name == "nt":
            os.startfile(action.target)
        else:
            import sys

            launcher = shutil.which("open" if sys.platform == "darwin" else "xdg-open")
            if launcher is None:
                return ActionResult("handler_unavailable")
            # The normalized target starts with an absolute path or HTTP(S).
            process = subprocess.Popen([launcher, action.target], stdin=subprocess.DEVNULL,
                                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            try:
                if process.wait(timeout=0.5) != 0:
                    return ActionResult("nonzero_exit")
            except subprocess.TimeoutExpired:
                Thread(target=process.wait, name="desktop-opener", daemon=True).start()
        return ActionResult("dispatched")

    process = subprocess.Popen([action.target, *action.arguments], cwd=action.directory, shell=False,
                               stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               start_new_session=os.name != "nt")
    chunks: list[bytes] = []
    reader = Thread(target=_collect, args=(process.stdout, chunks), name="command-output", daemon=True)
    reader.start()
    deadline = monotonic() + action.timeout
    try:
        while (code := process.poll()) is None:
            if stop.wait(0.05):
                _kill_command(process)
                return ActionResult("cancelled")
            if monotonic() >= deadline:
                _kill_command(process)
                reader.join(timeout=2)
                return ActionResult("timed_out", output=_decode(chunks))
        reader.join(timeout=5)
        return ActionResult("completed" if code == 0 else "nonzero_exit", code, _decode(chunks))
    finally:
        reader.join(timeout=2)
        if not reader.is_alive():
            process.stdout.close()

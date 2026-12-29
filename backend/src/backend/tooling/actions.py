"""Validate an exact local action and dispatch it after the broker claims approval."""

from __future__ import annotations

import codecs
from collections import Counter
from contextlib import suppress
from dataclasses import dataclass, replace
from datetime import datetime, timezone
import os
from pathlib import Path
import shutil
import signal
import stat
import subprocess
import tempfile
from threading import Event, Thread
from time import monotonic
from typing import Annotated, Literal
import unicodedata
from urllib.parse import urlsplit

from pydantic import AfterValidator, BaseModel, ConfigDict, Field, TypeAdapter

from backend import hub_account
from backend.paths import app_home
from backend.textcheck import ensure_utf8


CONTENT_LIMIT = 16_000
# Characters that reorder text on screen, so a preview could read differently from the file.
_DIRECTION_OVERRIDES = {chr(code) for code in (*range(0x202A, 0x202F), *range(0x2066, 0x206A))}


_REASONS = {
    "not_found": "The file or folder does not exist",
    "folder_not_found": "Write requires an existing folder",
    "not_a_file": "The target is not a regular file",
    "protected_location": "Magnite's own data folder cannot be changed",
}


class Rejected(ValueError):
    """An action that cannot be offered for approval, with a short reason code.

    ``str()`` is a readable message; for ``invalid_request`` it is the original error's.
    """

    def __init__(self, reason: str, message: str | None = None):
        super().__init__(message or _REASONS.get(reason, reason))
        self.reason = reason


def _argument(value: str) -> str:
    ensure_utf8(value, "Tool argument")
    if any(ord(ch) < 32 or ord(ch) == 127 for ch in value):
        raise ValueError("Tool arguments must be single-line text")
    if any(ch in _DIRECTION_OVERRIDES for ch in value):
        raise ValueError("Tool arguments may not contain text direction characters")
    return value


def model_content(value: str) -> str:
    """The stricter rule for text a model writes: short, and shown in full on its approval card."""
    ensure_utf8(value, "File content")
    if len(value.encode("utf-8")) > CONTENT_LIMIT:
        raise ValueError(f"File content is limited to {CONTENT_LIMIT} bytes")
    if any(ch in _DIRECTION_OVERRIDES or (ord(ch) < 32 and ch not in "\n\r\t") or 127 <= ord(ch) <= 159
           for ch in value):
        raise ValueError("File content may not contain control or text direction characters")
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
    append: bool = False  # Add to the end of the file instead of replacing it.


PROPOSAL = TypeAdapter(Annotated[OpenAction | ReadAction | CommandAction | ReadFilesAction | WriteAction
                                 | TrainAction,
                                 Field(discriminator="action")])


_KINDS = ("open", "read", "command", "read-files", "write", "train")
_MODEL_KINDS = {"run_command": "command", "read_file": "read", "list_folder": "read",
                "open_target": "open", "write_file": "write", "append_file": "write"}


def describe(request) -> tuple[str, dict]:
    """Summarize a refused request for its card: a broker action or a model tool call.

    File content is never included.
    """
    def text(value) -> str:
        return str("" if value is None else value)[:4096].encode("utf-8", "replace").decode("utf-8")

    request = request if isinstance(request, dict) else {}
    if "action" in request:
        kind = request["action"] if request["action"] in _KINDS else "unknown"
        if kind == "command":
            arguments = request.get("arguments")
            return kind, {"action": kind, "executable": text(request.get("executable")),
                          "arguments": [text(item) for item in arguments[:32]]
                          if isinstance(arguments, list) else []}
        return kind, {"action": kind, "target": text(request.get("target"))}
    name = request.get("name")
    arguments = request.get("arguments")
    arguments = arguments if isinstance(arguments, dict) else {}
    kind = _MODEL_KINDS.get(name, "unknown") if isinstance(name, str) else "unknown"
    target = {"command": arguments.get("command"), "read": arguments.get("path") or ".",
              "open": arguments.get("target"), "write": arguments.get("path"), "unknown": name}[kind]
    return kind, {"action": kind, "target": text(target)}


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
    existing_bytes: int | None = None  # Set when a write replaces or adds to a file.
    append: bool = False
    line_break: bytes = b""  # Added first, so an appended line does not join an unfinished last line.
    lost: tuple[int, int, str] | None = None  # Lines a replacement removes, of how many, and a preview.
    text_file: bool = False  # The file being replaced reads as UTF-8 text, so text can be added to it.
    timeout: int = 30
    train: TrainAction | None = None
    train_rows: int = 0
    dataset_name: str = ""

    @property
    def shows_content(self) -> bool:
        """Whether the approval card shows the whole text, not only a preview."""
        return self.action == "write" and len(self.content.encode("utf-8")) <= CONTENT_LIMIT

    @property
    def can_append(self) -> bool:
        """Whether the user may add the text to the end instead of replacing.

        Not when the new text keeps any existing line, which adding would repeat.
        """
        return (self.shows_content and self.text_file and not self.append and bool(self.existing_bytes)
                and bool(self.content) and (self.lost is None or self.lost[0] == self.lost[1] > 0))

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
            if self.shows_content:
                shown["content"] = self.content
            if self.replaces is not None:
                shown["replaces"] = self.replaces
            if self.renamed_from is not None:
                shown["renamed_from"] = self.renamed_from
            if self.existing_bytes is not None:
                shown["existing_bytes"] = self.existing_bytes
            if self.append:
                shown["append"] = True
            if self.line_break:
                shown["newline_first"] = True
            if self.lost is not None:
                shown["removed_lines"], shown["total_lines"], shown["removed"] = self.lost
            if self.can_append:
                shown["can_append"] = True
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


def _existing_target(value: str, directory: Path) -> Path:
    try:
        return _resolve_path(value, directory)
    except (FileNotFoundError, NotADirectoryError) as exc:
        raise Rejected("not_found") from exc


def _same(first: Path, second: Path) -> bool:
    try:
        return os.path.samefile(first, second)
    except OSError:
        return False


def _protected(path: Path) -> bool:
    """Magnite's own data, apart from the tool workspace. Compared by identity, not spelling."""
    home = Path(app_home()).expanduser()
    for parent in path.parents:
        if _same(parent, home / "tool-workspace"):
            return False
        if _same(parent, home):
            return True
    return False


_COMPARE_LIMIT = 64 * 1024
_PREVIEW_LIMIT = 2000


def _visible(text: str) -> str:
    """Spell out characters that would hide or reorder text on screen."""
    return "".join(ch if ch in "\n\t" or unicodedata.category(ch) not in ("Cc", "Cf", "Zl", "Zp")
                   else ch.encode("unicode_escape").decode("ascii") for ch in text)


def _describe_line(line: str) -> str:
    if not line.strip():
        return "(blank line)"
    return line if line == line.rstrip() else f"{line.rstrip()}  (ends in spaces)"


def _lost_lines(path: Path, size: int, content: str) -> tuple[int, int, str] | None:
    """What replacing ``path`` with ``content`` removes, or None when it cannot be told."""
    if size > _COMPARE_LIMIT:
        return None
    try:
        data = path.read_bytes()
    except OSError:
        return None
    if b"\0" in data:
        return None
    try:  # Replacement characters would make a changed line look kept.
        old = data.decode("utf-8-sig").splitlines()
    except UnicodeDecodeError:
        return None
    kept = Counter(content.splitlines())
    removed = []
    for line in old:
        if kept[line] > 0:
            kept[line] -= 1
        else:
            removed.append(line)
    preview = _visible("\n".join(map(_describe_line, removed)))
    if len(preview) > _PREVIEW_LIMIT:
        preview = preview[:_PREVIEW_LIMIT] + "\n[...]"
    return len(removed), len(old), preview


def _is_utf8_text(path: Path, size: int) -> bool:
    """Whether the start and end of ``path`` read as UTF-8 text."""
    try:
        with path.open("rb") as handle:
            head = handle.read(_COMPARE_LIMIT)
            handle.seek(max(0, size - _COMPARE_LIMIT))
            tail = handle.read(_COMPARE_LIMIT)
    except OSError:
        return False
    if size > _COMPARE_LIMIT:  # The last block may begin inside a character.
        tail = tail.lstrip(bytes(range(0x80, 0xC0)))
    try:
        # The first block may end inside a character, which only a final decode would refuse.
        codecs.getincrementaldecoder("utf-8")().decode(head, final=size <= _COMPARE_LIMIT)
        tail.decode("utf-8")
    except UnicodeDecodeError:
        return False
    return b"\0" not in head and b"\0" not in tail


def _missing_line_break(path: Path, size: int) -> bytes:
    """The line ending to add before appended text, in the file's own style."""
    if not size:
        return b""
    try:
        with path.open("rb") as handle:
            handle.seek(max(0, size - _COMPARE_LIMIT))
            tail = handle.read()
    except OSError:
        return b""
    if tail.endswith(b"\n"):
        return b""
    return b"\r\n" if b"\r\n" in tail else b"\n"


# Stop scanning a folder once this many files match, so a broad pattern cannot stall the worker.
MATCH_SCAN_LIMIT = 10_000


def _prepare_read_files(action: ReadFilesAction, directory: Path) -> PreparedAction:
    folder = _resolve_path(action.target, directory)
    if not folder.is_dir():
        raise ValueError("Read files requires a folder")
    # anchor also catches patterns that are rooted on Windows without being absolute there: "/etc/*", "C:x".
    if Path(action.pattern).anchor or ".." in Path(action.pattern).parts:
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
    if action.append and (action.overwrite or action.keep_both):
        raise ValueError("Adding to the end of a file cannot be combined with Overwrite or Keep both")
    raw = Path(action.target).expanduser()
    try:
        parent = _resolve_path(str(raw.parent), directory)
    except (FileNotFoundError, NotADirectoryError) as exc:
        raise Rejected("folder_not_found") from exc
    if not parent.is_dir():
        raise Rejected("folder_not_found")
    if raw.name in ("", ".", ".."):
        raise Rejected("not_a_file", "Write requires a file name in an existing folder")
    target = parent / raw.name
    if _protected(target):
        raise Rejected("protected_location")
    paths = (PathIdentity.read(parent),)
    exists = lambda path: path.exists() or path.is_symlink()  # noqa: E731
    renamed_from = None
    if exists(target) and not action.overwrite and not action.append and action.keep_both:
        renamed_from = target.name
        stem, suffix = target.stem, target.suffix
        number = 2
        while exists(parent / f"{stem} ({number}){suffix}"):
            number += 1
        target = parent / f"{stem} ({number}){suffix}"
    if not exists(target):
        # Adding to a file that does not exist yet is an ordinary create, and is shown as one.
        return PreparedAction("write", str(target), (), directory, paths, content=action.content,
                              overwrite=action.overwrite, renamed_from=renamed_from)
    if target.is_symlink() or not target.is_file():
        raise Rejected("not_a_file", "Write can only replace a regular file")
    paths += (PathIdentity.read(target),)  # Last: the file a replacement or an addition must still find.
    info = target.stat()
    size = info.st_size
    if action.append:
        return PreparedAction("write", str(target), (), directory, paths, content=action.content,
                              existing_bytes=size, append=True, line_break=_missing_line_break(target, size))
    if not action.overwrite:
        raise ValueError(f"'{target.name}' already exists. Turn on Overwrite to replace it, choose Keep both, "
                         "or write to another name.")
    replaces = {"bytes": size,
                "modified": datetime.fromtimestamp(info.st_mtime, timezone.utc).isoformat(timespec="seconds")}
    return PreparedAction("write", str(target), (), directory, paths, content=action.content, overwrite=True,
                          replaces=replaces, existing_bytes=size, lost=_lost_lines(target, size, action.content),
                          text_file=_is_utf8_text(target, size))


def appended(action: PreparedAction) -> PreparedAction:
    """The same approved text and file, added to the end instead of replacing it."""
    if not action.can_append:
        raise ValueError("This action cannot be turned into an addition")
    action.paths[-1].verify()  # Before opening it: a pipe put in its place would never answer.
    line_break = _missing_line_break(Path(action.target), action.existing_bytes)
    return replace(action, append=True, line_break=line_break, lost=None, replaces=None)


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
    """Validate a proposal and pin the paths it names. Every refusal is a ``Rejected``.

    An ``invalid_request`` keeps the original error as its cause and its message.
    """
    try:
        return _prepare(PROPOSAL.validate_python(proposal), directory)
    except Rejected:
        raise
    except (ValueError, OSError, RuntimeError) as exc:
        raise Rejected("invalid_request", str(exc) or None) from exc


def _prepare(action, directory: Path) -> PreparedAction:
    if isinstance(action, TrainAction):
        return _prepare_train(action, directory)
    if isinstance(action, ReadFilesAction):
        return _prepare_read_files(action, directory)
    if isinstance(action, WriteAction):
        return _prepare_write(action, directory)
    if isinstance(action, ReadAction):
        path = _existing_target(action.target, directory)
        if not (path.is_file() or path.is_dir()):
            raise Rejected("not_a_file")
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
        path = _existing_target(value, directory)
        if not (path.is_file() or path.is_dir()):
            raise Rejected("not_a_file")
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


def _command_environment() -> dict[str, str]:
    """The backend's environment minus the Hugging Face sign-in: a command a model asked
    to run never acts as the user's Hub account. Nor does it load this app's llama.cpp libraries."""
    from backend.gpu import llama_libs
    return llama_libs.without_choice(hub_account.scrub(dict(os.environ)))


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


def _entry(item: Path) -> tuple[bool, str]:
    """Whether a folder entry is itself a folder, and its line in a listing. One entry that cannot be read,
    such as a link to nowhere, never hides the others."""
    try:
        info = item.stat()
    except (OSError, RuntimeError):
        return False, f"{item.name}  ({'broken link' if os.path.islink(item) else 'cannot be read'})"
    if stat.S_ISDIR(info.st_mode):
        return True, item.name + "/"
    return False, f"{item.name}  ({info.st_size} bytes)"


def _read(path: Path) -> str:
    if path.is_dir():
        entries = sorted((not folder, name.lower(), line) for name, (folder, line) in
                         ((item.name, _entry(item)) for item in path.iterdir()))
        lines = [line for _, _, line in entries[:LIST_LIMIT]]
        if len(entries) > LIST_LIMIT:
            lines.append(f"[... {len(entries) - LIST_LIMIT} more entries ...]")
        return "\n".join(lines) or "(empty folder)"
    with path.open("rb") as handle:
        data = handle.read(OUTPUT_LIMIT + 1)
    if b"\0" in data[:4096]:
        return f"(binary file, {path.stat().st_size} bytes)"
    text = data[:OUTPUT_LIMIT].decode("utf-8", "replace")
    return text + (f"\n[... truncated at {OUTPUT_LIMIT} bytes ...]" if len(data) > OUTPUT_LIMIT else "")


def _append(action: PreparedAction, addition: bytes) -> None:
    """Add to the approved file, or leave it exactly as it was.

    Writes are unbuffered: a buffer would be flushed again after the file had been cut back.
    """
    flags = os.O_WRONLY | os.O_APPEND | getattr(os, "O_NOFOLLOW", 0) | getattr(os, "O_BINARY", 0)
    descriptor = os.open(action.target, flags)
    try:
        info = os.fstat(descriptor)
        opened = (info.st_dev, info.st_ino, info.st_mode, info.st_size, info.st_mtime_ns)
        # Windows does not report the same device and mode for a handle as for a path.
        compared = slice(3, None) if os.name == "nt" else slice(None)
        if opened[compared] != action.paths[-1].identity[compared]:
            raise ValueError("An approved path changed before dispatch")
        remaining = memoryview(addition)
        try:
            while remaining:
                remaining = remaining[os.write(descriptor, remaining):]
        except OSError:
            with suppress(OSError):
                os.ftruncate(descriptor, info.st_size)
            raise
    finally:
        os.close(descriptor)


# Half the 32 MiB run trace, so the rows can still pass on to the next step, which records them again.
READ_FILES_LIMIT = 8 * 1024**2
_EXTRACTED = ("pdf", "html", "htm")
# The extractors load the whole document, so a larger one is reported instead of opened.
EXTRACT_LIMIT = 64 * 1024**2


def _read_files(action: PreparedAction, stop: Event) -> ActionResult:
    from backend.rag.chunking import extract_text

    rows, total = [], 0
    for path, name in zip(action.files, action.names):
        if stop.is_set():
            return ActionResult("cancelled")
        # Read the pinned, resolved file, never a link that may have been retargeted since approval.
        row = {"path": str(Path(action.target) / name), "name": name}
        suffix = path.suffix.lower().lstrip(".")
        if suffix in _EXTRACTED:
            # PDF and HTML go through the Knowledge extractors; other files keep their own text.
            try:
                if (size := path.stat().st_size) > EXTRACT_LIMIT:
                    raise ValueError(f"The document is larger than {EXTRACT_LIMIT // 1024**2} MB ({size} bytes)")
                row["text"] = extract_text(str(path), "html" if suffix == "htm" else suffix)
            except Exception as exc:  # A scanned, damaged or unsupported document is one row, not a failed step.
                row.update(text="", skipped="unreadable", error=str(exc) or type(exc).__name__)
        else:
            with path.open("rb") as handle:
                data = handle.read(4096)
                if b"\0" in data:
                    row.update(text="", skipped="binary")
                else:
                    # One byte past what is left is enough to know the files are too large together.
                    data += handle.read(max(0, READ_FILES_LIMIT - total + 1 - len(data)))
                    row["text"] = data.decode("utf-8", "replace")
        total += len(row["text"].encode("utf-8"))
        if total > READ_FILES_LIMIT:
            raise ValueError(f"The matching files hold more than {READ_FILES_LIMIT // 1024**2} MiB of text together")
        rows.append(row)
    return ActionResult("completed", output=f"Read {len(rows)} files", data=rows)


def _write(action: PreparedAction) -> ActionResult:
    target = Path(action.target)
    data = action.content.encode("utf-8")
    if action.append:
        _append(action, action.line_break + data)
        return ActionResult("completed", output=f"Added {len(data)} bytes to the end of {target}.")
    if action.replaces is None and (target.exists() or target.is_symlink()):
        raise ValueError("The file appeared after approval")
    descriptor, name = tempfile.mkstemp(dir=target.parent, prefix=f".{target.name}.", suffix=".part")
    temporary = Path(name)
    try:
        with os.fdopen(descriptor, "wb") as handle:
            handle.write(data)
            handle.flush()
            os.fsync(handle.fileno())
        if action.replaces is not None:
            os.chmod(temporary, stat.S_IMODE(target.stat().st_mode))  # A replaced file keeps its permissions.
            action.paths[-1].verify()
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
    return ActionResult("completed", output=f"Wrote {len(data)} bytes to {target}.")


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
                                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                       env=_command_environment())
            try:
                if process.wait(timeout=0.5) != 0:
                    return ActionResult("nonzero_exit")
            except subprocess.TimeoutExpired:
                Thread(target=process.wait, name="desktop-opener", daemon=True).start()
        return ActionResult("dispatched")

    process = subprocess.Popen([action.target, *action.arguments], cwd=action.directory, shell=False,
                               stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               start_new_session=os.name != "nt", env=_command_environment())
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

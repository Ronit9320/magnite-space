"""Read the private publication without creating, fixing or removing anything."""

import json
import os
import re
import shutil
import stat
import sys
import sysconfig
from pathlib import Path
from typing import Literal

import psutil
from pydantic import BaseModel, ConfigDict, Field, ValidationError

from .output import Failure

GUIDANCE = "Open Magnite or start magnite serve for this data folder."


def home_path(explicit=None) -> Path:
    default = Path.home() / ".magnite"
    if os.name == "nt":
        default = Path(os.getenv("APPDATA") or default) / "Magnite"
    return Path(os.path.abspath(explicit or os.getenv("MAGNITE_HOME") or default))


def backend_executable():
    # Never let Windows prepend the working directory or select a batch file.
    name = "magnite-backend.exe" if os.name == "nt" else "magnite-backend"
    for entry in (sysconfig.get_path("scripts"), *os.get_exec_path()):
        candidate = Path(entry) / name
        if candidate.is_absolute() and shutil.which(str(candidate)) == str(candidate):
            return str(candidate)
    return None


def launch(home=None) -> None:
    executable = backend_executable()
    if not executable:
        raise Failure(3, "missing_executable", "Install the backend and put magnite-backend on PATH.")
    argv = [executable, "--serve", "--home", str(home_path(home))]
    try:
        if os.name == "nt":
            # Windows exec does not preserve the foreground process handle.
            import subprocess

            raise SystemExit(subprocess.call(argv))
        os.execv(executable, argv)
    except OSError:
        raise Failure(1, "launch", "Cannot launch magnite-backend. Check its installation.") from None


class Record(BaseModel):
    model_config = ConfigDict(strict=True, extra="ignore", hide_input_in_errors=True)
    pid: int = Field(gt=0, le=2147483647)
    mode: Literal["desktop", "serve"]
    token: str = Field(pattern=r"^[!-~]+$", repr=False)
    version: str = Field(pattern=r"\S")
    url: str


def _check(path, *, ancestor=False, private=False, file=False):
    info = path.lstat()
    if (
        sys.platform == "darwin"
        and ancestor
        and path in (Path("/tmp"), Path("/var"))
        and stat.S_ISLNK(info.st_mode)
        and info.st_uid == 0
    ):
        return
    if not (stat.S_ISREG if file else stat.S_ISDIR)(info.st_mode) or (file and info.st_nlink != 1):
        raise PermissionError
    if os.name == "nt":
        from . import windows

        if info.st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT:
            raise PermissionError
        windows.check(path, private, ancestor=ancestor)
    else:
        if info.st_uid != os.geteuid() and not (ancestor and info.st_uid == 0):
            raise PermissionError
        if info.st_mode & 0o022 and not (ancestor and info.st_mode & stat.S_ISVTX):
            raise PermissionError
        if private and stat.S_IMODE(info.st_mode) != (0o600 if file else 0o700):
            raise PermissionError
    return info


def _unique(pairs):
    result = dict(pairs)
    if len(result) != len(pairs):
        raise ValueError
    return result


def discover(home: Path) -> dict:
    """Authenticate the local file and listener. Client performs the HTTP probe."""
    path = home / "run" / "backend.json"
    try:
        for parent in reversed(home.parents):
            _check(parent, ancestor=True)
        _check(home)
        _check(path.parent, private=True)
        info = _check(path, private=True, file=True)
        if info.st_size > 16384:
            raise ValueError
        with path.open("rb") as stream:
            if not os.path.samestat(info, os.fstat(stream.fileno())):
                raise PermissionError
            raw = json.loads(stream.read(16385).decode(), object_pairs_hook=_unique)
        record = Record.model_validate(raw)
        match = re.fullmatch(r"http://127\.0\.0\.1:([1-9][0-9]{0,4})", record.url)
        if not match or int(match[1]) > 65535:
            raise ValueError
        owner = psutil.Process(record.pid)
        if os.name == "posix" and owner.uids().effective != os.geteuid():
            raise PermissionError
        if os.name == "nt" and owner.username() != psutil.Process().username():
            raise PermissionError
        address = ("127.0.0.1", int(match[1]))
        if (
            not any(
                c.status == psutil.CONN_LISTEN and c.laddr == address
                for c in owner.net_connections(kind="tcp4")
            )
            or not owner.is_running()
        ):
            raise ProcessLookupError
        return record.model_dump()
    except (FileNotFoundError, ProcessLookupError, psutil.NoSuchProcess):
        raise Failure(4, "disconnected", GUIDANCE) from None
    except (OSError, ValueError, ValidationError, RecursionError, psutil.Error):
        raise Failure(
            5, "unsafe_endpoint", "Cannot verify the endpoint. Use a private local home and restart Magnite."
        ) from None

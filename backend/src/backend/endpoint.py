"""Private, transient discovery record. Writers must hold the data-directory lock."""
from __future__ import annotations

import json
import os
from pathlib import Path
import secrets
import stat
import sys

import psutil


def _unsafe(path: Path):
    raise PermissionError(f"Unsafe discovery path {path}. Choose a private local --home without links.")


def _check(path: Path, *, file=False, private=True):
    info = path.lstat()
    if not (stat.S_ISREG if file else stat.S_ISDIR)(info.st_mode):
        _unsafe(path)
    if file and info.st_nlink != 1:
        _unsafe(path)
    if os.name == "nt":
        from backend import endpoint_windows
        if info.st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT:
            _unsafe(path)
        endpoint_windows.check(path, private)
    else:
        expected = 0o600 if file else 0o700
        if info.st_uid != os.geteuid() or info.st_mode & 0o022:
            _unsafe(path)
        if private and stat.S_IMODE(info.st_mode) != expected:
            _unsafe(path)


def check_home(home: Path):
    # Check before creating even the lock file. A sticky temp directory can
    # safely contain an existing user-owned home (e.g. a disposable test home).
    home = home.absolute()
    for ancestor in reversed(home.parents):
        try:
            info = ancestor.lstat()
        except FileNotFoundError:
            continue
        if os.name == "nt":
            from backend import endpoint_windows
            if info.st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT:
                _unsafe(ancestor)
            endpoint_windows.check(ancestor, private=False, ancestor=True)
            continue
        # macOS exposes the system temporary directories through root-owned aliases.
        if (sys.platform == "darwin" and ancestor in (Path("/tmp"), Path("/var"))
                and info.st_uid == 0 and stat.S_ISLNK(info.st_mode)):
            continue
        if not stat.S_ISDIR(info.st_mode) or info.st_uid not in (0, os.geteuid()):
            _unsafe(ancestor)
        if info.st_mode & 0o022 and not info.st_mode & stat.S_ISVTX:
            _unsafe(ancestor)
    if os.name == "nt":
        from backend import endpoint_windows
        # Windows may inherit writable grants from Temp even for mode 0700.
        # Never change the ACL of a pre-existing user directory.
        if not home.exists():
            home.parent.mkdir(parents=True, exist_ok=True)
            endpoint_windows.mkdir(home, inherit=True)
    else:
        home.mkdir(mode=0o700, parents=True, exist_ok=True)
    _check(home, private=False)


def _network_home(home: Path) -> bool:
    path = home.resolve()
    if os.name == "nt" and str(path).startswith("\\\\"):
        return True
    mounts = [p for p in psutil.disk_partitions(all=True) if path.is_relative_to(p.mountpoint)]
    if not mounts:
        return False
    mount = max(mounts, key=lambda p: len(p.mountpoint))
    return (mount.fstype.lower() in {"nfs", "nfs4", "cifs", "smbfs", "smb3", "fuse.sshfs", "9p", "afs", "ceph"}
            or "remote" in mount.opts.split(","))


def publish(home: Path, record: dict) -> Path:
    check_home(home)
    if _network_home(home):
        print("[magnite] warning: network-backed data folder. Use a private local --home.", file=sys.stderr)
        raise PermissionError("Cannot guarantee private endpoint permissions on a shared filesystem")
    run = home / "run"
    path = run / "backend.json"
    if os.name == "nt":
        from backend import endpoint_windows
        endpoint_windows.mkdir(run)
    else:
        run.mkdir(mode=0o700, exist_ok=True)
    _check(run)
    try:
        _check(path, file=True)
    except FileNotFoundError:
        pass
    tmp = run / f".backend-{secrets.token_hex(16)}.tmp"
    if os.name == "nt":
        fd = endpoint_windows.create(tmp)
    else:
        fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as stream:
            _check(tmp, file=True)
            json.dump(record, stream)
        os.replace(tmp, path)
    finally:
        tmp.unlink(missing_ok=True)
    return path


def cleanup(path: Path, pid: int, token: str) -> None:
    """Only remove the record we published, before releasing the home lock."""
    try:
        _check(path.parent)
        _check(path, file=True)
        record = json.loads(path.read_text(encoding="utf-8"))
        if isinstance(record, dict) and record.get("pid") == pid and record.get("token") == token:
            path.unlink()
    except FileNotFoundError:
        pass
    except (OSError, ValueError):
        print("[magnite] Could not safely clean up the endpoint record.", file=sys.stderr)

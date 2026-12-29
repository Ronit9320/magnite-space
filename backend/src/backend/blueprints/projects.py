"""Project folders: where they go by default, which folders are allowed, and the manifest that names them.

A project's workflows live in the Blueprints store; its folder holds the files its runs read and write,
plus ``magnite-project.json`` so Open folder… can find the project again after the folder moved.
"""
from __future__ import annotations

from contextlib import contextmanager
import json
import os
from pathlib import Path, PurePosixPath
import re
import stat
import tempfile
import zipfile
import zlib

from backend.paths import app_home
from backend.tooling.actions import _protected, _same

try:
    from lzma import LZMAError
except ImportError:  # A Python built without lzma cannot open such an archive at all.
    LZMAError = zlib.error

MANIFEST = "magnite-project.json"
_SLUG_LIMIT = 60
ARCHIVE_LIMIT = 500 * 1024 ** 2  # Files in one export or import, uncompressed.
_ENTRY_LIMIT = 20000
_WORKFLOW_LIMIT = 16 * 1024 ** 2


class ArchiveTooLarge(ValueError):
    pass


def default_parent() -> Path:
    return Path.home() / "Magnite" / "projects"


def slug(name: str) -> str:
    """Lowercase; every run of characters outside a-z and 0-9 becomes one "-"; at most 60 characters."""
    text = re.sub(r"[^a-z0-9]+", "-", name.lower()).strip("-")
    return text[:_SLUG_LIMIT].strip("-") or "project"


def free_folder(parent: Path, name: str) -> Path:
    """The slug of the name under parent, or slug-2, slug-3 … when something already has that name."""
    base = slug(name)
    candidate, number = parent / base, 2
    while candidate.exists() or candidate.is_symlink():
        candidate, number = parent / f"{base}-{number}", number + 1
    return candidate


def check_folder(path: str) -> Path:
    """An absolute folder a project may use. Raises ValueError with a message for the person."""
    text = (path or "").strip()
    if not text:
        raise ValueError("Choose a folder for the project")
    folder = Path(text).expanduser()
    if not folder.is_absolute():
        raise ValueError("Choose a full folder path, starting from the top of the disk")
    folder = Path(os.path.abspath(folder))
    if folder.exists() and not folder.is_dir():
        raise ValueError(f"{folder} is a file, not a folder")
    home = Path(app_home()).expanduser()
    workspace = home / "tool-workspace"
    # Checked where the path really leads, so a symbolic link cannot reach into the data folder.
    for spelling in {folder, Path(os.path.realpath(folder))}:
        if not _same(spelling, workspace) and (_same(spelling, home) or _protected(spelling)):
            raise ValueError("Project folders cannot be inside Magnite's data folder. Choose another folder.")
        if any(_same(spelling, parent) for parent in (*home.parents, *Path(os.path.realpath(home)).parents)):
            raise ValueError(f"{folder} contains Magnite's own data. Choose or create a folder inside it.")
    existing = folder
    while not existing.exists():
        if existing.parent == existing:
            break
        existing = existing.parent
    if not os.access(existing, os.W_OK | os.X_OK):
        raise ValueError(f"Magnite cannot write in {existing}. Choose another folder.")
    return folder


def same_folder(first: str | Path, second: str | Path) -> bool:
    """One folder by identity when both exist, else by normalised spelling."""
    if _same(Path(first), Path(second)):
        return True
    return os.path.normcase(os.path.abspath(first)) == os.path.normcase(os.path.abspath(second))


def prepare_folder(path: Path, project_id: str, name: str) -> None:
    """Create the folder if needed and write (or refresh) its manifest in one replace."""
    path.mkdir(parents=True, exist_ok=True)
    data = json.dumps({"magnite_project": 1, "id": project_id, "name": name}, indent=2) + "\n"
    handle, temporary = tempfile.mkstemp(prefix=".magnite-project-", suffix=".json", dir=path)
    try:
        with os.fdopen(handle, "w", encoding="utf-8") as stream:
            stream.write(data)
        os.replace(temporary, path / MANIFEST)
    except BaseException:
        Path(temporary).unlink(missing_ok=True)
        raise


def read_manifest(folder: Path) -> dict | None:
    """The folder's manifest, or None when it is missing, unreadable or not a Magnite project manifest."""
    try:
        data = json.loads((folder / MANIFEST).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None
    if not isinstance(data, dict) or data.get("magnite_project") != 1 or not isinstance(data.get("id"), str):
        return None
    if not isinstance(data.get("name"), str):
        data["name"] = ""
    return data


# ---- Export and import: magnite-project.json, workflows/<id>.json, files/<path> ----

def _too_large() -> ArchiveTooLarge:
    return ArchiveTooLarge(f"The project's files come to more than {ARCHIVE_LIMIT // 1024 ** 2} MB, too much for one "
                           "archive. Move large files out of the project folder and try again.")


def _unsafe_name(name: str) -> bool:
    """A member name import refuses: absolute, climbing out, or not a plain file name on this system.
    A colon or backslash is an ordinary character on macOS and Linux but not on Windows."""
    path = PurePosixPath(name)
    return (not name or path.is_absolute() or ".." in path.parts or "\\" in name or "\0" in name
            or (os.name == "nt" and ":" in name))


def folder_files(folder: Path) -> list[tuple[Path, str]]:
    """Regular files under the folder (no symlinks, not the manifest), with their archive names. Raises
    ValueError naming files whose names an import could not restore, rather than leaving them out."""
    found, total, unsafe = [], 0, []
    if not folder.is_dir():
        return found
    for root, dirs, files in os.walk(folder, followlinks=False):
        dirs[:] = sorted(d for d in dirs if not (Path(root) / d).is_symlink())
        for name in sorted(files):
            path = Path(root) / name
            relative = path.relative_to(folder).as_posix()
            if relative == MANIFEST or path.is_symlink() or not path.is_file():
                continue
            if _unsafe_name(relative):
                unsafe.append(relative)
                continue
            total += path.stat().st_size
            if total > ARCHIVE_LIMIT or len(found) >= _ENTRY_LIMIT:
                raise _too_large()
            found.append((path, "files/" + relative))
    if unsafe:
        shown = ", ".join(unsafe[:5]) + (f" and {len(unsafe) - 5} more" if len(unsafe) > 5 else "")
        raise ValueError(f"Rename these files before exporting, because their names cannot be restored: {shown}")
    return found


def write_archive(target: Path, manifest: dict, workflows: dict[str, str], folder: Path) -> None:
    files = folder_files(folder)  # Size checked before anything is written.
    # strict_timestamps=False: files dated before 1980 (common in unpacked archives) are stored as 1980.
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED, strict_timestamps=False) as archive:
        archive.writestr(MANIFEST, json.dumps(manifest, indent=2) + "\n")
        for blueprint_id, text in workflows.items():
            archive.writestr(f"workflows/{blueprint_id}.json", text)
        for path, name in files:
            archive.write(path, name)


@contextmanager
def _reading(name: str):
    """Turn what zipfile raises for a member it cannot read into a reason a person can act on."""
    try:
        yield
    except NotImplementedError as exc:
        raise ValueError(f"{name} uses a compression method Magnite cannot read. Zip the project again without "
                         "special compression") from exc
    except RuntimeError as exc:  # Also a Python without that decompressor.
        raise ValueError(f"{name} cannot be opened: {exc}") from exc
    except (zipfile.BadZipFile, zlib.error, LZMAError, EOFError) as exc:
        raise ValueError(f"the archive is damaged at {name}") from exc


def _read_json(archive: zipfile.ZipFile, name: str) -> dict:
    """A member that must hold a JSON object."""
    with _reading(name):
        data = archive.read(name)
    try:
        value = json.loads(data)
    except (ValueError, RecursionError) as exc:
        raise ValueError(f"{name} in the archive cannot be read") from exc
    if not isinstance(value, dict):
        raise ValueError(f"{name} in the archive cannot be read")
    return value


def _safe_member(entry: zipfile.ZipInfo) -> PurePosixPath:
    # ZipInfo turns backslashes into slashes on Windows: check the raw name first.
    name = entry.orig_filename
    path = PurePosixPath(name)
    if _unsafe_name(name) or stat.S_ISLNK(entry.external_attr >> 16):
        raise ValueError(f"The archive has an unsafe file name: {name!r}")
    return path


def read_archive(archive: zipfile.ZipFile) -> tuple[dict, dict[str, dict], list[tuple[zipfile.ZipInfo, str]]]:
    """Check every member before anything is written. Returns the manifest, workflow graphs by old id, and the
    file members with their paths inside the project folder."""
    workflows, files, seen, total = {}, [], set(), 0
    entries = archive.infolist()
    if len(entries) > _ENTRY_LIMIT:
        raise _too_large()
    for entry in entries:
        path = _safe_member(entry)
        if entry.filename in seen:
            raise ValueError(f"The archive lists {entry.filename} twice")
        seen.add(entry.filename)
        total += entry.file_size
        if total > ARCHIVE_LIMIT:
            raise _too_large()
        if entry.flag_bits & 0x1:
            raise ValueError("it is protected with a password. Export the project again, or zip it without one")
        if entry.is_dir():
            continue
        if path.parts[0] == "files" and len(path.parts) > 1:
            files.append((entry, PurePosixPath(*path.parts[1:]).as_posix()))
        elif path.parts[0] == "workflows" and len(path.parts) == 2 and path.suffix == ".json":
            if entry.file_size > _WORKFLOW_LIMIT:
                raise ValueError(f"{entry.filename} is larger than 16 MB")
            workflows[path.stem] = _read_json(archive, entry.filename)
    if MANIFEST not in seen:
        raise ValueError("This is not a Magnite project archive (it has no magnite-project.json)")
    manifest = _read_json(archive, MANIFEST)
    if manifest.get("magnite_project") != 1:
        raise ValueError("This is not a Magnite project archive")
    return manifest, workflows, files


def extract_files(archive: zipfile.ZipFile, files: list[tuple[zipfile.ZipInfo, str]], folder: Path) -> None:
    root = folder.resolve()
    for entry, relative in files:
        target = (folder / relative).resolve()
        if not target.is_relative_to(root):
            raise ValueError(f"The archive has an unsafe file name: {entry.orig_filename!r}")
        target.parent.mkdir(parents=True, exist_ok=True)
        with _reading(relative), archive.open(entry) as source, target.open("xb") as destination:
            while chunk := source.read(1024 * 1024):
                destination.write(chunk)

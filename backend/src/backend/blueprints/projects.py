"""Project folders: where they go by default, which folders are allowed, and the manifest that names them.

A project's workflows live in the Blueprints store; its folder holds the files its runs read and write,
plus ``magnite-project.json`` so Open folder… can find the project again after the folder moved.
"""
from __future__ import annotations

import json
import os
from pathlib import Path
import re
import tempfile

from backend.paths import app_home
from backend.tooling.actions import _protected, _same

MANIFEST = "magnite-project.json"
_SLUG_LIMIT = 60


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
    if not _same(folder, workspace) and (_same(folder, home) or _protected(folder)):
        raise ValueError("Project folders cannot be inside Magnite's data folder. Choose another folder.")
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

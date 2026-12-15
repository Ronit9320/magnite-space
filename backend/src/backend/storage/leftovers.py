"""Leftovers in the Hugging Face caches: space nothing in the app can use.

Only the hub cache and the datasets cache are ever looked at or changed here; files elsewhere on the
device are never called leftovers.
"""
from __future__ import annotations

import hashlib
import os
import shutil
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Optional

RECENT_SECONDS = 3600   # anything touched this recently may still be arriving from another tool
# A snapshot holding any of these, or any file this large, has model weights in some layout
# (Transformers, diffusers, ONNX, CoreML, whisper.cpp, single-file checkpoints, GGUF, …).
WEIGHT_SUFFIXES = {".safetensors", ".bin", ".pt", ".pth", ".ckpt", ".onnx", ".gguf", ".mlmodel", ".msgpack", ".h5",
                   ".tflite", ".npz"}
LARGE_FILE = 50_000_000


@dataclass(frozen=True)
class Leftover:
    id: str
    kind: str      # unfinished | no_weights | unused_file | original_weights | unfinished_dataset
    path: Path
    size: int
    repo: str
    label: str

    def as_dict(self) -> dict:
        return {"id": self.id, "kind": self.kind, "path": str(self.path), "bytes": self.size,
                "repo": self.repo, "label": self.label}


def _id(kind: str, path: Path) -> str:
    return hashlib.sha256(f"{kind}\0{path}".encode()).hexdigest()[:16]


def _make(kind: str, path: Path, size: int, repo: str, label: str) -> Leftover:
    return Leftover(id=_id(kind, path), kind=kind, path=path, size=size, repo=repo, label=label)


def _repo_id(folder: Path) -> str:
    return folder.name[len("models--"):].replace("--", "/", 1)


def _size(path: Path) -> int:
    if path.is_file():
        return path.stat().st_size
    total = 0
    for root, _dirs, files in os.walk(path):
        for name in files:
            file = Path(root) / name
            if not file.is_symlink():
                try:
                    total += file.stat().st_size
                except OSError:
                    pass
    return total


def _snapshot_links(hub: Path) -> dict[Path, list[Path]]:
    """Every blob a snapshot entry points at, with the entries pointing at it."""
    targets: dict[Path, list[Path]] = {}
    for snapshots in hub.glob("models--*/snapshots"):
        for root, _dirs, files in os.walk(snapshots):
            for name in files:
                entry = Path(root) / name
                if entry.is_symlink():
                    targets.setdefault(Path(os.path.realpath(entry)), []).append(entry)
    return targets


def _has_weights(snapshot: Path) -> bool:
    from backend.models.registry import ModelRegistry
    if ModelRegistry._has_model_weights(snapshot):
        return True
    for root, dirs, files in os.walk(snapshot):
        if any(d.endswith((".mlmodelc", ".mlpackage")) for d in dirs):
            return True
        for name in files:
            entry = Path(root) / name
            try:
                if entry.suffix.lower() in WEIGHT_SUFFIXES or entry.stat().st_size >= LARGE_FILE:
                    return True
            except OSError:
                continue
    return False


def _recent(path: Path, seconds: float) -> bool:
    """Whether anything in `path` (links themselves, not their targets) changed in the last `seconds`."""
    if seconds <= 0:
        return False
    cutoff = time.time() - seconds
    try:
        if path.lstat().st_mtime >= cutoff:
            return True
        for root, dirs, files in os.walk(path):
            for name in dirs + files:
                if (Path(root) / name).lstat().st_mtime >= cutoff:
                    return True
    except OSError:
        return True   # changing under us: leave it alone
    return False


def _hub_leftovers(hub: Path, library: set[Path], active: set[str], partials: list[dict],
                   recent_seconds: float) -> list[Leftover]:
    found: list[Leftover] = []
    partial_repos = {p["repo"].lower() for p in partials}
    for partial in partials:
        if partial["repo"].lower() in active:
            continue
        folder = hub / ("models--" + partial["repo"].replace("/", "--"))
        found.append(_make("unfinished", folder, int(partial.get("bytes", 0)), partial["repo"],
                           f"Unfinished download of {partial['repo']}"))
    links = _snapshot_links(hub)
    for folder in sorted(hub.glob("models--*")):
        if not folder.is_dir() or folder.is_symlink():
            continue
        repo = _repo_id(folder)
        if repo.lower() in active or _recent(folder, recent_seconds):
            continue
        snapshots = [s for s in (folder / "snapshots").glob("*") if s.is_dir()]
        in_library = any(Path(p).is_relative_to(folder) for p in library)
        if repo.lower() not in partial_repos and not in_library and not any(_has_weights(s) for s in snapshots):
            found.append(_make("no_weights", folder, _size(folder), repo,
                               f"{repo} — details only, no model weights"))
            continue
        for blob in sorted((folder / "blobs").glob("*")):
            if blob.is_file() and not blob.name.endswith(".incomplete") and blob.resolve() not in links:
                found.append(_make("unused_file", blob, blob.stat().st_size, repo,
                                   f"Unused file in {repo}"))
        for snapshot in snapshots:
            original = snapshot / "original"
            has_root_weights = any(p.suffix == ".safetensors" for p in snapshot.iterdir()
                                   if not p.is_dir())
            if not original.is_dir() or not has_root_weights:
                continue
            size = sum(_original_only_blobs(original, links).values())
            if size:
                found.append(_make("original_weights", original, size, repo,
                                   f"{repo} — duplicate original/ weights"))
    for blob in sorted((hub / "blobs").rglob("*")) if (hub / "blobs").is_dir() else []:
        if (not blob.is_file() or blob.name.startswith(".") or blob.suffix in (".lock", ".refs")
                or blob.resolve() in links):
            continue
        if not _root_blob_unused(blob, hub, recent_seconds):
            continue
        found.append(_make("unused_file", blob, blob.stat().st_size, "", "Unused shared file"))
    return found


def _original_only_blobs(original: Path, links: dict[Path, list[Path]]) -> dict[Path, int]:
    """Blobs referenced only from entries under `original/`, with their sizes."""
    blobs: dict[Path, int] = {}
    for entry in original.rglob("*"):
        if not entry.is_symlink():
            continue
        blob = Path(os.path.realpath(entry))
        if blob.is_file() and all(e.is_relative_to(original) for e in links.get(blob, [])):
            blobs[blob] = blob.stat().st_size
    return blobs


def _root_blob_unused(blob: Path, hub: Path, recent_seconds: float) -> bool:
    siblings = [blob, blob.with_name(blob.name + ".lock"), blob.with_name(blob.name + ".refs")]
    if any(_recent(p, recent_seconds) for p in siblings if p.exists()):
        return False
    refs = blob.with_name(blob.name + ".refs")
    try:
        lines = [line.strip() for line in refs.read_text(encoding="utf-8").splitlines() if line.strip()]
    except OSError:
        lines = []
    return not any((hub / line).exists() for line in lines if ".." not in Path(line).parts)


def _dataset_leftovers(datasets: Path, recent_seconds: float) -> list[Leftover]:
    found = []
    for top in sorted(p for p in datasets.iterdir() if p.is_dir() and not p.name.startswith(("_", "."))):
        if top.name == "downloads" or _recent(top, recent_seconds):   # downloads/: raw files, not an entry
            continue
        entries = [e for e in top.glob("*/*/*") if e.is_dir()]
        unfinished = [e for e in entries if not (e / "dataset_info.json").is_file()]
        name = top.name.split("___")[-1]
        if entries and len(unfinished) == len(entries):
            found.append(_make("unfinished_dataset", top, _size(top), "",
                               f"{name} — unfinished dataset download"))
            continue
        for entry in unfinished:
            found.append(_make("unfinished_dataset", entry, _size(entry), "",
                               f"{name} — unfinished dataset download"))
    return found


def find_leftovers(hub_cache: Path, datasets_cache: Optional[Path], library_paths: set[Path],
                   active_repos: set[str], partials: list[dict],
                   recent_seconds: float = RECENT_SECONDS) -> list[Leftover]:
    found: list[Leftover] = []
    if hub_cache.is_dir():
        found += _hub_leftovers(hub_cache, {Path(p) for p in library_paths},
                                {r.lower() for r in active_repos}, partials, recent_seconds)
    if datasets_cache is not None and datasets_cache.is_dir():
        found += _dataset_leftovers(datasets_cache, recent_seconds)
    return found


def delete_leftover(item: Leftover, hub_cache: Path, datasets_cache: Optional[Path], *, registry) -> int:
    """Delete one leftover and return the bytes freed. Refuses anything outside the two caches."""
    path = Path(item.path)
    roots = [hub_cache] + ([datasets_cache] if datasets_cache is not None else [])
    if not any(path.is_relative_to(root) and path != root for root in roots):
        raise ValueError(f"Refusing to delete outside the Hugging Face caches: {path}")
    if item.kind == "unfinished":
        return int(registry.delete_partial_download(item.repo)["bytes_freed"])
    if item.kind == "no_weights":
        size = _size(path)
        shutil.rmtree(path)
        shutil.rmtree(hub_cache / ".locks" / path.name, ignore_errors=True)
        return size
    if item.kind == "original_weights":
        blobs = _original_only_blobs(path, _snapshot_links(hub_cache))
        shutil.rmtree(path)
        for blob in blobs:
            blob.unlink(missing_ok=True)
        return sum(blobs.values())
    if item.kind == "unused_file":
        size = path.stat().st_size if path.exists() else 0
        path.unlink(missing_ok=True)
        for suffix in (".lock", ".refs"):
            path.with_name(path.name + suffix).unlink(missing_ok=True)
        if path.parent.parent == hub_cache / "blobs":
            try:
                path.parent.rmdir()
            except OSError:
                pass
        return size
    if item.kind == "unfinished_dataset":
        size = _size(path)
        shutil.rmtree(path)
        for lock in path.parent.glob(path.name + "*.lock"):
            lock.unlink(missing_ok=True)
        return size
    raise ValueError(f"Unknown leftover kind '{item.kind}'")

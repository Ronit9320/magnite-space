"""Walk a place and classify what is in it: model folders, GGUF files, adapters, dataset files and
Hugging Face dataset-cache splits. Read-only: nothing here changes the disk."""
from __future__ import annotations

import json
import os
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable, Iterable, Optional

from backend.models.adapterfiles import is_adapter_gguf
from backend.models.resolution import has_transformer_weights
from backend.storage.places import Place
from backend.training.datasets import arrow_split_files

DATASET_MIN_BYTES = 1_000_000
DATASET_FORMATS = {".jsonl": "jsonl", ".ndjson": "jsonl", ".json": "jsonl", ".csv": "csv",
                   ".parquet": "parquet", ".pq": "parquet"}
SKIP_DIRS = {".git", "node_modules", "__pycache__", "venv", ".venv"}


@dataclass
class Find:
    kind: str     # model_dir | gguf | adapter | dataset_file | hf_dataset_split
    path: Path
    place: str
    size: int
    extra: dict = field(default_factory=dict)


def _is_gguf(path: Path) -> bool:
    try:
        with open(path, "rb") as handle:
            return handle.read(4) == b"GGUF"
    except OSError:
        return False


def _tree_size(path: Path) -> int:
    total = 0
    for root, _dirs, files in os.walk(path):
        for name in files:
            try:
                total += os.stat(os.path.join(root, name)).st_size   # follows HF snapshot links
            except OSError:
                pass
    return total


def _adapter(path: Path) -> bool:
    return (path / "adapter_config.json").is_file() and any(
        (path / name).is_file() for name in ("adapter_model.safetensors", "adapter_model.bin"))


def _adapter_base(path: Path) -> str:
    try:
        config = json.loads((path / "adapter_config.json").read_text(encoding="utf-8"))
        return str(config.get("base_model_name_or_path") or "")
    except (OSError, ValueError, AttributeError):
        return ""


def hf_dataset_splits(entry: Path, place: str) -> list[Find]:
    """One find per split of a finished `datasets` cache entry (`<name>/<config>/<version>/<hash>`);
    an entry still being built (no dataset_info.json) gives none."""
    try:
        info = json.loads((entry / "dataset_info.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return []
    finds = []
    for split in sorted((info.get("splits") or {}) if isinstance(info, dict) else {}):
        files = [Path(f) for f in arrow_split_files(str(entry), split)]
        if not files:
            continue
        finds.append(Find(kind="hf_dataset_split", path=entry, place=place,
                          size=sum(p.stat().st_size for p in files),
                          extra={"split": split, "files": [str(p) for p in files], "format": "arrow",
                                 "name": entry.parents[2].name.split("___")[-1]}))
    return finds


def _classify_dir(path: Path, place: str) -> list[Find] | None:
    """Finds for a directory that is itself a model/adapter/dataset entry, else None (keep walking)."""
    if _adapter(path):
        return [Find("adapter", path, place, _tree_size(path), {"base_model": _adapter_base(path)})]
    if has_transformer_weights(path):
        return [Find("model_dir", path, place, _tree_size(path))]
    if (path / "dataset_info.json").is_file() and any(path.glob("*.arrow")):
        return hf_dataset_splits(path, place)
    return None


def walk(place: Place, skip: Iterable[Path], max_depth: int = 12, max_entries: int = 200_000,
         stop: Optional[Callable[[], bool]] = None) -> tuple[list[Find], bool]:
    """Everything usable under a place, and whether a depth/entry limit cut the walk short.
    `stop` is checked per folder; when it returns True the walk ends with what it found so far."""
    skipped = {Path(p) for p in skip}
    finds: list[Find] = []
    entries, limit_hit = 0, False
    stack = [(place.path, 0)]
    while stack:
        if stop is not None and stop():
            break
        folder, depth = stack.pop()
        if folder in skipped:
            continue
        if folder != place.path:
            found = _classify_dir(folder, place.key)
            if found is not None:
                finds.extend(found)
                continue
        if (folder / "pyvenv.cfg").is_file():
            continue
        try:
            items = sorted(os.scandir(folder), key=lambda e: e.name)
        except OSError:
            continue
        ggufs = []
        for item in items:
            entries += 1
            if entries > max_entries:
                return finds, True
            path = Path(item.path)
            try:
                if item.is_dir(follow_symlinks=False):
                    if item.name in SKIP_DIRS:
                        continue
                    if depth + 1 > max_depth:
                        limit_hit = True
                        continue
                    stack.append((path, depth + 1))
                elif item.is_file(follow_symlinks=False):
                    suffix = path.suffix.lower()
                    if suffix == ".gguf" and _is_gguf(path) and not is_adapter_gguf(path):
                        ggufs.append(path)
                    elif suffix in DATASET_FORMATS and item.stat().st_size >= DATASET_MIN_BYTES:
                        finds.append(Find("dataset_file", path, place.key, item.stat().st_size,
                                          {"format": DATASET_FORMATS[suffix]}))
            except OSError:
                continue
        projectors = [p for p in ggufs if "mmproj" in p.name.lower()]
        for path in ggufs:
            if path in projectors:
                continue
            extra = {"projector": str(projectors[0])} if projectors else {}
            finds.append(Find("gguf", path, place.key, path.stat().st_size, extra))
    finds.sort(key=lambda f: str(f.path))
    return finds, limit_hit

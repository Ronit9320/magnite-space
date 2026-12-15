"""The device scan: link what is usable, list what needs setup, find leftovers, and delete on request.

Linked items live in the existing model, adapter and dataset stores (see linking in each); this
service owns the saved folder/ignored state and the latest scan results.
"""
from __future__ import annotations

import logging
import os
import shutil
import threading
import time
from pathlib import Path
from typing import Callable, Optional

from backend.adapters.linking import link_adapter
from backend.storage.leftovers import RECENT_SECONDS, Leftover, _size, delete_leftover, find_leftovers
from backend.storage.places import Place, known_places, user_place
from backend.storage.scanstate import ScanState
from backend.storage.walker import Find, walk
from backend.training.datasets import parse_linked
from backend.training.schemas import DatasetMapping

logger = logging.getLogger(__name__)

STORE_PLACES = ("hf_hub", "hf_datasets", "ollama", "lmstudio", "gpt4all")   # sized as a whole


def _now() -> str:
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())


def _under(path: str | Path, root: str | Path) -> bool:
    return Path(path).is_relative_to(Path(root))


class DeviceScanner:
    def __init__(self, registry, datasets, adapters, state: ScanState,
                 places: Callable[[], list[Place]] = known_places, hub_cache: Optional[str] = None,
                 datasets_cache: Optional[str] = None, app_home: Optional[str] = None,
                 recent_seconds: float = RECENT_SECONDS):
        from huggingface_hub.constants import HF_HOME, HF_HUB_CACHE
        from backend.paths import app_home as default_home
        self.registry, self.datasets, self.adapters, self.state = registry, datasets, adapters, state
        self._places = places
        self.hub = Path(hub_cache or HF_HUB_CACHE)
        self.hf_datasets = Path(datasets_cache or os.environ.get("HF_DATASETS_CACHE")
                                or Path(HF_HOME) / "datasets")
        self.home = Path(app_home or default_home()).resolve()
        self.hub = self.hub.resolve()
        self.hf_datasets = self.hf_datasets.resolve()
        self._recent_seconds = recent_seconds
        self._generation = 0   # bumped by every scan: deletes of "all" must name the list the user saw
        self._lock = threading.RLock()
        self._running = False
        self._stop = threading.Event()
        self._thread: Optional[threading.Thread] = None
        self._scanned_places: list[Place] = []
        self._place_info: dict[str, dict] = {}
        self._needs_setup: list[dict] = []
        self._leftovers: list[Leftover] = []
        self._other: list[dict] = []
        self._limit_hit: list[str] = []

    # ---- scanning -------------------------------------------------------

    def start(self, include_user: bool) -> bool:
        with self._lock:
            if self._running:
                return False
            self._running = True
            self._stop.clear()
        self._thread = threading.Thread(target=self._run_logged, args=(include_user,), daemon=True,
                                        name="device-scan")
        self._thread.start()
        return True

    def _run_logged(self, include_user: bool) -> None:
        try:
            self._scan(include_user)
        except Exception:  # noqa: BLE001 -- a failed scan must never take the backend down
            logger.exception("Device scan failed")
        finally:
            with self._lock:
                self._running = False

    def stop(self, timeout: float = 10.0) -> None:
        """Stop a running scan (backend exit) and wait for it; what it already linked stays."""
        self._stop.set()
        thread = self._thread
        if thread is not None and thread is not threading.current_thread():
            thread.join(timeout)

    def run(self, include_user: bool) -> None:
        """Scan synchronously (tests, and the background thread's body)."""
        with self._lock:
            self._running = True
            self._stop.clear()
        try:
            self._scan(include_user)
        finally:
            with self._lock:
                self._running = False

    def _resolved_places(self) -> list[Place]:
        """Known places with symlinks resolved, so every path comparison below is like for like."""
        return [Place(p.key, p.path.resolve(), p.owner, p.read_only, p.label) for p in self._places()]

    def _scan(self, include_user: bool) -> None:
        known = self._resolved_places()
        places = list(known)
        if include_user:
            places += [user_place(str(Path(f).resolve())) for f in self.state.folders()]
        ignored = set(self.state.ignored())
        owned = self._owned_paths()
        info: dict[str, dict] = {}
        needs_setup: list[dict] = []
        limit_hit: list[str] = []
        seen: set[str] = set()
        for place in places:
            if self._stop.is_set():
                return
            entry = {"key": place.key, "label": place.label, "path": str(place.path), "owner": place.owner,
                     "read_only": place.read_only, "bytes": 0, "linked": 0}
            info[place.key] = entry
            if place.key in ("hf_hub", "ollama"):   # the library lists these itself; only sizes here
                entry["bytes"] = _size(place.path)
                continue
            # Every other known place, the app home and the hub cache are their own (or no) place.
            skip = [self.home, self.hub, self.hf_datasets / "downloads"] + [
                p.path for p in known if p.path != place.path and _under(p.path, place.path)]
            finds, hit = walk(place, skip=skip, stop=self._stop.is_set)
            if hit:
                limit_hit.append(place.key)
            for find in finds:
                if self._stop.is_set():
                    return
                key = f"{find.path}\0{find.extra.get('split', '')}"
                if key in seen or str(find.path) in ignored or str(find.path) in owned:
                    continue
                seen.add(key)
                if self._link(find, needs_setup, place):
                    entry["linked"] += 1
                    if place.key not in STORE_PLACES:
                        entry["bytes"] += find.size
            if place.key in STORE_PLACES:
                entry["bytes"] = _size(place.path)
            self.state.set_last_scan(place.key, _now())
        leftovers = find_leftovers(self.hub, self.hf_datasets, self._library_paths(),
                                   self.registry._active_hf_repos(), self.registry.list_partial_downloads(),
                                   self._recent_seconds)
        other = self._other_data(known, leftovers)
        with self._lock:
            if include_user or not self._scanned_places:
                self._scanned_places = places
                self._place_info = info
                self._needs_setup = needs_setup
            else:   # a known-places scan keeps the user folders' rows from the last full scan
                self._place_info = {**{k: v for k, v in self._place_info.items() if k.startswith("user:")}, **info}
                self._needs_setup = [n for n in self._needs_setup if n["place"].startswith("user:")] + needs_setup
            self._leftovers = leftovers
            self._other = other
            self._limit_hit = limit_hit
            self._generation += 1

    def _link(self, find: Find, needs_setup: list[dict], place: Place) -> bool:
        try:
            if find.kind in ("model_dir", "gguf"):
                self.registry.link_local(find.path, place.key, find.extra.get("projector", ""))
            elif find.kind == "adapter":
                link_adapter(self.adapters, find.path, place.key, find.extra.get("base_model", ""))
            elif find.kind == "dataset_file":
                try:
                    self.datasets.link(str(find.path), fmt=find.extra["format"], name="")
                except ValueError as exc:
                    needs_setup.append({"id": str(find.path), "path": str(find.path), "place": place.key,
                                        "format": find.extra["format"], "bytes": find.size, "reason": str(exc)})
                    return False
            elif find.kind == "hf_dataset_split":
                name = f"{find.extra.get('name', find.path.name)} · {find.extra['split']}"
                self.datasets.link(str(find.path), fmt="arrow", name=name, split=find.extra["split"])
            return True
        except (OSError, ValueError) as exc:
            logger.warning("Cannot link %s: %s", find.path, exc)
            return False

    def _owned_paths(self) -> set[str]:
        """Paths already in the library without being links (downloaded, imported, copied in)."""
        paths = {m.path for m in self.registry.list_models() if not m.meta.get("linked")}
        paths |= {a.path for a in self.adapters.list() if not a.meta.get("linked")}
        for d in self.datasets.list():
            if not self.datasets.is_linked(d):
                paths |= {d.source, d.path}   # the file it was imported from, and the app's own copy
        return paths

    def _library_paths(self) -> set[Path]:
        return {Path(m.path) for m in self.registry.list_models() if m.path}

    def _other_data(self, known: list[Place], leftovers: list[Leftover]) -> list[dict]:
        rows = []
        linked = [Path(d.path) for d in self.datasets.list() if self.datasets.is_linked(d)]
        leftover_paths = {lf.path for lf in leftovers}
        if self.hf_datasets.is_dir():
            for top in sorted(p for p in self.hf_datasets.iterdir() if p.is_dir() and not p.name.startswith((".", "_"))):
                if top in leftover_paths or any(_under(path, top) for path in linked):
                    continue
                rows.append({"id": f"hf_datasets:{top.name}", "label": top.name.split("___")[-1],
                             "path": str(top), "bytes": _size(top), "owner": "huggingface", "deletable": True})
        for place in known:
            if place.read_only:
                rows.append({"id": place.key, "label": place.label, "path": str(place.path),
                             "bytes": _size(place.path), "owner": place.owner, "deletable": False})
        return rows

    # ---- results --------------------------------------------------------

    def results(self) -> dict:
        with self._lock:
            info, needs, leftovers = dict(self._place_info), list(self._needs_setup), list(self._leftovers)
            other, limit_hit, running = list(self._other), list(self._limit_hit), self._running
        return {"running": running, "generation": self._generation, "last_scan": self.state.last_scan(), "places": list(info.values()),
                "linked": self.linked(), "needs_setup": needs, "leftovers": [lf.as_dict() for lf in leftovers],
                "other": other, "ignored": self.state.ignored(), "limit_hit": limit_hit,
                "folders": self.state.folders()}

    def linked(self) -> list[dict]:
        items = []
        for m in self.registry.list_models():
            if m.meta.get("linked"):
                items.append({"kind": "model", "id": m.id, "name": m.name, "path": m.path,
                              "place": m.meta.get("found_in", ""), "missing": not os.path.exists(m.path)})
        for a in self.adapters.list():
            if a.meta.get("linked"):
                items.append({"kind": "adapter", "id": a.id, "name": a.name, "path": a.path,
                              "place": a.meta.get("found_in", ""), "missing": not os.path.isdir(a.path)})
        for d in self.datasets.list():
            if self.datasets.is_linked(d):
                items.append({"kind": "dataset", "id": d.id, "name": d.name, "path": d.path,
                              "place": self._place_of(d.path), "missing": d.missing})
        return items

    def _place_of(self, path: str) -> str:
        places = self._places() + [user_place(f) for f in self.state.folders()]
        matches = [p for p in places if _under(path, p.path)]
        return max(matches, key=lambda p: len(p.path.parts)).key if matches else ""

    # ---- user actions -----------------------------------------------------

    def forget(self, path: str) -> None:
        self.state.ignore(path)

    def restore(self, path: str) -> None:
        self.state.restore(path)

    def add_folder(self, path: str) -> str:
        if path and os.path.isabs(path):
            resolved = Path(path).resolve()
            for root, what in ((self.home, "Magnite's own data folder"), (self.hub, "the Hugging Face model cache")):
                if _under(resolved, root):
                    raise ValueError(f"That folder is inside {what}, which is not scanned for links.")
        return self.state.add_folder(path)

    def remove_folder(self, path: str) -> int:
        if path not in self.state.folders():
            raise KeyError(path)
        with self._lock:
            if self._running:
                raise RuntimeError("A scan is running; remove the folder when it finishes.")
        key = f"user:{path}"
        known = [p.path for p in self._places()]
        removed = 0
        for m in self.registry.list_models():
            if m.meta.get("linked") and m.meta.get("found_in") == key:
                removed += self.registry._store.delete(m.id)
        for a in self.adapters.list():
            if a.meta.get("linked") and a.meta.get("found_in") == key:
                removed += self.adapters.delete(a.id)
        for d in self.datasets.list():
            if (self.datasets.is_linked(d) and _under(d.path, path)
                    and not any(_under(d.path, k) for k in known)):
                removed += self.datasets.delete(d.id)
        self.state.remove_folder(path)
        self.state.drop_ignored_under(path)
        with self._lock:
            self._place_info.pop(key, None)
            self._needs_setup = [n for n in self._needs_setup if n["place"] != key]
        return removed

    def link_needs_setup(self, path: str, mapping: DatasetMapping):
        with self._lock:
            entry = next((n for n in self._needs_setup if n["path"] == path), None)
        if entry is None:
            raise KeyError(path)
        record = self.datasets.link(path, fmt=entry["format"], name=Path(path).stem, mapping=mapping)
        with self._lock:
            self._needs_setup = [n for n in self._needs_setup if n["path"] != path]
        return record

    def delete_leftover(self, leftover_id: str) -> int:
        with self._lock:
            item = next((lf for lf in self._leftovers if lf.id == leftover_id), None)
            if item is None:
                raise KeyError(leftover_id)
            if self._running:
                raise RuntimeError("A scan is running; try again when it finishes.")
        with self.registry._sync_lock:   # a download started since the scan owns its folder now
            if item.repo and item.repo.lower() in self.registry._active_hf_repos():
                raise RuntimeError(f"{item.repo} is downloading now; it is no longer a leftover.")
            freed = delete_leftover(item, self.hub, self.hf_datasets, registry=self.registry)
        with self._lock:
            self._leftovers = [lf for lf in self._leftovers if lf.id != leftover_id]
        return freed

    def delete_all_leftovers(self, generation: int) -> int:
        with self._lock:
            if generation != self._generation:
                raise RuntimeError("The list of leftovers changed since you looked; review it and try again.")
            ids = [lf.id for lf in self._leftovers]
        return sum(self.delete_leftover(i) for i in ids)

    def delete_other(self, other_id: str) -> int:
        with self._lock:
            row = next((o for o in self._other if o["id"] == other_id), None)
        if row is None:
            raise KeyError(other_id)
        path = Path(row["path"])
        if not row["deletable"] or not _under(path, self.hf_datasets) or path == self.hf_datasets:
            raise PermissionError("This data belongs to another app and is not deleted from here.")
        size = _size(path)
        shutil.rmtree(path)
        with self._lock:
            self._other = [o for o in self._other if o["id"] != other_id]
        return size

    def linked_record(self, kind: str, item_id: str):
        record = {"model": self.registry.get_model, "adapter": self.adapters.get,
                  "dataset": self.datasets.get}[kind](item_id)
        if record is None or not (record.meta.get("linked") if kind != "dataset"
                                  else self.datasets.is_linked(record)):
            raise KeyError(item_id)
        return record

    def delete_linked_file(self, kind: str, item_id: str) -> int:
        """Delete the file or folder behind a linked item (after the user confirmed), then its record.
        The caller checks the item is not in use."""
        record = self.linked_record(kind, item_id)
        path = Path(parse_linked(record.source).path if kind == "dataset" else record.path).resolve()
        if _under(path, self.hub) or any(p.read_only and _under(path, p.path) for p in self._resolved_places()):
            raise PermissionError("These files belong to another app and are not deleted from here.")
        whole_dataset = (kind == "dataset" and record.format == "arrow" and len(path.parents) > 3
                         and path.parents[2].parent == self.hf_datasets)
        if whole_dataset:
            path = path.parents[2]   # a datasets-cache split: the whole downloaded dataset goes
        protected = (self.hub, self.hf_datasets, self.home, Path.home().resolve())
        if any(path == root or _under(root, path) for root in protected):
            raise PermissionError(f"Refusing to delete {path}: it holds other data.")
        size = _size(path) if path.exists() else 0
        if path.is_dir():
            shutil.rmtree(path)
        elif path.exists():
            path.unlink()
        if kind == "model":
            self.registry._store.delete(item_id)
        elif kind == "adapter":
            self.adapters.delete(item_id)
        else:
            self.datasets.delete(item_id)
            if whole_dataset:   # the other splits of the removed dataset folder
                for other in self.datasets.list():
                    if self.datasets.is_linked(other) and _under(other.path, path):
                        self.datasets.delete(other.id)
        return size

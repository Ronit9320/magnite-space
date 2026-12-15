"""The scan's saved state: folders the user added, links they removed, and when places were scanned."""
from __future__ import annotations

import json
import os
import threading
from pathlib import Path


class ScanState:
    def __init__(self, path: str):
        self._path = path
        self._lock = threading.Lock()
        self._data = self._load()

    def _load(self) -> dict:
        try:
            with open(self._path, encoding="utf-8") as handle:
                data = json.load(handle)
        except (OSError, ValueError):
            data = {}
        if not isinstance(data, dict):
            data = {}
        return {
            "folders": [f for f in data.get("folders", []) if isinstance(f, str)],
            "ignored": [p for p in data.get("ignored", []) if isinstance(p, str)],
            "last_scan": {k: v for k, v in (data.get("last_scan") or {}).items()
                          if isinstance(k, str) and isinstance(v, str)},
        }

    def _save(self) -> None:
        tmp = self._path + ".tmp"
        os.makedirs(os.path.dirname(self._path) or ".", exist_ok=True)
        with open(tmp, "w", encoding="utf-8") as handle:
            json.dump(self._data, handle, indent=1)
        os.replace(tmp, self._path)

    def folders(self) -> list[str]:
        with self._lock:
            return list(self._data["folders"])

    def add_folder(self, path: str) -> str:
        if not path or not os.path.isabs(path):
            raise ValueError("Choose a folder by its full path.")
        resolved = Path(path).resolve()
        if not resolved.is_dir():
            raise ValueError(f"Folder not found: {path}")
        folder = str(resolved)
        with self._lock:
            if folder not in self._data["folders"]:
                self._data["folders"].append(folder)
                self._save()
        return folder

    def remove_folder(self, path: str) -> None:
        with self._lock:
            if path in self._data["folders"]:
                self._data["folders"].remove(path)
                self._save()

    def ignored(self) -> list[str]:
        with self._lock:
            return list(self._data["ignored"])

    def ignore(self, path: str) -> None:
        with self._lock:
            if path not in self._data["ignored"]:
                self._data["ignored"].append(path)
                self._save()

    def restore(self, path: str) -> None:
        with self._lock:
            if path in self._data["ignored"]:
                self._data["ignored"].remove(path)
                self._save()

    def drop_ignored_under(self, folder: str) -> None:
        root = Path(folder)
        with self._lock:
            kept = [p for p in self._data["ignored"] if not Path(p).is_relative_to(root)]
            if kept != self._data["ignored"]:
                self._data["ignored"] = kept
                self._save()

    def set_last_scan(self, key: str, iso: str) -> None:
        with self._lock:
            self._data["last_scan"][key] = iso
            self._save()

    def last_scan(self) -> dict[str, str]:
        with self._lock:
            return dict(self._data["last_scan"])

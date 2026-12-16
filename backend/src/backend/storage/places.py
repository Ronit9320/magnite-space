"""Known places where models and datasets live on this computer."""
from __future__ import annotations

import os
import re
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Mapping, Optional


@dataclass(frozen=True)
class Place:
    key: str          # hf_hub | hf_datasets | ollama | lmstudio | gpt4all | downloads | user:<abs path>
    path: Path
    owner: str        # huggingface | ollama | lmstudio | gpt4all | user
    read_only: bool   # files here belong to another app: never linked for deletion
    label: str


def user_place(folder: str) -> Place:
    path = Path(folder)
    return Place(key=f"user:{path}", path=path, owner="user", read_only=False, label=str(path))


def _hf_home(home: Path, env: Mapping[str, str]) -> Path:
    if env.get("HF_HOME"):
        return Path(os.path.expanduser(env["HF_HOME"]))
    xdg = env.get("XDG_CACHE_HOME")
    return (Path(xdg) if xdg else home / ".cache") / "huggingface"


def _downloads(home: Path) -> Path:
    if sys.platform.startswith("linux"):
        try:
            text = (home / ".config" / "user-dirs.dirs").read_text(encoding="utf-8")
        except OSError:
            text = ""
        match = re.search(r'^XDG_DOWNLOAD_DIR="([^"]+)"', text, re.MULTILINE)
        if match:
            named = Path(match.group(1).replace("$HOME", str(home)))
            # Some desktops point it at home itself; that is not a downloads folder.
            if named.resolve() != home.resolve():
                return named
    return home / "Downloads"


def _gpt4all(home: Path, env: Mapping[str, str]) -> Path:
    if sys.platform == "darwin":
        return home / "Library" / "Application Support" / "nomic.ai" / "GPT4All"
    if sys.platform.startswith("win"):
        return Path(env.get("LOCALAPPDATA", str(home / "AppData" / "Local"))) / "nomic.ai" / "GPT4All"
    return home / ".local" / "share" / "nomic.ai" / "GPT4All"


def known_places(home: Optional[Path] = None, env: Optional[Mapping[str, str]] = None) -> list[Place]:
    """Each known place that exists, in a fixed order. Explicit `home`/`env` are for tests;
    by default the Hugging Face locations come from huggingface_hub's own constants."""
    explicit = home is not None or env is not None
    home = Path(home) if home is not None else Path.home()
    env = dict(os.environ) if env is None else dict(env)
    if explicit:
        base = _hf_home(home, env)
        hub = Path(env.get("HF_HUB_CACHE") or base / "hub")
    else:
        from huggingface_hub import constants
        base, hub = Path(constants.HF_HOME), Path(constants.HF_HUB_CACHE)
    datasets = Path(env.get("HF_DATASETS_CACHE") or base / "datasets")
    candidates = [
        ("hf_hub", hub, "huggingface", False, "Hugging Face model cache"),
        ("hf_datasets", datasets, "huggingface", False, "Hugging Face datasets cache"),
        ("ollama", Path(env.get("OLLAMA_MODELS") or home / ".ollama" / "models"), "ollama", True, "Ollama"),
        ("lmstudio", home / ".lmstudio" / "models", "lmstudio", True, "LM Studio"),
        ("lmstudio", home / ".cache" / "lm-studio" / "models", "lmstudio", True, "LM Studio"),
        ("gpt4all", _gpt4all(home, env), "gpt4all", True, "GPT4All"),
        ("downloads", _downloads(home), "user", False, "Downloads"),
    ]
    places, seen = [], set()
    for key, path, owner, read_only, label in candidates:
        if key in seen or not path.is_dir():
            continue
        seen.add(key)
        places.append(Place(key=key, path=path, owner=owner, read_only=read_only, label=label))
    return places

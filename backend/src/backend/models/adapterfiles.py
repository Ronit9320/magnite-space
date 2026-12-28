"""Telling LoRA adapters from models.

Before a download only file names are known, so ``is_adapter_name`` is a hint. Once a file is on
disk its GGUF header decides. Nothing here imports an ML runtime.
"""
from __future__ import annotations

from dataclasses import dataclass
from functools import lru_cache
from pathlib import Path, PurePosixPath
import re
import struct
from typing import Iterable

ADAPTER_NOT_MODEL = "This file is an adapter for another model, not a model."
ADAPTER_WEIGHTS = "adapter_model.safetensors"   # what PEFT calls them

_WORD = re.compile(r"(?:^|[/._-])(?:lora|adapter)s?(?=[/._-]|$)", re.IGNORECASE)
# "foo-lora-Q4_K_M.gguf" is a full model with a LoRA merged in: adapters themselves are not quantized like that.
_MERGED = re.compile(r"(?:^|[._-])(?:merged|I?Q\d(?:_[A-Z0-9]+)*)(?=[._-]|$)", re.IGNORECASE)
_FULL_WEIGHTS = {"model.safetensors", "model.safetensors.index.json", "pytorch_model.bin",
                 "pytorch_model.bin.index.json"}

MAX_KEYS = 4096
_MAX_STRING = 1024**2
_MAX_READ = 16 * 1024**2
STRING, _ARRAY = 8, 9
_SIZES = {0: 1, 1: 1, 2: 2, 3: 2, 4: 4, 5: 4, 6: 4, 7: 1, 10: 8, 11: 8, 12: 8}


@dataclass(frozen=True)
class GgufHeader:
    architecture: str = ""
    type: str = ""
    adapter_type: str = ""


class GgufReader:
    """Bounded reads: a damaged or hostile header ends in ValueError, never in a huge read."""

    def __init__(self, handle, limit: int = _MAX_READ):
        self._handle = handle
        self._limit = self._left = limit

    @property
    def position(self) -> int:
        return self._limit - self._left

    def take(self, size: int) -> bytes:
        if size > self._left:
            raise ValueError("GGUF metadata is too large")
        self._left -= size
        data = self._handle.read(size)
        if len(data) != size:
            raise ValueError("GGUF metadata is cut short")
        return data

    def number(self, form: str) -> int:
        return struct.unpack("<" + form, self.take(struct.calcsize("<" + form)))[0]

    def string(self) -> str:
        size = self.number("Q")
        if size > _MAX_STRING:
            raise ValueError("GGUF string is too long")
        return self.take(size).decode("utf-8", "replace")

    def skip_strings(self, count: int) -> None:
        """Pass over `count` strings. A vocabulary has hundreds of thousands, so this is a tight loop."""
        read, left, unpack = self._handle.read, self._left, struct.Struct("<Q").unpack
        for _ in range(count):   # each one is charged at least 8 bytes, so this is bounded
            head = read(8)
            if len(head) != 8:
                raise ValueError("GGUF metadata is cut short")
            size = unpack(head)[0]
            left -= 8 + size
            if size > _MAX_STRING or left < 0:
                raise ValueError("GGUF metadata is too large")
            if len(read(size)) != size:
                raise ValueError("GGUF metadata is cut short")
        self._left = left

    def skip(self, kind: int) -> None:
        if kind == STRING:
            self.string()
        elif kind == _ARRAY:
            item, count = self.number("I"), self.number("Q")
            if item == STRING:
                self.skip_strings(count)
            elif item in _SIZES:
                self.take(_SIZES[item] * count)
            else:
                raise ValueError("Unsupported GGUF array")
        elif kind in _SIZES:
            self.take(_SIZES[kind])
        else:
            raise ValueError("Unknown GGUF value type")


@lru_cache(maxsize=512)
def _read_header(path: str, _size: int, _modified: int) -> GgufHeader | None:
    names = {"general.architecture": "architecture", "general.type": "type", "adapter.type": "adapter_type"}
    found: dict[str, str] = {}
    try:
        with open(path, "rb") as handle:
            reader = GgufReader(handle)
            if reader.take(4) != b"GGUF" or reader.number("I") not in (2, 3):
                return None
            reader.number("Q")   # tensors
            count = reader.number("Q")
            if count > MAX_KEYS:
                return None
            for _ in range(count):
                key = reader.string()
                if key.startswith("tokenizer."):
                    break   # only models carry one, and it is long
                kind = reader.number("I")
                if key in names and kind == STRING:
                    found[names[key]] = reader.string()
                    if len(found) == len(names):
                        break
                else:
                    reader.skip(kind)
    except (OSError, ValueError, struct.error):
        return None
    return GgufHeader(**found)


def read_gguf_header(path: Path) -> GgufHeader | None:
    """What a GGUF file says it is, or None when that cannot be read. Never raises."""
    try:
        info = Path(path).stat()
    except (OSError, ValueError):
        return None
    return _read_header(str(path), info.st_size, info.st_mtime_ns)


def is_adapter_gguf(path: Path) -> bool:
    header = read_gguf_header(path)
    return header is not None and header.type == "adapter"


def is_adapter_name(path: str) -> bool:
    """Whether a repository path looks like a GGUF adapter rather than a model."""
    if not path.lower().endswith(".gguf"):
        return False
    stem = path[:-len(".gguf")]
    return bool(_WORD.search(stem)) and not _MERGED.search(PurePosixPath(stem).name)


def repo_adapter_kind(files: Iterable[str]) -> str:
    """"peft", "pickle" or "gguf" for an adapter repository; "" for anything else."""
    files = set(files)
    if files & _FULL_WEIGHTS:
        return ""
    if "adapter_config.json" in files:
        if "adapter_model.safetensors" in files:
            return "peft"
        if "adapter_model.bin" in files:
            return "pickle"
    ggufs = [f for f in files if f.lower().endswith(".gguf") and "mmproj" not in f.lower()]
    return "gguf" if ggufs and all(is_adapter_name(f) for f in ggufs) else ""


def is_adapter_only(path: Path) -> bool:
    """Whether a file or folder on disk holds an adapter and no model."""
    from backend.models.resolution import gguf_file, has_transformer_weights

    path = Path(path)
    if path.is_file():
        return is_adapter_gguf(path)
    if not path.is_dir() or has_transformer_weights(path) or gguf_file(path) is not None:
        return False
    peft = (path / "adapter_config.json").is_file() and any(
        (path / name).is_file() for name in ("adapter_model.safetensors", "adapter_model.bin"))
    return peft or any(is_adapter_gguf(file) for file in path.rglob("*.gguf"))

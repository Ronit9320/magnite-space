"""Whether a GGUF adapter fits a GGUF model, decided from both files' headers.

llama.cpp makes the same checks while loading, but reports the reason only in its log, and by then the
working model is gone. The rules follow llama-adapter.cpp of llama-cpp-python 0.3.35. No ML runtime is needed.
"""
from __future__ import annotations

from dataclasses import dataclass
from functools import lru_cache
import math
from pathlib import Path
import struct

from backend.inference.gguf import model_parts
from backend.models.adapterfiles import MAX_KEYS, STRING, GgufReader, read_gguf_header

DAMAGED = "This adapter file is damaged or incomplete."

_MAX_HEADER = 64 * 1024**2   # per file: a large vocabulary takes several MiB
_MAX_TENSORS = 100_000
_MAX_PARTS = 999
_UINT32, _FLOAT32 = 4, 6
# ggml type -> (values per block, bytes per block), for the types adapters are saved in.
_BLOCKS = {0: (1, 4), 1: (1, 2), 8: (32, 34), 30: (1, 2)}
_KEYS = {"general.architecture": "architecture", "general.type": "type", "adapter.type": "adapter_type"}


@dataclass(frozen=True)
class GgufTensors:
    architecture: str
    type: str
    adapter_type: str
    alora: bool                          # it only works after a trigger phrase
    shapes: dict[str, tuple[int, ...]]   # GGUF order, at least two sizes
    types: dict[str, int]                # ggml types
    alpha: float = 0.0
    heads: tuple[int, int] = (0, 0)      # attention and key/value heads; zeros when they differ between layers

    @property
    def rank(self) -> int:
        return max((b[0] for name, b in self.shapes.items() if name.endswith(".lora_b")), default=0)

    @property
    def targets(self) -> list[str]:
        """The kinds of layers an adapter changes: attn_q for blk.0.attn_q.weight.lora_a."""
        return sorted({name.split(".")[-3] for name in self.shapes
                       if name.endswith(".lora_a") and name.count(".") >= 2})


def _read_part(path: Path) -> tuple[dict, bool, dict[str, tuple[int, ...]], dict[str, int]]:
    found: dict = {}
    shapes: dict[str, tuple[int, ...]] = {}
    types: dict[str, int] = {}
    alora, alignment, data_end = False, 32, 0
    with open(path, "rb") as handle:
        reader = GgufReader(handle, _MAX_HEADER)
        if reader.take(4) != b"GGUF" or reader.number("I") not in (2, 3):
            raise ValueError("Not a GGUF file")
        tensors, keys = reader.number("Q"), reader.number("Q")
        if tensors > _MAX_TENSORS or keys > MAX_KEYS:
            raise ValueError("GGUF header is too large")
        for _ in range(keys):
            key, kind = reader.string(), reader.number("I")
            if key in _KEYS and kind == STRING:
                found[_KEYS[key]] = reader.string()
            elif key == "general.alignment" and kind == _UINT32:
                alignment = reader.number("I")
            elif key.endswith((".attention.head_count", ".attention.head_count_kv")):
                found[key.rsplit(".", 1)[-1]] = reader.number("I") if kind == _UINT32 else 0
                if kind != _UINT32:
                    reader.skip(kind)
            elif key == "adapter.lora.alpha" and kind == _FLOAT32:
                value = struct.unpack("<f", reader.take(4))[0]
                found["alpha"] = value if math.isfinite(value) else 0.0
            else:
                alora = alora or key == "adapter.alora.invocation_tokens"
                reader.skip(kind)
        for _ in range(tensors):
            name, dimensions = reader.string(), reader.number("I")
            if not 1 <= dimensions <= 4:
                raise ValueError("Unsupported GGUF tensor")
            shape = tuple(reader.number("Q") for _ in range(dimensions))
            kind, offset = reader.number("I"), reader.number("Q")
            size = 1
            for length in shape:
                size *= length
            values, stored = _BLOCKS.get(kind, (1, 0))
            data_end = max(data_end, offset + size // values * stored)
            shapes[name] = shape + (1,) * (2 - dimensions)
            types[name] = kind
        start = reader.position
    if alignment < 1:
        raise ValueError("Invalid GGUF alignment")
    start += -start % alignment
    if start + data_end > path.stat().st_size:
        raise ValueError("GGUF tensors are cut short")
    return found, alora, shapes, types


@lru_cache(maxsize=64)
def _read(parts: tuple[tuple[str, int, int], ...]) -> GgufTensors:
    found: dict = {}
    shapes: dict[str, tuple[int, ...]] = {}
    types: dict[str, int] = {}
    alora = False
    for number, (path, _size, _modified) in enumerate(parts):
        part = _read_part(Path(path))
        if number == 0:   # the first part describes the whole model
            found, alora = part[0], part[1]
        shapes.update(part[2])
        types.update(part[3])
    heads = found.get("head_count", 0)
    shared = found.get("head_count_kv", heads)
    return GgufTensors(found.get("architecture", ""), found.get("type", ""), found.get("adapter_type", ""), alora,
                       shapes, types, found.get("alpha", 0.0), (heads, shared) if heads and shared else (0, 0))


def read_tensors(path: Path) -> GgufTensors:
    """What a GGUF file, or all parts of a split one, holds. ValueError when that cannot be read."""
    parts = model_parts(path)
    if len(parts) > _MAX_PARTS:
        raise ValueError("Too many GGUF parts")
    try:
        stats = [(str(part), part.stat()) for part in parts]
        return _read(tuple((name, info.st_size, info.st_mtime_ns) for name, info in stats))
    except (OSError, struct.error, OverflowError) as exc:
        raise ValueError(f"Cannot read this GGUF file: {exc}") from exc


def _pairs(adapter: GgufTensors) -> dict[str, tuple[tuple[int, ...], tuple[int, ...]]]:
    """The model part each LoRA pair changes. Raises for anything llama.cpp would refuse, and for what it
    accepts while loading but aborts the whole process on at the first message."""
    halves: dict[str, dict[str, tuple[int, ...]]] = {}
    for name, shape in adapter.shapes.items():
        stem, _, half = name.rpartition(".")
        if stem and half in ("lora_a", "lora_b"):
            if adapter.types[name] not in _BLOCKS or 0 in shape:
                raise ValueError(DAMAGED)
            halves.setdefault(stem, {})[half] = shape
        elif not name.endswith("_norm.weight"):   # llama.cpp ignores those
            raise ValueError(DAMAGED)
    if not halves or any(len(pair) != 2 for pair in halves.values()):
        raise ValueError(DAMAGED)
    pairs = {name: (pair["lora_a"], pair["lora_b"]) for name, pair in halves.items()}
    # The rank: embeddings store the first half the other way round.
    if any(a[0 if _is_embedding(name) else 1] != b[0] or _experts(a) != _experts(b) for name, (a, b) in pairs.items()):
        raise ValueError(DAMAGED)
    return pairs


def _experts(shape: tuple[int, ...]) -> tuple[int, ...]:
    """The sizes past the second: how many experts a mixture-of-experts layer has."""
    return (shape + (1, 1))[2:4]


def _is_embedding(name: str) -> bool:
    return name.endswith("token_embd.weight")


def check_adapter_file(path: Path) -> GgufTensors:
    """The adapter in a GGUF file. Raises ValueError with a plain reason when it cannot be used."""
    try:
        adapter = read_tensors(path)
    except ValueError as exc:
        raise ValueError(DAMAGED) from exc
    if adapter.type != "adapter":
        raise ValueError("This file is not an adapter.")
    if adapter.adapter_type != "lora":
        raise ValueError("Only LoRA adapters are supported.")
    if adapter.alora:
        raise ValueError("This adapter only works after a trigger phrase, which is not supported.")
    if not adapter.architecture:
        raise ValueError(DAMAGED)
    _pairs(adapter)
    return adapter


def misfit(adapter: Path, model: Path, name: str = "") -> str:
    """Why an adapter cannot be used with a model, or "" when it can. `name` is what to call the model."""
    try:
        return misfit_with(check_adapter_file(adapter), model, name)
    except ValueError as exc:
        return str(exc)


def misfit_with(lora: GgufTensors, model: Path, name: str = "") -> str:
    """The same for an adapter that is not a file yet."""
    name = name or Path(model).name
    header = read_gguf_header(model)   # much quicker than all tensors, and usually enough to say no
    if header is not None and header.architecture and header.architecture != lora.architecture:
        return f"This adapter is for {lora.architecture} models. {name} is a {header.architecture} model."
    try:
        base = read_tensors(model).shapes
    except ValueError:
        return f"{name} could not be read. It may be damaged or incomplete."
    missing = False
    for part, (a, b) in _pairs(lora).items():
        shape = base.get(part)
        if shape is None:
            missing = True
        elif part == "token_embd.weight" and "output.weight" not in base:
            # The model uses its embeddings as the output layer too, where llama.cpp applies this pair wrongly.
            return f"This adapter also changes the word embeddings, which does not work with {name}."
        elif ((shape[0], shape[1]) != ((b[1], a[1]) if _is_embedding(part) else (a[0], b[1]))
              or _experts(shape) != _experts(a)):
            return f"This adapter was made for a model of a different size than {name}."
    return f"This adapter changes parts that {name} does not have." if missing else ""

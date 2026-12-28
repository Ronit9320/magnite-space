"""Making a GGUF copy of a standard (PEFT) LoRA adapter, so that llama.cpp can run it on a GGUF model.

The values stay the same: parts get their GGUF names, and Llama's rotated halves are reordered the way
llama.cpp's own converter does it. Only numpy is needed, not the original model or an ML runtime.
An adapter is converted completely or refused with the reason: nothing is ever left out.
"""
from __future__ import annotations

from dataclasses import dataclass
import hashlib
import json
import logging
import math
import os
from pathlib import Path
import re
import shutil
import struct
from typing import Iterable

import numpy as np

from backend.adapters.gguf_fit import GgufTensors, misfit, read_tensors
from backend.adapters.validation import validate_weights
from backend.models.adapterfiles import ADAPTER_WEIGHTS

logger = logging.getLogger(__name__)

# GGUF architecture -> the Transformers classes whose adapters are known to convert exactly.
_CLASSES = {
    "llama": ("LlamaForCausalLM", "MistralForCausalLM"), "qwen2": ("Qwen2ForCausalLM",),
    "qwen3": ("Qwen3ForCausalLM",), "gemma2": ("Gemma2ForCausalLM",),
    "gemma3": ("Gemma3ForCausalLM", "Gemma3ForConditionalGeneration"), "phi3": ("Phi3ForCausalLM",),
}
FAMILIES = frozenset(_CLASSES)

_PARTS = {
    "self_attn.q_proj": "attn_q", "self_attn.k_proj": "attn_k", "self_attn.v_proj": "attn_v",
    "self_attn.o_proj": "attn_output", "self_attn.qkv_proj": "attn_qkv", "mlp.gate_proj": "ffn_gate",
    "mlp.down_proj": "ffn_down", "mlp.up_proj": "ffn_up", "mlp.gate_up_proj": "ffn_up",
}
_KEY = re.compile(r"(?:base_model\.model\.)?(.+)\.lora_([AB])\.weight")
_LAYER = re.compile(r"(?:model\.)?(?:language_model\.)?(?:model\.)?layers\.(\d+)\.(.+)")
_DTYPES = {"F32": "<f4", "F16": "<f2", "BF16": "<u2"}
# Other ways to start training (PiSSA, OLoRA, ...) change the base model too, which a copy cannot carry.
_PLAIN_STARTS = (True, False, None, "gaussian", "eva", "orthogonal")
_ALIGNMENT = 32
_VERSION = 1   # raise it when the same adapter converts differently: older copies are then made again


class NotConvertible(ValueError):
    """This adapter has no exact GGUF form. The text says why, in words for the user."""

    def __init__(self, reason: str):
        super().__init__("This adapter cannot be used with GGUF models: " + reason)


@dataclass(frozen=True)
class _Tensor:
    key: str                 # its name in the safetensors file
    dtype: str
    shape: tuple[int, int]   # as PyTorch counts: lora_A is (rank, inputs), lora_B (outputs, rank)
    offset: int              # from the start of the file


def family_of(architecture: str) -> str:
    """The GGUF architecture of a Transformers class, or "" when its adapters are not supported."""
    return next((family for family, classes in _CLASSES.items() if architecture in classes), "")


def _check_config(config: dict) -> None:
    if config.get("use_dora"):
        raise NotConvertible("it uses DoRA.")
    if config.get("modules_to_save"):
        raise NotConvertible("it also replaces whole layers.")
    if config.get("bias") not in (None, "none") or config.get("lora_bias"):
        raise NotConvertible("it also changes bias values.")
    if config.get("rank_pattern") or config.get("alpha_pattern"):
        raise NotConvertible("its strength differs between layers.")
    if config.get("init_lora_weights") not in _PLAIN_STARTS:
        raise NotConvertible("it was trained from a modified copy of the model.")
    if config.get("alora_invocation_tokens"):
        raise NotConvertible("it only works after a trigger phrase.")
    if config.get("layer_replication"):
        raise NotConvertible("it repeats layers of the model.")
    if any(value for key, value in config.items() if key.startswith("use_") and key != "use_rslora"):
        raise NotConvertible("it uses a kind of LoRA that is not supported.")


def _gguf_name(key: str) -> str:
    """blk.0.attn_q.weight.lora_a for base_model.model.model.layers.0.self_attn.q_proj.lora_A.weight."""
    if "lora_magnitude_vector" in key:
        raise NotConvertible("it uses DoRA.")
    if key.endswith((".lora_A.bias", ".lora_B.bias")):
        raise NotConvertible("it also changes bias values.")
    found = _KEY.fullmatch(key)
    module = found[1] if found else ""
    if ".lora_embedding_" in key or module.rsplit(".", 1)[-1] in ("embed_tokens", "lm_head"):
        raise NotConvertible("it also changes the word embeddings or the output layer.")
    if not found:
        raise NotConvertible("it also replaces whole layers.")
    layer = _LAYER.fullmatch(module)
    part = _PARTS.get(layer[2]) if layer else None
    if part is None:
        raise NotConvertible(f"it changes a part that is not supported ({layer[2] if layer else module}).")
    return f"blk.{int(layer[1])}.{part}.weight.lora_{found[2].lower()}"


def _read(folder: Path) -> tuple[float, dict[str, _Tensor]]:
    """The strength for llama.cpp and the tensors by GGUF name, from the headers only."""
    weights = folder / ADAPTER_WEIGHTS
    if folder.is_dir() and not weights.is_file():
        raise NotConvertible("it has no safetensors weights.")
    validate_weights(folder)   # also lets the safetensors library check the header read below
    config = json.loads((folder / "adapter_config.json").read_text(encoding="utf-8"))
    _check_config(config)
    with open(weights, "rb") as handle:
        size = struct.unpack("<Q", handle.read(8))[0]
        header = json.loads(handle.read(size))
    rank, tensors = config["r"], {}
    for key, entry in sorted(header.items()):
        if key == "__metadata__":
            continue
        name, shape = _gguf_name(key), tuple(entry["shape"])
        if name in tensors or len(shape) != 2 or 0 in shape or entry["dtype"] not in _DTYPES:
            raise ValueError("This adapter file is damaged or incomplete.")
        if shape[0 if name.endswith("a") else 1] != rank:
            raise NotConvertible("its strength differs between layers.")
        tensors[name] = _Tensor(key, entry["dtype"], shape, 8 + size + entry["data_offsets"][0])
    if any(name[:-1] + other not in tensors for name in tensors for other in "ab"):
        raise ValueError("This adapter file is damaged or incomplete.")
    # llama.cpp divides by the rank, rsLoRA by its square root.
    return config["lora_alpha"] * (math.sqrt(rank) if config.get("use_rslora") else 1.0), tensors


def describe(folder: Path, family: str) -> GgufTensors:
    """What the GGUF copy for a family would hold. Raises ValueError when there can be none."""
    alpha, tensors = _read(folder)
    return GgufTensors(family, "adapter", "lora", False, {name: t.shape[::-1] for name, t in tensors.items()},
                       dict.fromkeys(tensors, 0), alpha)


def _reordered(name: str, family: str, heads: tuple[int, int]) -> int:
    """How many heads a tensor's rows are reordered by; 0 when they stay as they are."""
    if family != "llama":
        return 0
    return {"attn_q.weight.lora_b": heads[0], "attn_k.weight.lora_b": heads[1]}.get(name.split(".", 2)[2], 0)


def _values(handle, tensor: _Tensor, heads: int) -> np.ndarray:
    kind = np.dtype(_DTYPES[tensor.dtype])
    count = tensor.shape[0] * tensor.shape[1]
    handle.seek(tensor.offset)
    values = np.frombuffer(handle.read(count * kind.itemsize), kind)
    if tensor.dtype == "BF16":   # the upper half of a 32-bit value
        values = (values.astype("<u4") << 16).view("<f4")
    values = values.astype("<f4", copy=False).reshape(tensor.shape)
    if heads:
        rows, rank = tensor.shape
        values = values.reshape(heads, 2, rows // heads // 2, rank).swapaxes(1, 2).reshape(rows, rank)
    return values


def _text(value: str) -> bytes:
    data = value.encode("utf-8")
    return struct.pack("<Q", len(data)) + data


def convert(folder: Path, target: Path, family: str, heads: tuple[int, int]) -> None:
    """Write the adapter in `folder` to `target` as GGUF. `heads`: the model's attention and key/value heads."""
    if family not in FAMILIES:
        raise NotConvertible(f"{family or 'these'} models are not supported yet.")
    alpha, tensors = _read(folder)
    if family == "llama":
        for name, tensor in tensors.items():
            if name.endswith(("attn_q.weight.lora_b", "attn_k.weight.lora_b")):
                count = _reordered(name, family, heads)
                if count < 1 or tensor.shape[0] % (2 * count):
                    raise ValueError("This model does not say how its attention layers are divided.")
    metadata = [_text(key) + struct.pack("<I", 8) + _text(value) for key, value in (
        ("general.architecture", family), ("general.type", "adapter"), ("adapter.type", "lora"))]
    metadata.append(_text("adapter.lora.alpha") + struct.pack("<If", 6, alpha))
    table, offset = [], 0
    for name, tensor in tensors.items():
        rows, columns = tensor.shape
        table.append(_text(name) + struct.pack("<IQQIQ", 2, columns, rows, 0, offset))
        size = rows * columns * 4
        offset += size + -size % _ALIGNMENT
    head = b"GGUF" + struct.pack("<IQQ", 3, len(tensors), len(metadata)) + b"".join(metadata + table)
    try:
        with open(folder / ADAPTER_WEIGHTS, "rb") as source, open(target, "wb") as handle:
            handle.write(head + bytes(-len(head) % _ALIGNMENT))
            for name, tensor in tensors.items():
                data = _values(source, tensor, _reordered(name, family, heads)).tobytes()
                handle.write(data + bytes(-len(data) % _ALIGNMENT))
    except BaseException:
        Path(target).unlink(missing_ok=True)
        raise


def _copies(root: Path, adapter_id: str) -> Path:
    """The folder of one adapter's copies. IDs may hold characters that file names cannot."""
    return root / hashlib.sha256(adapter_id.encode("utf-8")).hexdigest()[:16]


def _discard(paths: Iterable[Path]) -> None:
    """Remove files nobody needs. One that another program holds open (Windows) can wait for the next time."""
    for path in list(paths):
        try:
            path.unlink(missing_ok=True)
        except OSError as exc:
            logger.info("Could not remove an old adapter copy yet: %s", exc)


def _stamp(folder: Path) -> str:
    """Changes whenever the adapter's files, or these rules, do."""
    info = (folder / ADAPTER_WEIGHTS).stat()
    key = f"{_VERSION}\n{info.st_size}\n{info.st_mtime_ns}\n".encode() + (folder / "adapter_config.json").read_bytes()
    return hashlib.sha256(key).hexdigest()[:12]


def converted_copy(root: Path, adapter_id: str, folder: Path, family: str, model: Path) -> Path:
    """The GGUF copy of the adapter in `folder` for a GGUF model of `family`, made now if there is none yet.
    It is checked against the model either way. The adapter's own folder is only read."""
    heads = read_tensors(model).heads if family == "llama" else (0, 0)
    copies = _copies(root, adapter_id)
    try:
        target = copies / f"{family}-{heads[0]}-{heads[1]}-{_stamp(folder)}.gguf"
        if target.is_file() and not misfit(target, model):
            return target
        copies.mkdir(parents=True, exist_ok=True)
        _discard(copies.glob("*.tmp"))   # the service was stopped while writing
        fresh = target.with_suffix(".tmp")
        try:
            convert(folder, fresh, family, heads)
            if reason := misfit(fresh, model):
                raise ValueError(reason)
            os.replace(fresh, target)
        finally:
            fresh.unlink(missing_ok=True)
    except OSError as exc:
        raise ValueError(f"Could not prepare the adapter for this model: {exc.strerror or exc}") from exc
    return target


def prune_copies(root: Path, adapter_id: str, keep: Path) -> None:
    """Remove an adapter's older copies once a newer one is in use."""
    _discard(path for path in _copies(root, adapter_id).glob("*") if path != keep)


def remove_copies(root: Path, adapter_id: str) -> None:
    shutil.rmtree(_copies(root, adapter_id), ignore_errors=True)

"""Which GGUF models in the Library an adapter can be used with."""
from __future__ import annotations

from pathlib import Path
import re

from backend.adapters.gguf_fit import misfit
from backend.adapters.schemas import AdapterRecord, gguf_path
from backend.models.adapterfiles import read_gguf_header
from backend.models.resolution import gguf_file
from backend.models.schemas import ModelRecord

_QUANTIZED = re.compile(r"[-_.](?:I?Q\d+(?:_[A-Z0-9]+)*|BF16|F16|F32)$", re.IGNORECASE)
_GGUF = re.compile(r"(?:[-_.]i1)?[-_.]gguf$", re.IGNORECASE)


def gguf_model_file(record: ModelRecord) -> Path | None:
    """The file llama.cpp opens for a model, or None when it has no GGUF weights on disk."""
    if record.source == "ollama" or record.status != "ready" or not record.path:
        return None
    path = Path(record.path)
    if path.is_file():   # its header decides: imported through a link, the real file may have no .gguf extension
        header = read_gguf_header(path)
        return path if header is not None and header.type != "adapter" else None
    return gguf_file(path)


def _plain_name(ref: str) -> str:
    """"Qwen3-4B" for Qwen/Qwen3-4B, unsloth/Qwen3-4B-GGUF, bartowski/Qwen_Qwen3-4B-GGUF and Qwen3-4B-Q4_K_M.gguf."""
    name = _QUANTIZED.sub("", _GGUF.sub("", ref.rsplit("/", 1)[-1]))
    return name.lower()


def same_base(record: ModelRecord, base: str, repo: str = "") -> bool:
    """Whether a GGUF model is, by its name, `base` (the model an adapter was made for) or came from
    `repo` (the adapter's own repository). What its header says it was derived from does not count: a
    fine-tune names its original there, and an adapter for the original may work poorly on it."""
    if record.ref.lower() in {base.lower(), repo.lower()} - {""}:
        return True
    owner, _, name = base.lower().rpartition("/")
    return bool(name) and _plain_name(record.ref) in (name, f"{owner}_{name}")


def has_gguf_of(records: list[ModelRecord], base: str) -> bool:
    """Whether the Library has a GGUF version of a model."""
    return any(same_base(record, base) and gguf_model_file(record) is not None for record in records)


def models_for(records: list[ModelRecord], adapter: AdapterRecord) -> dict:
    """The models it fits, those it was made for first, and why it does not fit one of the others."""
    fitting, reasons = [], []
    repo = str((adapter.meta.get("hub") or {}).get("repo") or "")
    for record in records:
        file = gguf_model_file(record)
        if file is None:
            continue
        same = same_base(record, adapter.base_model, repo)
        if reason := misfit(gguf_path(adapter), file, record.name):
            reasons.append((not same, reason))
        else:
            fitting.append({"id": record.id, "name": record.name, "size_mb": record.size_mb, "same_base": same})
    fitting.sort(key=lambda model: (not model["same_base"], model["name"].lower()))
    remembered = adapter.meta.get("model") or ""
    return {"base": adapter.base_model, "models": fitting, "others": len(reasons), "reason": min(reasons)[1] if reasons else "",
            "selected": remembered if any(model["id"] == remembered for model in fitting) else ""}

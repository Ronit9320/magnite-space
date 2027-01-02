"""Which GGUF models in the Library an adapter can be used with."""
from __future__ import annotations

from dataclasses import replace
from pathlib import Path
import re

from backend.adapters.convert import FAMILIES, NotConvertible, describe, family_of
from backend.adapters.gguf_fit import GgufTensors, misfit, misfit_with
from backend.adapters.schemas import AdapterRecord, gguf_path, is_gguf
from backend.models.adapterfiles import read_gguf_header
from backend.models.resolution import gguf_file
from backend.models.schemas import ModelRecord

_QUANTIZED = re.compile(r"[-_.](?:I?Q\d+(?:_[A-Z0-9]+)*|BF16|F16|F32)$", re.IGNORECASE)
ORIGINAL = "original"   # instead of a model ID: run a standard adapter on the model it was trained on
_GGUF = re.compile(r"(?:[-_.]i1)?[-_.]gguf$", re.IGNORECASE)


def gguf_model_file(record: ModelRecord) -> Path | None:
    """The file llama.cpp opens for a model, or None when it has no GGUF weights on disk."""
    if record.source == "ollama" or record.status != "ready" or not record.path:
        return None
    path = Path(record.path)
    variant = record.meta.get("gguf_file")
    if variant:
        if Path(variant).is_absolute() or ".." in Path(variant).parts:
            return None
        path = path / variant
        if not path.is_file():
            return None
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


def gguf_of(records: list[ModelRecord], base: str) -> tuple[bool, bool]:
    """Whether the Library has a GGUF version of a model, and one that standard adapters can be converted for."""
    files = [file for record in records if same_base(record, base) and (file := gguf_model_file(record)) is not None]
    headers = [read_gguf_header(file) for file in files]
    return bool(files), any(header is not None and header.architecture in FAMILIES for header in headers)


def base_repo(records: list[ModelRecord], base: str) -> str:
    """The repository behind an adapter's base model: training stores the Library ID, huggingface:org--name."""
    for record in records:
        if record.id == base:
            return record.ref
    if base.startswith("huggingface:"):
        return base.removeprefix("huggingface:").replace("--", "/", 1)
    return base.removeprefix("hf|")


def _is_same(adapter: AdapterRecord, base: str, record: ModelRecord) -> bool:
    """Whether a model is the one an adapter was made for. A repository of GGUF adapters may hold that model too.
    Next to a standard adapter a GGUF model is usually the finished fine-tune, with the adapter merged in."""
    hub = adapter.meta.get("hub")
    return same_base(record, base, str(hub.get("repo") or "") if is_gguf(adapter) and isinstance(hub, dict) else "")


def standard_tensors(adapter: AdapterRecord) -> GgufTensors:
    """What a GGUF copy of a standard adapter would hold, its architecture "" when it does not say what model
    it is for. Raises ValueError when it cannot be converted."""
    family = family_of(adapter.architecture)
    if adapter.architecture and not family:
        raise NotConvertible(f"{adapter.architecture} models are not supported yet.")
    return describe(Path(adapter.path), family)


def is_convertible(adapter: AdapterRecord) -> bool:
    """Whether a standard adapter can run on some GGUF model."""
    try:
        standard_tensors(adapter)
    except (ValueError, OSError):
        return False
    return True


def standard_misfit(lora: GgufTensors, adapter: AdapterRecord, base: str, record: ModelRecord, file: Path) -> str:
    """Why a standard adapter's copy cannot be used with a GGUF model, or "". `lora` is its standard_tensors."""
    if not lora.architecture:   # sizes alone cannot tell a Qwen2 adapter from a Qwen3 one: go by the name
        if not _is_same(adapter, base, record):
            return f"This adapter was made for {base}."
        header = read_gguf_header(file)
        family = header.architecture if header is not None else ""
        if family not in FAMILIES:
            return str(NotConvertible(f"{family or 'these'} models are not supported yet."))
        lora = replace(lora, architecture=family)
    return misfit_with(lora, file, record.name)


def models_for(records: list[ModelRecord], adapter: AdapterRecord, original: str = "", llama_cpp: bool = True) -> dict:
    """The GGUF models it fits, those it was made for first, and why it does not fit one of the others.
    `original`: for a standard adapter, whether the model it was trained on can run. Without `llama_cpp` nothing else can."""
    base, fitting, reasons = base_repo(records, adapter.base_model), [], []
    lora, problem = None, ""
    if not is_gguf(adapter):
        try:
            lora = standard_tensors(adapter)
        except ValueError as exc:
            problem = str(exc)
    for record in records if llama_cpp and not problem else ():
        file = gguf_model_file(record)
        if file is None:
            continue
        same = _is_same(adapter, base, record)
        reason = (misfit(gguf_path(adapter), file, record.name) if lora is None
                  else standard_misfit(lora, adapter, base, record, file))
        if reason:
            reasons.append((not same, reason))
        else:
            fitting.append({"id": record.id, "name": record.name, "size_mb": record.size_mb, "same_base": same})
    fitting.sort(key=lambda model: (not model["same_base"], model["name"].lower()))
    remembered = adapter.meta.get("model") or ""
    usable = {model["id"] for model in fitting} | ({ORIGINAL} if original == "ready" else set())
    return {"base": base, "original": original, "convertible": not problem, "models": fitting, "others": len(reasons),
            "reason": problem or (min(reasons)[1] if reasons else ""),
            "selected": remembered if remembered in usable else ""}

"""Which local models can be LoRA fine-tuned, decided from files on disk (no ML imports).

Training loads the base with AutoModelForCausalLM, so only causal language models can
be trained. GGUF files are inference-only, and embedding encoders (bge-m3, MiniLM) have
no language-model head: training them wastes memory and, on small machines, has taken
the whole system down.
"""
from __future__ import annotations

import json
from pathlib import Path

from backend.models.resolution import has_transformer_weights

GGUF_REASON = ("GGUF files are for chat only. Training needs the model's original "
               "weights (safetensors), so download the non-GGUF version.")
EMBEDDING_REASON = ("Embedding models turn text into vectors for Knowledge search; "
                    "they can't be fine-tuned into a chat adapter.")
OLLAMA_REASON = "Ollama models run inside Ollama and can't be fine-tuned here."
NOT_CAUSAL_REASON = "Only text-generation models can be fine-tuned here."
NO_WEIGHTS_REASON = "No trainable weights were found in this model's folder."

_CAUSAL_SUFFIXES = ("ForCausalLM", "LMHeadModel")
_SENTENCE_MARKERS = ("config_sentence_transformers.json", "modules.json", "sentence_bert_config.json")


def _architectures(folder: Path) -> list[str]:
    try:
        config = json.loads((folder / "config.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return []
    names = config.get("architectures") if isinstance(config, dict) else None
    return [n for n in names if isinstance(n, str)] if isinstance(names, list) else []


def path_trainability(path: str) -> tuple[bool, str]:
    """(trainable, reason) for a model file or folder; the reason is empty when trainable."""
    folder = Path(path)
    if folder.is_file():
        return (False, GGUF_REASON) if folder.suffix.lower() == ".gguf" else (False, NO_WEIGHTS_REASON)
    if not folder.is_dir():
        return True, ""   # not on disk yet (a Hub id); the trainer reports what it finds
    if any((folder / marker).is_file() for marker in _SENTENCE_MARKERS):
        return False, EMBEDDING_REASON
    architectures = _architectures(folder)
    if any(name.endswith(_CAUSAL_SUFFIXES) for name in architectures):
        return True, ""
    if not has_transformer_weights(folder):
        return (False, GGUF_REASON) if any(folder.rglob("*.gguf")) else (False, NO_WEIGHTS_REASON)
    # A bare encoder ("BertModel", "XLMRobertaModel") is how embedding models ship.
    if architectures and all(name.endswith("Model") for name in architectures):
        return False, EMBEDDING_REASON
    return False, NOT_CAUSAL_REASON


def record_trainability(record) -> tuple[bool, str]:
    if record.source == "ollama":
        return False, OLLAMA_REASON
    return path_trainability(record.path)


def base_model_problem(ref: str) -> str:
    """Why a training request's base model cannot be trained, or "" when it can (or is unknown)."""
    from fastapi import HTTPException
    from backend.routes.models import _get_registry
    ref = (ref or "").strip()
    try:
        registry = _get_registry()
    except HTTPException:
        registry = None
    try:
        if ref.startswith(("huggingface:", "local:")):
            record = registry.get_model(ref) if registry else None
            return record_trainability(record)[1] if record else ""
        if Path(ref).expanduser().exists():
            return path_trainability(str(Path(ref).expanduser()))[1]
        if registry is not None and "/" in ref:
            repo = ref.removeprefix("hf|").lower()
            for record in registry.list_synced(source="huggingface"):
                if record.ref.lower() == repo:
                    return record_trainability(record)[1]
    except Exception:  # noqa: BLE001 -- an unreadable registry or cache must not block a start
        return ""
    return ""


class TrainingTargetChanged(ValueError):
    pass


def guarded_base(cfg) -> str:
    """Resolve once from the checked record, never from a bare Hub reference."""
    from backend.models.adapterfiles import is_adapter_only
    from backend.models.schemas import selection_revision
    from backend.routes.models import _get_registry

    if not cfg.base_model.startswith(("local:", "huggingface:")):
        raise ValueError("Training requires a registered Library model")
    record = _get_registry().get_model(cfg.base_model)
    if record is None or record.id != cfg.base_model or selection_revision(record) != cfg.expected_revision:
        raise TrainingTargetChanged("The registered training model changed. Check the Library.")
    path = Path(record.path)
    if (record.status != "ready" or not path.is_absolute() or record.meta.get("gguf_file")
            or not has_transformer_weights(path) or is_adapter_only(path)):
        raise ValueError("Registered training weights are unavailable")
    trainable, reason = record_trainability(record)
    if not trainable:
        raise ValueError(reason)
    return record.path

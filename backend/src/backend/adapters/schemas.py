from __future__ import annotations

import hashlib
import json
from pathlib import Path, PurePosixPath

from pydantic import BaseModel, Field


class AdapterRecord(BaseModel):
    """A LoRA/QLoRA adapter, trained here or downloaded. meta["format"] is "gguf" for GGUF adapters."""

    id: str
    name: str
    base_model: str = Field(description="Base model ref/id used for training")
    architecture: str = ""
    rank: int = 0
    alpha: int = 0
    target_modules: str = ""
    method: str = "lora"  # lora | qlora
    quantization: str = "none"  # none|4bit|8bit
    path: str = Field(description="Directory holding the adapter's files")
    size_mb: float = 0.0
    training_job_id: str = ""
    trained_at: str = ""
    meta: dict = Field(default_factory=dict)
    status: str = "ready"
    missing: bool = False   # a linked adapter's files are gone (computed, not stored)


def is_gguf(rec: AdapterRecord) -> bool:
    """Whether llama.cpp runs this adapter, on a GGUF model. All others are PEFT adapters."""
    return rec.meta.get("format") == "gguf"


def gguf_path(rec: AdapterRecord) -> Path:
    return Path(rec.path) / PurePosixPath(str(rec.meta.get("file") or "")).name


def adapter_revision(rec: AdapterRecord) -> str:
    """Identify an installed copy independently of its remembered inference target."""
    identity = rec.model_dump(exclude={"meta": {"model"}, "missing": True})
    return hashlib.sha256(json.dumps(identity, sort_keys=True).encode()).hexdigest()

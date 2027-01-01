from __future__ import annotations

import hashlib
from typing import Optional

from pydantic import BaseModel, Field


class ModelRecord(BaseModel):
    """A model registered in the local registry."""

    id: str
    name: str
    source: str = Field(description="huggingface, ollama, or local")
    ref: str = Field(description="Original repo id / ollama name")
    path: str = Field(description="Local cache path (HF dir) or ollama name")
    architecture: str = ""
    size_mb: float = 0.0
    license: str = ""
    meta: dict = Field(default_factory=dict)
    revision: str = Field("", description="Opaque selection identity supplied by the Library list")
    downloaded_at: str = ""
    status: str = "ready"
    trainable: bool = Field(default=True, description="Can be LoRA fine-tuned (computed, not stored)")
    trainable_reason: str = Field(default="", description="Why not, when trainable is false")
    missing: bool = Field(default=False, description="A linked model's files are gone (computed, not stored)")
    adapter_only: bool = Field(default=False, description="An adapter, not a model (computed, not stored)")


def selection_revision(record: ModelRecord) -> str:
    """Bind a Library selection to the exact snapshot and requested variant."""
    identity = (record.id, record.ref, record.path, record.meta.get("gguf_file", ""))
    return hashlib.sha256(repr(identity).encode()).hexdigest()


class HubSearchResult(BaseModel):
    id: str
    repo_id: str
    downloads: int = 0
    likes: int = 0
    gated: bool = False
    license: str = ""
    tags: list[str] = Field(default_factory=list)
    source: str = "huggingface"
    downloaded: bool = Field(default=False, description="Already available in the local library")
    pipeline_tag: str = ""
    library_name: str = ""
    architecture: str = ""
    parameters: int | None = None
    context_length: int | None = None
    languages: list[str] = Field(default_factory=list)
    formats: list[str] = Field(default_factory=list)
    last_modified: str = Field("", description="Last commit to the repository, ISO 8601 UTC; empty when unknown")
    adapter_for: str = Field("", description="The model this repository is an adapter for; empty for a model")
    adapter_kind: str = Field("", description="peft | pickle | gguf for an adapter repository")


class ImportModelRequest(BaseModel):
    path: str = Field(min_length=1)


class PullRequest(BaseModel):
    replace: bool | None = Field(None, strict=True, description="False protects cached GGUF variants. "
                                "Omit for legacy desktop replacement behavior.")
    ref: str = Field(description="HF repo id or Ollama model name")
    source: str = Field("huggingface", description="'huggingface' or 'ollama'")
    file: Optional[str] = Field(None, max_length=300, description=(
        "One GGUF variant to download instead of the whole repository: a repo-relative "
        "*.gguf path. It replaces any other variant of the repo already downloaded."))


class PullJob(BaseModel):
    id: str
    ref: str
    source: str
    status: str = Field(description="queued|running|done|error|cancelled")
    progress: float = 0.0
    bytes_done: int = Field(default=0, description="Bytes downloaded so far (0 if unknown)")
    bytes_total: int = Field(default=0, description="Expected total bytes (0 if unknown)")
    message: str = ""
    error: Optional[str] = Field(None, description="What went wrong, in plain words")
    error_kind: Optional[str] = Field(None, description=(
        "access_required|sign_in_required|token_permission|token_rejected|not_found|disk_full|"
        "cache_unwritable|network, or None when the cause is unknown"))
    error_url: Optional[str] = Field(None, description="A page that fixes the failure (model page, token settings)")
    error_detail: Optional[str] = Field(None, description="The Hub client's own error text, for diagnosis")


class HealthResponse(BaseModel):
    status: str
    version: str


def model_id(source: str, ref: str) -> str:
    """URL-safe registry id. Slashes are encoded as '--' (HF cache convention)
    so ids can appear unencoded in REST paths."""
    return f"{source}:{ref.replace('/', '--')}"
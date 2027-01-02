from __future__ import annotations

from typing import Literal, Optional

from pydantic import BaseModel, Field

# One bound for both an explicit max_steps and the steps an epochs-based run would take.
MAX_TOTAL_STEPS = 100_000


class DatasetRecord(BaseModel):
    id: str
    name: str
    format: str = Field(description="jsonl|csv|text|parquet")
    path: str = Field(description="Normalized JSONL file on disk")
    rows: int = 0
    size_kb: float = 0.0
    source: str = Field(default="", description="Original local path or 'upload'")
    created_at: str = ""
    # Rows an explicit column mapping left out because a mapped field was empty; only the import
    # response fills it.
    skipped: int = 0
    # True when a linked dataset's file is gone (computed when listing, never stored).
    missing: bool = False


class DatasetMapping(BaseModel):
    """Which columns become a training sample. "auto" recognises the known shapes (messages,
    ShareGPT conversations, instruction/output, prompt/response, prompt/completion, text)."""
    kind: Literal["auto", "prompt_response", "text", "messages"] = "auto"
    prompt: str = Field(default="", max_length=200)
    response: str = Field(default="", max_length=200)
    system: str = Field(default="", max_length=200, description="Optional system-prompt column")
    text: str = Field(default="", max_length=200)
    messages: str = Field(default="", max_length=200, description="A column holding a chat as a list of turns")


class TrainingOptions(BaseModel):
    """Hyperparameters for a LoRA/QLoRA training job."""
    name: str = Field(default="", description="Adapter name; auto-generated when empty")

    rank: int = Field(8, ge=1, le=512)
    alpha: int = Field(16, ge=1, le=1024)
    target_modules: str = Field("q_proj,v_proj", description="Comma-separated or 'all-linear'")
    quantization: str = Field("none", description="none|4bit|8bit")

    dropout: float = Field(0.05, ge=0.0, lt=1.0)
    validation_split: float = Field(0.0, ge=0.0, le=0.5)

    epochs: int = Field(3, ge=1, le=100)
    max_steps: int = Field(0, ge=0, le=MAX_TOTAL_STEPS, description="0 = derive from epochs")
    learning_rate: float = Field(2e-4, gt=0.0, le=1.0)
    batch_size: int = Field(1, ge=1, le=128)
    warmup_ratio: float = Field(0.03, ge=0.0, le=1.0)
    max_length: int = Field(512, ge=8, le=8192)
    seed: int = Field(42, ge=0, le=2**32 - 1)


class BlueprintTrainingOrigin(BaseModel):
    blueprint_id: str
    revision: int
    node_id: str
    model_id: str
    tokenizer_sha256: str


class TrainingConfig(TrainingOptions):
    expected_revision: str | None = Field(None, min_length=1, exclude=True)
    base_model: str = Field(description="Registered model id, HF repo id, or local dir")
    dataset_id: str = Field(description="Must reference an ingested dataset")
    blueprint_node: BlueprintTrainingOrigin | None = None


class TrainingJob(BaseModel):
    id: str
    name: str
    status: str = Field(description="queued|running|done|error|cancelled")
    base_model: str
    dataset_id: str
    config: dict = Field(default_factory=dict)
    progress: float = 0.0
    current_step: int = 0
    total_steps: int = 0
    loss: Optional[float] = None
    history: list[dict] = Field(default_factory=list)
    message: str = ""
    error: Optional[str] = None
    adapter_id: Optional[str] = None
    created_at: str = ""
    started_at: Optional[str] = None
    finished_at: Optional[str] = None
    # Notes for the person who started the job; only the start response fills them.
    warnings: list[str] = Field(default_factory=list)


class DatasetIngestRequest(BaseModel):
    name: str = Field(default="", description="Display name; default from filename")
    path: str = Field(default="", description="Local file path to ingest")
    content: str = Field(default="", description="Raw content (requires 'name')")
    format: str = Field(default="", description="jsonl|csv|text|parquet; auto by extension")
    mapping: Optional[DatasetMapping] = None
    max_rows: Optional[int] = Field(default=None, ge=1, le=10_000_000, description="Keep at most this many rows")


class DatasetHubPullRequest(BaseModel):
    repo: str = Field(min_length=3, max_length=200)
    config: str = Field(min_length=1, max_length=200)
    split: str = Field(min_length=1, max_length=200)
    mapping: Optional[DatasetMapping] = None
    max_rows: Optional[int] = Field(default=None, ge=1, le=10_000_000)
    name: str = Field(default="", max_length=200)


class DatasetInspectRequest(BaseModel):
    path: str = Field(min_length=1, max_length=4096)
    mapping: Optional[DatasetMapping] = None

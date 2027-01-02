"""Offline versioned experiments and the flat training wire format."""

import os
import re
import tempfile
from contextlib import contextmanager
from pathlib import Path
from typing import Literal

import yaml
from pydantic import BaseModel, ConfigDict, Field, field_validator

LIMIT = 64 * 1024


class Strict(BaseModel):
    model_config = ConfigDict(strict=True, extra="forbid", allow_inf_nan=False, frozen=True)


class Options(Strict):
    name: str = ""
    rank: int = Field(8, ge=1, le=512)
    alpha: int = Field(16, ge=1, le=1024)
    target_modules: str = "q_proj,v_proj"
    quantization: Literal["none", "4bit", "8bit"] = "none"
    dropout: float = Field(0.05, ge=0, lt=1)
    validation_split: float = Field(0.0, ge=0, le=0.5)
    epochs: int = Field(3, ge=1, le=100)
    max_steps: int = Field(0, ge=0, le=100000)
    learning_rate: float = Field(0.0002, gt=0, le=1)
    batch_size: int = Field(1, ge=1, le=128)
    warmup_ratio: float = Field(0.03, ge=0, le=1)
    max_length: int = Field(512, ge=8, le=8192)
    seed: int = Field(42, ge=0, le=2**32 - 1)

    @field_validator("learning_rate", mode="before")
    @classmethod
    def decimal(cls, v):
        if isinstance(v, str) and re.fullmatch(
            r"[+-]?(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+)(?:[eE][+-]?[0-9]+)?", v
        ):
            return float(v)
        return v


class TrainingConfig(Options):
    base_model: str = Field(min_length=1)
    dataset_id: str = Field(min_length=1)

    def payload(self, model_id):
        return {**self.model_dump(), "base_model": model_id}


class Experiment(Strict):
    version: int = Field(ge=1, le=1)
    base_model: str
    dataset_id: str
    options: Options

    def flatten(self):
        return TrainingConfig(
            base_model=self.base_model, dataset_id=self.dataset_id, **self.options.model_dump()
        )


class Loader(yaml.SafeLoader):
    depth = 0

    def compose_node(self, parent, index):
        event = self.peek_event()
        if getattr(event, "anchor", None) or event.tag is not None or self.depth > 2:
            raise ValueError("Unexpected YAML structure, tag or alias")
        self.depth += 1
        try:
            return super().compose_node(parent, index)
        finally:
            self.depth -= 1

    def construct_mapping(self, node, deep=False):
        seen = set()
        for key, _ in node.value:
            if key.tag != "tag:yaml.org,2002:str" or key.value in seen:
                raise ValueError("Expected unique string keys")
            seen.add(key.value)
        return super().construct_mapping(node, deep)


def read_experiment(path: Path) -> TrainingConfig:
    with path.open("rb") as stream:
        data = stream.read(LIMIT + 1)
    if len(data) > LIMIT:
        raise ValueError("Experiment exceeds 64 KiB")
    try:
        return Experiment.model_validate(yaml.load(data.decode("utf-8"), Loader=Loader)).flatten()
    except (yaml.YAMLError, OverflowError) as exc:
        raise ValueError("Invalid experiment YAML") from exc


@contextmanager
def exclusive_output(path: Path):
    """Publish a complete private sibling without a check/replace race."""
    if os.path.lexists(path):
        raise FileExistsError(str(path))
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as stream:
        temp = Path(stream.name)
    try:
        yield temp
        os.link(temp, path)
    finally:
        temp.unlink(missing_ok=True)


def save_experiment(path: Path, cfg: TrainingConfig) -> None:
    data = cfg.model_dump()
    doc = {
        "version": 1,
        "base_model": data.pop("base_model"),
        "dataset_id": data.pop("dataset_id"),
        "options": data,
    }
    encoded = yaml.safe_dump(doc, sort_keys=False, allow_unicode=True).encode()
    if len(encoded) > LIMIT:
        raise ValueError("Experiment exceeds 64 KiB")
    with exclusive_output(path) as temp:
        temp.write_bytes(encoded)

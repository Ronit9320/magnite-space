"""Training admission and monitoring for a single authenticated owner."""

import asyncio
import sys
from typing import Literal

from pydantic import BaseModel, ConfigDict, ValidationError

from .client import segment
from .datasets import Datasets
from .models import Models
from .output import Failure, safe_text


class TrainingJob(BaseModel):
    model_config = ConfigDict(extra="allow", strict=True)
    id: str
    status: Literal["queued", "running", "done", "cancelled", "error"]
    warnings: list[str] = []


def diagnostics(value):
    """Redact worker diagnostics without rewriting names or configuration."""
    if not isinstance(value, dict):
        return value
    result = value.copy()
    for field in (
        "message",
        "error",
        "detail",
        "error_detail",
        "error_kind",
        "error_url",
        "warning",
        "reason",
    ):
        if isinstance(value.get(field), str):
            result[field] = safe_text(value[field])
    if isinstance(value.get("warnings"), list):
        result["warnings"] = [safe_text(w) if isinstance(w, str) else w for w in value["warnings"]]
    if isinstance(value.get("history"), list):
        result["history"] = [diagnostics(entry) for entry in value["history"]]
    return result


def snapshot(data, expected=None):
    try:
        job = TrainingJob.model_validate(diagnostics(data))
    except ValidationError:
        raise Failure(1, "invalid_response", "Invalid training job.") from None
    if not job.id or (expected and job.id != expected):
        raise Failure(1, "invalid_response", "Unexpected training job ID.")
    return job


class Jobs:
    def __init__(self, client, warn=None):
        self.client = client
        self.warn = warn or (
            lambda msg: print(safe_text(self.client.display(msg)), file=sys.stderr, flush=True)
        )

    async def _preflight(self, cfg):
        model = await Models(self.client).resolve(cfg.base_model)
        if self.client.status.get("training_guards") is not True or not model.get("revision"):
            raise Failure(1, "unsupported", "Update Magnite for guarded training.")
        if (
            model.get("trainable") is not True
            or model["source"] == "ollama"
            or model.get("meta", {}).get("gguf_file")
        ):
            raise Failure(
                2,
                "not_trainable",
                self.client.display(
                    model.get("trainable_reason") or "Select trainable Transformers weights."
                ),
            )
        dataset = next((d for d in await Datasets(self.client).list() if d["id"] == cfg.dataset_id), None)
        if not dataset or dataset.get("missing"):
            raise Failure(3, "not_found", "Registered dataset is missing.")
        rows = dataset["rows"]
        if rows < 1 or (cfg.validation_split and rows < 2):
            raise Failure(2, "dataset_size", "Insufficient dataset rows for these settings.")
        if not cfg.max_steps and cfg.epochs * ((rows + cfg.batch_size - 1) // cfg.batch_size) > 100000:
            raise Failure(2, "step_limit", "Training would exceed 100000 steps.")
        caps = await self.client.request("GET", "/training/capabilities")
        if caps.get("training_ready") is not True:
            raise Failure(1, "runtime_required", "Training runtime unavailable. Run magnite doctor.")
        if cfg.quantization != "none" and caps.get("quantization") is not True:
            raise Failure(
                1, "runtime_required", caps.get("quantization_detail") or "Quantization unavailable."
            )
        return dict(cfg.payload(model["id"]), expected_revision=model["revision"]), dataset

    async def _estimate(self, cfg):
        candidate = await self._preflight(cfg)
        if self.client.status.get("loaded_model"):
            self.warn("A loaded inference model shares memory with training.")
        result = await self.client.request("POST", "/training/estimate", body=candidate[0])
        if not isinstance(result, dict):
            raise Failure(1, "invalid_response", "Invalid training estimate.")
        return candidate, diagnostics(
            dict(
                result,
                base_model=self.client.display(candidate[0]["base_model"]),
                dataset_id=self.client.display(cfg.dataset_id),
            )
        )

    async def estimate(self, cfg):
        return (await self._estimate(cfg))[1]

    async def start(self, cfg):
        candidate, estimate = await self._estimate(cfg)
        if estimate.get("detail"):
            self.warn(estimate["detail"])
        if candidate != await self._preflight(cfg):
            raise Failure(6, "model_changed", "Training inputs changed. Review the experiment.")
        if self.client.mode == "desktop":
            self.warn("Closing Magnite ends this run. Use magnite serve for long jobs.")
        try:
            data = await self.client.request(
                "POST", "/training/start", body=candidate[0], expected_status=202
            )
            job = snapshot(data)
            if any(data.get(k) != self.client.display(candidate[0][k]) for k in ("base_model", "dataset_id")):
                raise Failure(1, "invalid_response", "Unexpected training receipt.")
        except Failure as exc:
            if exc.code not in ("unknown_outcome", "invalid_response"):
                raise
            message = "Submission outcome unknown. Check magnite jobs list before resubmitting."
            try:
                matches = [
                    f"{j['id']} ({j.get('created_at', '')})"
                    for j in await self.list()
                    if j.get("base_model") == candidate[0]["base_model"]
                    and j.get("dataset_id") == cfg.dataset_id
                    and (not cfg.name.strip() or j.get("name") == cfg.name.strip())
                ]
                if matches:
                    message += " Possible matches: " + ", ".join(matches)
            except Failure:
                pass
            raise Failure(4, "unknown_outcome", message) from None
        for warning in job.warnings:
            self.warn(warning)
        return job

    async def list(self):
        return [snapshot(d).model_dump() for d in await self.client.request("GET", "/training/jobs")]

    async def status(self, job_id):
        return snapshot(await self.client.request("GET", "/training/status/" + segment(job_id)), job_id)

    async def cancel(self, job_id):
        try:
            data = await self.client.request("POST", "/training/cancel/" + segment(job_id))
        except Failure as exc:
            if exc.status == 3:
                job = await self.status(job_id)
                if job.status in ("done", "error", "cancelled"):
                    raise Failure(6, "already_finished", f"Job already {job.status}.") from None
            raise
        return snapshot(data, job_id)

    async def watch(self, job_id):
        previous = None
        while True:
            job = await self.status(job_id)
            if job != previous:
                yield job
            if job.status in ("done", "error", "cancelled"):
                return
            previous = job
            await asyncio.sleep(1)

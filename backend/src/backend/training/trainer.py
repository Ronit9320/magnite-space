from __future__ import annotations

import importlib.util
import math
import os
import shutil
import sys
from contextlib import nullcontext
import threading
import time
from dataclasses import dataclass
from typing import Callable

from backend.adapters.schemas import AdapterRecord
from backend.adapters.store import AdapterStore
from backend.training.schemas import TrainingConfig, TrainingJob

_ML_HELP = (
    "Training requires the ML extras. Open Settings → Runtime → Set up runtime → Training."
)


def _require_ml():
    try:
        import torch  # noqa: F401
        import transformers  # noqa: F401
        from transformers import (  # noqa: F401
            AutoModelForCausalLM,
            AutoTokenizer,
            BitsAndBytesConfig,
            DataCollatorForLanguageModeling,
            Trainer,
            TrainerCallback,
            TrainerControl,
            TrainerState,
            TrainingArguments,
        )
        import peft  # noqa: F401
        from peft import LoraConfig, get_peft_model, prepare_model_for_kbit_training  # noqa: F401
        from datasets import Dataset  # noqa: F401
    except ImportError as exc:
        raise RuntimeError(_ML_HELP) from exc
    return locals()


def require_ml_installed() -> None:
    """Raise the ML-extras message when the training stack is absent, without importing it.

    The training child process would only discover this after starting; asking `find_spec`
    keeps the backend itself free of torch and answers at once."""
    for name in ("torch", "transformers", "peft", "datasets", "accelerate"):
        try:
            found = importlib.util.find_spec(name)
        except (ImportError, ValueError):   # a finder that refuses the package counts as absent
            found = None
        if found is None:
            raise RuntimeError(_ML_HELP)


class _CancelHandler:
    """Default arg/state/control stand-ins for the cancel path."""

    class Control:
        should_training_stop = False

    def __init__(self):
        self.args = type("Args", (), {})()
        self.state = type("State", (), {"global_step": 0, "log_history": []})()
        self.control = self.Control()


def _resolve_base(ref: str) -> str:
    from backend.models.resolution import resolve_base
    return resolve_base(ref)


class TrainingCancellation(threading.Event):
    """Serialize accepted cancellation with adapter publication."""
    def __init__(self):
        super().__init__()
        self.publication_lock = threading.RLock()

    def set(self):
        with self.publication_lock:
            super().set()


def quantization_support() -> tuple[bool, str]:
    """Whether 4-bit/8-bit (bitsandbytes) QLoRA can run here, and why not.

    On Apple silicon bitsandbytes keeps quantized weights on the CPU and 8-bit
    training fails (docs/release/macos/ML_MATRIX.md), so macOS offers LoRA only."""
    if sys.platform == "darwin":
        return False, ("4-bit/8-bit QLoRA is not supported on macOS. "
                       "Choose quantization 'None' (LoRA trains on the Apple GPU).")
    if importlib.util.find_spec("bitsandbytes") is None:
        return False, ("4-bit/8-bit QLoRA needs bitsandbytes, which this installation does not include. "
                       "Choose quantization 'None'.")
    return True, ""


def _quantized(cfg: TrainingConfig) -> bool:
    return cfg.quantization in ("4bit", "8bit")


def _build_model_kwargs(cfg: TrainingConfig, torch, BitsAndBytesConfig):
    kwargs = {}
    if cfg.quantization == "4bit":
        kwargs["quantization_config"] = BitsAndBytesConfig(
            load_in_4bit=True,
            bnb_4bit_quant_type="nf4",
            bnb_4bit_use_double_quant=True,
            bnb_4bit_compute_dtype=torch.float16,
        )
    elif cfg.quantization == "8bit":
        kwargs["quantization_config"] = BitsAndBytesConfig(load_in_8bit=True)
    elif not torch.cuda.is_available():
        # Checkpoints saved in bfloat16 would otherwise load as bfloat16, which most CPUs run
        # hundreds of times slower than float32 (one Qwen3-0.6B step: ~25 min against ~3.5 s).
        kwargs["dtype"] = torch.float32
    return kwargs


def _target_modules(cfg: TrainingConfig, model=None, torch=None) -> list[str] | str:
    """Resolve the LoRA target modules for the actual base model.

    Explicit lists ("q_proj,v_proj") are respected when the modules exist on
    the model; otherwise we auto-derive the set of attention/MLP linear layers
    so training works across naming conventions (LLaMA q_proj vs GPT-2 c_attn)."""
    tm = (cfg.target_modules or "").strip()
    if not tm or tm == "all-linear":
        return "all-linear"
    requested = [x.strip() for x in tm.split(",") if x.strip()]

    # No model? Trust the caller's explicit list.
    if model is None or torch is None:
        return requested

    try:
        linear_names = [
            name for name, mod in model.named_modules()
            if isinstance(mod, torch.nn.Linear)
        ]
    except Exception:  # noqa: BLE001
        return requested

    skip = ("lm_head", "embed", "classifier", "score", "head", "wte", "wpe")
    candidates = [n for n in linear_names if not any(s in n for s in skip)]
    found = [n for n in candidates
             if any(r.lower() in n.lower() for r in requested)]
    if found:
        return found
    # Nothing matched the explicit names: fall back while keeping the UI
    # unaware — a helpful message is surfaced via the job status.
    return "all-linear"


def _micro_batch(batch_size: int) -> int:
    """MAGNITE_TRAIN_MICRO_BATCH: micro-batch size, used only if it divides the batch size."""
    try:
        micro = int(os.environ.get("MAGNITE_TRAIN_MICRO_BATCH", "0"))
    except ValueError:
        return batch_size
    return micro if 0 < micro < batch_size and batch_size % micro == 0 else batch_size


def _messages_to_text(tokenizer, messages: list[dict]) -> str:
    try:
        return tokenizer.apply_chat_template(
            messages, tokenize=False, add_generation_prompt=False
        )
    except Exception:  # noqa: BLE001 -- fall back to a readable flat format
        return "\n".join(f"{m.get('role', 'user')}: {m.get('content', '')}"
                         for m in messages)


def _tokenize_jsonl(path: str, tokenizer, cfg: TrainingConfig, Dataset):
    import json
    if cfg.blueprint_node is not None:
        from backend.blueprints.training import example_tokens

    samples = []
    with open(path, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                sample = json.loads(line)
                if cfg.blueprint_node is not None:
                    ids, labels = example_tokens(tokenizer, sample.get("messages", []))
                    if len(ids) > cfg.max_length:
                        raise ValueError("Blueprint example exceeds training max_length")
                    pad = cfg.max_length - len(ids)
                    samples.append({"input_ids": ids + [tokenizer.pad_token_id] * pad,
                                    "attention_mask": [1] * len(ids) + [0] * pad,
                                    "labels": labels + [-100] * pad})
                    continue
                # Normalize before constructing Arrow columns: mixed text/chat rows
                # otherwise acquire missing/null fields or lose columns entirely.
                text = (_messages_to_text(tokenizer, sample["messages"])
                        if sample.get("messages") else sample.get("text", ""))
                samples.append({"text": text})
            except json.JSONDecodeError as exc:
                raise ValueError("Stored dataset contains invalid JSON") from exc
    raw = Dataset.from_list(samples)
    if cfg.blueprint_node is not None:
        return raw

    def _tok(ex):
        text = ex["text"]
        enc = tokenizer(text, truncation=True, max_length=cfg.max_length,
                        padding="max_length")
        enc["labels"] = list(enc["input_ids"])
        return enc

    return raw.map(_tok, remove_columns=raw.column_names, batched=False)


def record_metrics(job: TrainingJob, step: int, logs: dict, elapsed: float,
                   epoch: float | None = None) -> None:
    """Keep measured, finite scalar telemetry; never invent missing metrics."""
    entry = {"step": step, "elapsed_seconds": max(0.0, elapsed)}
    for key in ("loss", "eval_loss", "learning_rate", "grad_norm"):
        value = logs.get(key)
        if isinstance(value, (int, float)) and math.isfinite(value):
            entry[key] = float(value)
    if epoch is not None and math.isfinite(epoch):
        entry["epoch"] = float(epoch)
    if not any(key in entry for key in ("loss", "eval_loss", "learning_rate", "grad_norm")):
        return
    if "loss" in entry:
        job.loss = entry["loss"]
    # Replace the list so an HTTP response/persistence snapshot cannot observe
    # an append followed by truncation. The history is bounded for polling.
    job.history = (job.history + [entry])[-1000:]


def split_dataset(dataset, cfg: TrainingConfig):
    if cfg.validation_split == 0:
        return dataset, None
    if len(dataset) < 2:
        raise ValueError("Validation requires at least two dataset rows")
    count = max(1, min(len(dataset) - 1, math.ceil(len(dataset) * cfg.validation_split)))
    parts = dataset.train_test_split(test_size=count, seed=cfg.seed)
    return parts["train"], parts["test"]


@dataclass
class TrainOutcome:
    """What a finished fine-tune hands to publication; plain data so a child process can report it."""
    adapter_dir: str
    architecture: str
    size_mb: float
    global_step: int
    total_steps: int
    training_loss: float | None
    resolved_base: str


def _now() -> str:
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())


def adapter_dir_for(adapter_dir_root: str, job_id: str) -> str:
    """Names are display text, never filesystem paths: each job owns its weights."""
    return os.path.join(adapter_dir_root, f"adapter-{job_id}")


def apply_event(job: TrainingJob, event: dict) -> None:
    """Apply one progress event from `train_lora` to the job (in-process or from a worker).

    Parent-side on purpose: `record_metrics` drops NaN/inf, whatever the sender reports."""
    if "status" in event:
        job.status = event["status"]
        if event["status"] == "running" and not job.started_at:
            job.started_at = _now()
    if "message" in event:
        job.message = event["message"]
    if "progress" in event:
        job.progress = event["progress"]
    if "total_steps" in event:
        job.total_steps = event["total_steps"]
    if "current_step" in event:
        job.current_step = event["current_step"]
    log = event.get("log")
    if log:
        logs = log.get("logs") or {}
        job.current_step = log["step"]
        record_metrics(job, log["step"], logs, log.get("elapsed", 0.0), log.get("epoch"))
        if "loss" in logs and job.loss is not None:
            job.message = f"Training (step {log['step']}/{job.total_steps}): loss={job.loss:.4f}"


def train_lora(cfg: TrainingConfig, dataset_path: str, adapter_dir_root: str, job_id: str,
               report: Callable[[dict], None], cancel: threading.Event,
               base: str | None = None) -> TrainOutcome:
    """Fine-tune and save the adapter weights; no job, no store (so it can run in a child process).

    `base` is the already-resolved base model (path or Hub id). A child process has no model
    registry, so its parent resolves `cfg.base_model` and passes the result; None resolves here.

    `report` receives {"status", "message", "progress", "current_step", "total_steps"} (any subset)
    and {"log": {"step", "logs", "elapsed", "epoch"}}. Raises `_Cancelled` or the underlying error."""
    ml = _require_ml()
    torch, AutoModelForCausalLM = ml["torch"], ml["AutoModelForCausalLM"]
    AutoTokenizer = ml["AutoTokenizer"]
    BitsAndBytesConfig = ml["BitsAndBytesConfig"]
    DataCollatorForLanguageModeling = ml["DataCollatorForLanguageModeling"]
    Trainer = ml["Trainer"]
    TrainingArguments = ml["TrainingArguments"]
    steps = {"total": 0}

    class _ProgressCallback(ml["TrainerCallback"]):
        """Bridge from the transformers `Trainer` into `report`, so pollers see live loss/steps."""

        def __init__(self):
            self._began = time.monotonic()

        def on_train_begin(self, args, state, control, **kwargs):
            steps["total"] = state.max_steps
            report({"status": "running", "message": "Training...", "progress": 5.0,
                    "total_steps": state.max_steps})
            self._began = time.monotonic()
            if cancel.is_set():
                control.should_training_stop = True

        def on_log(self, args, state, control, logs=None, **kwargs):
            # Only plain numbers cross the process boundary.
            plain = {k: v for k, v in (logs or {}).items()
                     if isinstance(v, (int, float)) and not isinstance(v, bool)}
            report({"log": {"step": state.global_step, "logs": plain,
                            "elapsed": time.monotonic() - self._began, "epoch": state.epoch}})

        def on_step_end(self, args, state, control, **kwargs):
            event = {"current_step": state.global_step}
            if steps["total"] > 0:
                event["progress"] = 5.0 + 85.0 * min(1.0, state.global_step / steps["total"])
            report(event)
            if cancel.is_set():
                control.should_training_stop = True

    work_dir = None
    try:
        base = base or _resolve_base(cfg.base_model)

        report({"status": "running", "message": "Loading base model", "progress": 2.0})
        if cancel.is_set():
            raise _Cancelled()

        local = {}
        if cfg.expected_revision:
            local = {"local_files_only": True, "trust_remote_code": False}
        if cfg.blueprint_node is not None:
            from backend.blueprints.runtime import tokenizer_fingerprint
            from pathlib import Path

            if tokenizer_fingerprint(Path(base)) != cfg.blueprint_node.tokenizer_sha256:
                raise ValueError("The Blueprint training tokenizer changed after the job was queued")
            local = {"local_files_only": True, "trust_remote_code": False}
        tokenizer = AutoTokenizer.from_pretrained(base, **local)
        if tokenizer.pad_token is None:
            tokenizer.pad_token = tokenizer.eos_token

        load_kwargs = _build_model_kwargs(cfg, torch, BitsAndBytesConfig)
        model = AutoModelForCausalLM.from_pretrained(
            base, **load_kwargs, **({"use_safetensors": True, **local} if cfg.blueprint_node is not None else local))
        architecture = ""
        try:
            archs = getattr(model.config, "architectures", None) or []
            if archs:
                architecture = archs[0] if isinstance(archs, list) else str(archs)
            else:
                architecture = getattr(model.config, "model_type", "") or ""
        except Exception:  # noqa: BLE001
            architecture = getattr(model.config, "model_type", "") or ""

        report({"message": "Preparing dataset"})
        if cancel.is_set():
            raise _Cancelled()

        from peft import LoraConfig, get_peft_model, prepare_model_for_kbit_training  # noqa: F811
        from datasets import Dataset  # noqa: F811

        if _quantized(cfg):
            model = prepare_model_for_kbit_training(model)

        resolved_targets = _target_modules(cfg, model, torch)
        explicit = _target_modules(cfg)
        if isinstance(resolved_targets, list) and resolved_targets != explicit:
            report({"message": f"Auto-mapped target modules to: {', '.join(resolved_targets)}"})
        elif (resolved_targets == "all-linear"
              and isinstance(explicit, list) and explicit):
            report({"message": "Requested target modules not found on this model; "
                               "training all linear layers"})

        lora = LoraConfig(
            r=cfg.rank,
            lora_alpha=cfg.alpha,
            target_modules=resolved_targets,
            lora_dropout=cfg.dropout,
            bias="none",
            task_type="CAUSAL_LM",
        )
        model = get_peft_model(model, lora)

        train_ds = _tokenize_jsonl(dataset_path, tokenizer, cfg, Dataset)
        train_ds, eval_ds = split_dataset(train_ds, cfg)
        steps_per_epoch = max(1, (len(train_ds) + cfg.batch_size - 1) // cfg.batch_size)
        total_steps = cfg.max_steps if cfg.max_steps > 0 else steps_per_epoch * cfg.epochs
        steps["total"] = total_steps
        report({"total_steps": total_steps})
        warmup_steps = int(cfg.warmup_ratio * total_steps)

        # Optional: split each batch into micro-batches of this size (gradient accumulation) so the same
        # effective batch fits in memory. Unset or invalid = no change (micro-batch == batch_size).
        micro = _micro_batch(cfg.batch_size)
        args = TrainingArguments(
            output_dir=os.path.join(adapter_dir_root, "_work"),
            per_device_train_batch_size=micro,
            gradient_accumulation_steps=cfg.batch_size // micro,
            num_train_epochs=cfg.epochs,
            max_steps=cfg.max_steps if cfg.max_steps > 0 else -1,
            learning_rate=cfg.learning_rate,
            warmup_steps=warmup_steps,
            logging_steps=1,
            eval_strategy="epoch" if eval_ds is not None else "no",
            report_to=[],
            save_strategy="no",
            remove_unused_columns=False,
            fp16=bool(torch.cuda.is_available()),
            gradient_checkpointing=_quantized(cfg),
            dataloader_pin_memory=False,
            disable_tqdm=True,
            seed=cfg.seed,
            use_cpu=False,
        )

        if cfg.blueprint_node is not None:
            from transformers import default_data_collator

            collator = default_data_collator
        else:
            collator = DataCollatorForLanguageModeling(tokenizer=tokenizer, mlm=False)

        trainer = Trainer(
            model=model,
            args=args,
            train_dataset=train_ds,
            eval_dataset=eval_ds,
            data_collator=collator,
            callbacks=[_ProgressCallback()],
        )

        try:
            train_result = trainer.train()
        except SystemExit:
            raise
        except Exception as exc:  # noqa: BLE001
            if cancel.is_set():
                raise _Cancelled() from exc
            raise

        if cancel.is_set():
            raise _Cancelled()

        report({"message": "Saving adapter", "progress": 95.0})

        work_dir = adapter_dir_for(adapter_dir_root, job_id)
        os.makedirs(work_dir, exist_ok=True)
        model.save_pretrained(work_dir)
        try:
            tokenizer.save_pretrained(work_dir)
        except Exception:  # noqa: BLE001 -- tokenizer save is best-effort
            pass

        size_mb = 0.0
        for root, _dirs, files in os.walk(work_dir):
            for name in files:
                try:
                    size_mb += os.path.getsize(os.path.join(root, name))
                except OSError:
                    pass
        return TrainOutcome(adapter_dir=work_dir, architecture=architecture,
                            size_mb=round(size_mb / (1024 * 1024), 2),
                            global_step=train_result.global_step, total_steps=total_steps,
                            training_loss=train_result.training_loss, resolved_base=base)
    except _Cancelled:
        if work_dir:
            shutil.rmtree(work_dir, ignore_errors=True)
        raise
    except BaseException:
        if work_dir and _is_empty(work_dir):
            try:
                os.rmdir(work_dir)
            except OSError:
                pass
        raise


def publish_adapter(job: TrainingJob, cfg: TrainingConfig, outcome: TrainOutcome,
                    adapter_store: AdapterStore, cancel: threading.Event) -> None:
    """Register the saved weights and finish the job, unless the job was cancelled first.

    A cancel accepted before this point (it takes the same lock) wins: nothing is registered
    and the weights are removed; raises `_Cancelled`."""
    adapter_id = f"adapter:{job.id}"
    rec = AdapterRecord(
        id=adapter_id,
        name=cfg.name or job.name,
        base_model=cfg.base_model,
        architecture=outcome.architecture,
        rank=cfg.rank,
        alpha=cfg.alpha,
        target_modules=cfg.target_modules,
        method="qlora" if _quantized(cfg) else "lora",
        quantization=cfg.quantization,
        path=outcome.adapter_dir,
        size_mb=outcome.size_mb,
        training_job_id=job.id,
        trained_at=_now(),
        meta={"current_step": outcome.global_step, "total_steps": outcome.total_steps,
              "resolved_base_model": outcome.resolved_base},
        status="ready",
    )
    if cfg.blueprint_node is not None:
        rec.meta["tokenizer_sha256"] = cfg.blueprint_node.tokenizer_sha256
    with getattr(cancel, "publication_lock", nullcontext()):
        if cancel.is_set():
            shutil.rmtree(outcome.adapter_dir, ignore_errors=True)
            raise _Cancelled()
        adapter_store.upsert(rec)
        job.adapter_id = adapter_id

        job.status = "done"
        job.progress = 100.0
        loss = outcome.training_loss
        if isinstance(loss, (int, float)) and math.isfinite(loss):
            job.loss = float(loss)      # a non-finite final loss never replaces the last good one
        job.finished_at = _now()
        job.message = f"Done — adapter '{rec.name}' saved ({outcome.size_mb} MB)"


def mark_cancelled(job: TrainingJob) -> None:
    job.status = "cancelled"
    job.error = None
    job.message = "Cancelled by user"
    job.finished_at = _now()


def mark_failed(job: TrainingJob, message: str) -> None:
    job.status = "error"
    job.error = message
    job.message = f"Failed: {message}"
    job.finished_at = _now()


def run_training(job: TrainingJob, cfg: TrainingConfig, dataset_path: str,
                 adapter_dir_root: str, adapter_store: AdapterStore,
                 cancel_event: threading.Event) -> None:
    """Run a LoRA/QLoRA fine-tune in the caller's (background) thread and
    register the resulting adapter in `adapter_store`."""
    try:
        outcome = train_lora(cfg, dataset_path, adapter_dir_root, job.id,
                             lambda event: apply_event(job, event), cancel_event)
        publish_adapter(job, cfg, outcome, adapter_store, cancel_event)
    except _Cancelled:
        mark_cancelled(job)
    except Exception as exc:  # noqa: BLE001
        mark_failed(job, str(exc))


class _Cancelled(Exception):
    """Internal sentinel: training was cancelled by the user."""


def _is_empty(path: str) -> bool:
    try:
        return not os.listdir(path)
    except OSError:
        return True

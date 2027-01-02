from __future__ import annotations

import hashlib
import logging
import os
import sys
import platform
import threading
import anyio
from contextlib import contextmanager, aclosing
from pathlib import Path
from typing import Optional

from backend.adapters.convert import converted_copy, prune_copies
from backend.adapters.gguf_fit import misfit, read_tensors
from backend.adapters.gguf_models import ORIGINAL, base_repo, gguf_model_file, standard_misfit, standard_tensors
from backend.adapters.schemas import AdapterRecord, adapter_revision, gguf_path, is_gguf
from backend.adapters.store import AdapterStore
from backend.inference.engines.base import BaseEngine
from backend.inference.engines.llamacpp import DEFAULT_CONTEXT, LlamaCppEngine
from backend.inference.engines.torch import TorchPeftEngine
from backend.inference.engines.vllm import VllmEngine
from backend.inference.engines.ollama import OllamaEngine, is_running as ollama_running
from backend.inference.engines.streaming import run_blocking
from backend.inference.schemas import EngineInfo, ExpectedSelection, InferenceStatus
from backend.gpu import devices
from backend.models.schemas import selection_revision
from backend.models.adapterfiles import ADAPTER_NOT_MODEL, is_adapter_only
from backend.models.resolution import gguf_file, has_transformer_weights, registered_model, resolve_base_offline

logger = logging.getLogger(__name__)


def detect_gpu(cards: list[devices.NvidiaCard] | None = None) -> tuple[bool, str]:
    """Whether llama.cpp has a graphics card to use, and which."""
    if sys.platform == "darwin" and platform.machine().lower() in ("arm64", "aarch64"):
        return True, "Apple Silicon (Metal/MPS)"
    listed = devices.llama_devices()
    if listed is None:   # nobody asked llama.cpp: a source checkout, where an NVIDIA card is what counts
        if cards is None:
            cards = devices.nvidia_cards()
        if cards:
            return True, f"{cards[0].name}, {cards[0].total_bytes // devices.MIB} MiB"
        return False, "No NVIDIA GPU detected"
    card = next(iter(devices.usable(listed)), None)
    if card is None:
        return False, "No supported graphics card detected"
    return True, f"{card.name}, {card.total_bytes // devices.MIB} MiB"


def _context_size(value: str | None) -> int:
    """The app's saved Context size, or automatic for anything the setting could not hold."""
    size = int(value) if value and value.isascii() and value.isdigit() else 0
    return size if 512 <= size <= 1_048_576 else 0


class EngineUnavailable(RuntimeError):
    """No usable engine is currently loaded."""


class ModelChanged(RuntimeError):
    """The caller authorized a change to a different selection."""


class InferenceBusy(RuntimeError):
    """Another operation owns the inference engine."""


class TorchUnavailable(RuntimeError):
    def __init__(self):
        super().__init__("Transformers and adapters require the ML runtime. "
                         "Open Settings → Runtime → Set up runtime → PyTorch and Transformers.")


class InferenceSupervisor:
    """Detects hardware and owns the currently-active inference engine."""

    def __init__(self, model_ref: Optional[str] = None, engine_override: int = 0):
        self._operation = threading.Lock()
        self._engine: Optional[BaseEngine] = None
        self.model_ref = model_ref
        self.engine_override = int(os.environ.get("MAGNITE_ENGINE_OVERRIDE", engine_override))
        # Settings' Context size for the next load, in tokens; 0 leaves it to each engine.
        self.context_size = _context_size(os.environ.get("MAGNITE_CONTEXT_SIZE"))
        self.use_gpu = os.environ.get("MAGNITE_USE_GPU") != "0"   # Settings' switch, for the next llama.cpp load
        self._adapter_store: Optional[AdapterStore] = None
        self.active_adapter: Optional[AdapterRecord] = None
        self._lora = ""   # the GGUF file the active adapter runs from; empty with torch

        self.nvidia_inventory = devices.NvidiaInventory()
        cards = self.nvidia_inventory.read() if sys.platform != "darwin" else []
        has_gpu, gpu_detail = detect_gpu(cards)
        self.has_gpu = has_gpu
        self.gpu_detail = gpu_detail
        self.has_nvidia = bool(cards)   # vLLM runs on nothing else
        self.llamacpp_ok = LlamaCppEngine.is_available()
        self.vllm_ok = VllmEngine.is_available()
        self.torch_peft_ok = TorchPeftEngine.is_available()

    def refresh_availability(self) -> None:
        """Re-probe optional engines after a package was installed at runtime."""
        import importlib
        importlib.invalidate_caches()
        self.llamacpp_ok = LlamaCppEngine.is_available()
        self.vllm_ok = VllmEngine.is_available()
        self.torch_peft_ok = TorchPeftEngine.is_available()

    def set_adapter_store(self, store: AdapterStore) -> None:
        self._adapter_store = store

    def _preferred_engine_name(self) -> str:
        # Override meanings (kept in sync with the C++ Settings panel orders):
        #   0 Auto, 1 vLLM, 2 llama.cpp, 3 Hosted (handled elsewhere in Phase 7)
        if self.engine_override == 1:
            return "vllm"
        if self.engine_override == 2:
            return "llamacpp"
        if self.has_nvidia and self.vllm_ok:
            return "vllm"
        if self.llamacpp_ok:
            return "llamacpp"
        return "llamacpp" if self._engine is not None else "none"

    def llamacpp_context(self) -> int:
        return self.context_size or DEFAULT_CONTEXT

    def available_engines(self, model_ref: str | None = None) -> list[EngineInfo]:
        preferred = self._preferred_engine_name()
        ollama = ollama_running()
        engines = [
            EngineInfo(name="ollama", available=ollama, selected=False,
                       description="Local Ollama server", detail="Running" if ollama else "Not running"),
            EngineInfo(
                name="vllm",
                available=self.vllm_ok,
                selected=(preferred == "vllm"),
                description="Local GPU serving (requires vLLM)",
                detail=("GPU: " + self.gpu_detail) if (self.vllm_ok and self.has_nvidia) else "Not installed",
            ),
            EngineInfo(
                name="llamacpp",
                available=self.llamacpp_ok,
                selected=(preferred == "llamacpp"),
                description="Local serving via llama.cpp (CPU/GPU)",
                detail=("GPU: " + self.gpu_detail) if self.has_gpu and self.use_gpu else "CPU-only",
            ),
            EngineInfo(
                name="torch",
                available=self.torch_peft_ok,
                selected=False,
                description="Transformers + PEFT serving for LoRA adapters",
                detail="Adapter engine (requires transformers + peft)" if self.torch_peft_ok else "Not installed",
            ),
        ]
        return engines

    def make_engine(self, engine_name: str, model_ref: str) -> BaseEngine:
        if engine_name == "torch":
            return TorchPeftEngine(model_ref)
        if engine_name == "ollama":
            return OllamaEngine(model_ref, context_size=self.context_size)
        if engine_name == "vllm":
            gpu_util = 0.85 if self.has_nvidia else 0.0
            return VllmEngine(model_ref, gpu_memory_utilization=gpu_util, context_size=self.context_size)
        if engine_name != "llamacpp":
            raise ValueError(f"Unsupported inference engine: {engine_name}")
        return self.llamacpp_engine(model_ref, self.llamacpp_context())

    def _engine_for(self, name: str, ref: str, adapter: AdapterRecord | None, lora: str) -> BaseEngine:
        """The engine for a model and, if there is one, its adapter: with llama.cpp when it is a GGUF file (`lora`)."""
        if adapter is None:
            return self.make_engine(name, ref)
        if lora:
            return self.llamacpp_engine(ref, self.llamacpp_context(), lora_path=lora)
        return TorchPeftEngine(ref, adapter.path)

    def llamacpp_engine(self, model_ref: str, n_ctx: int, **options) -> LlamaCppEngine:
        """Chat and Blueprint steps both load GGUF models through here, so both follow the graphics card switch."""
        return LlamaCppEngine(
            model_ref,
            n_ctx=n_ctx,
            fit_gpu=self.has_gpu and self.llamacpp_ok and self.use_gpu,
            use_gpu=self.use_gpu,
            **options,
        )

    def _resolve_engine(self, requested: str | None, model_ref: str | None = None, *, record=None) -> tuple[str, str]:
        """Return (engine_name, model_ref). Picks sensible defaults."""
        ref = model_ref or self.model_ref
        if requested and requested not in ("torch", "llamacpp", "vllm", "ollama"):
            raise ValueError(f"Unsupported inference engine: {requested}")
        if ref and ref.startswith(("huggingface:", "ollama:", "local:")):
            record = record or registered_model(ref)
            if record.source == "ollama":
                if requested and requested != "ollama":
                    raise ValueError("Ollama models must use Auto or the Ollama engine")
                return "ollama", record.ref
            from backend.models.resolution import local_model_path
            ref = local_model_path(record)
            if record.source == "local" and not os.path.isdir(ref):   # a linked folder picks like any folder
                if requested and requested != "llamacpp":
                    raise ValueError("Local GGUF models require Auto or llama.cpp")
                return "llamacpp", ref
        if ref and os.path.isdir(ref) and not requested:
            # The default engine in Settings is a preference: it never blocks a model only another engine can open.
            has_gguf = gguf_file(Path(ref)) is not None
            if self.engine_override == 1 and (not has_gguf or has_transformer_weights(Path(ref))):
                return "vllm", ref
            if has_gguf:
                return "llamacpp", ref
            return ("vllm" if self.has_nvidia and self.vllm_ok else "torch"), ref
        if requested:
            return requested, (ref or "")
        prefer = self._preferred_engine_name()
        if prefer == "vllm":
            return "vllm", (ref or "")
        return "llamacpp", (ref or "")

    def status(self) -> InferenceStatus:
        available = self.available_engines()
        # An engine whose server died holds no model, whatever was loaded before.
        engine = self._engine if self._engine is not None and self._engine.failure() is None else None
        active_name = engine.name if engine else None
        active = next((e for e in available if e.name == active_name), None)
        return InferenceStatus(
            engine=active,
            loaded_model=self.model_ref if engine else None,
            loaded_revision=getattr(engine, "loaded_revision", None),
            model_source="",
            backend_available=True,
            active_adapter=self.active_adapter.name if self.active_adapter else None,
            active_adapter_id=self.active_adapter.id if self.active_adapter else None,
            active_adapter_revision=adapter_revision(self.active_adapter) if self.active_adapter else None,
        )

    def _check_selection(self, expected: ExpectedSelection | None) -> None:
        if expected is None:
            return
        current = self._snapshot()
        if (expected.loaded_model != (current[1] if current else None)
                or expected.loaded_revision != (current[5] if current else None)
                or expected.engine != (current[0] if current else None)
                or ("active_adapter_revision" in expected.model_fields_set and expected.active_adapter_revision
                    != (adapter_revision(self.active_adapter) if self.active_adapter else None))
                or expected.active_adapter_id != (self.active_adapter.id if self.active_adapter else None)):
            raise ModelChanged("The shared model, engine or adapter changed. Check status and try again.")

    def load_model(self, model_ref: str, engine_name: str | None = None, cancelled=None,
                   expected: ExpectedSelection | None = None, expected_revision: str | None = None) -> None:
        with self.operation():
            self._check_selection(expected)
            if expected is not None and not model_ref.startswith(("local:", "huggingface:", "ollama:")):
                raise ValueError("Guarded loads require a Library ID")
            self._load_model(model_ref, engine_name, cancelled, offline=expected is not None,
                             expected_revision=expected_revision)

    def _load_model(self, model_ref: str, engine_name: str | None = None, cancelled=None,
                    *, offline: bool = False, expected_revision: str | None = None) -> None:
        """Load (or swap) a model into the active engine. Clears any active adapter."""
        record = None
        revision = None
        variant = None
        if model_ref and model_ref.startswith(("local:", "huggingface:", "ollama:")):
            record = registered_model(model_ref)
            revision = selection_revision(record)
            variant = record.meta.get("gguf_file")
        if expected_revision is not None and revision != expected_revision:
            raise ModelChanged("The target Library revision changed. Check the Library and try again.")
        ename, mref = self._resolve_engine(engine_name, model_ref, record=record)
        if not mref:
            raise ValueError("No model selected for inference")
        if offline and ename != "ollama" and not os.path.isabs(mref):
            raise ValueError("Expected an absolute Library path")
        # Reject an unusable model before touching the one that works.
        weights = mref
        if variant and ename == "llamacpp":
            if Path(variant).is_absolute() or ".." in Path(variant).parts:
                raise ValueError("Invalid registered GGUF variant")
            weights = str(Path(mref) / variant)
            if not os.path.isfile(weights):
                raise ValueError("Registered GGUF variant is missing")
        self._validate_ref(ename, weights)
        if ename == "torch" and not self.torch_peft_ok:
            raise TorchUnavailable()
        previous = self._snapshot()
        # Unload any existing engine/model (also clears the active adapter).
        self._unload()

        engine = None
        try:
            engine = self.make_engine(ename, weights)
            engine.loaded_revision = revision
            if offline:
                engine.offline_only = True
            engine.cancel_load = cancelled
            if cancelled is not None and cancelled.is_set():
                raise RuntimeError("Model loading cancelled")
            engine.load()
            if cancelled is not None and cancelled.is_set():
                raise RuntimeError("Model loading cancelled")
        except Exception:
            if engine is not None:
                engine.unload()
            self._restore(previous, offline=offline)
            raise
        self._engine = engine
        self.model_ref = mref

    @staticmethod
    def _validate_ref(engine_name: str, ref: str) -> None:
        """Cheap checks on a model path, so a bad one never unloads the working model.

        Only absolute paths are checked: registry and Ollama references are resolved by the engine.
        """
        # Since Python 3.13, Windows no longer calls a rooted path without a drive ("\\models\\x.gguf") absolute.
        if not (os.path.isabs(ref) or ref.startswith(("/", "\\"))):
            return
        if not os.path.exists(ref):
            raise ValueError(f"Model not found: {ref}")
        if is_adapter_only(Path(ref)):
            raise ValueError(ADAPTER_NOT_MODEL)
        if engine_name == "llamacpp" and os.path.isfile(ref):
            try:
                with open(ref, "rb") as f:
                    magic = f.read(4)
            except OSError as exc:
                raise ValueError(f"Cannot read model file: {exc}") from exc
            if magic != b"GGUF":
                raise ValueError(f"Not a GGUF model file (empty or damaged): {ref}")

    def _snapshot(self):
        """Retain the public model identity separately from a selected GGUF file for rollback."""
        if self._engine is None or self._engine.failure() is not None:
            return None
        revision = getattr(self._engine, "loaded_revision", None)
        weights = self._engine.model_ref if revision and self._engine.name == "llamacpp" else self.model_ref
        offline = getattr(self._engine, "offline_only", False)
        safe_only = offline and getattr(self._engine, "safetensors_only", False)
        return self._engine.name, self.model_ref, self.active_adapter, self._lora, weights, revision, offline, safe_only

    def _restore(self, previous, *, offline=False) -> None:
        """Best-effort reload of what was loaded before a failed swap; never raises."""
        if previous is None:
            return
        name, ref, adapter, lora, weights, revision, was_offline, safe_only = previous
        try:
            engine = self._engine_for(name, weights, adapter, lora)
            engine.loaded_revision = revision
            if offline or was_offline:
                engine.offline_only = True
                if name == "torch":
                    engine.safetensors_only = safe_only
            engine.load()
        except Exception as exc:  # noqa: BLE001
            logger.warning("Could not restore the previous model %s after a failed load: %s", ref, exc)
            return
        self._engine, self.model_ref, self.active_adapter, self._lora = engine, ref, adapter, lora

    def activate_adapter(self, adapter_id: str, cancelled=None, model: str = "",
                         expected: ExpectedSelection | None = None, expected_revision: str | None = None,
                         expected_adapter_revision: str | None = None) -> AdapterRecord:
        with self.operation():
            self._check_selection(expected)
            if expected is not None and (not expected_revision or not model):
                raise ValueError("Guarded activation requires an explicit target and revision")
            return self._activate_adapter(adapter_id, cancelled, model, expected_revision, expected_adapter_revision)

    def _activate_adapter(self, adapter_id: str, cancelled=None, model: str = "",
                          expected_revision=None, expected_adapter_revision=None) -> AdapterRecord:
        """Activate an adapter for inference, restarting the engine.

        A PEFT adapter is loaded on top of its base model via transformers + PEFT (the 'torch' engine), or, as a
        GGUF copy made here, on a GGUF model. A GGUF adapter always needs a GGUF model. `model` is that model's
        Library ID, or "original"; left out, it is the last choice. Any currently-loaded model is unloaded, but
        only after every check passed.
        """
        if self._adapter_store is None:
            raise RuntimeError("Adapter store not initialized")
        rec = self._adapter_store.get(adapter_id)
        if rec is None:
            raise ValueError(f"Unknown adapter '{adapter_id}'")
        if expected_adapter_revision is not None and adapter_revision(rec) != expected_adapter_revision:
            raise ModelChanged("The selected adapter changed.")
        if rec.status != "ready" or not rec.path or not os.path.isdir(rec.path):
            raise ValueError(
                f"Adapter '{rec.name}' cannot be used (missing files on disk)"
            )
        wanted = model or str(rec.meta.get("model") or "")
        if is_gguf(rec) or wanted not in ("", ORIGINAL):
            record, weights, lora = self._gguf_adapter_base(rec, model, expected_revision)
            base, chosen, revision = record.path, record.id, selection_revision(record)
        else:
            base, chosen, lora = self._peft_adapter_base(rec), ORIGINAL, ""
            weights, revision = base, self._original_revision(base)
            if expected_revision and (revision != expected_revision or not has_transformer_weights(Path(base))):
                raise ModelChanged("The original adapter base changed.")
        if cancelled is not None and cancelled.is_set():   # converting may have taken a while
            raise RuntimeError("Adapter loading cancelled")

        previous = self._snapshot()
        self._unload()
        engine = None
        try:
            engine = self._engine_for("", weights, rec, lora)
            engine.loaded_revision = revision
            if expected_revision:
                engine.offline_only = True
            if cancelled is not None and cancelled.is_set():
                raise RuntimeError("Adapter loading cancelled")
            engine.load()
            if cancelled is not None and cancelled.is_set():
                raise RuntimeError("Adapter loading cancelled")
        except Exception:
            if engine is not None:
                engine.unload()
            self._restore(previous, offline=bool(expected_revision))
            raise
        self._engine = engine
        self.model_ref = base
        self._lora = lora
        self.active_adapter = rec = rec.model_copy(update={"meta": {**rec.meta, "model": chosen}})
        if lora and not is_gguf(rec):
            prune_copies(self._adapter_store.copies, rec.id, Path(lora))
        try:
            stored = self._adapter_store.get(rec.id)   # a new download may have replaced it during the load
            if stored is not None and stored.meta.get("model") != chosen:
                self._adapter_store.upsert(stored.model_copy(update={"meta": {**stored.meta, "model": chosen}}))
        except Exception as exc:  # noqa: BLE001 -- it is loaded: forgetting the choice is no reason to fail
            logger.warning("Could not remember the model for adapter %s: %s", rec.name, exc)
        return rec

    @staticmethod
    def _original_revision(base: str) -> str:
        return hashlib.sha256(os.fsencode(base)).hexdigest()

    def original_identity(self, rec: AdapterRecord):
        try:
            base = self._original_base(rec)
            if os.path.isabs(base) and has_transformer_weights(Path(base)):
                return ("ready" if self.torch_peft_ok else "no_pytorch", base, self._original_revision(base))
        except (ValueError, OSError):
            pass
        return "no_weights", None, None

    def original_model_state(self, rec: AdapterRecord) -> str:
        """Whether a standard adapter can run on the model it was trained on: ready, no_pytorch or no_weights."""
        return self.original_identity(rec)[0]

    def _peft_adapter_base(self, rec: AdapterRecord) -> str:
        if not self.torch_peft_ok:
            raise TorchUnavailable()
        return self._original_base(rec)

    def _original_base(self, rec: AdapterRecord) -> str:
        # Even a pinned value goes through the offline resolver: records imported before imports stripped it can
        # still carry an archive-chosen name. A pinned local directory is returned unchanged.
        if rec.meta.get("hub"):
            base = self._hub_adapter_base(rec)
        else:
            base = resolve_base_offline(rec.meta.get("resolved_base_model") or rec.base_model)
        if os.path.isabs(base) and not os.path.isdir(base):
            raise ValueError(f"Adapter base snapshot is unavailable: {base}")
        return base

    def _gguf_adapter_base(self, rec: AdapterRecord, model: str, expected_revision=None):
        """(Library record, exact weights, adapter file) of the GGUF model to run an adapter on, checked to fit it.
        A standard adapter is converted here, if that has not been done yet."""
        from backend.routes.models import _get_registry

        if not self.llamacpp_ok:
            raise ValueError("Using an adapter with a GGUF model needs llama.cpp, which is not installed.")
        if is_gguf(rec) and not gguf_path(rec).is_file():
            raise ValueError(f"Adapter '{rec.name}' cannot be used (missing files on disk)")
        record = _get_registry().get_model(model or str(rec.meta.get("model") or ""))
        if expected_revision and (not record or selection_revision(record) != expected_revision):
            raise ModelChanged("The adapter target changed.")
        file = gguf_model_file(record) if record is not None else None
        if file is None:
            if not model:   # nothing remembered, or that model is gone
                raise ValueError("Choose a model for this adapter.")
            raise ValueError(f"{record.name} has no GGUF weights on this computer." if record is not None
                             else f"Model is no longer registered: {model}")
        if is_gguf(rec):
            if reason := misfit(gguf_path(rec), file, record.name):
                raise ValueError(reason)
            return record, str(file), str(gguf_path(rec))
        tensors = standard_tensors(rec)
        if reason := standard_misfit(tensors, rec, base_repo(_get_registry().list_models(), rec.base_model), record, file):
            raise ValueError(reason)
        family = tensors.architecture or read_tensors(file).architecture
        return record, str(file), str(converted_copy(self._adapter_store.copies, rec.id, Path(rec.path), family, file))

    @staticmethod
    def _hub_adapter_base(rec: AdapterRecord) -> str:
        """The Library's own copy of a Hub adapter's base model; it is never fetched here."""
        from backend.adapters.hub import base_record
        from backend.routes.models import _get_registry

        base = base_record(_get_registry(), rec.base_model)
        if base is None:
            raise ValueError(f"Adapter base model is not downloaded: {rec.base_model}")
        return base.path

    def deactivate_adapter(self, expected: ExpectedSelection | None = None) -> None:
        """Clear the active adapter and unload the adapter engine."""
        self.unload(expected)

    def current_engine(self) -> BaseEngine:
        """The loaded engine, without taking the operation lock (read-only uses)."""
        engine = self._engine
        if engine is None:
            raise EngineUnavailable("No inference engine loaded. Load a model first.")
        if reason := engine.failure():
            raise EngineUnavailable(reason)
        return engine

    def chat_stream(self, messages, **kwargs):
        return self._stream("chat_stream", messages, **kwargs)

    def complete_stream(self, prompt, **kwargs):
        return self._stream("complete_stream", prompt, **kwargs)

    @contextmanager
    def operation(self, *, wait_for=None):
        if wait_for is None:
            if not self._operation.acquire(blocking=False):
                raise InferenceBusy("Inference is busy. Stop generation or wait for model loading to finish.")
        else:
            while not self._operation.acquire(timeout=0.1):
                if wait_for.is_set():
                    raise RuntimeError("Inference cancelled while waiting for the model")
        try:
            if wait_for is not None and wait_for.is_set():
                raise RuntimeError("Inference cancelled before generation")
            yield
        finally:
            self._operation.release()

    async def _stream(self, method, data, **kwargs):
        with self.operation():
            engine = self.current_engine()
            prepare = kwargs.pop("prepare", None)
            # Filled in once the reply has ended, while this call still owns the engine.
            outcome = kwargs.pop("outcome", None)
            if prepare:
                with anyio.CancelScope(shield=True):
                    data = await run_blocking(prepare, engine)
            engine.finish_reason = None
            async with aclosing(getattr(engine, method)(data, **kwargs)) as stream:
                async for text in stream:
                    yield text
            if outcome is not None:
                outcome["finish_reason"] = engine.finish_reason

    def unload(self, expected: ExpectedSelection | None = None) -> None:
        with self.operation():
            self._check_selection(expected)
            self._unload()

    def _unload(self) -> None:
        if self._engine is not None:
            try:
                self._engine.unload()
            finally:
                self._engine = None
        self.active_adapter, self._lora = None, ""


_supervisor: InferenceSupervisor | None = None


def get_supervisor() -> InferenceSupervisor:
    global _supervisor
    if _supervisor is None:
        _supervisor = InferenceSupervisor()
    return _supervisor


def current_supervisor() -> InferenceSupervisor | None:
    """Read startup state without triggering engine imports during discovery."""
    return _supervisor

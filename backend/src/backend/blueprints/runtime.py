"""Offline Torch/PEFT execution for the Blueprint worker."""

from __future__ import annotations

from dataclasses import dataclass
import hashlib
import json
from pathlib import Path

from backend.blueprints.constrain import answer_schema
from backend.blueprints.graph import Graph
from backend.blueprints.schemas import (
    Bindings, GenerationNode, Issue, ModelSnapshot, Problems, ReasoningNode, checked_json,
)
from backend.inference.engines.torch import TorchPeftEngine, messages_to_prompt, torch_device
from backend.inference.supervisor import get_supervisor


def model_messages(node: GenerationNode, inputs: dict, feedback=()) -> list[dict[str, str]]:
    message = next(iter(inputs.values())) if len(inputs) == 1 else inputs
    if not isinstance(message, str):
        message = json.dumps(message, ensure_ascii=False, sort_keys=True)
    if feedback:
        # Retries add why earlier answers were rejected to the same turn (templates expect alternating roles).
        message += "\n\n" + "\n".join(feedback)
    messages = [{"role": "user", "content": message}]
    if node.system_prompt:
        messages.insert(0, {"role": "system", "content": node.system_prompt})
    return messages


def encode_answer(node: GenerationNode, outputs: dict) -> str:
    answer = next(iter(outputs.values())) if len(node.outputs) == 1 else outputs
    if node.response == "text":
        if not answer or answer != answer.strip():
            raise ValueError("Text training answers must be nonempty with no surrounding whitespace")
        return answer
    return json.dumps(answer, ensure_ascii=False)


def decode_answer(node: GenerationNode, response: str) -> dict:
    answer = response if node.response == "text" else checked_json(json.loads(response))
    if len(node.outputs) == 1:
        return {next(iter(node.outputs)): answer}
    if not isinstance(answer, dict):
        raise ValueError("Multiple output ports require a JSON object keyed by port")
    return answer


def _weights_size(path: Path) -> int:
    single = path / "model.safetensors"
    if single.is_file() and single.stat().st_size:
        return single.stat().st_size
    index = path / "model.safetensors.index.json"
    if index.is_file():
        shards = {Path(part) for part in json.loads(index.read_text(encoding="utf-8"))["weight_map"].values()}
        if shards and all(not shard.is_absolute() and ".." not in shard.parts for shard in shards):
            sizes = [(path / shard).stat().st_size for shard in shards]
            if all(sizes):
                return sum(sizes)
    raise ValueError("Local Blueprint execution requires a complete Safetensors checkpoint")


def tokenizer_fingerprint(path: Path) -> str:
    digest = hashlib.sha256()
    for name in ("tokenizer_config.json", "tokenizer.json", "tokenizer.model", "spiece.model",
                 "vocab.json", "merges.txt", "special_tokens_map.json", "added_tokens.json",
                 "chat_template.jinja"):
        asset = path / name
        if asset.is_file():
            digest.update(name.encode())
            with asset.open("rb") as handle:
                for chunk in iter(lambda: handle.read(128 * 1024), b""):
                    digest.update(chunk)
    return digest.hexdigest()


@dataclass
class GgufInfo:
    context: int
    template: str
    architecture: str
    layers: int = 0
    width: int = 0
    heads: int = 0
    kv_heads: int = 0
    key_length: int = 0
    value_length: int = 0

    def kv_bytes(self, tokens: int) -> int:
        """llama.cpp's f16 key and value cache for `tokens` tokens."""
        if not (self.layers and self.width and self.heads):
            return 0
        heads = self.kv_heads or self.heads
        head = self.width // self.heads
        per_token = heads * ((self.key_length or head) + (self.value_length or head))
        return self.layers * tokens * per_token * 2

    @property
    def reasoning(self) -> bool:
        return "enable_thinking" in self.template


def gguf_info(path: str) -> GgufInfo:
    """Read a GGUF file's metadata without loading its weights."""
    from llama_cpp import Llama

    llm = Llama(model_path=path, vocab_only=True, verbose=False)
    try:
        metadata = dict(llm.metadata or {})
    finally:
        llm.close()
    architecture = str(metadata.get("general.architecture", ""))
    try:
        context = int(metadata.get(f"{architecture}.context_length", 2048))
    except (TypeError, ValueError):
        context = 2048
    def number(key: str) -> int:
        try:
            return int(metadata.get(f"{architecture}.{key}", 0))
        except (TypeError, ValueError):
            return 0

    return GgufInfo(context=context, template=str(metadata.get("tokenizer.chat_template", "")),
                    architecture=architecture, layers=number("block_count"), width=number("embedding_length"),
                    heads=number("attention.head_count"), kv_heads=number("attention.head_count_kv"),
                    key_length=number("attention.key_length"), value_length=number("attention.value_length"))


@dataclass
class Checkpoint:
    model: ModelSnapshot
    tokenizer: object
    context: int
    weights_bytes: int
    reasoning: bool
    kv_values_per_token: int

    def check(self, node: GenerationNode, device: str, available: int) -> int:
        if isinstance(node, ReasoningNode) and not self.reasoning:
            raise ValueError("The checkpoint's chat template must support explicit thinking mode")
        if node.max_tokens >= self.context:
            raise ValueError(f"Output budget must leave room for input in the {self.context}-token context")
        # CPU inference loads fp32, which can double the bytes of a half-precision
        # checkpoint. Reserve room for runtime allocations and the token budget.
        scalar_bytes = 4 if device == "cpu" else 2
        required = self.weights_bytes * (2 if device == "cpu" else 1) + 256 * 1024**2
        required += node.max_tokens * self.kv_values_per_token * scalar_bytes
        if required > available:
            raise ValueError(f"Approximately {required / 1024**2:.0f} MiB is needed to load this checkpoint; "
                             f"{available / 1024**2:.0f} MiB is available on {device}")
        return required


def check_adapter(checkpoint: Checkpoint, adapter) -> None:
    if adapter is None:
        return
    if adapter.tokenizer_sha256 and adapter.tokenizer_sha256 != checkpoint.model.tokenizer_sha256:
        raise ValueError("The adapter was trained with a different tokenizer")
    config = json.loads((Path(adapter.path) / "adapter_config.json").read_text(encoding="utf-8"))
    if config.get("bias", "none") != "none":
        raise ValueError("Blueprint adapter switching requires LoRA weights trained without shared biases")


def read_checkpoint(model: ModelSnapshot) -> Checkpoint:
    from transformers import AutoConfig, AutoModelForCausalLM, AutoTokenizer

    path = Path(model.path)
    options = {"local_files_only": True, "trust_remote_code": False}
    size = _weights_size(path)
    config = AutoConfig.from_pretrained(model.path, **options)
    if type(config) not in AutoModelForCausalLM._model_mapping:
        raise ValueError("Torch requires a supported decoder-only text checkpoint")
    if getattr(config, "quantization_config", None):
        raise ValueError("Local Blueprint execution requires an unquantized checkpoint")
    tokenizer = AutoTokenizer.from_pretrained(model.path, **options)
    fingerprint = tokenizer_fingerprint(path)
    if model.tokenizer_sha256 and model.tokenizer_sha256 != fingerprint:
        raise ValueError("The tokenizer changed after the run was queued")
    model = model.model_copy(update={"tokenizer": type(tokenizer).__name__,
                                    "tokenizer_sha256": fingerprint, "architecture": config.model_type})
    messages = [{"role": "user", "content": "Test"}]
    reasoning = False
    try:
        thinking = messages_to_prompt(tokenizer, messages, thinking=True)
        plain = tokenizer.apply_chat_template(messages, tokenize=False, add_generation_prompt=True,
                                             enable_thinking=False)
        # The runtime expects native think blocks and a final answer.
        reasoning = thinking != plain and "</think>" in plain
    except (ValueError, TypeError, RuntimeError):
        pass
    context = int(getattr(config, "max_position_embeddings", 2048))
    heads = getattr(config, "num_attention_heads", None) or 1
    kv_heads = getattr(config, "num_key_value_heads", None) or heads
    head_width = getattr(config, "head_dim", None) or getattr(config, "hidden_size", 0) // heads
    kv_values = 2 * kv_heads * head_width * getattr(config, "num_hidden_layers", 0)
    return Checkpoint(model, tokenizer, context, size, reasoning, kv_values)


def device_memory() -> tuple[str, int]:
    import psutil
    import torch

    device = torch_device(torch)
    if device == "cuda":
        return device, torch.cuda.mem_get_info()[0]
    return device, int(psutil.virtual_memory().available)


# llama.cpp allocates its KV cache for the whole context up front, so cap it.
MAX_GGUF_CONTEXT = 8192


def check_gguf(node: GenerationNode, model: ModelSnapshot, adapter, available: int) -> dict:
    """Admission checks for a node that runs a GGUF file through llama.cpp."""
    if adapter is not None:
        raise Problems([Issue(code="unsupported_checkpoint", node_id=node.id, path="binding.adapter_id",
                              message="LoRA adapters need a Transformers checkpoint; GGUF models run "
                                      "without adapters")])
    info = gguf_info(model.path)
    if isinstance(node, ReasoningNode) and not info.reasoning:
        raise ValueError("The GGUF chat template must support explicit thinking mode")
    context = min(info.context, MAX_GGUF_CONTEXT)
    if node.max_tokens >= context:
        raise ValueError(f"Output budget must leave room for input in the {context}-token context")
    # Weights, the KV cache llama.cpp allocates for the whole context up front, and runtime overhead.
    required = Path(model.path).stat().st_size + info.kv_bytes(context) + 256 * 1024**2
    if required > available:
        raise ValueError(f"Approximately {required / 1024**2:.0f} MiB is needed to load this model; "
                         f"{available / 1024**2:.0f} MiB of memory is available")
    return {"engine": "llamacpp", "model_id": model.id, "context_tokens": context,
            "reasoning": info.reasoning, "estimated_load_bytes": required}


def check_runtime(graph: Graph, bindings: Bindings) -> dict:
    nodes = [node for node in graph.nodes.values() if isinstance(node, GenerationNode)]
    if not nodes:
        return {"engine": "torch", "device": None, "nodes": {}}

    torch_nodes = [node for node in nodes if bindings.models[node.id].format != "gguf"]
    gguf_nodes = [node for node in nodes if bindings.models[node.id].format == "gguf"]
    device = None
    try:
        if torch_nodes:
            if not TorchPeftEngine.is_available():
                raise ValueError("Install Torch, Transformers and PEFT to run locally")
            device, available = device_memory()
        if gguf_nodes:
            from backend.inference.engines.llamacpp import LlamaCppEngine
            import psutil

            if not LlamaCppEngine.is_available():
                raise ValueError("Install llama-cpp-python to run GGUF models")
            memory = int(psutil.virtual_memory().available)
    except (ImportError, RuntimeError, OSError, ValueError) as exc:
        raise Problems([Issue(code="runtime_unavailable", message=str(exc))]) from exc

    checkpoints = {}
    hardware = {}
    issues = []
    for node in gguf_nodes:
        try:
            hardware[node.id] = check_gguf(node, bindings.models[node.id], bindings.adapters.get(node.id), memory)
        except Problems as exc:
            issues.extend(exc.issues)
        except Exception as exc:
            issues.append(Issue(code="unsupported_checkpoint", node_id=node.id, path="binding.model_id",
                                message=str(exc)))
    for node in torch_nodes:
        model = bindings.models[node.id]
        path = "binding.model_id"
        try:
            if model.path not in checkpoints:
                checkpoints[model.path] = read_checkpoint(model)
            checkpoint = checkpoints[model.path]
            required = checkpoint.check(node, device, available)
            path = "binding.adapter_id"
            check_adapter(checkpoint, bindings.adapters.get(node.id))
            bindings.models[node.id] = checkpoint.model.model_copy(update={"id": model.id, "ref": model.ref})
            hardware[node.id] = {"engine": "torch", "model_id": model.id, "context_tokens": checkpoint.context,
                                 "reasoning": checkpoint.reasoning, "estimated_load_bytes": required}
        except Exception as exc:
            issues.append(Issue(code="unsupported_checkpoint", node_id=node.id, path=path,
                                message=str(exc)))
    if issues:
        raise Problems(issues)
    report = {"engine": "torch" if torch_nodes else "llamacpp", "device": device, "nodes": hardware,
              "adapter_switching": bool(torch_nodes)}
    if torch_nodes:
        report["available_bytes"] = available
    return report


class TorchBlueprintSession:
    """Hold one checkpoint between graph steps, with selection and generation serialized."""

    def __init__(self):
        self._engine: TorchPeftEngine | None = None

    def generate(self, node: GenerationNode, inputs: dict, bindings: Bindings, stop, feedback=()) -> dict:
        model = bindings.models[node.id]
        adapter = bindings.adapters.get(node.id)
        try:
            with get_supervisor().operation(wait_for=stop):
                if self._engine is None or self._engine.model_ref != model.path:
                    self.close()
                    device, available = device_memory()
                    read_checkpoint(model).check(node, device, available)
                    self._engine = TorchPeftEngine(model.path, offline_only=True)
                    self._engine.load()
                raw = self._engine.generate_blueprint(
                    model_messages(node, inputs, feedback), max_tokens=node.max_tokens,
                    adapter=adapter.path if adapter else "", reasoning=isinstance(node, ReasoningNode), stop=stop,
                    schema=answer_schema(node),
                )
        except Exception as exc:
            raise Problems([Issue(code="runtime_failed", node_id=node.id, message=str(exc))]) from exc
        if stop.is_set():
            return {}
        try:
            return decode_answer(node, raw)
        except (ValueError, RecursionError) as exc:
            raise Problems([Issue(code="invalid_model_output", node_id=node.id, path="outputs",
                                  message=f"Could not read the model answer: {exc}")]) from exc

    def close(self) -> None:
        if self._engine is not None:
            self._engine.unload()
            self._engine = None


class LlamaBlueprintSession:
    """Hold one GGUF model between graph steps; generation is greedy and serialized."""

    def __init__(self):
        self._engine = None

    def generate(self, node: GenerationNode, inputs: dict, bindings: Bindings, stop, feedback=()) -> dict:
        from backend.inference.engines.llamacpp import LlamaCppEngine

        model = bindings.models[node.id]
        try:
            with get_supervisor().operation(wait_for=stop):
                if self._engine is None or self._engine.model_ref != model.path:
                    self.close()
                    context = min(gguf_info(model.path).context, MAX_GGUF_CONTEXT)
                    self._engine = LlamaCppEngine(model.path, n_ctx=context)
                    self._engine.load()
                raw = self._engine.generate_blueprint(model_messages(node, inputs, feedback), max_tokens=node.max_tokens,
                                                      reasoning=isinstance(node, ReasoningNode), stop=stop,
                                                      schema=answer_schema(node))
        except Exception as exc:
            raise Problems([Issue(code="runtime_failed", node_id=node.id, message=str(exc))]) from exc
        if stop.is_set():
            return {}
        try:
            return decode_answer(node, raw)
        except (ValueError, RecursionError) as exc:
            raise Problems([Issue(code="invalid_model_output", node_id=node.id, path="outputs",
                                  message=f"Could not read the model answer: {exc}")]) from exc

    def close(self) -> None:
        if self._engine is not None:
            self._engine.unload()
            self._engine = None


class BlueprintSession:
    """Route each step to the Torch or llama.cpp session, keeping only one engine loaded."""

    def __init__(self):
        self._format: str | None = None
        self._session = None

    def generate(self, node: GenerationNode, inputs: dict, bindings: Bindings, stop, feedback=()) -> dict:
        model_format = bindings.models[node.id].format
        if self._session is None or self._format != model_format:
            self.close()
            self._session = LlamaBlueprintSession() if model_format == "gguf" else TorchBlueprintSession()
            self._format = model_format
        return self._session.generate(node, inputs, bindings, stop, feedback)

    def close(self) -> None:
        if self._session is not None:
            session, self._session, self._format = self._session, None, None
            session.close()

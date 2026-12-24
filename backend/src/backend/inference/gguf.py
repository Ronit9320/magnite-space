"""GGUF metadata, and how much of a model fits in GPU memory. No weights are loaded here."""
from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
import re
import subprocess
import sys

# Kept free on the GPU for llama.cpp's compute buffers and whatever else is on screen.
GPU_RESERVE_BYTES = 768 * 1024**2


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


def parse_metadata(metadata: dict) -> GgufInfo:
    architecture = str(metadata.get("general.architecture", ""))

    def number(key: str, default: int = 0) -> int:
        try:
            return int(metadata.get(f"{architecture}.{key}", default))
        except (TypeError, ValueError):
            return default

    return GgufInfo(context=number("context_length", 2048), template=str(metadata.get("tokenizer.chat_template", "")),
                    architecture=architecture, layers=number("block_count"), width=number("embedding_length"),
                    heads=number("attention.head_count"), kv_heads=number("attention.head_count_kv"),
                    key_length=number("attention.key_length"), value_length=number("attention.value_length"))


def gguf_info(path: str) -> GgufInfo:
    """Read a GGUF file's metadata without loading its weights."""
    from llama_cpp import Llama

    llm = Llama(model_path=path, vocab_only=True, verbose=False)
    try:
        return parse_metadata(dict(llm.metadata or {}))
    finally:
        llm.close()


def weights_bytes(path: str) -> int:
    """The size of a GGUF model, counting every part of a split one."""
    file = Path(path)
    parts = [file]
    if match := re.fullmatch(r"(.*)-\d{5}-of-(\d{5})\.gguf", file.name):
        parts = [file.with_name(f"{match[1]}-{number:05d}-of-{match[2]}.gguf")
                 for number in range(1, int(match[2]) + 1)]
    return sum(part.stat().st_size for part in parts if part.is_file())


def free_gpu_bytes() -> int:
    """Memory llama.cpp may use on the GPU right now; 0 when it cannot be told."""
    if sys.platform == "darwin":
        import psutil

        # Unified memory. Metal's own limit is about two thirds of it.
        return int(psutil.virtual_memory().total * 0.66)
    try:
        out = subprocess.run(["nvidia-smi", "--query-gpu=memory.free", "--format=csv,noheader,nounits"],
                             capture_output=True, text=True, timeout=5)
        if out.returncode:
            return 0
        return sum(int(line) for line in out.stdout.split() if line.isdigit()) * 1024**2
    except (OSError, subprocess.SubprocessError):
        return 0


def layers_that_fit(info: GgufInfo, weights: int, n_ctx: int, free: int) -> int:
    """llama.cpp's ``n_gpu_layers``: -1 for the whole model, else as many layers as fit in ``free`` bytes."""
    budget = free - GPU_RESERVE_BYTES
    needed = weights + info.kv_bytes(n_ctx)
    if budget >= needed:
        return -1
    if budget <= 0 or not info.layers:
        return 0
    # The output layer counts as one more.
    return min(info.layers, int(budget / (needed / (info.layers + 1))))

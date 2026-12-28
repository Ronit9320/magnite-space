"""Small real GGUF files for tests: string metadata, tensor tables and F32 data."""
from pathlib import Path
import struct

ALIGNMENT = 32


def text(value: str) -> bytes:
    data = value.encode()
    return struct.pack("<Q", len(data)) + data


def write_gguf(path: Path, metadata: dict, tensors: dict, *, kind=0, fill=lambda name, count: b"\0" * 4 * count) -> Path:
    """`metadata` values: str, int (u32), float (f32) or a list of ints (u32 array). `tensors`: name -> GGUF shape."""
    body = b""
    for key, value in metadata.items():
        body += text(key)
        if isinstance(value, str):
            body += struct.pack("<I", 8) + text(value)
        elif isinstance(value, float):
            body += struct.pack("<If", 6, value)
        elif isinstance(value, int):
            body += struct.pack("<II", 4, value)
        else:
            body += struct.pack(f"<IIQ{len(value)}I", 9, 4, len(value), *value)
    data = b""
    for name, shape in tensors.items():
        count = 1
        for size in shape:
            count *= size
        body += text(name) + struct.pack(f"<I{len(shape)}Q", len(shape), *shape) + struct.pack("<IQ", kind, len(data))
        data += fill(name, count)
        data += b"\0" * (-len(data) % ALIGNMENT)
    head = b"GGUF" + struct.pack("<IQQ", 3, len(tensors), len(metadata)) + body
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(head + b"\0" * (-len(head) % ALIGNMENT) + data)
    return path


def write_model(path: Path, *, arch="llama", width=8, blocks=2, base="", vocab=16, tied=False) -> Path:
    metadata = {"general.architecture": arch, "general.type": "model", f"{arch}.attention.head_count": 2}
    if base:
        metadata["general.base_model.0.repo_url"] = "https://huggingface.co/" + base
    tensors = {"token_embd.weight": (width, vocab)}
    if not tied:
        tensors["output.weight"] = (width, vocab)
    for block in range(blocks):
        tensors[f"blk.{block}.attn_q.weight"] = (width, width * 2)
        tensors[f"blk.{block}.attn_norm.weight"] = (width,)
    return write_gguf(path, metadata, tensors)


def write_adapter(path: Path, *, arch="llama", width=8, block=0, rank=2, missing="", kind="lora", extra=None,
                  metadata=None) -> Path:
    name = f"blk.{block}.attn_q.weight"
    tensors = {name + ".lora_a": (width, rank), name + ".lora_b": (rank, width * 2), **(extra or {})}
    if missing:
        del tensors[f"{name}.{missing}"]
    return write_gguf(path, {"general.architecture": arch, "general.type": "adapter", "adapter.type": kind,
                             "adapter.lora.alpha": 4.0, **(metadata or {})}, tensors)


def read_gguf(path: Path) -> tuple[dict, dict[str, tuple[tuple[int, ...], int, bytes]]]:
    """({key: string or number}, {tensor: (GGUF shape, type, data)}) of a file with 32-bit tensors."""
    with open(path, "rb") as handle:
        def number(form):
            return struct.unpack("<" + form, handle.read(struct.calcsize("<" + form)))[0]

        def string():
            return handle.read(number("Q")).decode()
        assert handle.read(4) == b"GGUF" and number("I") == 3
        tensors, keys = number("Q"), number("Q")
        metadata, found = {}, {}
        for _ in range(keys):
            key, kind = string(), number("I")
            metadata[key] = string() if kind == 8 else number({4: "I", 6: "f"}[kind])
        for _ in range(tensors):
            name = string()
            shape = tuple(number("Q") for _ in range(number("I")))
            found[name] = (shape, number("I"), number("Q"))
        start = handle.tell() + -handle.tell() % ALIGNMENT
        data = {}
        for name, (shape, kind, offset) in found.items():
            count = 4
            for size in shape:
                count *= size
            handle.seek(start + offset)
            data[name] = (shape, kind, handle.read(count))
    return metadata, data

"""One place that knows the graphics cards. Nothing here imports torch or llama_cpp.

Two sources, because neither sees everything: ``nvidia-smi`` for NVIDIA cards (exact, and asking CUDA itself would
hold graphics memory), and llama.cpp's own device list for every vendor, recorded at start by the library choice.
"""
from __future__ import annotations

import csv
import importlib.util
import re
import subprocess
import threading
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Union

MIB = 1024**2


@dataclass(frozen=True)
class GpuDevice:
    """A graphics device as llama.cpp reports it."""
    name: str
    vendor: str        # "nvidia", "amd", "intel", "apple" or "other"
    integrated: bool
    free_bytes: int
    total_bytes: int


@dataclass(frozen=True)
class NvidiaCard:
    name: str
    driver: str
    compute: tuple[int, int]   # (0, 0) when the driver is too old to say
    free_bytes: int
    total_bytes: int
    ordinal: int = 0  # original SMI row, even when a preceding row could not be parsed


_VENDORS = (("nvidia", r"nvidia|geforce|quadro|tesla"), ("amd", r"\bamd\b|radeon|\bradv\b"),
            ("intel", r"intel"), ("apple", r"apple"))


def vendor_of(description: str) -> str:
    text = description.lower()
    return next((vendor for vendor, pattern in _VENDORS if re.search(pattern, text)), "other")


# ---- llama.cpp's devices ----------------------------------------------------------------------

DeviceSource = Union[list[GpuDevice], Callable[[], list[GpuDevice]], None]
_llama_source: DeviceSource = None


def set_llama_devices(source: DeviceSource) -> None:
    """Record what llama.cpp can use: a list, a function that reads it afresh, or None for "not known"."""
    global _llama_source
    _llama_source = source


def llama_devices() -> list[GpuDevice] | None:
    """None when the devices were never listed (a source checkout, macOS); an empty list when there are none."""
    return _llama_source() if callable(_llama_source) else _llama_source


def usable(devices: list[GpuDevice]) -> list[GpuDevice]:
    """Separate cards only: integrated graphics measured slower than the processor."""
    return [device for device in devices if not device.integrated]


def llama_gpu() -> GpuDevice | None:
    return next(iter(usable(llama_devices() or [])), None)


def free_llama_bytes() -> int:
    """Free memory of every card llama.cpp will spread a model over."""
    listed = llama_devices()
    if listed is None:
        return sum(card.free_bytes for card in nvidia_cards())
    cards = usable(listed)
    nvidia = [card for card in cards if card.vendor == "nvidia"]
    if nvidia:
        # nvidia-smi is the more exact of the two, if it answers and means the same cards.
        exact = nvidia_cards()
        if len(exact) == len(nvidia):
            return sum(c.free_bytes for c in exact) + sum(c.free_bytes for c in cards if c.vendor != "nvidia")
    return sum(card.free_bytes for card in cards)


# ---- NVIDIA -----------------------------------------------------------------------------------


def _query_nvidia(fields: str) -> list[list[str]] | None:
    try:
        result = subprocess.run(["nvidia-smi", f"--query-gpu={fields}", "--format=csv,noheader,nounits"],
                                capture_output=True, text=True, timeout=5)
    except (OSError, subprocess.SubprocessError, UnicodeError):
        return []
    if result.returncode:
        return None
    return [[value.strip() for value in row] for row in csv.reader(result.stdout.splitlines())]


def nvidia_cards() -> list[NvidiaCard]:
    rows = _query_nvidia("name,driver_version,compute_cap,memory.free,memory.total")
    if rows is None:   # drivers before 2021 refuse the whole query over compute_cap
        rows = [[*row[:2], "0.0", *row[2:]] for row in _query_nvidia("name,driver_version,memory.free,memory.total") or []]
    cards = []
    for ordinal, row in enumerate(rows):
        try:
            name, driver, compute, free, total = row
            free_bytes, total_bytes = int(free) * MIB, int(total) * MIB
        except ValueError:
            continue
        major, _, minor = compute.partition(".")
        try:
            capability = int(major), int(minor or 0)
        except ValueError:
            capability = (0, 0)
        cards.append(NvidiaCard(name, driver, capability, free_bytes, total_bytes, ordinal))
    return cards


class NvidiaInventory:
    """Share startup detection with discovery. Live memory queries still use nvidia_cards."""

    def __init__(self):
        self._lock = threading.Lock()
        self._expires = 0.0
        self._cards: list[NvidiaCard] = []

    def read(self) -> list[NvidiaCard]:
        with self._lock:
            if time.monotonic() >= self._expires:
                self._cards = nvidia_cards()
                self._expires = time.monotonic() + 45
            return self._cards


# ---- PyTorch ----------------------------------------------------------------------------------


def torch_cuda_build() -> str | None:
    """The CUDA version PyTorch was built for, or None for a processor build or no PyTorch.

    Read from its version file: importing torch takes seconds and would hold graphics memory."""
    try:
        spec = importlib.util.find_spec("torch")
        root = next(iter(spec.submodule_search_locations or [])) if spec else None
        text = (Path(root) / "version.py").read_text(encoding="utf-8") if root else ""
    except (ImportError, OSError, StopIteration, ValueError):
        return None
    found = re.search(r"^cuda\b[^=\n]*=\s*['\"]([\d.]+)['\"]", text, re.MULTILINE)
    return found[1] if found else None

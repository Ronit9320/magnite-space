"""Read local device telemetry without importing an ML runtime."""
from __future__ import annotations

import csv
import functools
import math
import platform
import subprocess
import sys
import time


def _number(value: str) -> float | None:
    try:
        result = float(value.strip())
        return result if math.isfinite(result) and result >= 0 else None
    except ValueError:
        return None


def _read_text(path: str) -> str:
    with open(path, encoding="utf-8", errors="replace") as handle:
        return handle.read()


@functools.lru_cache(maxsize=1)
def chip_name() -> str:
    """The processor's marketing name ("Apple M1", "Intel(R) Core(TM) i7-…"), or "This computer"."""
    name = ""
    try:
        if sys.platform == "darwin":
            name = subprocess.run(["sysctl", "-n", "machdep.cpu.brand_string"], capture_output=True,
                                  text=True, timeout=2, check=True).stdout
        elif sys.platform.startswith("linux"):
            for line in _read_text("/proc/cpuinfo").splitlines():
                key, _, value = line.partition(":")
                if key.strip() in ("model name", "Model", "Hardware") and value.strip():
                    name = value
                    break
        else:
            name = platform.processor()
    except (OSError, ValueError, subprocess.SubprocessError):
        name = ""
    return " ".join(name.split()) or "This computer"


_CPU_MIN_WINDOW_SECONDS = 1.0
_cpu_last_time: float | None = None
_cpu_last_value: float | None = None


def _cpu() -> tuple[float | None, int | None]:
    """System-wide CPU over a window of at least a second.

    Several callers share one counter (Training polls it, Settings reads it), and a window of a few
    milliseconds reads as 0%. Callers inside the window get the last measured value; the very first
    call only sets the baseline, so it is unknown rather than a guess.
    """
    global _cpu_last_time, _cpu_last_value
    try:
        import psutil
        count = psutil.cpu_count(logical=True)
        now = time.monotonic()
        if _cpu_last_time is None:
            psutil.cpu_percent(interval=None)
            _cpu_last_time = now
        elif now - _cpu_last_time >= _CPU_MIN_WINDOW_SECONDS:
            percent = float(psutil.cpu_percent(interval=None))
            _cpu_last_time = now
            _cpu_last_value = percent if math.isfinite(percent) and 0 <= percent <= 100 else None
    except (ImportError, OSError):
        return None, None
    return _cpu_last_value, count


def _ram() -> tuple[int | None, int | None]:
    """The computer's own memory, which the device reading leaves out when it describes a graphics card."""
    try:
        import psutil
        memory = psutil.virtual_memory()
        return max(0, int(memory.total) - int(memory.available)), int(memory.total)
    except (ImportError, OSError, RuntimeError, AttributeError):
        return None, None


def device_telemetry() -> dict:
    cpu_percent, cpu_count = _cpu()
    data = _device_readings()
    data["cpu_percent"], data["cpu_count"] = cpu_percent, cpu_count
    data["ram_used_bytes"], data["ram_total_bytes"] = _ram()
    return data


def _device_readings() -> dict:
    """Report one GPU, never aggregate several devices or infer job allocation."""
    try:
        result = subprocess.run(
            ["nvidia-smi", "--query-gpu=name,memory.used,memory.total,utilization.gpu,temperature.gpu,power.draw",
             "--format=csv,noheader,nounits"],
            capture_output=True, text=True, timeout=2, check=True,
        )
        row = next(csv.reader(result.stdout.splitlines()))
        if len(row) != 6:
            raise ValueError("Unexpected device telemetry")
        used, total, utilization, temperature, power = map(_number, row[1:])
        return {"device": row[0].strip(), "kind": "VRAM", "accelerator": "CUDA",
                "used_bytes": used * 1024**2 if used is not None else None,
                "total_bytes": total * 1024**2 if total is not None else None,
                "utilization_percent": utilization if utilization is not None and utilization <= 100 else None,
                "temperature_c": temperature, "power_w": power,
                "detail": "Device-wide readings. Other processes may also use this GPU."}
    except (OSError, ValueError, StopIteration, subprocess.SubprocessError):
        from backend.gpu import devices, llama_libs
        # Otherwise there is only the reading from the start, and models use system memory.
        card = devices.llama_gpu() if llama_libs.selected() == "vulkan" else None
        if card is not None:
            return {"device": card.name, "kind": "VRAM", "accelerator": "VULKAN", "total_bytes": card.total_bytes,
                    "used_bytes": max(0, card.total_bytes - card.free_bytes),
                    "utilization_percent": None, "temperature_c": None, "power_w": None,
                    "detail": "Device-wide memory. This card does not report its load or temperature here."}
        from backend.training.estimates import memory_budget
        memory = memory_budget()
        total, available = memory.get("total_bytes"), memory.get("available_bytes")
        return {"device": chip_name(), "kind": memory["kind"],
                "accelerator": "SYSTEM", "total_bytes": total,
                "used_bytes": max(0, total - available) if total is not None and available is not None else None,
                "utilization_percent": None, "temperature_c": None, "power_w": None,
                "detail": "GPU utilization is not exposed on this system. CPU and memory are system-wide."}

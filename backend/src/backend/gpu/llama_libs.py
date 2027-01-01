"""Choose which llama.cpp libraries this backend loads, before anything imports llama_cpp.

Packages carry a second set built with Vulkan, for any vendor's card. It is used only when a separate process could
load it and found a card; otherwise the installed set runs, as it always has.
"""
from __future__ import annotations

import json
import logging
import os
import platform
import subprocess
import sys
from pathlib import Path
from typing import Callable

from backend.gpu import devices
from backend.gpu.devices import GpuDevice
from backend.gpu.probe_worker import open_ggml, read_rows, to_devices

logger = logging.getLogger(__name__)
PROBE_SECONDS = 10.0
_selected = "installed"
_SLOW_PATH_OFF = "GGML_VK_DISABLE_HOST_VISIBLE_VIDMEM"
_set_here: set[str] = set()   # variables this module put in the environment


def vulkan_dir() -> Path | None:
    chosen = os.environ.get("MAGNITE_LLAMA_VULKAN_DIR")
    folder = Path(chosen) if chosen else Path(sys.prefix).parent / "llama-vulkan"
    return folder if folder.is_dir() else None


def _probe_command(folder: Path) -> list[str]:
    flags = ["-B"]
    if sys.flags.isolated:
        flags.append("-I")
    return [sys.executable, *flags, "-m", "backend.gpu.probe_worker", str(folder)]


def probe(folder: Path) -> list[GpuDevice]:
    """The devices this folder's libraries can use; empty when they cannot be loaded or asked."""
    try:
        worker = subprocess.Popen(_probe_command(folder), stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL)
        try:
            output, _ = worker.communicate(timeout=PROBE_SECONDS)
        except subprocess.TimeoutExpired:
            worker.kill()
            try:   # one stuck inside its driver cannot even be killed: leave it, and start without the card
                worker.communicate(timeout=1)
            except subprocess.TimeoutExpired:
                pass
            raise
        if worker.returncode:
            raise ValueError(f"exit code {worker.returncode}")
        line = next(line for line in reversed(output.decode("utf-8", "replace").splitlines())
                    if line.startswith('{"devices"'))
        return to_devices(json.loads(line)["devices"])
    except (OSError, subprocess.SubprocessError, StopIteration, ValueError, TypeError) as exc:
        logger.warning("The graphics card libraries could not be used: %s", str(exc) or type(exc).__name__)
        return []


def _live_reader(folder: Path) -> Callable[[], list[GpuDevice]]:
    """Read free memory as it is now, from the libraries llama_cpp itself will load."""
    ggml = open_ggml(folder)
    return lambda: to_devices(read_rows(ggml))


def select() -> str:
    """"vulkan", "off" (a card is there, but Settings says not to use it) or "installed"."""
    global _selected
    _selected = "installed"
    folder = vulkan_dir()
    if folder is None or os.environ.get("LLAMA_CPP_LIB_PATH"):
        return _selected
    found = probe(folder)
    devices.set_llama_devices(found)
    if not devices.usable(found):
        return _selected
    if os.environ.get("MAGNITE_USE_GPU") == "0":
        _selected = "off"
        return _selected
    # Writing the weights straight into the card's memory took 34 s for a 2.5 GB model; through a buffer, 1.2 s.
    if _SLOW_PATH_OFF not in os.environ:
        os.environ[_SLOW_PATH_OFF] = "1"
        _set_here.add(_SLOW_PATH_OFF)
    try:
        devices.set_llama_devices(_live_reader(folder))
    except (OSError, AttributeError) as exc:
        logger.warning("The graphics card libraries could not be loaded: %s", exc)
        devices.set_llama_devices([])
        return _selected
    os.environ["LLAMA_CPP_LIB_PATH"] = str(folder)
    _set_here.add("LLAMA_CPP_LIB_PATH")
    _selected = "vulkan"
    return _selected


def selected() -> str:
    return _selected


def without_choice(environment: dict[str, str]) -> dict[str, str]:
    """The environment for programs that are not ours: their llama_cpp must find its own libraries."""
    return {name: value for name, value in environment.items() if name not in _set_here}


def reset() -> None:
    """Forget the choice (tests)."""
    global _selected
    _set_here.clear()
    _selected = "installed"
    devices.set_llama_devices(None)


def graphics_state(listed: list[GpuDevice] | None, cards: list[devices.NvidiaCard], use_gpu: bool) -> dict:
    """Shared Settings and setup view. The switch only affects the next model load."""
    choice = selected()
    card, backend = None, "cpu"
    if sys.platform == "darwin":
        if platform.machine().lower() in ("arm64", "aarch64"):
            from backend.training.telemetry import chip_name
            card = {"name": chip_name(), "vendor": "apple", "total_bytes": None}
            backend = "metal"
    elif listed is not None:
        found = next(iter(devices.usable(listed)), None)
        if found is not None:
            card = {"name": found.name, "vendor": found.vendor, "total_bytes": found.total_bytes}
            if choice == "vulkan":
                backend = "vulkan"
    elif cards:
        # In a source checkout the supervisor has already probed the installed binding.
        card = {"name": cards[0].name, "vendor": "nvidia", "total_bytes": cards[0].total_bytes}
        binding = sys.modules.get("llama_cpp")
        try:
            if binding and binding.llama_supports_gpu_offload():
                backend = "cuda"
        except (AttributeError, OSError, RuntimeError):
            pass  # Partially loaded binding or unavailable native library.
    return {"card": card, "llama": backend, "use_gpu": use_gpu, "restart_needed": choice == "off", "training": None}


def binding_build() -> dict:
    """Opt-in probe of the selected libraries, independent of torch and model loading."""
    unknown = {"offload": None, "backend": None, "detail": "Unable to probe the llama.cpp binding."}
    try:
        script = Path(__file__).with_name("binding_probe.py").resolve()
        result = subprocess.run([sys.executable, "-I", "-B", str(script)],
                                stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                timeout=PROBE_SECONDS, check=True)
        data = json.loads(result.stdout)
        if isinstance(data, dict) and isinstance(data.get("offload"), bool):
            kind = data.get("backend")
            if kind not in (None, "cpu", "cuda", "vulkan", "metal", "rocm", "sycl"):
                return unknown
            return {"offload": data["offload"], "backend": kind,
                    "detail": None if kind else "The binding did not identify its graphics backend."}
    except subprocess.TimeoutExpired:
        unknown["detail"] = "llama.cpp probe timed out."
    except (OSError, ValueError, subprocess.SubprocessError):
        pass
    return unknown

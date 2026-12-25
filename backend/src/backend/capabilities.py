"""Local runtime recommendations. Never load an ML library or contact a package index."""
from __future__ import annotations

import csv
import platform
import subprocess
import sys
import threading
import time
from pathlib import Path

import psutil

from backend import runtime_packages
from backend.training.telemetry import chip_name


def nvidia_devices() -> list[dict]:
    try:
        result = subprocess.run(
            ["nvidia-smi", "--query-gpu=name,memory.total,driver_version", "--format=csv,noheader,nounits"],
            capture_output=True, text=True, check=True, timeout=2,
        )
    except (OSError, subprocess.SubprocessError, UnicodeError):
        return []
    devices = []
    for line in result.stdout.splitlines():
        try:
            name, memory, driver = next(csv.reader([line], skipinitialspace=True))
            mib = int(memory)
        except (ValueError, csv.Error):
            continue
        if name and 0 < mib < 2**31:
            devices.append({"vendor": "nvidia", "name": name, "vramBytes": mib * 1024**2,
                            "driver": driver, "source": "nvidia-smi"})
    return devices


def drm_devices(root: Path = Path("/sys/class/drm")) -> list[dict]:
    devices = []
    for card in root.glob("card[0-9]*"):
        if not card.name[4:].isdigit():
            continue
        device = card / "device"
        try:
            vendor = {"0x1002": "amd", "0x8086": "intel"}.get((device / "vendor").read_text().strip())
        except (OSError, UnicodeError):
            continue
        if vendor:
            try:
                name = (device / "product_name").read_text().strip()
            except (OSError, UnicodeError):
                name = "AMD graphics" if vendor == "amd" else "Intel graphics"
            devices.append({"vendor": vendor, "name": name, "vramBytes": None, "source": "drm"})
    return devices


def profile_for(apple: bool, devices: list[dict]) -> str:
    if apple:
        return "apple_silicon"
    largest = max((d["vramBytes"] for d in devices if d["vendor"] == "nvidia"), default=0)
    if largest:
        return "nvidia_large" if largest >= 16 * 1024**3 else "nvidia_small"
    return "cpu_only"


_lock = threading.Lock()
_cached: tuple[float, dict] | None = None


def hardware() -> dict:
    """Cache slow probes only. Disk, memory and package state can change after an install."""
    global _cached
    with _lock:
        now = time.monotonic()
        if _cached and now - _cached[0] < 45:
            return _cached[1]
        system, machine = platform.system(), platform.machine().lower()
        apple = system == "Darwin" and machine in ("arm64", "aarch64")
        cpu = chip_name()
        devices = ([{"vendor": "apple", "name": cpu, "vramBytes": None, "source": "platform"}]
                   if apple else nvidia_devices())
        if system == "Linux":
            devices.extend(drm_devices())
        facts = {"platform": {"system": system, "machine": machine, "python": platform.python_version(),
                              "appleSilicon": apple},
                 "cpu": {"name": cpu, "logicalCores": psutil.cpu_count()},
                 "gpus": devices, "profile": profile_for(apple, devices)}
        _cached = now, facts
        return facts


_TORCH = ("torch", "transformers", "peft", "accelerate")
_FEATURES = {"torch-ml": _TORCH, "training": (*_TORCH, "datasets"),
             "rag": (*_TORCH, "sentence-transformers", "pypdf")}
# Rough decimal GB budgets for planning only. Phase 1 must replace these with recipe estimates.
_BUDGETS = {
    "nvidia-gpu": ("NVIDIA GPU support", "Enable GPU acceleration for CPU runtimes.", 3, 7),
    "torch-ml": ("PyTorch and Transformers", "Run Transformers models and adapters.", 1, 3),
    "training": ("Training", "Fine-tune models with LoRA.", 2, 5),
    "rag": ("Knowledge and PDF support", "Embed documents and extract PDF text.", 2, 5),
    "vllm": ("vLLM", "Advanced GPU serving on Linux.", 5, 12),
}


def recommendations(profile: str, system: str, machine: str, missing: set[str], engines: dict,
                    free: int | None, installer: bool) -> list[dict]:
    rows = []

    def add(key: str, recommended: bool = False, *, quantization: bool = False):
        label, reason, download, disk = _BUDGETS[key]
        if quantization:
            reason = "Add bitsandbytes for optional 4-bit and 8-bit QLoRA training."
        minimum = (disk + max(5, 2 * download)) * 10**9
        if not installer:
            blocked = "No installer is available."
        elif free is None or free < minimum:
            blocked = "Insufficient or unknown free disk space."
        else:
            blocked = "Bundle installation is not available in this build."
        rows.append({"id": key, "label": label, "reason": reason, "downloadBytes": download * 10**9,
                     "diskBytes": disk * 10**9, "estimated": True, "recommended": recommended,
                     "diskSufficient": free is not None and free >= minimum,
                     "installable": False, "blockedReason": blocked})

    nvidia = profile.startswith("nvidia_") and machine in ("x86_64", "amd64") and system in ("Linux", "Windows")
    if nvidia and not all(engines[name]["gpuCapable"] for name in ("llamacpp", "torch")):
        add("nvidia-gpu", True)
    for key, dependencies in _FEATURES.items():
        if missing.intersection(dependencies):
            add(key, key == "torch-ml" and profile == "apple_silicon")
        elif key == "training" and nvidia and "bitsandbytes" in missing:
            add(key, quantization=True)
    if nvidia and system == "Linux" and profile == "nvidia_large" and "vllm" in missing:
        add("vllm")
    return rows


def _gpu_capable(engine: str) -> bool | None:
    """Build capability of an already loaded runtime, independent of usable hardware."""
    try:
        if engine == "llamacpp":
            return bool(sys.modules["llama_cpp"].llama_supports_gpu_offload())
        torch = sys.modules["torch"]
        return bool(torch.version.cuda or torch.backends.mps.is_built())
    except Exception:  # A missing or partially imported native module is unknown.
        return None


def report(disk: dict) -> dict:
    from backend.inference.supervisor import availability_snapshot

    facts = hardware()
    platform_info = facts["platform"]
    packages = runtime_packages.status()
    versions = {row["id"]: row["installed_version"] for row in packages}
    distributions = {p.distribution: versions[p.id] for p in runtime_packages.CATALOGUE}
    for dependencies in _FEATURES.values():
        for name in dependencies:
            if name not in distributions:
                distributions[name] = runtime_packages.installed_version(name)
    distributions["bitsandbytes"] = runtime_packages.installed_version("bitsandbytes")
    missing = {name for name, version in distributions.items() if not version}
    available = availability_snapshot()
    engines = {}
    for key, package, deps in (("llamacpp", "llama.cpp", ("llama-cpp-python",)),
                               ("torch", "torch", ("torch", "transformers", "peft")),
                               ("vllm", "vLLM", ("vllm",))):
        engines[key] = {"available": available.get(key), "version": versions[package],
                        "missing": [name for name in deps if name in missing]}
        if key != "vllm":
            engines[key]["gpuCapable"] = _gpu_capable(key)
    engines["vllm"]["supported"] = (platform_info["system"] == "Linux"
                                    and platform_info["machine"] in ("x86_64", "amd64")
                                    and facts["profile"].startswith("nvidia_"))
    installer = runtime_packages.find_installer() is not None
    choices = recommendations(facts["profile"], platform_info["system"], platform_info["machine"],
                              missing, engines, disk["appHomeFreeBytes"], installer)
    try:
        ram = psutil.virtual_memory()
        memory = {"totalBytes": ram.total, "availableBytes": ram.available}
    except (OSError, RuntimeError):
        memory = {"totalBytes": None, "availableBytes": None}
    memory["kind"] = "Unified/system RAM" if platform_info["appleSilicon"] else "System RAM"
    warnings = []
    if not installer:
        warnings.append("No installer is available in this runtime.")
    if not engines["vllm"]["supported"]:
        warnings.append("vLLM requires Linux x86-64 and an NVIDIA GPU.")
    if any(not row["diskSufficient"] for row in choices):
        warnings.append("Free disk space is insufficient or unknown for some bundles.")
    if facts["profile"] == "cpu_only" and "torch" in missing:
        warnings.append("Training on the CPU can be slow.")
    return {**facts, "memory": memory, "disk": disk, "packages": packages, "engines": engines,
            "installerAvailable": installer, "recommendations": choices, "warnings": warnings}

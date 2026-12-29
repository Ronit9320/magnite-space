"""Read-only setup recommendations. Never load an ML library or contact a package index."""
from __future__ import annotations

import os
import platform
import re
import sys

import psutil

from backend import runtime_bundles, runtime_packages
from backend.gpu import devices, llama_libs
from backend.training.telemetry import chip_name


_TORCH = ("torch", "transformers", "peft", "accelerate")
_FEATURES = {"torch-ml": _TORCH, "training": (*_TORCH, "datasets"),
             "rag": (*_TORCH, "sentence-transformers", "pypdf")}


def _nvidia(card: devices.NvidiaCard) -> dict:
    major, minor = card.compute
    return {"vendor": "nvidia", "name": card.name, "vramBytes": card.total_bytes,
            "driver": card.driver, "computeCapability": f"{major}.{minor}" if major else None,
            "source": "nvidia-smi"}


def _inventory(listed, cards, apple: bool) -> list[dict]:
    if apple:
        return [{"vendor": "apple", "name": chip_name(), "vramBytes": None, "source": "platform"}]
    rows = [_nvidia(card) for card in cards]
    # Match each SMI row at most once, including machines with identical cards.
    unmatched = rows.copy()
    for gpu in listed or []:
        if gpu.vendor == "nvidia":
            match = next((row for row in unmatched if row["name"] == gpu.name), None)
            if match is not None:
                match["integrated"] = gpu.integrated
                unmatched.remove(match)
                continue
        rows.append({"vendor": gpu.vendor, "name": gpu.name, "vramBytes": gpu.total_bytes,
                     "integrated": gpu.integrated, "source": "llama.cpp"})
    return rows


def _cuda_candidate(cards: list[devices.NvidiaCard], system: str, machine: str) -> dict | None:
    """Conservative CUDA 13 screening only. Wheel ABI and actual device use need a separate check."""
    if not cards or system not in ("Linux", "Windows") or machine not in ("x86_64", "amd64"):
        return None
    # Match training's first-card budget. Never infer a device from Vulkan or pool multiple GPUs.
    if "CUDA_VISIBLE_DEVICES" in os.environ:
        return None  # SMI ordinals may differ from a masked or reordered CUDA device list.
    card = cards[0]
    if not re.fullmatch(r"[0-9]{3,4}(?:\.[0-9]+){1,2}", card.driver) or int(card.driver.split(".")[0]) < 580:
        return None
    if card.compute not in {(7, 5), (8, 0), (8, 6), (8, 9), (9, 0), (10, 0), (12, 0)}:
        return None
    if card.ordinal != 0 or not card.name or card.total_bytes <= 0:
        return None
    return _nvidia(card)


_UNVERIFIED = "CUDA compatibility could not be verified."


def _cuda_reason(cards: list[devices.NvidiaCard], listed) -> str | None:
    """Why this computer cannot train on its graphics card, for a person to act on."""
    if cards:
        card = cards[0]
        driver = re.match(r"(\d{3,4})\.", card.driver)
        if (0, 0) < card.compute < (7, 5):
            return "This card is too old for GPU training. GGUF chat still uses it."
        if driver and int(driver[1]) < 580:
            return "Update your NVIDIA driver to version 580 or newer."
        return _UNVERIFIED
    vendors = {gpu.vendor for gpu in listed or [] if not gpu.integrated}
    if "nvidia" in vendors:
        return _UNVERIFIED
    for vendor, name in (("amd", "AMD"), ("intel", "Intel")):
        if vendor in vendors:
            return f"GPU training is not available for {name} cards yet."
    return None


def _recommendations(missing: set[str], torch: dict, vllm: bool, apple: bool,
                     free: int | None, installer: bool, system: str) -> list[dict]:
    rows = []
    target = torch["cudaTarget"]

    def add(key: str, packages: tuple[str, ...], recommended: bool = False):
        label, reason, *_ = runtime_bundles.BUDGETS[key]
        download, disk = runtime_bundles.estimate(key, bool(target), bool(missing.intersection(_TORCH)), system)
        if packages == ("bitsandbytes",):
            reason = "Add bitsandbytes for optional 4-bit and 8-bit QLoRA training."
        minimum = runtime_bundles.space_for(key, download, disk) * 10**9
        enough = free is not None and free >= minimum
        rows.append({"id": key, "label": label, "reason": reason, "packages": list(packages),
                     "downloadBytes": round(download * 10**9), "diskBytes": round(disk * 10**9), "estimated": True,
                     "recommended": recommended and installer and enough, "diskSufficient": enough})

    if target and torch["build"] == "cpu":
        add("torch-cuda", ("torch",), True)
    for key, dependencies in _FEATURES.items():
        needed = tuple(name for name in dependencies if name in missing)
        if needed:
            add(key, needed, key == "torch-ml" and (apple or bool(target and "torch" in missing)))
        elif key == "training" and target and torch["build"] == "cuda" and "bitsandbytes" in missing:
            add(key, ("bitsandbytes",))
    if vllm and "vllm" in missing:
        add("vllm", ("vllm",))
    return rows


def _torch_build(version: str | None, apple: bool) -> tuple[str, str | None]:
    if not version:
        return "missing", None
    cuda = devices.torch_cuda_build()
    if cuda:
        return "cuda", cuda
    if version.endswith("+cpu"):
        return "cpu", None
    # A missing version file alone cannot prove a CPU build. Only inspect a loaded module.
    loaded = sys.modules.get("torch")
    version_info = getattr(loaded, "version", None)
    if version_info and hasattr(version_info, "cuda"):
        if version_info.cuda:
            return "cuda", version_info.cuda
        if apple:
            mps = getattr(getattr(loaded, "backends", None), "mps", None)
            try:
                if mps.is_built():
                    return "mps", None
            except (AttributeError, RuntimeError):
                return "unknown", None
        if not getattr(version_info, "hip", None) and not getattr(version_info, "xpu", None):
            return "cpu", None
    return "unknown", None


def report(disk: dict) -> dict:
    from backend.inference.supervisor import current_supervisor

    current = current_supervisor()
    system, machine = platform.system(), platform.machine().lower()
    apple = system == "Darwin" and machine in ("arm64", "aarch64")
    cards = []
    if system != "Darwin":
        cards = current.nvidia_inventory.read() if current else devices.nvidia_cards()
    listed = devices.llama_devices()
    use_gpu = current.use_gpu if current else os.environ.get("MAGNITE_USE_GPU") != "0"
    graphics = llama_libs.graphics_state(listed, cards, use_gpu)
    target = _cuda_candidate(cards, system, machine)
    profile = "apple_silicon" if apple else "cpu_only"
    if target:
        profile = "nvidia_large" if target["vramBytes"] >= 16 * 1024**3 else "nvidia_small"

    packages = runtime_packages.status()
    versions = {row["id"]: row["installed_version"] for row in packages}
    distributions = {p.distribution: versions[p.id] for p in runtime_packages.CATALOGUE}
    for dependencies in _FEATURES.values():
        for name in dependencies:
            if name not in distributions:
                distributions[name] = runtime_packages.installed_version(name)
    distributions["bitsandbytes"] = runtime_packages.installed_version("bitsandbytes")
    missing = {name for name, version in distributions.items() if not version}

    def engine(package, attribute, dependencies):
        return {"available": getattr(current, attribute, None), "version": versions[package],
                "missing": [name for name in dependencies if name in missing]}

    llama = engine("llama.cpp", "llamacpp_ok", ("llama-cpp-python",))
    llama.update(backend=graphics["llama"], gpuCapable=graphics["llama"] != "cpu",
                 card=graphics["card"], use_gpu=use_gpu, restart_needed=graphics["restart_needed"])
    torch = engine("torch", "torch_peft_ok", ("torch", "transformers", "peft"))
    build, cuda = _torch_build(torch["version"], apple)
    torch.update(build=build, cudaBuild=cuda, cudaTarget=target, missingAccelerate="accelerate" in missing,
                 cudaReason=None if target or apple or build == "cuda" else _cuda_reason(cards, listed),
                 gpuCapable=None if build in ("unknown", "missing") else build in ("cuda", "mps"))
    vllm = engine("vLLM", "vllm_ok", ("vllm",))
    vllm["supported"] = system == "Linux" and target is not None
    installer = runtime_packages.find_installer() is not None
    choices = _recommendations(missing, torch, vllm["supported"] and profile == "nvidia_large",
                               apple, disk["appHomeFreeBytes"], installer, system)
    try:
        ram = psutil.virtual_memory()
        memory = {"totalBytes": ram.total, "availableBytes": ram.available}
    except (OSError, RuntimeError):
        memory = {"totalBytes": None, "availableBytes": None}
    memory["kind"] = "Unified/system RAM" if apple else "System RAM"
    warnings = []
    if not installer:
        warnings.append("No installer is available in this runtime.")
    if not vllm["supported"]:
        warnings.append("vLLM requires Linux x86-64 and an eligible NVIDIA GPU.")
    nvidia_detected = bool(cards) or any(gpu.vendor == "nvidia" for gpu in listed or [])
    if nvidia_detected and (target is None or build == "unknown"):
        warnings.append(torch["cudaReason"] or _UNVERIFIED)
    if any(not row["diskSufficient"] for row in choices):
        warnings.append("Free disk space is insufficient or unknown for some bundles.")
    if profile == "cpu_only" and "torch" in missing:
        warnings.append("Training on the CPU can be slow.")
    facts = {"platform": {"system": system, "machine": machine, "python": platform.python_version(),
                         "appleSilicon": apple},
            "cpu": {"name": chip_name(), "logicalCores": psutil.cpu_count()},
            "gpus": _inventory(listed, cards, apple), "profile": profile,
            "memory": memory, "disk": disk, "packages": packages,
            "engines": {"llamacpp": llama, "torch": torch, "vllm": vllm},
            "installerAvailable": installer, "recommendations": choices, "warnings": warnings}
    facts["bundles"] = runtime_bundles.rows(facts)
    by_id = {row["id"]: row for row in facts["bundles"]}
    for choice in choices:
        row = by_id[choice["id"]]
        choice.update(installable=row["installable"], blockedReason=row["reason"] or None,
                      recommended=choice["recommended"] and row["installable"])
    for package in packages:
        if package["installable"] and package["id"] == "vLLM":
            package.update(installable=False, reason="Use the separate vLLM bundle on eligible Linux systems.")
    return facts

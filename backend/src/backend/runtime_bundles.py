"""Fixed feature recipes and restart-only publication of verified optional packages."""
from __future__ import annotations

import json
import logging
import os
import shutil
import sys
import time
from contextlib import contextmanager
from pathlib import Path

from backend import bundle_runtime as runtime
from backend import runtime_packages as rp
from backend.torch_wheels import HASHES

# Planning estimates in decimal GB, including resolver dependencies. Recheck before each job.
BUDGETS = {
    "torch-cuda": ("NVIDIA PyTorch acceleration", "Use CUDA for Transformers, training and embeddings.", 3, 5.7),
    "torch-ml": ("PyTorch and Transformers", "Run Transformers models and adapters.", 1, 3),
    "training": ("Training", "Fine-tune models with LoRA.", 2, 5),
    "rag": ("Knowledge and PDF support", "Embed documents and extract PDF text.", 2, 5),
    "vllm": ("vLLM server", "Separate GPU serving runtime on Linux.", 9, 18),
}


# Linux was measured with 2.14.0+cu130: 3.02 GB downloaded, 5.64 GB installed. The Windows download
# is known, its installed size is a cautious guess.
WINDOWS_CUDA = (2, 12)


DISTRIBUTIONS = {
    "torch-cuda": {"torch"}, "torch-ml": {"torch", "transformers", "peft", "accelerate"},
    "training": {"datasets", "bitsandbytes"}, "rag": {"sentence-transformers", "pypdf"}, "vllm": {"vllm"},
}


def root() -> Path:
    # Disposable package cache. Do not share compiled wheels across Python ABIs.
    return rp.packages_dir() / (".bundles-v1-" + sys.implementation.cache_tag)


# Training workers start in fresh interpreters and inherit the backend's recovery decision.
_disabled = os.environ.get("MAGNITE_DISABLE_BUNDLES") == "1"


def startup_checkpoint(operation):
    global _disabled
    if _disabled:
        return
    try:
        operation()
    except OSError:
        if operation is not finish_startup:
            _disabled = True
            os.environ["MAGNITE_DISABLE_BUNDLES"] = "1"
        logging.exception("Optional runtime change deferred. Restart to recover.")


def requires_torch_check():
    backup = root() / "rollback"
    if (backup / "torch-ml").exists() and (root() / "torch-ml").is_dir():
        return True
    # Partial source installs may have torch alone, without an adapter engine.
    return (backup / "torch-cuda").exists() and all(
        rp.installed_version(name) for name in ("transformers", "peft")
    )


def active() -> dict[str, Path]:
    if _disabled:
        return {}
    base = root()
    skipped = outdated()
    return {key: base / key for key in runtime.LAYERS if (base / key).is_dir() and key not in skipped}


def outdated() -> set[str]:
    """Layers left from an earlier app version. They stay on disk but never load."""
    return runtime.outdated(root())


def temporary_dir() -> Path:
    # The system folder is often a small memory disk. An unpacked CUDA build needs several GB.
    return root() / "tmp"


@contextmanager
def scratch():
    temporary_dir().mkdir(parents=True, exist_ok=True)
    try:
        yield
    finally:
        shutil.rmtree(temporary_dir(), ignore_errors=True)


def cache_dir() -> Path:
    return root() / "cache"


KEEP_CACHE_SECONDS = 7 * 86400


@contextmanager
def download_cache(key: str):
    """Finished downloads of one bundle, kept after a failure or cancel so a retry can reuse them."""
    marker = cache_dir() / ".bundle"
    if not _cached_for(key):
        shutil.rmtree(cache_dir(), ignore_errors=True)
    cache_dir().mkdir(parents=True, exist_ok=True)
    marker.write_text(key)
    try:
        yield
    finally:
        if cache_dir().is_dir() and not any(path != marker for path in cache_dir().iterdir()):
            shutil.rmtree(cache_dir(), ignore_errors=True)


def _cached_for(key: str) -> bool:
    try:
        return (cache_dir() / ".bundle").read_text() == key
    except OSError:
        return False


def _cached_gb(key: str) -> float:
    if not _cached_for(key):
        return 0
    total = 0
    for path in cache_dir().rglob("*"):
        try:
            total += path.stat().st_size if path.is_file() else 0
        except OSError:
            continue  # An install may be writing here.
    return total / 10**9


def _drop_old_cache():
    try:
        if time.time() - (cache_dir() / ".bundle").stat().st_mtime < KEEP_CACHE_SECONDS:
            return
    except OSError:
        pass  # Without a marker nothing can reuse it.
    shutil.rmtree(cache_dir(), ignore_errors=True)


def vllm_path() -> Path | None:
    return active().get("vllm")


def torch_spec(system: str, machine: str, cuda: bool) -> str:
    if system == "Darwin" and machine in ("arm64", "aarch64") and not cuda:
        return "torch==2.14.0"
    flavor = "cu130" if cuda else "cpu"
    tag = f"cp{sys.version_info.major}{sys.version_info.minor}"
    host = {"Windows": "win_amd64", "Linux": "manylinux_2_28_x86_64"}.get(system)
    filename = f"torch-2.14.0%2B{flavor}-{tag}-{tag}-{host}.whl"
    if machine not in ("x86_64", "amd64") or filename not in HASHES or sys.implementation.name != "cpython":
        raise rp.InstallRefused(409, "No verified PyTorch wheel for this platform and Python version.")
    return f"https://download-r2.pytorch.org/whl/{flavor}/{filename}#sha256={HASHES[filename]}"


def needs_core(torch):
    return torch["build"] == "missing" or bool(torch.get("missing")) or torch.get("missingAccelerate", False)


def plan(key: str, facts: dict) -> dict[str, list[tuple[bool, list[str]]]]:
    """Each layer has resolver groups and optional pinned additions without dependency expansion.

    PyTorch dependents use the already resolved shared core instead of pulling a second torch.
    """
    system, machine = facts["platform"]["system"], facts["platform"]["machine"]
    torch = facts["engines"]["torch"]
    cuda = torch["cudaTarget"] is not None
    layers = {}
    if key == "rag" and sys.version_info < (3, 11):
        raise rp.InstallRefused(409, "The pinned Knowledge bundle requires Python 3.11 or newer.")
    if key == "vllm":
        if system != "Linux" or machine not in ("x86_64", "amd64") or not cuda or facts["profile"] != "nvidia_large" or sys.version_info < (3, 11):
            raise rp.InstallRefused(409, "vLLM needs Linux x86-64, Python 3.11+ and an eligible 16 GiB NVIDIA card.")
        return {key: [(True, ["vllm==0.35.0", "torch==2.14.0"])]}
    if key == "torch-cuda":
        if not cuda:
            raise rp.InstallRefused(409, "No eligible NVIDIA device.")
        return {key: [(True, [torch_spec(system, machine, True)])]}

    # A slim install needs one shared core. Subsequent feature installs only stage the additions.
    core = "torch-ml"
    if key == core or needs_core(torch) or core in outdated():
        requirements = ["transformers==5.16.1", "fsspec==2026.6.0", "safetensors==0.8.0"]
        extensions = ["peft==0.20.0", "accelerate==1.14.0"]
        if torch["build"] == "missing" or (root() / core / "torch").is_dir():
            # Repair the fallback independently of an active acceleration upgrade.
            core_cuda = cuda and not (root() / "torch-cuda").is_dir()
            requirements.extend([torch_spec(system, machine, core_cuda), *extensions])
            layers[core] = [(True, requirements)]
        else:
            layers[core] = [(True, [*requirements, "packaging==26.3", "psutil==7.2.2", "pyyaml==6.0.3"]),
                            (False, extensions)]
    if key == "training":
        layers[key] = [(True, ["datasets==5.0.1"])]
        if cuda and (torch["build"] in ("cuda", "missing")):
            layers[key].append((False, ["bitsandbytes==0.50.2"]))
    if key == "rag":
        layers[key] = [(True, ["pypdf==6.19.0", "scikit-learn==1.9.1"]),
                       (False, ["sentence-transformers==6.0.1"])]
    return layers


def expected(layers):
    result = {}
    for key, groups in layers.items():
        pins = []
        for _, specs in groups:
            for spec in specs:
                if spec.startswith("https://"):
                    spec = "torch==2.14.0+" + spec.split("/")[4]
                pins.append(spec.lower())
        result[key] = pins
    return result


def command(installer, folder, deps, specs):
    if installer.kind == "uv":
        argv = [installer.executable, "--no-config", "pip", "install", "--python", sys.executable]
    else:
        argv = [sys.executable, "-I", "-B", "-m", "pip", "--isolated", "install",
                "--disable-pip-version-check", "--no-input", "--progress-bar", "raw",
                "--cache-dir", str(cache_dir())]
    return [*argv, "--only-binary=:all:", "--index-url", "https://pypi.org/simple",
            "--target", str(folder), *([] if deps else ["--no-deps"]), *specs]


def verify_command(stage, pins):
    return [sys.executable, "-I", "-B", runtime.__file__, "--verify", str(stage), json.dumps(pins)]


def space_needed(download: float, disk: float) -> float:
    """Peak GB while installing: the download cache, the installer's working copy and the result, plus 1 GB."""
    return round(2 * download + disk + 1, 1)


def space_for(key: str, download: float, disk: float) -> float:
    """What is still needed: files kept from an earlier try already take their part of the drive."""
    return round(space_needed(download, disk) - min(_cached_gb(key), download), 1)


def estimate(key, cuda, needs_core, system):
    def budget(name):
        return WINDOWS_CUDA if name == "torch-cuda" and system == "Windows" else BUDGETS[name][2:]

    download, disk = budget(key)
    if needs_core and key in ("training", "rag"):
        download += budget("torch-ml")[0]
        disk += budget("torch-ml")[1]
    if cuda and needs_core and key in ("torch-ml", "training", "rag"):
        download += budget("torch-cuda")[0]
        disk += budget("torch-cuda")[1]
    return download, round(disk, 1)


def rows(facts):
    result = []
    managed = active()
    stale = set() if _disabled else outdated()
    installed = managed.keys() | stale
    base = root()
    pending = base / "pending"
    choices = {row["id"]: row for row in facts["recommendations"]}
    torch = facts["engines"]["torch"]
    for key, (label, role, _, _) in BUDGETS.items():
        staged = (pending / key).exists()
        owned = key in installed
        if not (owned or staged or key in choices):
            continue
        reason = ""
        requires_core = needs_core(torch) or key == "torch-ml" or "torch-ml" in stale
        core_cuda = bool(torch["cudaTarget"]) and "torch-cuda" not in installed
        download, disk = estimate(key, core_cuda, requires_core, facts["platform"]["system"])
        needed = space_for(key, download, disk)
        free = facts["disk"]["appHomeFreeBytes"]
        recovering = _disabled or (base / "rollback").exists()
        if recovering:
            reason = "Restart the local service to recover the previous runtime."
        elif pending.exists():
            reason = "Restart the local service to apply pending changes."
        elif not facts["installerAvailable"]:
            reason = "No installer is available."
        elif free is None:
            reason = "Free disk space could not be read."
        elif free < needed * 10**9:
            reason = f"Needs {needed:g} GB free. This drive has {free // 10**8 / 10:g} GB."
        else:
            try:
                plan(key, facts)
            except rp.InstallRefused as exc:
                reason = exc.detail
        blocked_remove = key == "torch-ml" and bool({"training", "rag"} & installed)
        if blocked_remove and not reason:
            role += " Remove Training and Knowledge bundles before removing this shared core."
        result.append({"id": key, "label": label, "role": role, "bundle": True,
                       "state": ("pending" if staged else "outdated" if key in stale
                                 else "installed" if owned else "missing"),
                       "size_hint": f"Estimated download {download} GB · {disk} GB installed",
                       "downloadBytes": round(download * 10**9), "diskBytes": round(disk * 10**9),
                       "spaceBytes": round(needed * 10**9),
                       "restart": recovering or staged,
                       "reason": reason or ("Update this to match the new version of Magnite Space."
                                             if key in stale and not staged else ""),
                       "installable": not owned and not reason,
                       "repairable": owned and not reason, "removable": owned and not pending.exists() and not recovering and not blocked_remove})
    return result


def request(key, action, facts):
    if key not in BUDGETS or action not in ("install", "repair", "remove"):
        raise rp.InstallRefused(404, "Unknown runtime bundle or action")
    row = next((item for item in rows(facts) if item["id"] == key), None)
    flag = {"install": "installable", "repair": "repairable", "remove": "removable"}[action]
    if not row or not row[flag]:
        raise rp.InstallRefused(409, (row and row["reason"]) or "This bundle action is unavailable.")
    return {} if action == "remove" else plan(key, facts)


def prepare_startup():
    """Apply a fully staged transaction only at process start, before any native imports."""
    base = root()
    if not base.is_dir():
        return
    pending, backup = base / "pending", base / "rollback"
    if backup.exists():
        # A previous startup did not reach the engine-ready checkpoint.
        for key in runtime.LAYERS:
            prior = backup / key
            if not prior.exists():
                continue
            current = base / key
            if current.is_dir():
                shutil.rmtree(current)
            if prior.is_dir():
                prior.rename(current)
            else:
                prior.unlink()
        # A partial transaction must never be replayed, even if a locked file delays cleanup.
        if pending.exists():
            shutil.rmtree(pending)
        backup.rmdir()
        return
    for stage in base.glob("stage-*"):
        shutil.rmtree(stage, ignore_errors=True)
    shutil.rmtree(temporary_dir(), ignore_errors=True)
    _drop_old_cache()
    if not pending.is_dir():
        return
    backup.mkdir()
    for key in runtime.LAYERS:
        incoming, current = pending / key, base / key
        if not incoming.exists():
            continue
        if current.is_dir():
            current.rename(backup / key)
        else:
            (backup / key).touch()
        if incoming.is_dir():
            incoming.rename(current)
        else:
            incoming.unlink()  # removal request
    pending.rmdir()


def finish_startup():
    backup = root() / "rollback"
    if backup.is_dir():
        retired = root() / "stage-retired"
        backup.rename(retired)
        shutil.rmtree(retired, ignore_errors=True)

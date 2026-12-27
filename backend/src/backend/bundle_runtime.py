"""Import boundaries shared by the backend, training worker and isolated bundle verifier.

The verifier runs this file directly with -I. Keep imports here standard-library only.
"""
from __future__ import annotations

import importlib
import importlib.metadata
import importlib.util
import json
import os
import sys
from importlib.machinery import PathFinder
from pathlib import Path

LAYERS = ("torch-cuda", "torch-ml", "training", "rag", "vllm")
MODULES = {"torch-cuda": ("torch",), "torch-ml": ("torch", "transformers", "peft", "accelerate"),
           "training": ("datasets", "peft", "accelerate"), "rag": ("sentence_transformers", "pypdf"), "vllm": ("vllm", "torch")}
TORCH_VERSION = "2.14.0"
TORCH_MODULES = {"torch", "torchgen", "functorch", "triton", "nvidia", "cuda"}


class LayerFinder:
    """Override only ML modules, never arbitrary packages or the installed llama_cpp binding."""

    def __init__(self, paths: list[str]):
        self.paths = paths

    def find_spec(self, fullname, path=None, target=None):
        if fullname in TORCH_MODULES or fullname in {"transformers", "peft", "accelerate", "datasets",
                                                     "sentence_transformers", "pypdf", "bitsandbytes"}:
            return PathFinder.find_spec(fullname, self.paths)
        return None


def activate(paths: dict[str, Path]) -> None:
    targets = [str(paths[k]) for k in LAYERS if k != "vllm" and k in paths
               and PathFinder.find_spec("llama_cpp", [str(paths[k])]) is None]
    if not targets:
        return
    if not any(isinstance(f, LayerFinder) and f.paths == targets for f in sys.meta_path):
        sys.meta_path.insert(0, LayerFinder(targets))
    # Torch also searches sys.path for CUDA libraries. Dependencies follow the signed runtime.
    for target in targets:
        if target not in sys.path:
            sys.path.append(target)
    importlib.invalidate_caches()


def versions(folder: Path) -> dict[str, str]:
    return {d.name.lower().replace("_", "-"): d.version
            for d in importlib.metadata.distributions(path=[str(folder)]) if d.name}


def outdated(root: Path) -> set[str]:
    """Installed layers built around another PyTorch than this app pins, and the features that share it.

    vLLM is left out: it runs in its own process with its own PyTorch.
    """
    def differs(key):
        found = [d.name.removeprefix("torch-").removesuffix(".dist-info")
                 for d in (root / key).glob("torch-*.dist-info")]
        return bool(found) and any(version.partition("+")[0] != TORCH_VERSION for version in found)

    stale = {key for key in LAYERS if key != "vllm" and differs(key)}
    if "torch-ml" in stale:
        stale |= {key for key in ("training", "rag") if (root / key).is_dir()}
    return stale


def check_four_bit(torch) -> None:
    """QLoRA needs bitsandbytes kernels that match this CUDA build."""
    if importlib.util.find_spec("bitsandbytes") is None:
        return
    nn = importlib.import_module("bitsandbytes").nn
    layer = nn.Linear4bit(64, 64, bias=False, quant_type="nf4", compute_dtype=torch.float16).to("cuda")
    if not torch.isfinite(layer(torch.ones(1, 64, device="cuda", dtype=torch.float16))).all():
        raise RuntimeError("4-bit check failed")


def verify(stage: Path, expected: dict[str, list[str]]) -> None:
    root = stage.parent
    skipped = outdated(root)
    paths = {key: stage / key if key in expected else root / key for key in LAYERS
             if key in expected or key not in skipped}
    for key, specs in expected.items():
        folder = paths[key]
        if PathFinder.find_spec("llama_cpp", [str(folder)]) is not None:
            raise RuntimeError("Bundle must not contain llama_cpp")
        installed = versions(folder)
        for spec in specs:
            name, _, version = spec.partition("==")
            if name not in installed or (version and installed[name] != version):
                raise RuntimeError(f"Missing or incorrect distribution: {spec}")
    if "vllm" in expected:
        sys.path.insert(0, str(paths["vllm"]))
    else:
        if any(pin.startswith("torch==") for pin in expected.get("torch-ml", ())):
            # A replacement shared core must work on its own after acceleration is removed.
            paths.pop("torch-cuda", None)
        sys.path.append(str(root.parent))
        activate({k: p for k, p in paths.items() if p.is_dir()})
    for key, specs in expected.items():
        for name in MODULES[key]:
            module = importlib.import_module(name)
            if any(spec.startswith(name.replace("_", "-") + "==") for spec in specs):
                if not Path(module.__file__).resolve().is_relative_to(paths[key].resolve()):
                    raise RuntimeError(f"Wrong import location for {name}")
        if any(spec.startswith("bitsandbytes==") for spec in specs):
            importlib.import_module("bitsandbytes")
        if key == "vllm" or any(spec.endswith("+cu130") for spec in specs):
            import torch
            if not torch.version.cuda or not torch.cuda.is_available() or torch.tensor([1, 2], device="cuda").sum().item() != 3:
                raise RuntimeError("CUDA device check failed")
            if key == "torch-cuda":
                check_four_bit(torch)
    print("Bundle distributions and imports verified.")


if __name__ == "__main__":
    if len(sys.argv) != 4 or sys.argv[1] != "--verify":
        raise SystemExit(2)
    os.environ["HF_HUB_OFFLINE"] = "1"
    verify(Path(sys.argv[2]), json.loads(sys.argv[3]))

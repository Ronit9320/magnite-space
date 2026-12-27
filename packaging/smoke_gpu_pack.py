"""Check a trusted unpacked CUDA PyTorch candidate with the packaged interpreter.

This experiment runs only in fresh processes. Never change the installed packages, the
user's GGUF library choice or the production import path.
"""
from __future__ import annotations

import argparse
import importlib.util
import io
import json
import os
import subprocess
import sys
import tempfile
from importlib.machinery import PathFinder
from pathlib import Path


class TorchPack:
    """Only resolve torch and its accelerator dependencies from the candidate."""

    def __init__(self, pack: Path):
        self.path = [str(pack)]

    def find_spec(self, fullname, path=None, target=None):
        if fullname in {"torch", "torchgen", "functorch", "nvidia", "triton"}:
            return PathFinder.find_spec(fullname, self.path)
        return None


def check_cuda(pack: Path) -> str:
    from backend.inference.engines.torch import torch_device
    import torch

    path = Path(torch.__file__).resolve()
    if not path.is_relative_to(pack):
        raise RuntimeError("PyTorch did not load from the candidate")
    if not torch.version.cuda or torch_device(torch) != "cuda":
        raise RuntimeError("CUDA is unavailable")
    if torch.tensor([2, 3], device="cuda").sum().item() != 5:
        raise RuntimeError("CUDA computation failed")
    return str(path)


def probe_worker(pack: Path) -> None:
    """Run the worker's normal activation and import sequence with a tiny CUDA job."""
    from backend.training import train_worker

    torch_path = None

    def tensor_job(cfg, *args, **kwargs):
        nonlocal torch_path
        torch_path = check_cuda(pack)
        import torch
        if "dtype" in train_worker.trainer._build_model_kwargs(cfg, torch, None):
            raise RuntimeError("Training selected processor defaults")
        return train_worker.trainer.TrainOutcome("", "", 0, 1, 1, 0.0, cfg.base_model)

    # Replace only the expensive model training body, inside this disposable interpreter.
    train_worker.train_lora = tensor_job
    with tempfile.TemporaryDirectory() as directory:
        spec = Path(directory) / "probe.json"
        spec.write_text(json.dumps({"cfg": {"base_model": "probe", "dataset_id": "probe"},
                                    "dataset_path": "", "adapter_dir_root": "", "job_id": "probe"}))
        output = io.StringIO()
        if train_worker.main([str(spec)], out=output, stdin=io.StringIO()) or not torch_path:
            raise RuntimeError(output.getvalue())
    print(json.dumps({"torch": torch_path}))


def probe(pack: Path | None, worker: bool):
    if pack:
        sys.meta_path.insert(0, TorchPack(pack))
        if worker:
            probe_worker(pack)
            return

    from backend import runtime_packages
    from backend.gpu import llama_libs
    from backend.inference.supervisor import get_supervisor

    choice = llama_libs.select()
    runtime_packages.activate()
    supervisor = get_supervisor()
    import llama_cpp
    torch_path = None
    if pack:
        torch_path = check_cuda(pack)
    elif importlib.util.find_spec("torch"):
        import torch
        torch_path = str(Path(torch.__file__).resolve())
    gguf = [choice, llama_cpp.__file__, str(llama_cpp.llama_cpp._base_path),
            os.environ.get("LLAMA_CPP_LIB_PATH"), supervisor.use_gpu]
    print(json.dumps({"gguf": gguf, "torch": torch_path}))


def launch(pack: Path | None = None, *, worker=False) -> dict | None:
    command = [sys.executable, "-I", "-B", __file__, "--probe"]
    if worker:
        command.append("--worker")
    if pack:
        command.append(str(pack))
    try:
        result = subprocess.run(command, stdout=subprocess.PIPE, timeout=60, check=True)
        return json.loads(result.stdout.splitlines()[-1])
    except (OSError, subprocess.SubprocessError, ValueError, IndexError):
        return None


def check(pack: Path):
    if PathFinder.find_spec("llama_cpp", [str(pack)]) is not None:
        raise SystemExit("The torch candidate must not contain llama_cpp")
    baseline = launch()
    if not baseline:
        raise SystemExit("Cannot load the original runtime")
    candidate = None
    for stage in ("backend", "restart", "training worker"):
        result = launch(pack, worker=stage == "training worker")
        if (not result or (stage != "training worker" and result.get("gguf") != baseline["gguf"])
                or (candidate and result["torch"] != candidate)):
            if launch() != baseline:
                raise SystemExit("Original runtime could not be restored")
            print("Original runtime fallback verified")
            raise SystemExit(f"Torch pack failed on {stage}")
        candidate = result["torch"]
        print(f"Torch pack passed {stage}" + (", GGUF unchanged" if "gguf" in result else ""))
    with tempfile.TemporaryDirectory() as directory:
        broken = Path(directory)
        (broken / "torch.py").write_text("raise OSError('simulated broken torch library')\n")
        if launch(broken) is not None or launch() != baseline:
            raise SystemExit("Broken pack did not recover")
        print("Original runtime fallback verified after simulated failure")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pack", type=Path, nargs="?")
    parser.add_argument("--probe", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--worker", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.probe:
        probe(args.pack, args.worker)
    elif args.pack and args.pack.is_dir():
        with tempfile.TemporaryDirectory() as home:
            os.environ["MAGNITE_HOME"] = home
            check(args.pack.resolve())
    else:
        parser.error("Provide a trusted directory containing CUDA PyTorch")

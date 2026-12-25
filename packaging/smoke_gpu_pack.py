"""Run with the staged Python and a trusted, unpacked CUDA pack. Never modifies the runtime."""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path


def probe(pack: Path | None):
    # Always start clean. Unloading a failed native library in-process is unsafe.
    if pack:
        sys.path.insert(0, str(pack))
    import llama_cpp
    if pack:
        import torch
        for module in (llama_cpp, torch):
            if not Path(module.__file__).resolve().is_relative_to(pack):
                raise RuntimeError(f"{module.__name__} did not load from the pack")
        if not (torch.version.cuda and torch.cuda.is_available()
                and llama_cpp.llama_supports_gpu_offload()
                and b"CUDA" in llama_cpp.llama_print_system_info()):
            raise RuntimeError("CUDA or llama.cpp GPU offload unavailable")
    else:
        print("Bundled llama.cpp:", llama_cpp.__file__, flush=True)


def launch(pack: Path | None) -> bool:
    command = [sys.executable, "-I", "-B", __file__, "--probe"]
    if pack:
        command.append(str(pack))
    try:
        return subprocess.run(command, timeout=45).returncode == 0
    except subprocess.TimeoutExpired:
        return False


def check(pack: Path) -> None:
    for stage in ("initial load", "restart"):
        if not launch(pack):
            if launch(None):
                print("GGUF fallback loaded")
            raise SystemExit(f"GPU pack failed on {stage}")
        print(f"GPU pack passed {stage}")
    with tempfile.TemporaryDirectory() as directory:
        broken = Path(directory)
        (broken / "llama_cpp.py").write_text("raise OSError('simulated broken GPU library')\n")
        if launch(broken) or not launch(None):
            raise SystemExit("Broken pack did not recover")
        print("GGUF fallback loaded after simulated failure")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pack", type=Path, nargs="?")
    parser.add_argument("--probe", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.probe:
        probe(args.pack)
    elif args.pack and args.pack.is_dir():
        check(args.pack.resolve())
    else:
        parser.error("Provide a directory containing trusted torch and llama_cpp packages")

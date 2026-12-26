"""Build llama.cpp's libraries a second time, with Vulkan, for graphics cards of any vendor.

They go to runtime/llama-vulkan, beside the processor set that llama_cpp carries. The backend picks one at start
(backend/gpu/llama_libs.py). The Vulkan SDK is a build tool: nothing of it is shipped, and the Vulkan loader comes with
the user's graphics driver.
"""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

from fetch_tools import fetch_tool

REPO = Path(__file__).resolve().parents[1]
WORK = REPO / "build" / "packaging" / "vulkan-sdk"
LOCK = REPO / "packaging" / "vulkan.lock.json"


def llama_requirement(requirements: Path) -> str:
    for line in requirements.read_text(encoding="utf-8").splitlines():
        if re.fullmatch(r"llama-cpp-python==[\w.]+", line.strip()):
            return line.strip()
    raise RuntimeError(f"No pinned llama-cpp-python in {requirements}")


# ---- the SDK ----------------------------------------------------------------------------------


def _needed(path: PurePosixPath) -> PurePosixPath | None:
    """Where a file of the Linux SDK goes, or None for the many the build does not use."""
    if "x86_64" not in path.parts:
        return None
    inside = PurePosixPath(*path.parts[path.parts.index("x86_64") + 1:])
    if inside.name.startswith("libvulkan.so"):   # nested in the SDK; CMake looks in lib
        return PurePosixPath("lib") / inside.name
    keep = str(inside) == "bin/glslc" or inside.parts[:1] == ("include",) or "SPIRV-Headers" in inside.parts
    return inside if keep else None


def unpack_linux(archive: Path, target: Path) -> Path:
    partial = target.with_name(target.name + ".partial")
    shutil.rmtree(partial, ignore_errors=True)
    with tarfile.open(archive) as tar:
        for member in tar:
            inside = _needed(PurePosixPath(member.name))
            if inside is None or member.isdir():
                continue
            member.name = str(inside)
            tar.extract(member, partial, filter="data")
    shutil.rmtree(target, ignore_errors=True)
    partial.rename(target)
    return target


def ensure_sdk() -> Path:
    lock = json.loads(LOCK.read_text(encoding="utf-8"))
    entry = lock["windows" if sys.platform == "win32" else "linux"]
    target = WORK / f"{lock['version']}-{entry['sha256'][:12]}"
    if target.is_dir():
        return target
    download = fetch_tool(entry, WORK / "download")
    if sys.platform != "win32":
        return unpack_linux(download, target)
    # copy_only: no registry entries, no system-wide install.
    partial = target.with_name(target.name + ".partial")
    shutil.rmtree(partial, ignore_errors=True)
    subprocess.run([str(download), "--root", str(partial), "--accept-licenses", "--default-answer",
                    "--confirm-command", "install", "copy_only=1"], check=True)
    partial.rename(target)
    return target


# ---- the build --------------------------------------------------------------------------------


def build_environment(base: dict, sdk: Path) -> dict:
    from prepare_runtime import PROCESSOR_CMAKE_ARGS

    env = {key: value for key, value in base.items() if key not in ("PYTHONPATH", "PYTHONHOME")}
    env["VULKAN_SDK"] = str(sdk)
    env["PATH"] = os.pathsep.join([str(sdk / ("Bin" if sys.platform == "win32" else "bin")), env.get("PATH", "")])
    env["CMAKE_PREFIX_PATH"] = os.pathsep.join(filter(None, [str(sdk), env.get("CMAKE_PREFIX_PATH")]))
    env["CMAKE_ARGS"] = f"{PROCESSOR_CMAKE_ARGS} -DGGML_VULKAN=ON"
    env.setdefault("CMAKE_BUILD_PARALLEL_LEVEL", "2")
    # uv reuses a built wheel whatever its CMake flags were, so this build never shares a cache with the other.
    env["UV_CACHE_DIR"] = str(REPO / "build" / "packaging" / "uv-cache-vulkan")
    if sys.platform == "win32":   # the shader build nests deeply; a long prefix would pass the 260-character limit
        env["UV_CACHE_DIR"] = str(Path(tempfile.gettempdir()) / "mvk")
    return env


def keep_origin_only(library: Path) -> None:
    """Blank the build machine's folders in an ELF search path, in place, as chrpath does.

    llama-cpp-python's build always records the folder it found the Vulkan loader in."""
    data = library.read_bytes()
    cleaned = re.sub(rb"(\$ORIGIN)(:[^\0]+)", lambda found: found[1] + b"\0" * len(found[2]), data)
    if cleaned != data:
        library.write_bytes(cleaned)


def stage_libraries(source: Path, target: Path, platform: str) -> list[Path]:
    """Copy each library once, under the name the others link to."""
    names = {path.name for path in source.iterdir()}
    if platform == "win32":
        chosen = {name: None for name in names if name.endswith(".dll") and name != "vulkan-1.dll"}
    else:
        chosen = {}
        for name in names:
            match = re.fullmatch(r"(lib[\w-]+\.so)(\.0)?", name)
            if match is None or name.startswith("libvulkan"):
                continue
            plain, versioned = match[1], match[1] + ".0"
            chosen[versioned if versioned in names else plain] = plain if versioned in names else None
    if not any("ggml-vulkan" in name for name in chosen) or not any("llama" in name for name in chosen):
        raise RuntimeError(f"The llama.cpp build has no Vulkan support: {sorted(names)}")
    shutil.rmtree(target, ignore_errors=True)
    target.mkdir(parents=True)
    for name, link in sorted(chosen.items()):
        shutil.copy2(source / name, target / name)
        if platform != "win32":
            keep_origin_only(target / name)
        if link:
            (target / link).symlink_to(name)
    return sorted(path for path in target.iterdir() if not path.is_symlink())


def prepare_vulkan(destination: Path, python: Path, requirements: Path) -> dict | None:
    """Fill <destination>/runtime/llama-vulkan; what was built, for the build record. None on macOS."""
    if sys.platform == "darwin":
        return None
    requirement, sdk = llama_requirement(requirements), ensure_sdk()
    staging = REPO / "build" / "packaging" / "llama-vulkan-wheel"
    shutil.rmtree(staging, ignore_errors=True)
    command = [shutil.which("uv"), "pip", "install", "--python", str(python), "--target", str(staging), "--no-deps",
               "--no-binary", "llama-cpp-python", requirement]
    print("+", " ".join(map(str, command)), flush=True)
    subprocess.run(command, check=True, env=build_environment(dict(os.environ), sdk))
    files = stage_libraries(staging / "llama_cpp" / "lib", destination / "runtime" / "llama-vulkan", sys.platform)
    shutil.rmtree(staging, ignore_errors=True)
    print(f"Vulkan libraries staged: {sum(path.stat().st_size for path in files) / 1e6:.0f} MB", flush=True)
    return {"requirement": requirement, "sdk": json.loads(LOCK.read_text(encoding="utf-8"))["version"],
            "sha256": {path.name: hashlib.sha256(path.read_bytes()).hexdigest() for path in files}}

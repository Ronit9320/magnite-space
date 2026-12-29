"""Check the packaged Vulkan llama.cpp libraries, run by the bundled Python itself.

Build machines have no graphics card. What must hold there: the libraries are in place, asking them for devices ends
cleanly, and the backend falls back to the processor. MAGNITE_REQUIRE_VULKAN_LOAD=1 also demands that they load,
for machines that have the Vulkan loader.
"""
import os
from pathlib import Path
import subprocess
import sys

from backend.gpu import devices, llama_libs


def main():
    folder = llama_libs.vulkan_dir()
    if folder is None:
        raise SystemExit("The package has no llama-vulkan folder")
    if folder != Path(sys.prefix).parent / "llama-vulkan":
        raise SystemExit(f"Not the packaged folder: {folder}")
    names = sorted(path.name for path in folder.iterdir())
    print("files:", ", ".join(names))
    if any(name.startswith(("libvulkan", "vulkan-1")) or name.endswith(".lib") for name in names):
        raise SystemExit("The Vulkan loader and link files must not be shipped")
    result = subprocess.run(llama_libs._probe_command(folder), capture_output=True, text=True, timeout=60)
    print("probe exit code:", result.returncode, "\n" + result.stdout + result.stderr)
    if result.returncode and os.environ.get("MAGNITE_REQUIRE_VULKAN_LOAD") == "1":
        raise SystemExit("The Vulkan libraries did not load")
    chosen = llama_libs.select()
    import llama_cpp   # with the chosen set

    loaded = Path(llama_cpp.llama_cpp._base_path)
    print("chosen:", chosen, "| card:", devices.llama_gpu(), "| llama_cpp from:", loaded)
    if (loaded == folder) != (chosen == "vulkan"):
        raise SystemExit("llama_cpp did not load the chosen libraries")
    print("Vulkan package check OK")


if __name__ == "__main__":
    main()

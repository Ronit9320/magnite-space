"""Run only in a disposable interpreter with the backend's library selection."""
import json
import re
import sys


def main():
    if sys.platform == "win32":
        import ctypes
        ctypes.windll.kernel32.SetErrorMode(0x0001 | 0x0002 | 0x8000)
    import llama_cpp

    offload = bool(llama_cpp.llama_supports_gpu_offload())
    info = llama_cpp.llama_print_system_info().decode("ascii", "ignore").lower()
    names = set(re.findall(r"\b(cuda|metal|vulkan|rocm|sycl)\b", info))
    kind = next(iter(names)) if len(names) == 1 else None
    if not names and not offload and "cpu" in info:
        kind = "cpu"
    print(json.dumps({"offload": offload, "backend": kind}))


if __name__ == "__main__":
    main()

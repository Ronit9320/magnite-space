"""List the devices one folder of llama.cpp libraries can use, as a JSON line.

Run as its own process, so a graphics driver that crashes or hangs takes only this process with it. It loads libggml
directly: llama_cpp's own ggml module ignores LLAMA_CPP_LIB_PATH and would load the installed libraries as well.
"""
from __future__ import annotations

import ctypes
import json
import os
import re
import sys
from pathlib import Path

from backend.gpu.devices import GpuDevice, vendor_of

_SEPARATE, _INTEGRATED = 1, 2   # ggml_backend_dev_type; 0 is the processor


def open_ggml(folder: Path) -> ctypes.CDLL:
    if sys.platform == "win32":
        os.add_dll_directory(str(folder))
        names = ("ggml.dll", "libggml.dll")
    else:
        names = ("libggml.so",)
    path = next((folder / name for name in names if (folder / name).is_file()), None)
    if path is None:
        raise OSError(f"No ggml library in {folder}")
    return ctypes.CDLL(str(path))


def read_rows(ggml: ctypes.CDLL) -> list[list]:
    """[description, type, free bytes, total bytes] for every device."""
    pointer, size = ctypes.c_void_p, ctypes.c_size_t

    def function(name, result, *arguments):
        found = getattr(ggml, name)
        found.restype, found.argtypes = result, arguments
        return found

    get = function("ggml_backend_dev_get", pointer, size)
    describe = function("ggml_backend_dev_description", ctypes.c_char_p, pointer)
    kind = function("ggml_backend_dev_type", ctypes.c_int, pointer)
    memory = function("ggml_backend_dev_memory", None, pointer, ctypes.POINTER(size), ctypes.POINTER(size))
    rows = []
    for index in range(function("ggml_backend_dev_count", size)()):
        device, free, total = get(index), size(), size()
        memory(device, ctypes.byref(free), ctypes.byref(total))
        rows.append([describe(device).decode("utf-8", "replace"), kind(device), free.value, total.value])
    return rows


def to_devices(rows: list[list]) -> list[GpuDevice]:
    # Free memory is an unsigned difference and wraps to a huge number when other programs hold the card's memory.
    # "AMD Radeon RX 7800 XT (RADV NAVI32)": the driver's own note is not part of the card's name.
    return [GpuDevice(re.sub(r"\s+\([^()]*\)$", "", str(name)), vendor_of(str(name)), kind == _INTEGRATED,
                      int(free) if free <= total else 0, int(total))
            for name, kind, free, total in rows if kind in (_SEPARATE, _INTEGRATED)]


if __name__ == "__main__":
    if sys.platform == "win32":
        ctypes.windll.kernel32.SetErrorMode(0x0001 | 0x0002 | 0x8000)   # a missing vulkan-1.dll never opens a dialog
    print(json.dumps({"devices": read_rows(open_ggml(Path(sys.argv[1])))}), flush=True)
    os._exit(0)   # a driver's exit handlers may crash after the answer is out

"""Exercise the packaged-runtime experiment with disposable stand-ins, without CUDA."""
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[2] / "packaging/smoke_gpu_pack.py"


class PackSmokeTests(unittest.TestCase):
    def test_restart_and_fallback(self):
        with tempfile.TemporaryDirectory() as directory:
            pack = Path(directory)
            (pack / "torch.py").write_text(
                "from types import SimpleNamespace as NS\n"
                "version = NS(cuda='test')\ncuda = NS(is_available=lambda: True)\n")
            (pack / "llama_cpp.py").write_text(
                "def llama_supports_gpu_offload(): return True\n"
                "def llama_print_system_info(): return b'CUDA : test'\n")
            result = subprocess.run([sys.executable, "-I", "-B", str(SCRIPT), str(pack)],
                                    capture_output=True, text=True, timeout=90)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("restart", result.stdout)
            self.assertIn("fallback", result.stdout)
            with (pack / "llama_cpp.py").open("a") as stream:
                stream.write("def llama_print_system_info(): return b'Vulkan'\n")
            result = subprocess.run([sys.executable, "-I", "-B", str(SCRIPT), str(pack)],
                                    capture_output=True, text=True, timeout=90)
            self.assertNotEqual(result.returncode, 0)
            (pack / "torch.py").write_text("raise OSError('broken library')\n")
            result = subprocess.run([sys.executable, "-I", "-B", str(SCRIPT), str(pack)],
                                    capture_output=True, text=True, timeout=90)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("fallback", result.stdout)

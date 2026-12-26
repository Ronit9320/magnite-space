"""Torch-only pack experiment with disposable stand-ins and the installed GGUF binding."""
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[2] / "packaging/smoke_gpu_pack.py"
TORCH = """
from types import SimpleNamespace as NS
version = NS(cuda="13.0")
cuda = NS(is_available=lambda: True)
def tensor(values, *, device):
    assert device == "cuda"
    return NS(sum=lambda: NS(item=lambda: sum(values)))
"""


class PackSmokeTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.pack = Path(directory.name)
        self.torch = self.pack / "torch.py"
        self.torch.write_text(TORCH)

    def check_pack(self):
        return subprocess.run([sys.executable, "-I", "-B", str(SCRIPT), str(self.pack)],
                              env={**os.environ, "MAGNITE_USE_GPU": "0"},
                              capture_output=True, text=True, timeout=120)

    def test_restart_worker_and_fallback(self):
        result = self.check_pack()
        self.assertEqual(result.returncode, 0, result.stderr)
        for stage in ("restart", "training worker", "fallback", "GGUF unchanged"):
            self.assertIn(stage, result.stdout)

    def test_worker_startup_can_fail_independently_of_inference(self):
        self.torch.write_text(TORCH + """
import sys
if "backend.training.train_worker" in sys.modules:
    raise RuntimeError("worker cannot import candidate")
""")
        result = self.check_pack()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("failed on training worker", result.stderr)
        self.assertIn("fallback", result.stdout)

    def test_pack_cannot_supply_llama(self):
        (self.pack / "llama_cpp.py").write_text("raise RuntimeError('shadowed binding')\n")
        result = self.check_pack()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("must not contain llama_cpp", result.stderr)
        self.assertNotIn("shadowed binding", result.stderr)

    def test_wrong_cuda_result_falls_back(self):
        self.torch.write_text(TORCH.replace("sum(values)", "-1"))
        result = self.check_pack()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("CUDA computation", result.stderr)
        self.assertIn("fallback", result.stdout)

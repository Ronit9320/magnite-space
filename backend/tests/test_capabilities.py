"""First-run discovery must leave GGUF selection and the user's preference alone."""
import os
import sys
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

import backend.capabilities as cap
from backend.gpu import devices, llama_libs
from backend.gpu.devices import GpuDevice, NvidiaCard
from backend.inference import supervisor
from backend.routes import system

GB = 1024**3
AMD = GpuDevice("Radeon", "amd", False, 12 * GB, 16 * GB)
ARC = GpuDevice("Arc", "intel", False, 6 * GB, 8 * GB)
UHD = GpuDevice("UHD", "intel", True, 4 * GB, 8 * GB)
RTX = NvidiaCard("RTX", "620.85", (8, 6), 4 * GB, 8 * GB)
BIG = NvidiaCard("RTX Large", "620.85", (8, 9), 15 * GB, 16 * GB)
VK = GpuDevice(RTX.name, "nvidia", False, RTX.free_bytes, RTX.total_bytes)


class DiscoveryTests(unittest.TestCase):
    def setUp(self):
        self.cards = []
        self.listed = []
        self.selected = "installed"
        self.platform = "linux"
        self.machine = "x86_64"
        self.missing = set()
        self.torch_version = "2.14.0+cpu"
        self.cuda = None
        self.free = 80 * GB
        self.installer = True
        self.current = None
        for target, name in ((supervisor.LlamaCppEngine, "is_available"),
                             (supervisor.TorchPeftEngine, "is_available"),
                             (supervisor.VllmEngine, "is_available")):
            self.start(patch.object(target, name, return_value=True))
        self.start(patch.object(supervisor, "_supervisor", None))
        self.probe = self.start(patch.object(devices, "nvidia_cards", side_effect=lambda: self.cards))
        self.start(patch.object(devices, "llama_devices", side_effect=lambda: self.listed))
        self.start(patch.object(devices, "torch_cuda_build", side_effect=lambda: self.cuda))
        self.start(patch.object(llama_libs, "selected", side_effect=lambda: self.selected))
        self.start(patch.object(llama_libs, "select", side_effect=AssertionError("Vulkan reselected")))
        self.start(patch.object(cap.runtime_packages, "installed_version", side_effect=self.version))
        self.start(patch.object(cap.runtime_packages, "find_installer",
                               side_effect=lambda: object() if self.installer else None))
        self.start(patch.dict(os.environ, MAGNITE_USE_GPU="1"))
        os.environ.pop("CUDA_VISIBLE_DEVICES", None)

    def start(self, mock):
        self.addCleanup(mock.stop)
        return mock.start()

    def version(self, name):
        if name in self.missing:
            return None
        return self.torch_version if name == "torch" else "1"

    def read(self):
        with patch.object(sys, "platform", self.platform), patch("platform.machine", return_value=self.machine), \
             patch("platform.system", return_value={"linux": "Linux", "win32": "Windows", "darwin": "Darwin"}[self.platform]):
            self.current = supervisor.get_supervisor()
            result = cap.report({"appHomeFreeBytes": self.free})
            self.gguf = result["engines"]["llamacpp"]
            gpu = system.gpu_info()
            self.assertEqual(self.gguf["card"], gpu["card"])
            self.assertEqual(self.gguf["backend"], gpu["llama"])
            self.torch = result["engines"]["torch"]
            self.rows = {row["id"]: row for row in result["recommendations"]}
            for row in self.rows.values():
                self.assertEqual(row["installable"], not row["blockedReason"])
            return result

    def test_vulkan_with_cpu_torch_and_live_switch(self):
        self.cards, self.listed, self.selected = [RTX], [UHD, VK], "vulkan"
        result = self.read()
        self.assertEqual(self.probe.call_count, 1)
        self.assertEqual(self.gguf["backend"], "vulkan")
        self.assertTrue(self.gguf["gpuCapable"])
        self.assertFalse(self.torch["gpuCapable"])
        self.assertEqual(self.torch["cudaTarget"]["computeCapability"], "8.6")
        self.assertEqual([g["name"] for g in result["gpus"]].count("RTX"), 1)
        self.assertEqual(set(self.rows), {"torch-cuda"})
        self.assertEqual(self.rows["torch-cuda"]["packages"], ["torch"])
        self.assertTrue(self.rows["torch-cuda"]["recommended"])
        self.assertTrue(self.rows["torch-cuda"]["installable"])
        self.free = 12_600_000_000
        self.read()
        self.assertFalse(self.rows["torch-cuda"]["diskSufficient"])
        self.free = 12_800_000_000
        self.read()
        self.assertTrue(self.rows["torch-cuda"]["diskSufficient"])
        self.assertTrue(self.rows["torch-cuda"]["installable"])
        self.current.use_gpu = False
        self.read()
        self.assertFalse(self.gguf["use_gpu"])
        self.assertFalse(self.gguf["restart_needed"])
        self.assertEqual(self.gguf["backend"], "vulkan")
        self.assertEqual(self.probe.call_count, 1)
        with patch("time.monotonic", return_value=10**12):
            self.read()
        self.assertEqual(self.probe.call_count, 2)

    def test_non_nvidia_and_integrated(self):
        self.selected = "vulkan"
        for card in (AMD, ARC, UHD):
            self.listed = [card]
            result = self.read()
            self.assertEqual(self.gguf["backend"], "cpu" if card.integrated else "vulkan")
            self.assertEqual(result["gpus"][0]["integrated"], card.integrated)
            self.assertFalse(self.rows)

    def test_switched_off_at_boot_then_enabled(self):
        self.listed, self.selected = [AMD], "off"
        self.read()
        self.assertTrue(self.gguf["restart_needed"])
        self.assertTrue(self.gguf["use_gpu"])
        self.assertEqual(self.gguf["backend"], "cpu")
        self.assertFalse(self.rows)

    def test_failed_vulkan_probe_does_not_suggest_replacing_cuda_torch(self):
        self.cards, self.cuda, self.torch_version = [RTX], "13.0", "2.14.0+cu130"
        self.read()
        self.assertEqual(self.gguf["backend"], "cpu")
        self.assertTrue(self.torch["gpuCapable"])
        self.assertFalse(self.rows)
        self.missing.add("bitsandbytes")
        self.read()
        self.assertIn("QLoRA", self.rows["training"]["reason"])

    def test_mixed_devices_and_slim_install(self):
        self.cards, self.listed, self.selected = [RTX, BIG], [AMD, VK], "vulkan"
        self.missing = {"torch", "vllm"}
        result = self.read()
        self.assertEqual(self.gguf["card"]["name"], AMD.name)
        self.assertEqual(self.torch["cudaTarget"]["name"], RTX.name)
        self.assertEqual(result["profile"], "nvidia_small")
        self.assertEqual(set(self.rows), {"torch-ml", "training", "rag"})
        for row in self.rows.values():
            self.assertEqual(row["packages"].count("torch"), 1)
            self.assertNotIn("llama-cpp-python", row["packages"])

    def test_large_nvidia_advanced_linux_only_and_disk_gates(self):
        self.cards, self.missing = [BIG], {"vllm"}
        self.read()
        self.assertFalse(self.rows["vllm"]["recommended"])
        self.platform, self.machine = "win32", "amd64"
        self.read()
        self.assertEqual(set(self.rows), {"torch-cuda"})
        for self.free in (0, None):
            self.read()
            self.assertRegex(self.rows["torch-cuda"]["blockedReason"], "drive|disk")
            self.assertFalse(self.rows["torch-cuda"]["recommended"])
        self.installer = False
        self.read()
        self.assertIn("installer", self.rows["torch-cuda"]["blockedReason"])

    def test_unknown_or_old_card_never_promises_cuda(self):
        self.missing = {"vllm", "bitsandbytes"}
        for driver, compute in (("N/A", (8, 6)), ("390.10", (8, 6)), ("620.85", (0, 0)), ("620.85", (5, 2))):
            self.cards = [NvidiaCard("Old", driver, compute, GB, 24 * GB)]
            supervisor._supervisor = None
            result = self.read()
            self.assertFalse(self.rows)
            self.assertTrue(result["warnings"])
            self.assertIsNone(self.torch["cudaTarget"])

    def test_the_reason_against_gpu_training_is_plain(self):
        old = "This card is too old for GPU training. GGUF chat still uses it."
        driver = "Update your NVIDIA driver to version 580 or newer."
        unsure = "CUDA compatibility could not be verified."
        for version, compute, reason in (("620.85", (8, 6), None), ("570.10", (8, 6), driver),
                                         ("390.10", (5, 2), old), ("620.85", (7, 0), old), ("N/A", (8, 6), unsure)):
            self.cards = [NvidiaCard("Card", version, compute, GB, 24 * GB)]
            supervisor._supervisor = None
            result = self.read()
            self.assertEqual(self.torch["cudaReason"], reason, (version, compute))
            if reason:
                self.assertIn(reason, result["warnings"])
        self.cards = []
        for card, reason in ((AMD, "GPU training is not available for AMD cards yet."),
                             (ARC, "GPU training is not available for Intel cards yet."), (UHD, None), (VK, unsure)):
            self.listed, self.selected = [card], "vulkan"
            supervisor._supervisor = None
            self.read()
            self.assertEqual(self.torch["cudaReason"], reason, card.name)

    def test_apple_silicon_is_independent_of_nvidia(self):
        self.platform, self.machine = "darwin", "arm64"
        self.missing = {"bitsandbytes"}
        result = self.read()
        self.assertEqual(result["profile"], "apple_silicon")
        self.assertEqual(self.gguf["backend"], "metal")
        self.probe.assert_not_called()
        self.assertFalse(self.rows)

    def test_partial_imports_are_unverified(self):
        self.cards = [RTX]
        self.torch_version = "2.14.0"
        self.listed = None
        with patch.dict(sys.modules, torch=SimpleNamespace(), llama_cpp=SimpleNamespace()):
            result = self.read()
            self.assertEqual(self.torch["build"], "unknown")
            self.assertNotIn("torch-cuda", self.rows)
            self.assertTrue(result["warnings"])

    def test_nvidia_missing_from_smi_does_not_hide_vulkan(self):
        self.listed, self.selected = [VK], "vulkan"
        result = self.read()
        self.assertEqual(self.gguf["backend"], "vulkan")
        self.assertEqual(result["gpus"][0]["vendor"], "nvidia")
        self.assertIsNone(self.torch["cudaTarget"])
        self.assertFalse(self.rows)
        self.assertTrue(any("CUDA" in warning for warning in result["warnings"]))

    def test_hidden_devices_are_not_assumed_to_match_training(self):
        self.cards = [BIG, RTX]
        self.listed, self.selected = [VK], "vulkan"
        with patch.dict(os.environ, CUDA_VISIBLE_DEVICES="1"):
            self.read()
            self.assertIsNone(self.torch["cudaTarget"])
            self.assertFalse(self.rows)
            self.assertEqual(self.gguf["backend"], "vulkan")

    def test_missing_apple_build_details_are_unknown(self):
        self.platform, self.machine, self.torch_version = "darwin", "arm64", "2.14.0"
        incomplete = SimpleNamespace(version=SimpleNamespace(cuda=None), backends=SimpleNamespace(mps=object()))
        with patch.dict(sys.modules, torch=incomplete):
            self.read()
            self.assertEqual(self.torch["build"], "unknown")
            self.assertEqual(self.gguf["backend"], "metal")

    def test_source_checkout_uses_loaded_binding_only(self):
        self.listed, self.cards = None, [RTX]
        with patch.dict(sys.modules, llama_cpp=SimpleNamespace(llama_supports_gpu_offload=lambda: True)):
            self.read()
            self.assertEqual(self.gguf["backend"], "cuda")
            self.assertEqual(self.probe.call_count, 1)
        self.missing = {"transformers"}
        with patch.dict(sys.modules, llama_cpp=None):   # another test may have loaded the real one
            self.read()
        self.assertEqual(self.gguf["backend"], "cpu")
        self.assertEqual(self.torch["missing"], ["transformers"])


class InventoryTests(unittest.TestCase):
    def test_unverified_primary_never_promotes_a_second_card(self):
        for primary in ("First, 620.85, N/A, 8192, 16384", "First, 620.85, 8.6, N/A, 16384"):
            output = primary + "\nSecond, 620.85, 8.6, 16000, 16384\n"
            with self.subTest(primary=primary), patch("subprocess.run", return_value=SimpleNamespace(
                    stdout=output, returncode=0)), patch.dict(os.environ):
                os.environ.pop("CUDA_VISIBLE_DEVICES", None)
                cards = devices.nvidia_cards()
                self.assertIsNone(cap._cuda_candidate(cards, "Linux", "x86_64"))
                if "N/A, 8192" in primary:
                    self.assertEqual(cards[0].compute, (0, 0))


class RouteTests(unittest.IsolatedAsyncioTestCase):
    async def test_authenticated_read_without_ml_imports(self):
        import httpx
        from fastapi import FastAPI
        from backend.local_access import LocalAccessMiddleware
        app = FastAPI()
        app.include_router(system.router)
        transport = httpx.ASGITransport(app=LocalAccessMiddleware(app, "secret"))
        with patch.object(supervisor, "_supervisor", None), \
             patch.object(supervisor, "InferenceSupervisor", side_effect=AssertionError("engine probe")), \
             patch.object(cap.runtime_packages, "installed_version", return_value=None), \
             patch.object(devices, "nvidia_cards", return_value=[]):
            async with httpx.AsyncClient(transport=transport, base_url="http://127.0.0.1") as client:
                url = "/system/capabilities"
                self.assertEqual((await client.get(url)).status_code, 401)
                before = set(sys.modules)
                response = await client.get(url, headers={"Authorization": "Bearer secret"})
                self.assertFalse((set(sys.modules) - before) & {"torch", "transformers", "peft", "llama_cpp", "vllm"})
                self.assertEqual(response.status_code, 200)
                data = response.json()
                self.assertEqual(data["engines"]["torch"]["missing"], ["torch", "transformers", "peft"])
                self.assertIsNone(data["engines"]["llamacpp"]["available"])
                self.assertIn("availableBytes", data["memory"])
                self.assertIn("cacheFreeBytes", data["disk"])
                self.assertIn("vLLM", " ".join(data["warnings"]))
                self.assertNotIn(str(Path.home()), response.text)

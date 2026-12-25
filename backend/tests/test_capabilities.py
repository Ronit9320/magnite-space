import subprocess
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

import backend.capabilities as cap


class HardwareTests(unittest.TestCase):
    def test_multiple_devices_and_bad_rows(self):
        output = 'small, 8192, 555.2\nbad, N/A, 555.2\n"large, GPU", 16384, 555.2\n'
        with patch.object(subprocess, "run", return_value=SimpleNamespace(stdout=output)) as run:
            devices = cap.nvidia_devices()
        self.assertLessEqual(run.call_args.kwargs["timeout"], 2)
        self.assertEqual(devices[-1]["driver"], "555.2")
        self.assertEqual(devices[-1]["vramBytes"], 16 * 1024**3)
        self.assertEqual(cap.profile_for(False, devices), "nvidia_large")
        self.assertEqual(cap.profile_for(False, devices[:1]), "nvidia_small")

    def test_failed_probe_and_unsupported_graphics(self):
        for error in (FileNotFoundError(), subprocess.TimeoutExpired("probe", 2)):
            with patch.object(subprocess, "run", side_effect=error):
                self.assertEqual(cap.nvidia_devices(), [])
        with tempfile.TemporaryDirectory() as root:
            for index, vendor in enumerate(("0x1002", "0x8086")):
                device = Path(root) / f"card{index}" / "device"
                device.mkdir(parents=True)
                (device / "vendor").write_text(vendor)
            devices = cap.drm_devices(Path(root))
            self.assertEqual({d["vendor"] for d in devices}, {"amd", "intel"})
            self.assertEqual(cap.profile_for(False, devices), "cpu_only")

    def test_cache(self):
        with patch.object(cap, "nvidia_devices", return_value=[]) as probe, \
             patch.object(cap.time, "monotonic", side_effect=[0, 1, 61]), \
             patch.object(cap, "_cached", None), patch.object(cap.platform, "system", return_value="Linux"):
            for _ in range(3):
                cap.hardware()
            self.assertEqual(probe.call_count, 2)


class RecommendationTests(unittest.TestCase):
    def choices(self, profile, system="Linux", missing=(), free=80 * 10**9, installer=True, gpu=False):
        engines = {"torch": {"gpuCapable": gpu}, "llamacpp": {"gpuCapable": gpu}}
        rows = cap.recommendations(profile, system, "x86_64", set(missing), engines, free, installer)
        self.assertTrue(all(not row["installable"] for row in rows))
        return {row["id"]: row for row in rows}

    def test_full_and_slim(self):
        self.assertEqual(self.choices("cpu_only"), {})
        self.assertEqual(self.choices("apple_silicon", "Darwin", ["bitsandbytes"]), {})
        self.assertEqual(cap.profile_for(True, []), "apple_silicon")
        slim = self.choices("cpu_only", missing=["torch"])
        self.assertEqual(set(slim), {"torch-ml", "training", "rag"})
        self.assertFalse(any(row["recommended"] for row in slim.values()))
        self.assertEqual(set(self.choices("cpu_only", missing=["datasets"])), {"training"})

    def test_optional_quantization_only_on_nvidia(self):
        for system in ("Linux", "Windows"):
            options = self.choices("nvidia_small", system, ["bitsandbytes"], gpu=True)
            self.assertEqual(set(options), {"training"})
            self.assertIn("QLoRA", options["training"]["reason"])
        self.assertEqual(self.choices("cpu_only", missing=["bitsandbytes"]), {})

    def test_nvidia_and_disk_gates(self):
        self.assertEqual(set(self.choices("nvidia_small")), {"nvidia-gpu"})
        self.assertEqual(self.choices("nvidia_small", gpu=True), {})
        self.assertEqual(set(self.choices("nvidia_large", "Windows", ["vllm"])), {"nvidia-gpu"})
        large = self.choices("nvidia_large", missing=["vllm"])
        self.assertFalse(large["vllm"]["recommended"])
        self.assertTrue(large["nvidia-gpu"]["recommended"])
        for free in (0, None):
            row = self.choices("nvidia_small", free=free)["nvidia-gpu"]
            self.assertIn("disk", row["blockedReason"])
        self.assertIn("installer", self.choices("nvidia_small", installer=False)["nvidia-gpu"]["blockedReason"])


class RouteTests(unittest.IsolatedAsyncioTestCase):
    async def test_authenticated_read_without_ml_imports(self):
        import httpx
        from fastapi import FastAPI
        from backend.local_access import LocalAccessMiddleware
        from backend.routes import system
        import backend.inference.supervisor as supervisor
        app = FastAPI()
        app.include_router(system.router)
        transport = httpx.ASGITransport(app=LocalAccessMiddleware(app, "secret"))
        with patch.object(supervisor, "_supervisor", None), \
             patch.object(supervisor, "InferenceSupervisor", side_effect=AssertionError("engine probe")), \
             patch.object(cap, "_cached", None), \
             patch.object(cap.runtime_packages, "installed_version", return_value=None), \
             patch.object(cap, "nvidia_devices", return_value=[]):
            async with httpx.AsyncClient(transport=transport, base_url="http://127.0.0.1") as client:
                url = "/system/capabilities"
                self.assertEqual((await client.get(url)).status_code, 401)
                response = await client.get(url, headers={"Authorization": "Bearer secret"})
                self.assertEqual(response.status_code, 200)
                data = response.json()
                self.assertEqual(data["engines"]["torch"]["missing"], ["torch", "transformers", "peft"])
                self.assertIsNone(data["engines"]["llamacpp"]["available"])
                self.assertIn("availableBytes", data["memory"])
                self.assertIn("cacheFreeBytes", data["disk"])
                self.assertIn("vLLM", " ".join(data["warnings"]))
                self.assertNotIn(str(Path.home()), response.text)


class RuntimeTests(unittest.TestCase):
    def test_cpu_build_on_nvidia_and_missing_dependencies(self):
        import backend.inference.supervisor as supervisor
        facts = {"profile": "nvidia_large", "platform": {"system": "Linux", "machine": "x86_64",
                                                       "appleSilicon": False}}
        current = SimpleNamespace(llamacpp_ok=True, torch_peft_ok=False, vllm_ok=False)
        modules = {"torch": SimpleNamespace(version=SimpleNamespace(cuda=None),
                                           backends=SimpleNamespace(mps=SimpleNamespace(is_built=lambda: False))),
                   "llama_cpp": SimpleNamespace(llama_supports_gpu_offload=lambda: False)}
        with patch.object(cap, "hardware", return_value=facts), patch.dict(cap.sys.modules, modules), \
             patch.object(supervisor, "_supervisor", current), \
             patch.object(cap.runtime_packages, "installed_version",
                          side_effect=lambda name: None if name in ("transformers", "vllm") else "1"):
            report = cap.report({"appHomeFreeBytes": 100 * 10**9})
        self.assertEqual(report["engines"]["torch"]["missing"], ["transformers"])
        self.assertFalse(report["engines"]["torch"]["available"])
        self.assertTrue(report["engines"]["llamacpp"]["available"])
        self.assertFalse(report["engines"]["llamacpp"]["gpuCapable"])
        self.assertEqual(report["recommendations"][0]["id"], "nvidia-gpu")

import subprocess
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

from backend.gpu import devices
from backend.gpu.devices import GpuDevice, NvidiaCard

MB = 1024**2
RTX_3050 = GpuDevice("NVIDIA GeForce RTX 3050 6GB Laptop GPU", "nvidia", False, 6100 * MB, 6144 * MB)
RX_7800 = GpuDevice("AMD Radeon RX 7800 XT (RADV NAVI32)", "amd", False, 15000 * MB, 16384 * MB)
INTEL_UHD = GpuDevice("Intel(R) UHD Graphics (ADL-S GT0.5)", "intel", True, 8800 * MB, 12000 * MB)
SMI = "NVIDIA GeForce RTX 3050 6GB Laptop GPU, 620.85.02, 8.6, 5818, 6144\n"


def smi(stdout="", code=0):
    return SimpleNamespace(stdout=stdout, stderr="", returncode=code)


class DeviceCase(unittest.TestCase):
    def setUp(self):
        self.addCleanup(devices.set_llama_devices, None)
        devices.set_llama_devices(None)


class DescriptionTests(DeviceCase):
    def test_vendor_comes_from_the_description(self):
        for text, vendor in (("NVIDIA GeForce RTX 3050 6GB Laptop GPU", "nvidia"),
                             ("AMD Radeon RX 7800 XT (RADV NAVI32)", "amd"), ("Radeon RX 580 Series", "amd"),
                             ("Intel(R) UHD Graphics (ADL-S GT0.5)", "intel"), ("Intel(R) Arc(TM) B580", "intel"),
                             ("Apple M1", "apple"), ("Something else", "other")):
            self.assertEqual(devices.vendor_of(text), vendor, text)


class LlamaDeviceTests(DeviceCase):
    def test_a_separate_card_wins_over_integrated_graphics(self):
        self.assertEqual(devices.usable([INTEL_UHD, RTX_3050]), [RTX_3050])

    def test_integrated_graphics_alone_are_not_used(self):
        devices.set_llama_devices([INTEL_UHD])
        self.assertEqual(devices.usable([INTEL_UHD]), [])
        self.assertIsNone(devices.llama_gpu())
        self.assertEqual(devices.free_llama_bytes(), 0)

    def test_free_memory_counts_only_the_cards_llama_uses(self):
        devices.set_llama_devices([INTEL_UHD, RX_7800])
        self.assertEqual(devices.free_llama_bytes(), RX_7800.free_bytes)

    def test_a_reader_gives_the_memory_of_this_moment(self):
        readings = [[RX_7800], [GpuDevice(RX_7800.name, "amd", False, 5 * MB, RX_7800.total_bytes)]]
        devices.set_llama_devices(lambda: readings.pop(0))
        self.assertEqual(devices.free_llama_bytes(), RX_7800.free_bytes)
        self.assertEqual(devices.free_llama_bytes(), 5 * MB)


class NvidiaTests(DeviceCase):
    def test_cards_are_read_in_one_call(self):
        with patch("subprocess.run", return_value=smi(SMI)) as run:
            cards = devices.nvidia_cards()
        self.assertEqual(cards, [NvidiaCard("NVIDIA GeForce RTX 3050 6GB Laptop GPU", "620.85.02", (8, 6),
                                            5818 * MB, 6144 * MB)])
        self.assertEqual(run.call_count, 1)

    def test_a_missing_or_hung_nvidia_smi_means_no_card(self):
        for error in (FileNotFoundError(), subprocess.TimeoutExpired("nvidia-smi", 5)):
            with patch("subprocess.run", side_effect=error):
                self.assertEqual(devices.nvidia_cards(), [])

    def test_an_old_driver_that_cannot_report_compute_capability_is_still_a_card(self):
        with patch("subprocess.run", side_effect=[smi(code=2), smi("GTX 970, 390.157, 3900, 4096\n")]):
            self.assertEqual(devices.nvidia_cards(), [NvidiaCard("GTX 970", "390.157", (0, 0), 3900 * MB, 4096 * MB)])

    def test_unreadable_rows_are_skipped(self):
        with patch("subprocess.run", return_value=smi("No devices were found\nRTX, 600.1, 8.6, [N/A], [N/A]\n" + SMI)):
            self.assertEqual(len(devices.nvidia_cards()), 1)


class TorchBuildTests(DeviceCase):
    def build(self, line):
        with tempfile.TemporaryDirectory() as root:
            (Path(root) / "version.py").write_text(f"__version__ = '2.14.0'\n{line}\nhip = None\n", encoding="utf-8")
            with patch("importlib.util.find_spec", return_value=SimpleNamespace(submodule_search_locations=[root])):
                return devices.torch_cuda_build()

    def test_the_cuda_build_is_read_from_its_version_file(self):
        self.assertEqual(self.build("cuda: Optional[str] = '13.0'"), "13.0")
        self.assertEqual(self.build("cuda = '12.6'"), "12.6")

    def test_a_processor_build_or_no_torch_is_none(self):
        self.assertIsNone(self.build("cuda: Optional[str] = None"))
        with patch("importlib.util.find_spec", return_value=None):
            self.assertIsNone(devices.torch_cuda_build())


class GgufMemoryTests(DeviceCase):
    def free(self, llama, stdout="", code=0):
        from backend.inference.gguf import free_gpu_bytes
        devices.set_llama_devices(llama)
        with patch("sys.platform", "linux"), patch("subprocess.run", return_value=smi(stdout, code)):
            return free_gpu_bytes()

    def test_nvidia_memory_comes_from_nvidia_smi(self):
        self.assertEqual(self.free([INTEL_UHD, RTX_3050], SMI), 5818 * MB)

    def test_other_cards_are_read_through_llama(self):
        self.assertEqual(self.free([INTEL_UHD, RX_7800], code=9), RX_7800.free_bytes)

    def test_an_nvidia_card_without_nvidia_smi_is_read_through_llama(self):
        self.assertEqual(self.free([RTX_3050], code=9), RTX_3050.free_bytes)

    def test_two_vendors_add_up_in_either_order(self):
        for order in ([RTX_3050, RX_7800], [RX_7800, RTX_3050]):
            self.assertEqual(self.free(order, SMI), 5818 * MB + RX_7800.free_bytes)

    def test_nvidia_cards_llama_cannot_use_are_not_counted(self):
        self.assertEqual(self.free([RTX_3050], SMI + SMI), RTX_3050.free_bytes)

    def test_an_unknown_device_list_keeps_the_nvidia_reading(self):
        self.assertEqual(self.free(None, SMI), 5818 * MB)

    def test_no_card_is_no_memory(self):
        self.assertEqual(self.free([INTEL_UHD], code=9), 0)


class SupervisorTests(DeviceCase):
    def supervisor(self, llama, cards):
        from backend.inference import supervisor
        devices.set_llama_devices(llama)
        with patch.object(devices, "nvidia_cards", return_value=cards), patch("sys.platform", "linux"), \
             patch.object(supervisor.VllmEngine, "is_available", return_value=True), \
             patch.object(supervisor.LlamaCppEngine, "is_available", return_value=True):
            sup = supervisor.InferenceSupervisor()
            return sup, sup._preferred_engine_name()

    CARD = NvidiaCard("NVIDIA GeForce RTX 3050 6GB Laptop GPU", "620.85.02", (8, 6), 5818 * MB, 6144 * MB)

    def test_an_amd_card_runs_llama_and_never_vllm(self):
        sup, preferred = self.supervisor([RX_7800], [])
        self.assertTrue(sup.has_gpu)
        self.assertFalse(sup.has_nvidia)
        self.assertEqual(preferred, "llamacpp")
        self.assertIn("AMD Radeon RX 7800 XT", sup.gpu_detail)

    def test_an_nvidia_card_still_prefers_vllm(self):
        for llama in (None, [RTX_3050]):
            sup, preferred = self.supervisor(llama, [self.CARD])
            self.assertTrue(sup.has_gpu and sup.has_nvidia)
            self.assertEqual(preferred, "vllm")

    def test_processor_libraries_do_not_claim_the_nvidia_card(self):
        sup, _ = self.supervisor([], [self.CARD])
        self.assertFalse(sup.has_gpu)
        self.assertTrue(sup.has_nvidia)


class PytorchDeviceTests(DeviceCase):
    """An NVIDIA card is only useful to training and embeddings when PyTorch was built for it."""

    def test_a_processor_pytorch_estimates_against_system_memory(self):
        from backend.training.estimates import memory_budget
        for build, kind in ((None, "System RAM"), ("13.0", "VRAM")):
            with patch.object(devices, "torch_cuda_build", return_value=build), patch("sys.platform", "linux"), \
                 patch("backend.training.estimates.subprocess.run", return_value=smi("5818, 6144\n")), \
                 patch("backend.training.estimates.Path.read_text", return_value="MemTotal: 100 kB\nMemAvailable: 50 kB"):
                self.assertEqual(memory_budget()["kind"], kind)

    def test_the_embedding_default_ignores_a_card_pytorch_cannot_use(self):
        from backend.rag import embeddings
        with patch.dict("sys.modules"), patch("shutil.which", return_value="/usr/bin/nvidia-smi"):
            __import__("sys").modules.pop("torch", None)
            for build, hint in ((None, False), ("13.0", True)):
                with patch.object(devices, "torch_cuda_build", return_value=build):
                    self.assertEqual(embeddings._cuda_hint(), hint)

    def test_telemetry_names_an_amd_card_without_inventing_readings(self):
        from backend.training.telemetry import device_telemetry
        from backend.gpu import llama_libs
        devices.set_llama_devices([INTEL_UHD, RX_7800])
        with patch("backend.training.telemetry.subprocess.run", side_effect=FileNotFoundError):
            with patch.object(llama_libs, "selected", return_value="off"):   # only a reading from the start exists
                self.assertEqual(device_telemetry()["accelerator"], "SYSTEM")
            with patch.object(llama_libs, "selected", return_value="vulkan"):
                data = device_telemetry()
        self.assertEqual((data["device"], data["kind"], data["accelerator"]), (RX_7800.name, "VRAM", "VULKAN"))
        self.assertEqual(data["total_bytes"], RX_7800.total_bytes)
        self.assertEqual(data["used_bytes"], RX_7800.total_bytes - RX_7800.free_bytes)
        for key in ("utilization_percent", "temperature_c", "power_w"):
            self.assertIsNone(data[key])


if __name__ == "__main__":
    unittest.main()

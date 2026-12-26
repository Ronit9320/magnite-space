import unittest
from types import SimpleNamespace
from unittest.mock import patch

from backend.gpu import devices, llama_libs, probe_worker
from backend.gpu.devices import GpuDevice, NvidiaCard
from backend.routes import system

GB = 1024**3
RX_7800 = GpuDevice("AMD Radeon RX 7800 XT", "amd", False, 15 * GB, 16 * GB)
RTX = NvidiaCard("NVIDIA GeForce RTX 3050", "620.85", (8, 6), 5 * GB, 6 * GB)


class GpuRouteTests(unittest.TestCase):
    def tearDown(self):
        llama_libs.reset()

    def gpu(self, *, llama=None, cards=(), selected="installed", use_gpu=True, offload=False, platform="linux"):
        devices.set_llama_devices(llama)
        fake = SimpleNamespace(llama_supports_gpu_offload=lambda: offload)
        with patch.object(llama_libs, "selected", return_value=selected), patch("sys.platform", platform), \
             patch.object(devices, "nvidia_cards", return_value=list(cards)), patch.dict("sys.modules", llama_cpp=fake), \
             patch("backend.inference.supervisor.get_supervisor", return_value=SimpleNamespace(use_gpu=use_gpu)), \
             patch("backend.training.telemetry.chip_name", return_value="Apple M1"):
            return system.gpu_info()

    def test_an_amd_card_runs_gguf_through_vulkan(self):
        self.assertEqual(self.gpu(llama=[RX_7800], selected="vulkan"), {
            "card": {"name": "AMD Radeon RX 7800 XT", "vendor": "amd", "total_bytes": 16 * GB},
            "llama": "vulkan", "use_gpu": True, "restart_needed": False, "training": None})

    def test_switched_off_names_the_card_and_uses_the_processor(self):
        data = self.gpu(llama=[RX_7800], selected="vulkan", use_gpu=False)
        self.assertEqual((data["card"]["vendor"], data["llama"], data["restart_needed"]), ("amd", "cpu", False))

    def test_switching_on_after_a_start_without_the_card_needs_a_restart(self):
        data = self.gpu(llama=[RX_7800], selected="off")
        self.assertEqual((data["llama"], data["restart_needed"]), ("cpu", True))
        self.assertFalse(self.gpu(llama=[RX_7800], selected="off", use_gpu=False)["restart_needed"])

    def test_a_source_checkout_says_what_its_own_llama_can_do(self):
        self.assertEqual(self.gpu(cards=[RTX], offload=True)["llama"], "cuda")
        data = self.gpu(cards=[RTX], offload=False)
        self.assertEqual((data["llama"], data["card"]["name"]), ("cpu", RTX.name))

    def test_no_card(self):
        data = self.gpu(llama=[])
        self.assertIsNone(data["card"])
        self.assertEqual(data["llama"], "cpu")

    def test_apple_silicon_uses_metal(self):
        with patch("platform.machine", return_value="arm64"):
            data = self.gpu(platform="darwin")
        self.assertEqual((data["card"]["name"], data["card"]["vendor"], data["llama"]), ("Apple M1", "apple", "metal"))

    def test_driver_names_are_left_out_of_card_names(self):
        rows = [["AMD Radeon RX 7800 XT (RADV NAVI32)", 1, 1, 2], ["AMD Radeon(TM)", 1, 1, 2]]
        self.assertEqual([d.name for d in probe_worker.to_devices(rows)], ["AMD Radeon RX 7800 XT", "AMD Radeon(TM)"])


if __name__ == "__main__":
    unittest.main()

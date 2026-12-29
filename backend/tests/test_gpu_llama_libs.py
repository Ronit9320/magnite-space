import os
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest.mock import patch

from backend.gpu import devices, llama_libs, probe_worker
from backend.gpu.devices import GpuDevice

GB = 1024**3
RX_7800 = GpuDevice("AMD Radeon RX 7800 XT", "amd", False, 15 * GB, 16 * GB)
INTEL_UHD = GpuDevice("Intel(R) UHD Graphics", "intel", True, 8 * GB, 12 * GB)
ROWS = ('{"devices": [["AMD Radeon RX 7800 XT", 1, %d, %d], ["Intel(R) UHD Graphics", 2, %d, %d]]}'
        % (15 * GB, 16 * GB, 8 * GB, 12 * GB))
GOOD = f"print('ggml_vulkan: chatter'); print('''{ROWS}''')"
SLOW_PATH = "GGML_VK_DISABLE_HOST_VISIBLE_VIDMEM"


class LibraryCase(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.vulkan = Path(temp.name) / "Données de test" / "llama vulkan"
        self.vulkan.mkdir(parents=True)
        environment = patch.dict(os.environ, {"MAGNITE_LLAMA_VULKAN_DIR": str(self.vulkan)})
        environment.start()
        self.addCleanup(environment.stop)
        for name in ("LLAMA_CPP_LIB_PATH", SLOW_PATH, "MAGNITE_USE_GPU"):
            os.environ.pop(name, None)
        self.addCleanup(llama_libs.reset)
        llama_libs.reset()

    def worker(self, code):
        """Stand in for the probe process; the folder arrives as its argument."""
        return patch.object(llama_libs, "_probe_command", lambda folder: [sys.executable, "-c", code, str(folder)])


class ProbeTests(LibraryCase):
    def test_devices_are_read_past_other_output(self):
        with self.worker(GOOD):
            self.assertEqual(llama_libs.probe(self.vulkan), [RX_7800, INTEL_UHD])

    def test_a_folder_with_spaces_and_accents_reaches_the_worker(self):
        check = "import sys; assert sys.argv[1].endswith('Données de test/llama vulkan'.replace('/', __import__('os').sep)); "
        with self.worker(check + GOOD):
            self.assertEqual(len(llama_libs.probe(self.vulkan)), 2)

    def test_the_real_worker_fails_quietly_on_an_empty_folder(self):
        self.assertEqual(llama_libs.probe(self.vulkan), [])

    def test_the_worker_never_imports_llama_cpp(self):
        # llama_cpp's own ggml module ignores LLAMA_CPP_LIB_PATH and would load the installed libraries as well.
        code = "import sys, backend.gpu.probe_worker, backend.gpu.llama_libs; sys.exit('llama_cpp' in sys.modules)"
        source = Path(llama_libs.__file__).parents[2]
        self.assertEqual(subprocess.run([sys.executable, "-c", code], env={**os.environ, "PYTHONPATH": str(source)}).returncode, 0)

    def test_software_devices_are_left_out(self):
        self.assertEqual(probe_worker.to_devices([["llvmpipe", 0, 1, 1], ["Accelerator", 3, 1, 1]]), [])


    def test_a_wrapped_free_reading_counts_as_no_memory(self):
        # The driver's budget minus what is in use is unsigned, and wraps when other programs take the memory.
        self.assertEqual(probe_worker.to_devices([["AMD Radeon", 1, 2**64 - 4096, 16 * GB]])[0].free_bytes, 0)


class SelectionTests(LibraryCase):
    def test_a_card_selects_the_vulkan_set(self):
        with self.worker(GOOD), patch.object(llama_libs, "_live_reader", return_value=lambda: [RX_7800, INTEL_UHD]):
            self.assertEqual(llama_libs.select(), "vulkan")
            self.assertEqual(devices.llama_gpu(), RX_7800)
        self.assertEqual(os.environ["LLAMA_CPP_LIB_PATH"], str(self.vulkan))
        self.assertEqual(os.environ[SLOW_PATH], "1")
        self.assertEqual(llama_libs.selected(), "vulkan")

    def test_a_user_choice_about_the_loading_path_is_kept(self):
        os.environ[SLOW_PATH] = "0"
        with self.worker(GOOD), patch.object(llama_libs, "_live_reader", return_value=lambda: [RX_7800]):
            llama_libs.select()
        self.assertEqual(os.environ[SLOW_PATH], "0")

    def test_every_probe_failure_keeps_the_installed_libraries(self):
        workers = {"crash": "import os; os.abort()", "rubbish": "print('{not json')", "silent": "",
                   "wrong shape": "print('{\"devices\": [[1]]}')", "exit code": GOOD + "; raise SystemExit(3)"}
        for name, code in workers.items():
            with self.subTest(name), self.worker(code):
                llama_libs.reset()
                self.assertEqual(llama_libs.select(), "installed")
                self.assertNotIn("LLAMA_CPP_LIB_PATH", os.environ)
                self.assertEqual(devices.llama_devices(), [])

    def test_a_hung_driver_does_not_hold_up_the_start(self):
        begun = time.monotonic()
        with self.worker("import time; time.sleep(30)"), patch.object(llama_libs, "PROBE_SECONDS", 0.5):
            self.assertEqual(llama_libs.select(), "installed")
        self.assertLess(time.monotonic() - begun, 5)

    def test_a_probe_that_cannot_be_killed_does_not_hold_up_the_start(self):
        class Stuck:
            def __init__(self, *args, **kwargs): pass
            def communicate(self, timeout=None): raise subprocess.TimeoutExpired("probe", timeout)
            def kill(self): pass
        with patch.object(llama_libs.subprocess, "Popen", Stuck):
            self.assertEqual(llama_libs.probe(self.vulkan), [])

    def test_commands_the_user_runs_do_not_inherit_the_choice(self):
        from backend.tooling import actions
        with self.worker(GOOD), patch.object(llama_libs, "_live_reader", return_value=lambda: [RX_7800]):
            llama_libs.select()
        self.assertFalse({"LLAMA_CPP_LIB_PATH", SLOW_PATH} & set(actions._command_environment()))
        llama_libs.reset()
        os.environ["LLAMA_CPP_LIB_PATH"] = "/my/own"   # the user's own setting is theirs to pass on
        llama_libs.select()
        self.assertEqual(actions._command_environment().get("LLAMA_CPP_LIB_PATH"), "/my/own")

    def test_integrated_graphics_alone_keep_the_processor_set(self):
        with patch.object(llama_libs, "probe", return_value=[INTEL_UHD]):
            self.assertEqual(llama_libs.select(), "installed")

    def test_without_a_vulkan_folder_nothing_is_probed_or_claimed(self):
        self.vulkan.rmdir()
        with patch.object(llama_libs, "probe") as probe:
            self.assertEqual(llama_libs.select(), "installed")
        probe.assert_not_called()
        self.assertIsNone(devices.llama_devices())

    def test_a_user_set_library_path_is_left_alone(self):
        os.environ["LLAMA_CPP_LIB_PATH"] = "/my/own"
        with patch.object(llama_libs, "probe") as probe:
            self.assertEqual(llama_libs.select(), "installed")
        probe.assert_not_called()
        self.assertEqual(os.environ["LLAMA_CPP_LIB_PATH"], "/my/own")

    def test_switched_off_never_loads_the_card_libraries(self):
        os.environ["MAGNITE_USE_GPU"] = "0"
        with patch.object(llama_libs, "probe", return_value=[RX_7800]):
            self.assertEqual(llama_libs.select(), "off")
        self.assertNotIn("LLAMA_CPP_LIB_PATH", os.environ)
        self.assertEqual(devices.llama_gpu(), RX_7800)   # Settings still names the card


class UseGpuTests(LibraryCase):
    def engine(self, use_gpu):
        from backend.inference import supervisor
        devices.set_llama_devices([RX_7800])
        with patch.object(devices, "nvidia_cards", return_value=[]), \
             patch.object(supervisor.LlamaCppEngine, "is_available", return_value=True):
            sup = supervisor.InferenceSupervisor()
        sup.use_gpu = use_gpu
        return sup.make_engine("llamacpp", "/m.gguf")

    def test_off_keeps_every_part_of_the_model_off_the_card(self):
        for use_gpu in (True, False):
            engine, seen = self.engine(use_gpu), {}
            engine.n_gpu_layers = 5 if use_gpu else 0
            engine._create(lambda **options: seen.update(options), "/m.gguf")
            self.assertEqual(engine.fit_gpu, use_gpu)
            self.assertEqual(seen.get("op_offload", True), use_gpu)
            self.assertEqual(seen.get("offload_kqv", True), use_gpu)
            self.assertEqual(seen["n_gpu_layers"], 5 if use_gpu else 0)

    def test_the_start_value_comes_from_the_app(self):
        from backend.inference.supervisor import InferenceSupervisor
        for value, expected in (("0", False), ("1", True), (None, True)):
            os.environ.pop("MAGNITE_USE_GPU", None)
            if value is not None:
                os.environ["MAGNITE_USE_GPU"] = value
            self.assertEqual(InferenceSupervisor().use_gpu, expected)

    def test_the_settings_route_changes_it_and_leaves_it_alone_when_absent(self):
        from backend.inference.supervisor import InferenceSupervisor
        from backend.routes import inference
        sup = InferenceSupervisor()
        with patch.object(inference, "get_supervisor", return_value=sup):
            self.assertFalse(inference.runtime_settings(inference.RuntimeSettings(use_gpu=False))["use_gpu"])
            self.assertFalse(inference.runtime_settings(inference.RuntimeSettings())["use_gpu"])
            self.assertTrue(inference.runtime_settings(inference.RuntimeSettings(use_gpu=True))["use_gpu"])

    def test_the_backend_chooses_before_llama_cpp_is_imported(self):
        source = Path(llama_libs.__file__).parents[2]
        code = "import sys, backend.main; sys.exit('llama_cpp' in sys.modules)"
        self.assertEqual(subprocess.run([sys.executable, "-c", code], env={**os.environ, "PYTHONPATH": str(source)}).returncode, 0)


if __name__ == "__main__":
    unittest.main()

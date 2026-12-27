"""Offline bundle installation, isolated activation and recovery."""
import os
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path
from unittest.mock import patch

import backend.runtime_bundles as bundles
from backend import runtime_packages as rp
from test_runtime_packages import FakeProcess


def facts():
    return {"platform": {"system": "Linux", "machine": "x86_64"}, "profile": "cpu_only",
            "engines": {"torch": {"build": "missing", "cudaTarget": None}},
            "installerAvailable": True, "disk": {"appHomeFreeBytes": 100 * 10**9},
            "recommendations": [{"id": key, "installable": True, "packages": ["torch"]}
                                for key in ("torch-ml", "training", "rag")]}


class BundleTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name)
        self.data = facts()
        self.calls = []
        self.pip = rp.Installer("pip", sys.executable)
        for mock in (patch.object(rp, "app_home", return_value=tmp.name),
                     patch.object(rp, "busy_reason", return_value=""),
                     patch.object(rp, "find_installer", return_value=self.pip),
                     patch("backend.routes.system.capabilities", return_value=self.data)):
            mock.start()
            self.addCleanup(mock.stop)
        self.root = bundles.root()

    def test_fixed_recipes_and_one_torch(self):
        for key in ("training", "rag"):
            plan = bundles.plan(key, self.data)
            self.assertIn("torch-ml", plan)
            specs = [s for groups in plan.values() for _, group in groups for s in group]
            self.assertEqual(sum("torch-2.14.0%2Bcpu" in s for s in specs), 1)
            self.assertIn("pypdf==6.19.0" if key == "rag" else "datasets==5.0.1", specs)
            self.assertFalse(any("llama" in s or "bitsandbytes" in s for s in specs))
        self.data["engines"]["torch"]["cudaTarget"] = {"name": "RTX"}
        plan = bundles.plan("training", self.data)
        self.assertIn("cu130", str(plan))
        self.assertIn("#sha256=", str(plan))
        self.assertIn("bitsandbytes==0.50.2", str(plan))
        self.data["engines"]["torch"]["build"] = "cpu"
        self.assertNotIn("torch-ml", bundles.plan("training", self.data))
        self.assertIn("cu130", str(bundles.plan("torch-cuda", self.data)))
        self.data["platform"] = {"system": "Darwin", "machine": "arm64"}
        self.data["engines"]["torch"] = {"build": "missing", "cudaTarget": None}
        self.assertIn("torch==2.14.0", str(bundles.plan("torch-ml", self.data)))

    def test_refuse_unknown_busy_blocked_and_unmanaged_actions(self):
        manager = rp.InstallManager(popen=lambda *a, **k: self.fail("started a process"))
        for key, action in (("../other", "install"), ("torch", "install"), ("rag", "remove"),
                            ("rag", "repair"), ("vllm", "install"), ("torch-cuda", "install"),
                            ("rag", "bad")):
            with self.assertRaises(rp.InstallRefused):
                manager.start_bundle(key, action)
        with patch.object(rp, "busy_reason", return_value="busy"):
            with self.assertRaisesRegex(rp.InstallRefused, "busy"):
                manager.start_bundle("rag", "install")
        self.data["disk"]["appHomeFreeBytes"] = 1
        with self.assertRaisesRegex(rp.InstallRefused, "drive"):
            manager.start_bundle("training", "install")

    def process(self, argv, **kwargs):
        self.calls.append((argv, kwargs))
        return FakeProcess(["OK\n"])

    def test_stage_then_restart_repair_and_offline_removal(self):
        manager = rp.InstallManager(self.process)
        with patch.dict(os.environ, {"MAGNITE_API_TOKEN": "secret", "PIP_INDEX_URL": "bad",
                                     "LLAMA_CPP_LIB_PATH": "Vulkan"}):
            manager.start_bundle("training", "install")
            manager.wait(5)
        self.assertEqual(manager.status()["state"], "done")
        self.assertTrue(manager.status()["restart_required"])
        self.assertFalse((self.root / "training").exists())
        self.assertTrue((self.root / "pending" / "training").is_dir())
        for argv, kw in self.calls:
            self.assertFalse(any(k.startswith("MAGNITE_") for k in kw["env"]))
            self.assertNotIn("LLAMA_CPP_LIB_PATH", kw["env"])
            self.assertNotIn("bad", kw["env"].values())
            if "--target" in argv:
                self.assertIn("--only-binary=:all:", argv)
        self.assertIn("--verify", self.calls[-1][0])
        with self.assertRaises(rp.InstallRefused):
            manager.start_bundle("rag", "install")
        bundles.prepare_startup()
        bundles.finish_startup()
        self.assertTrue((self.root / "training").is_dir())
        self.assertTrue((self.root / "torch-ml").is_dir())
        (self.root / "training" / "original").touch()
        self.data["engines"]["torch"]["build"] = "cpu"
        manager.start_bundle("training", "repair")
        manager.wait(5)
        self.assertTrue((self.root / "training" / "original").exists())
        bundles.prepare_startup()
        # Simulate a crash before startup finished. Recover the last working layer.
        bundles.prepare_startup()
        bundles.finish_startup()
        self.assertTrue((self.root / "training" / "original").exists())
        self.calls.clear()
        with patch.object(rp, "find_installer", return_value=None):
            manager.start_bundle("training", "remove")
            manager.wait(5)
        bundles.prepare_startup()
        bundles.finish_startup()
        self.assertFalse((self.root / "training").exists())
        self.assertTrue((self.root / "torch-ml").exists())
        self.assertEqual(self.calls, [])

    def test_failed_verification_keeps_working_copy_and_redacts_logs(self):
        (self.root / "rag").mkdir(parents=True)
        (self.root / "rag" / "old").touch()
        def run(argv, **kwargs):
            return FakeProcess(["Bearer TOPSECRET\n"], returncode=int("--verify" in argv))
        manager = rp.InstallManager(run)
        manager.start_bundle("rag", "repair")
        manager.wait(5)
        self.assertEqual(manager.status()["state"], "failed")
        self.assertNotIn("TOPSECRET", manager.status()["log_tail"])
        self.assertEqual(list(self.root.iterdir()), [self.root / "rag"])
        self.assertTrue((self.root / "rag" / "old").exists())

    def test_publication_denied_preserves_active_copy_and_allows_retry(self):
        original = self.root / "training" / "original"
        original.parent.mkdir(parents=True)
        original.touch()
        manager = rp.InstallManager(self.process)
        with patch.object(Path, "rename", side_effect=PermissionError("read only")):
            manager.start_bundle("training", "repair")
            manager.wait(5)
        result = manager.status()
        self.assertEqual(result["state"], "failed")
        self.assertFalse(result["restart_required"])
        self.assertIn("PermissionError", result["log_tail"])
        self.assertEqual(list(self.root.iterdir()), [original.parent])
        manager.start_bundle("training", "remove")
        manager.wait(5)
        self.assertEqual(manager.status()["state"], "done")
        self.assertTrue(original.is_file())

    def test_cancel_and_mutual_exclusion(self):
        started, hold = threading.Event(), threading.Event()
        def run(*a, **kw):
            started.set()
            return FakeProcess(hold=hold)
        manager = rp.InstallManager(run)
        manager.start_bundle("rag", "install")
        self.assertTrue(started.wait(3))
        with self.assertRaises(rp.InstallRefused):
            manager.start_bundle("training", "install")
        self.assertTrue(manager.cancel())
        manager.wait(5)
        self.assertEqual(manager.status()["state"], "cancelled")
        self.assertEqual(list(self.root.iterdir()), [])

    def test_child_verification_rejects_empty_target(self):
        self.root.mkdir(parents=True)
        result = subprocess.run(bundles.verify_command(self.root, {"torch-ml": ["torch==2.14.0"]}),
                                capture_output=True, text=True, timeout=30)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("torch", result.stderr)

    def test_vllm_not_in_backend_and_gguf_never_shadowed(self):
        for layer in ("torch-cuda", "vllm"):
            target = self.root / layer
            target.mkdir(parents=True)
            (target / "llama_cpp.py").write_text("raise RuntimeError('wrong binding')")
        with patch.object(sys, "path", list(sys.path)), patch.object(sys, "meta_path", list(sys.meta_path)):
            rp.activate()
            self.assertNotIn(str(self.root / "vllm"), sys.path)
            self.assertNotIn(str(self.root / "torch-cuda"), sys.path)
            self.assertEqual(bundles.vllm_path(), self.root / "vllm")

    def test_shared_core_cannot_be_removed_under_features(self):
        for key in ("torch-ml", "rag"):
            (self.root / key).mkdir(parents=True)
        with self.assertRaises(rp.InstallRefused):
            bundles.request("torch-ml", "remove", self.data)
        with patch.object(sys, "version_info", (3, 10)):
            with self.assertRaisesRegex(rp.InstallRefused, "3.11"):
                bundles.plan("rag", self.data)

    def test_vllm_isolated_child_and_version(self):
        from backend.inference.engines import vllm
        self.data.update(profile="nvidia_large")
        self.data["engines"]["torch"].update(cudaTarget={"name": "RTX"})
        self.assertEqual(list(bundles.plan("vllm", self.data)), ["vllm"])
        folder = self.root / "vllm"
        (folder / "vllm").mkdir(parents=True)
        (folder / "vllm" / "__init__.py").touch()
        meta = folder / "vllm-0.35.0.dist-info"
        meta.mkdir()
        (meta / "METADATA").write_text("Name: vllm\nVersion: 0.35.0\n")
        self.assertTrue(vllm.VllmEngine.is_available())
        self.assertEqual(vllm.vllm_version(), (0, 35))
        with patch.object(vllm, "app_home", return_value=str(self.home)), \
                patch.object(vllm.VllmEngine, "_wait_ready"), patch("subprocess.Popen") as child:
            engine = vllm.VllmEngine("model", port=8080)
            try:
                engine.load()
                self.assertEqual(child.call_args.kwargs["env"]["PYTHONPATH"], str(folder))
            finally:
                engine.unload()

    def test_repair_preserves_and_checks_the_cpu_fallback(self):
        self.data["engines"]["torch"].update(build="cuda", cudaTarget={"name": "RTX"})
        (self.root / "torch-ml" / "torch").mkdir(parents=True)
        overlay = self.root / "torch-cuda" / "torch"
        overlay.mkdir(parents=True)
        (overlay / "__init__.py").write_text("raise AssertionError('active CUDA stack used')")
        recipe = bundles.plan("torch-ml", self.data)
        self.assertIn("%2Bcpu", str(recipe))
        stage = self.root / "stage-repair"
        layer = stage / "torch-ml"
        for module in ("torch", "transformers", "peft", "accelerate"):
            package = layer / module
            package.mkdir(parents=True)
            (package / "__init__.py").touch()
        metadata = layer / "torch-2.14.0+cpu.dist-info"
        metadata.mkdir()
        (metadata / "METADATA").write_text("Name: torch\nVersion: 2.14.0+cpu\n")
        result = subprocess.run(bundles.verify_command(stage, {"torch-ml": ["torch==2.14.0+cpu"]}),
                                capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_failed_cleanup_cannot_replay_partial_transaction(self):
        backup = self.root / "rollback"
        pending = self.root / "pending"
        (backup / "torch-ml").mkdir(parents=True)
        (backup / "torch-ml" / "original").touch()
        (pending / "training").mkdir(parents=True)
        with patch.object(bundles.shutil, "rmtree", side_effect=PermissionError("locked")):
            with self.assertRaises(OSError):
                bundles.prepare_startup()
        self.assertTrue(backup.exists())
        self.assertFalse((self.root / "training").exists())
        bundles.prepare_startup()
        self.assertTrue((self.root / "torch-ml" / "original").exists())
        self.assertFalse(pending.exists())

    @staticmethod
    def deny_cleanup():
        raise PermissionError("busy files")

    def test_worker_inherits_recovery_decision(self):
        (self.root / "torch-ml").mkdir(parents=True)
        with patch.dict(os.environ, MAGNITE_HOME=str(self.home)), patch.object(bundles, "_disabled", False):
            with self.assertLogs(level="ERROR"):
                bundles.startup_checkpoint(self.deny_cleanup)
            self.assertEqual(bundles.active(), {})
            code = "from backend.runtime_bundles import active; assert not active(), active()"
            proc = subprocess.run([sys.executable, "-c", code], text=True, capture_output=True, timeout=20)
            self.assertEqual(proc.returncode, 0, proc.stderr)

    def test_verified_core_is_seen_by_isolated_interpreter(self):
        stage = self.root / "stage-test"
        layer = stage / "torch-ml"
        for module in ("torch", "transformers", "peft", "accelerate"):
            package = layer / module
            package.mkdir(parents=True)
            (package / "__init__.py").touch()
            metadata = layer / f"{module}-1.dist-info"
            metadata.mkdir()
            (metadata / "METADATA").write_text(f"Name: {module}\nVersion: 1\n")
        pins = {"torch-ml": ["torch==1", "transformers==1", "peft==1", "accelerate==1"]}
        result = subprocess.run(bundles.verify_command(stage, pins), capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stderr)
        (layer / "llama_cpp.py").touch()
        result = subprocess.run(bundles.verify_command(stage, pins), capture_output=True, text=True, timeout=30)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("llama_cpp", result.stderr)

    def layer(self, key, torch=None, base=None):
        folder = (base or self.root) / key
        folder.mkdir(parents=True)
        if torch:
            (folder / "torch").mkdir()
            (folder / "torch" / "__init__.py").touch()
            metadata = folder / f"torch-{torch}.dist-info"
            metadata.mkdir()
            (metadata / "METADATA").write_text(f"Name: torch\nVersion: {torch}\n")
        return folder

    def row(self, key):
        return next(row for row in bundles.rows(self.data) if row["id"] == key)

    def test_outdated_acceleration_is_skipped_and_can_be_updated_or_removed(self):
        self.data["engines"]["torch"].update(build="cpu", cudaTarget={"name": "RTX"})
        layer = self.layer("torch-cuda", "2.0.0+cu118")
        self.assertEqual(bundles.outdated(), {"torch-cuda"})
        self.assertEqual(bundles.active(), {})
        self.assertNotEqual(rp.installed_version("torch"), "2.0.0+cu118")
        with patch.object(sys, "path", list(sys.path)), patch.object(sys, "meta_path", list(sys.meta_path)):
            rp.activate()
            self.assertNotIn(str(layer), sys.path)
        row = self.row("torch-cuda")
        self.assertEqual(row["state"], "outdated")
        self.assertEqual(row["reason"], "Update this to match the new version of Magnite Space.")
        self.assertEqual((row["installable"], row["repairable"], row["removable"]), (False, True, True))
        manager = rp.InstallManager(self.process)
        for action in ("repair", "remove"):
            manager.start_bundle("torch-cuda", action)
            manager.wait(5)
            self.assertEqual(manager.status()["state"], "done")
            bundles.prepare_startup()
            bundles.finish_startup()
            self.assertEqual(bundles.outdated(), set())
            self.assertEqual((self.root / "torch-cuda").is_dir(), action == "repair")

    def test_recipes_install_the_version_that_counts_as_current(self):
        version = bundles.runtime.TORCH_VERSION
        self.assertIn(f"torch-{version}%2Bcu130", bundles.torch_spec("Linux", "x86_64", True))
        self.assertEqual(bundles.torch_spec("Darwin", "arm64", False), f"torch=={version}")

    def test_current_and_separate_layers_are_not_outdated(self):
        self.layer("torch-cuda", "2.14.0+cu130")
        self.layer("vllm", "2.0.0")  # runs in its own process with its own PyTorch
        self.assertEqual(bundles.outdated(), set())
        self.assertEqual(set(bundles.active()), {"torch-cuda", "vllm"})

    def test_outdated_core_turns_off_its_features_and_is_replaced_with_them(self):
        self.layer("torch-ml", "2.0.0+cpu")
        self.layer("training")
        self.layer("rag")
        self.assertEqual(bundles.outdated(), {"torch-ml", "training", "rag"})
        self.assertEqual(bundles.active(), {})
        self.assertFalse(self.row("torch-ml")["removable"])
        self.data["engines"]["torch"]["build"] = "cpu"  # even when the app now bundles a core
        self.assertEqual(set(bundles.plan("training", self.data)), {"torch-ml", "training"})

    def test_a_blocked_outdated_layer_says_what_blocks_it(self):
        self.data["engines"]["torch"].update(build="cpu", cudaTarget={"name": "RTX"})
        self.layer("torch-cuda", "2.0.0+cu118")
        self.data["disk"]["appHomeFreeBytes"] = 1
        row = self.row("torch-cuda")
        self.assertEqual(row["state"], "outdated")
        self.assertFalse(row["repairable"])
        self.assertIn("drive", row["reason"])

    def test_installs_unpack_in_the_data_folder_and_clean_up(self):
        temporary, cache = self.root / "tmp", self.root / "cache"
        failing = True
        def run(argv, **kwargs):
            self.calls.append((argv, kwargs))
            self.assertTrue(temporary.is_dir())
            (temporary / "unpacked").touch()
            (cache / "finished").touch()
            return FakeProcess([], returncode=int(failing and "--verify" in argv))
        manager = rp.InstallManager(run)
        manager.start_bundle("rag", "install")
        manager.wait(5)
        self.assertEqual(manager.status()["state"], "failed")
        self.assertEqual(list(self.root.iterdir()), [cache])  # finished downloads wait for the retry
        for argv, kwargs in self.calls:
            self.assertEqual({kwargs["env"][name] for name in ("TMPDIR", "TEMP", "TMP")}, {str(temporary)})
            if "--target" in argv:
                self.assertEqual(argv[argv.index("--cache-dir") + 1], str(cache))
        failing = False
        manager.start_bundle("rag", "install")
        manager.wait(5)
        self.assertEqual(manager.status()["state"], "done")
        self.assertEqual(list(self.root.iterdir()), [self.root / "pending"])
        (temporary / "left").mkdir(parents=True)
        bundles.prepare_startup()
        self.assertFalse(temporary.exists())

    def keep_cache(self, key, size):
        """An install that fails after downloading `size` bytes."""
        def run(argv, **kwargs):
            with open(self.root / "cache" / "finished", "wb") as handle:
                handle.truncate(size)  # sparse
            return FakeProcess([], returncode=1)
        manager = rp.InstallManager(run)
        manager.start_bundle(key, "install")
        manager.wait(5)
        self.assertEqual(manager.status()["state"], "failed")

    def test_kept_downloads_do_not_block_their_own_retry(self):
        self.data["engines"]["torch"].update(build="cpu", cudaTarget={"name": "RTX"})
        self.data["recommendations"].append({"id": "torch-cuda"})
        self.data["disk"]["appHomeFreeBytes"] = 13 * 10**9
        self.keep_cache("torch-cuda", 3 * 10**9)
        self.data["disk"]["appHomeFreeBytes"] = 10 * 10**9  # what the kept files leave
        row = self.row("torch-cuda")
        self.assertTrue(row["installable"], row["reason"])
        self.assertEqual(row["spaceBytes"], 9_700_000_000)
        self.assertEqual(self.row("rag")["spaceBytes"], bundles.space_needed(2, 5) * 10**9)  # not its files
        self.data["disk"]["appHomeFreeBytes"] = 9 * 10**9
        self.assertEqual(self.row("torch-cuda")["reason"], "Needs 9.7 GB free. This drive has 9 GB.")

    def test_kept_downloads_end_with_another_install_or_after_a_week(self):
        cache = self.root / "cache"
        self.keep_cache("rag", 10)
        seen = []
        def run(argv, **kwargs):
            seen.append((cache / "finished").exists())
            return FakeProcess([], returncode=1)
        manager = rp.InstallManager(run)
        manager.start_bundle("training", "install")
        manager.wait(5)
        self.assertEqual(seen, [False])
        self.assertFalse(cache.exists())  # nothing was downloaded, nothing is kept
        self.keep_cache("rag", 10)
        bundles.prepare_startup()
        self.assertTrue(cache.exists())
        week_ago = time.time() - 8 * 86400
        os.utime(cache / ".bundle", (week_ago, week_ago))
        bundles.prepare_startup()
        self.assertFalse(cache.exists())

    def test_a_row_says_when_only_a_restart_helps(self):
        self.layer("rag")
        self.assertFalse(self.row("rag")["restart"])
        (self.root / "rollback").mkdir()
        row = self.row("rag")
        self.assertTrue(row["restart"])
        self.assertFalse(row["repairable"])

    def test_cancelled_install_removes_its_temporary_files(self):
        started, hold = threading.Event(), threading.Event()
        def run(*args, **kwargs):
            (self.root / "tmp" / "unpacked").touch()
            started.set()
            return FakeProcess(hold=hold)
        manager = rp.InstallManager(run)
        manager.start_bundle("rag", "install")
        self.assertTrue(started.wait(3))
        manager.cancel()
        manager.wait(5)
        self.assertFalse((self.root / "tmp").exists())

    def test_acceleration_sizes_and_space_per_platform(self):
        self.data["engines"]["torch"].update(build="cpu", cudaTarget={"name": "RTX"})
        self.data["recommendations"].append({"id": "torch-cuda"})
        for system, machine, download, disk, needed in (("Linux", "x86_64", 3, 5.7, 12.7),
                                                        ("Windows", "amd64", 2, 12, 17)):
            self.data["platform"] = {"system": system, "machine": machine}
            self.data["disk"]["appHomeFreeBytes"] = round((needed - 0.1) * 10**9)
            row = self.row("torch-cuda")
            self.assertEqual((row["downloadBytes"], row["diskBytes"]), (download * 10**9, disk * 10**9))
            self.assertEqual(row["spaceBytes"], needed * 10**9)
            self.assertEqual(row["size_hint"], f"Estimated download {download} GB · {disk} GB installed")
            self.assertFalse(row["installable"])
            self.assertEqual(row["reason"], f"Needs {needed} GB free. This drive has {needed - 0.1:g} GB.")
            self.data["disk"]["appHomeFreeBytes"] = round((needed + 0.1) * 10**9)
            self.assertTrue(self.row("torch-cuda")["installable"])
        self.data["disk"]["appHomeFreeBytes"] = None
        self.assertEqual(self.row("torch-cuda")["reason"], "Free disk space could not be read.")

    def test_download_bytes_add_up_and_stay_out_of_the_log(self):
        seen = []
        manager = None
        def lines(argv):
            if "--verify" in argv:
                seen.append(manager.status())
                return
            for line in ("Progress 0 of 100", "Progress 60 of 100", "Progress 0 of 100", "Progress 100 of 100",
                         "Progress 0 of 40", "Progress 40 of 40", "Installing collected packages: torch"):
                yield line + "\n"
                seen.append(manager.status())
        self.data["engines"]["torch"].update(build="cpu", cudaTarget={"name": "RTX"})
        self.data["recommendations"].append({"id": "torch-cuda"})
        manager = rp.InstallManager(lambda argv, **kwargs: FakeProcess(lines(argv)))
        manager.start_bundle("torch-cuda", "install")
        manager.wait(5)
        self.assertEqual([s["done_bytes"] for s in seen], [0, 60, 60, 100, 100, 140, 140, 140])
        self.assertEqual({s["total_bytes"] for s in seen}, {3 * 10**9})
        self.assertEqual([s["phase"] for s in seen], ["downloading"] * 6 + ["installing", "checking"])
        final = manager.status()
        self.assertIsNone(final["phase"])
        self.assertNotIn("Progress", final["log_tail"])
        self.assertIn("Installing collected packages", final["log_tail"])

    def test_an_installer_without_byte_counts_reports_none(self):
        manager = rp.InstallManager(self.process)
        manager.start_bundle("rag", "install")
        manager.wait(5)
        status = manager.status()
        self.assertIsNone(status["done_bytes"])
        self.assertIsNone(status["total_bytes"])
        self.assertIn("raw", self.calls[0][0])

    FAKE_TORCH = """
class version: cuda = "13.0"
class cuda: is_available = staticmethod(lambda: True)
class Value:
    def sum(self): return self
    def item(self): return 3
    def all(self): return True
float16 = "float16"
def tensor(*a, **k): return Value()
ones = isfinite = tensor
"""
    FAKE_BNB = """
class nn:
    class Linear4bit:
        def __init__(self, *a, **k): pass
        def to(self, device): return self
        def __call__(self, value):
            print("ran 4-bit")
            %s
            return value
"""

    def verify_cuda(self, home, bitsandbytes):
        stage = home / "stage-test"
        torch = self.layer("torch-cuda", "2.14.0+cu130", stage) / "torch" / "__init__.py"
        torch.write_text(self.FAKE_TORCH)
        # An outdated core left beside it must not take part in the check.
        old = self.layer("torch-ml", "2.0.0+cpu", home)
        (old / "bitsandbytes.py").write_text("raise RuntimeError('outdated layer used')")
        (home.parent / "bitsandbytes.py").write_text(bitsandbytes)
        # -S hides this checkout's own bitsandbytes, so only the fake one can be found.
        argv = bundles.verify_command(stage, {"torch-cuda": ["torch==2.14.0+cu130"]})
        return subprocess.run([argv[0], "-S", *argv[1:]], capture_output=True, text=True, timeout=30)

    def test_acceleration_check_runs_a_four_bit_layer(self):
        result = self.verify_cuda(self.home / "good" / "root", self.FAKE_BNB % "")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("ran 4-bit", result.stdout)
        result = self.verify_cuda(self.home / "bad" / "root", self.FAKE_BNB % "raise RuntimeError('no kernel')")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("no kernel", result.stderr)

    def test_verification_in_a_folder_with_spaces_and_accents(self):
        result = self.verify_cuda(self.home / "Données de test" / "root", self.FAKE_BNB % "")
        self.assertEqual(result.returncode, 0, result.stderr)


class BundleApiTests(unittest.IsolatedAsyncioTestCase):
    async def test_authenticated_fixed_actions_only(self):
        import httpx
        from fastapi import FastAPI
        from backend.local_access import LocalAccessMiddleware
        from backend.routes import system

        app = FastAPI()
        app.include_router(system.router)
        transport = httpx.ASGITransport(app=LocalAccessMiddleware(app, "bundle-key"))
        async with httpx.AsyncClient(transport=transport, base_url="http://127.0.0.1") as client:
            path = "/system/bundles/rag/install"
            self.assertEqual((await client.post(path)).status_code, 401)
            client.headers["Authorization"] = "Bearer bundle-key"
            self.assertEqual((await client.post(path, json={"index": "bad"})).status_code, 422)
            self.assertEqual((await client.post("/system/bundles/pip/install")).status_code, 404)
            self.assertEqual((await client.post("/system/bundles/rag/other")).status_code, 404)
            with patch.object(rp.get_manager(), "start_bundle") as start:
                self.assertEqual((await client.post(path, json={})).status_code, 202)
                start.assert_called_once_with("rag", "install")

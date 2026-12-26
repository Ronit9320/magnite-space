import ctypes
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch

PACKAGING = Path(__file__).parents[1]
sys.path.insert(0, str(PACKAGING))
import prepare_vulkan as pv  # noqa: E402


class Case(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def library_folder(self, *names):
        folder = self.root / "built"
        folder.mkdir()
        for name in names:
            (folder / name).write_bytes(name.encode())
        return folder


class LockTests(Case):
    def test_both_platforms_are_pinned_to_one_version(self):
        lock = json.loads((PACKAGING / "vulkan.lock.json").read_text())
        for platform in ("linux", "windows"):
            entry = lock[platform]
            self.assertTrue(entry["url"].startswith("https://sdk.lunarg.com/"))
            self.assertRegex(entry["sha256"], r"^[0-9a-f]{64}$")
            self.assertIn(lock["version"], entry["name"])

    def test_the_library_version_is_the_one_the_package_installs(self):
        requirements = self.root / "requirements.txt"
        requirements.write_text("numpy==1\nllama-cpp-python==0.3.35\n")
        self.assertEqual(pv.llama_requirement(requirements), "llama-cpp-python==0.3.35")
        requirements.write_text("llama-cpp-python>=0.3\n")
        with self.assertRaises(RuntimeError):
            pv.llama_requirement(requirements)


class BuildTests(Case):
    def test_the_processor_flags_are_kept_and_the_cache_is_its_own(self):
        # uv reuses a built wheel whatever its CMake flags were.
        env = pv.build_environment({"PATH": "/bin", "UV_CACHE_DIR": "/shared", "PYTHONPATH": "/x"}, self.root / "sdk")
        import prepare_runtime
        for flag in prepare_runtime.PROCESSOR_CMAKE_ARGS.split():
            self.assertIn(flag, env["CMAKE_ARGS"].split())
        self.assertIn("-DGGML_VULKAN=ON", env["CMAKE_ARGS"].split())
        self.assertNotIn("-DGGML_VULKAN=ON", prepare_runtime.PROCESSOR_CMAKE_ARGS)
        self.assertNotEqual(env["UV_CACHE_DIR"], "/shared")
        self.assertEqual(env["VULKAN_SDK"], str(self.root / "sdk"))
        self.assertTrue(env["PATH"].startswith(str(self.root / "sdk")))
        self.assertNotIn("PYTHONPATH", env)


class StageTests(Case):
    LINUX = [f"lib{stem}{end}" for stem in ("llama", "ggml", "ggml-base", "ggml-cpu", "ggml-vulkan")
             for end in (".so", ".so.0", ".so.0.20.0")] + ["libmtmd.so", "libmtmd.so.SOVERSION"]

    @unittest.skipIf(os.name == "nt", "symbolic links")
    def test_linux_keeps_one_copy_of_each_library(self):
        target = self.root / "llama-vulkan"
        pv.stage_libraries(self.library_folder(*self.LINUX), target, "linux")
        files = sorted(p.name for p in target.iterdir() if not p.is_symlink())
        self.assertEqual(files, ["libggml-base.so.0", "libggml-cpu.so.0", "libggml-vulkan.so.0", "libggml.so.0",
                                 "libllama.so.0", "libmtmd.so"])
        links = {p.name: os.readlink(p) for p in target.iterdir() if p.is_symlink()}
        self.assertEqual(links["libllama.so"], "libllama.so.0")   # the names llama_cpp and the probe open
        self.assertEqual(links["libggml.so"], "libggml.so.0")

    def test_windows_keeps_libraries_and_leaves_link_files(self):
        target = self.root / "llama-vulkan"
        pv.stage_libraries(self.library_folder("llama.dll", "ggml.dll", "ggml-vulkan.dll", "ggml-vulkan.lib"), target, "win32")
        self.assertEqual(sorted(p.name for p in target.iterdir()), ["ggml-vulkan.dll", "ggml.dll", "llama.dll"])

    def test_the_vulkan_loader_is_never_shipped(self):
        for platform, names in (("linux", ["libggml-vulkan.so.0", "libggml.so.0", "libllama.so.0", "libvulkan.so.1"]),
                                ("win32", ["ggml-vulkan.dll", "ggml.dll", "llama.dll", "vulkan-1.dll"])):
            with self.subTest(platform), tempfile.TemporaryDirectory() as folder:
                source = Path(folder) / "from"
                source.mkdir()
                for name in names:
                    (source / name).write_bytes(b"x")
                pv.stage_libraries(source, Path(folder) / "to", platform)
                self.assertFalse([p for p in (Path(folder) / "to").iterdir() if p.name in ("libvulkan.so.1", "vulkan-1.dll")])

    def test_a_build_without_vulkan_is_refused(self):
        with self.assertRaisesRegex(RuntimeError, "Vulkan"):
            pv.stage_libraries(self.library_folder("libllama.so.0", "libggml.so.0"), self.root / "out", "linux")

    def test_an_older_folder_is_replaced(self):
        target = self.root / "llama-vulkan"
        target.mkdir()
        (target / "stale.dll").write_bytes(b"old")
        pv.stage_libraries(self.library_folder("llama.dll", "ggml.dll", "ggml-vulkan.dll"), target, "win32")
        self.assertFalse((target / "stale.dll").exists())


class SearchPathTests(Case):
    @unittest.skipUnless(sys.platform == "linux" and shutil.which("cc") and shutil.which("readelf"), "needs a Linux compiler")
    def test_libraries_look_only_beside_themselves(self):
        # CMake records the SDK's folder; on a user's computer the loader must come from their driver alone.
        source = self.root / "x.c"
        source.write_text("int x(void) { return 7; }\n")
        library = self.root / "libx.so"
        subprocess.run(["cc", "-shared", "-fPIC", str(source), "-o", str(library),
                        "-Wl,--enable-new-dtags,-rpath,$ORIGIN:/build/machine/sdk/lib"], check=True)
        size = library.stat().st_size
        pv.keep_origin_only(library)
        dynamic = subprocess.run(["readelf", "-d", str(library)], capture_output=True, text=True, check=True).stdout
        self.assertIn("[$ORIGIN]", dynamic)
        self.assertNotIn(b"/build/machine", library.read_bytes())
        self.assertEqual(library.stat().st_size, size)
        self.assertEqual(ctypes.CDLL(str(library)).x(), 7)


class SdkTests(Case):
    def test_only_the_needed_linux_parts_are_unpacked(self):
        archive = self.root / "sdk.tar.xz"
        with tarfile.open(archive, "w:xz") as tar:
            for name in ("1.4/x86_64/bin/glslc", "1.4/x86_64/bin/vkcube", "1.4/x86_64/include/vulkan/vulkan.h",
                         "1.4/x86_64/lib/VulkanLoader/lib/libvulkan.so.1", "1.4/x86_64/lib/libshaderc.a", "1.4/source/big.c",
                         "1.4/x86_64/share/cmake/SPIRV-Headers/SPIRV-HeadersConfig.cmake"):
                info = tarfile.TarInfo(name)
                info.size = 1
                tar.addfile(info, io.BytesIO(b"x"))
        sdk = pv.unpack_linux(archive, self.root / "sdk")
        found = sorted(str(p.relative_to(sdk)) for p in sdk.rglob("*") if p.is_file())
        self.assertEqual(found, ["bin/glslc", "include/vulkan/vulkan.h", "lib/libvulkan.so.1",
                                 "share/cmake/SPIRV-Headers/SPIRV-HeadersConfig.cmake"])

    def test_macos_has_no_vulkan_set(self):
        with patch.object(pv.sys, "platform", "darwin"), patch.object(pv, "ensure_sdk") as sdk:
            self.assertIsNone(pv.prepare_vulkan(self.root, self.root / "python", self.root / "requirements.txt"))
        sdk.assert_not_called()


if __name__ == "__main__":
    unittest.main()

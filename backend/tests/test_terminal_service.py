"""Exercise the advertised backend through real loopback requests in disposable homes."""
import asyncio
from contextlib import contextmanager, suppress
import json
import os
import re
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import Mock, patch

import httpx
import psutil

from backend._version import RELEASE_VERSION
from backend.local_access import LocalAccessMiddleware
from backend.maintenance import UpdateGate


class ServiceTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name) / "data"
        self.path = self.home / "run/backend.json"
        self.command = [sys.executable, "-m", "backend.main", "--home", str(self.home)]

    @contextmanager
    def launch(self, mode, *, timeout=60, discovery=True):
        # On Windows the venv executable can be a redirector which waits for
        # the real interpreter. Only accept a PID in this launch's process tree.
        logfile = self.home.parent / "startup.log"
        with logfile.open("w+b") as log:
            proc = subprocess.Popen([*self.command, "--" + mode], stdout=log, stderr=log,
                                    env=dict(os.environ, MAGNITE_API_TOKEN="desktop-test"))
            launcher = psutil.Process(proc.pid)
            published = None
            try:
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline and proc.poll() is None:
                    if not discovery:
                        match = re.search(rb"backend starting on (http://127\.0\.0\.1:\d+)\s",
                                          logfile.read_bytes())
                        if match:
                            yield proc, launcher, {"url": match[1].decode()}, log
                            return
                    elif self.path.exists():
                        record = json.loads(self.path.read_text())
                        published = record["pid"]
                        if published == proc.pid:
                            owner = launcher
                        else:
                            owner = next((child for child in launcher.children(recursive=True)
                                          if child.pid == published), None)
                        if owner is not None:
                            yield proc, owner, record, log
                            return
                    time.sleep(.05)
                # Report startup milestones, never raw environment or credential data.
                log.seek(0)
                output = log.read().decode(errors="replace")
                milestones = re.findall(
                    r"^(?:INFO: +(?:Started server process \[\d+\]|Waiting for application startup\.|"
                    r"Application startup complete\.)|Magnite Space backend starting on http://127\.0\.0\.1:\d+|"
                    r"\[magnite\] data folder (?=.* is in use by another Magnite backend)|"
                    r"[a-zA-Z]+Error:|ERROR: +Application startup failed)", output, re.MULTILINE)
                summary = "\n".join(milestones[-10:]) or "no startup milestones"
                self.fail(f"{mode} failed to publish, exit {proc.poll()}, launcher PID {proc.pid}, "
                          f"record PID {published}, startup log: {summary}")
            finally:
                # Reap before the next subtest opens this home, even on timeout.
                if proc.poll() is None:
                    with suppress(psutil.NoSuchProcess):
                        for child in reversed(launcher.children(recursive=True)):
                            with suppress(psutil.NoSuchProcess):
                                child.kill()
                    proc.kill()
                proc.wait(10)

    @unittest.skipUnless(os.name == "nt", "Windows ACLs")
    def test_python_temp_directory_is_a_safe_parent_but_not_a_private_endpoint(self):
        from backend import endpoint_windows
        # Python 3.12.4+ grants SYSTEM, Administrators and OWNER RIGHTS access.
        endpoint_windows.check(self.home.parent, private=False, ancestor=True)
        with self.assertRaises(PermissionError):
            endpoint_windows.check(self.home.parent, private=True)

    @unittest.skipUnless(os.name == "nt", "Windows ACLs")
    def test_new_windows_home_is_private_and_existing_home_is_preserved(self):
        from backend import endpoint, endpoint_windows
        with patch.object(endpoint_windows, "mkdir", wraps=endpoint_windows.mkdir) as create:
            endpoint.check_home(self.home)
            create.assert_called_once_with(self.home, inherit=True)
            endpoint.check_home(self.home)
            self.assertEqual(create.call_count, 1)
        endpoint_windows.check(self.home, private=True, inherit=True)

    def assert_desktop_only(self):
        with self.launch("desktop", discovery=False) as (proc, _, record, log):
            self.assertFalse(self.path.exists())
            with httpx.Client(base_url=record["url"], trust_env=False) as client:
                self.assertEqual(client.get("/health").status_code, 401)
                client.headers["Authorization"] = "Bearer desktop-test"
                self.assertEqual(client.get("/health").status_code, 200)
                self.assertEqual(client.post("/_desktop/shutdown").status_code, 200)
            self.assertEqual(proc.wait(20), 0)
            log.seek(0)
            output = log.read()
            self.assertFalse(b"desktop-test" in output)
            self.assertIn(b"terminal discovery disabled", output)
        result = subprocess.run([*self.command, "--serve"], capture_output=True, timeout=60)
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse(self.path.exists())

    @unittest.skipUnless(os.name == "posix", "POSIX permissions")
    def test_desktop_group_writable(self):
        self.home.mkdir()
        self.home.chmod(0o775)
        self.assert_desktop_only()

    @unittest.skipUnless(os.name == "posix", "POSIX links")
    def test_desktop_link(self):
        target = self.home.with_name("target")
        target.mkdir(mode=0o700)
        self.home.symlink_to(target)
        self.assert_desktop_only()
        self.home /= "child"
        self.path = self.home / "run/backend.json"
        self.command[-1] = str(self.home)
        self.assert_desktop_only()

    @unittest.skipUnless(os.name == "nt", "Windows inherited permissions")
    def test_desktop_inherited_write_grant(self):
        from backend import endpoint_windows

        parent = self.home.parent / "volume"
        parent.mkdir()
        # LOCAL SERVICE resolves on Windows runners regardless of language.
        # Grant only add-file access to child directories in this disposable tree.
        subprocess.run(["icacls", str(parent), "/grant", "*S-1-5-19:(CI)(IO)(WD)"], check=True)
        endpoint_windows.check(parent, private=False, ancestor=True)
        self.home = parent / "existing"
        self.home.mkdir()
        with self.assertRaises(PermissionError):
            endpoint_windows.check(self.home, private=False)
        self.path = self.home / "run/backend.json"
        self.command[-1] = str(self.home)
        self.assert_desktop_only()

    def test_desktop_network_home(self):
        self.command = [sys.executable, "-c", "from backend import endpoint, main; "
                        "endpoint._network_home = lambda home: True; main.main()", "--home", str(self.home)]
        self.assert_desktop_only()

    def test_authenticated_stop(self):
        for mode in ("desktop", "serve"):
            with self.subTest(mode=mode), self.launch(mode) as (proc, owner, record, log):
                self.assertEqual(record["pid"], owner.pid)
                self.assertEqual(set(record), {"url", "token", "pid", "version", "mode"})
                self.assertEqual(record["mode"], mode)
                self.assertEqual(record["version"], RELEASE_VERSION)
                self.assertRegex(record["url"], r"^http://127\.0\.0\.1:[1-9]\d*$")
                self.assertEqual(record["token"] == "desktop-test", mode == "desktop")
                if os.name == "posix":
                    self.assertEqual(self.path.stat().st_mode & 0o777, 0o600)
                    self.assertEqual(self.path.parent.stat().st_mode & 0o777, 0o700)
                else:
                    from backend import endpoint_windows
                    endpoint_windows.check(self.path.parent, private=True)
                    endpoint_windows.check(self.path, private=True)
                with httpx.Client(base_url=record["url"], trust_env=False) as client:
                    self.assertEqual(client.get("/health").status_code, 401)
                    self.assertEqual(client.post("/_terminal/stop").status_code, 401)
                    client.headers["Authorization"] = "Bearer " + record["token"]
                    self.assertEqual(client.get("/inference/status").status_code, 200)
                    self.assertEqual(client.get("/health").status_code, 200)
                    if mode == "desktop":
                        self.assertEqual(client.post("/_terminal/stop").status_code, 403)
                        self.assertEqual(client.post("/_desktop/shutdown").status_code, 200)
                    else:
                        self.assertEqual(client.post("/_desktop/shutdown").status_code, 403)
                        second = subprocess.run([*self.command, "--serve"], timeout=60, capture_output=True)
                        self.assertEqual(second.returncode, 75)
                        self.assertTrue(json.loads(self.path.read_text()) == record)
                        self.assertEqual(client.post("/_terminal/stop").status_code, 200)
                self.assertEqual(proc.wait(20), 0)
                self.assertFalse(self.path.exists())
                log.seek(0)
                self.assertFalse(record["token"].encode() in log.read())

    def test_no_publication_on_failure(self):
        import socket
        env = os.environ.copy()
        env.pop("MAGNITE_API_TOKEN", None)
        with socket.socket() as bound:
            bound.bind(("127.0.0.1", 0))
            bound.listen()
            for args in (["--desktop"], ["--serve", "--port", str(bound.getsockname()[1])]):
                result = subprocess.run(self.command + args, env=env, capture_output=True, timeout=60)
                self.assertNotEqual(result.returncode, 0)
                self.assertFalse(self.path.exists())

    def test_failed_lifespan_never_publishes(self):
        code = """
from pathlib import Path
import sys
from backend import main
async def fail():
    assert not (Path(sys.argv[-1]) / "run/backend.json").exists()
    raise RuntimeError("synthetic startup failure")
main.app.router.on_startup.insert(0, fail)
main.main()
"""
        result = subprocess.run([sys.executable, "-c", code, "--serve", "--home", str(self.home)],
                                capture_output=True, timeout=60)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(b"synthetic startup failure", result.stderr)
        self.assertFalse(self.path.exists())

    def test_network_home_warning(self):
        from backend import endpoint
        with patch.object(endpoint, "_network_home", return_value=True), patch("sys.stderr") as stderr:
            with self.assertRaises(PermissionError):
                endpoint.publish(self.home, {})
            self.assertIn("network-backed", str(stderr.write.call_args_list))
            self.assertFalse(self.path.exists())

    @unittest.skipUnless(os.name == "posix", "POSIX reparenting")
    def test_parent_lifetime(self):
        launcher = ("import subprocess, sys, time; "
                    "child = subprocess.Popen(sys.argv[1:]); print(child.pid, flush=True); time.sleep(120)")
        for mode in ("desktop", "standalone", "serve"):
            with self.subTest(mode=mode), tempfile.TemporaryFile() as log:
                flags = [] if mode == "standalone" else ["--" + mode]
                parent = subprocess.Popen([sys.executable, "-c", launcher, *self.command, *flags],
                                          env=dict(os.environ, MAGNITE_API_TOKEN="test"),
                                          stdout=subprocess.PIPE, stderr=log, text=True)
                child = psutil.Process(int(parent.stdout.readline()))
                def running():
                    return child.is_running() and child.status() != psutil.STATUS_ZOMBIE
                try:
                    deadline = time.monotonic() + 60
                    while running() and time.monotonic() < deadline:
                        if b"starting on http" in os.pread(log.fileno(), 65536, 0):
                            break
                        time.sleep(.1)
                    else:
                        self.fail("backend did not become ready")
                    self.assertEqual(self.path.exists(), mode != "standalone")
                    parent.kill()
                    parent.wait(5)
                    if mode == "serve":
                        time.sleep(1.5)
                        record = json.loads(self.path.read_text())
                        with httpx.Client(base_url=record["url"], trust_env=False,
                                          headers={"Authorization": "Bearer " + record["token"]}) as client:
                            self.assertEqual(client.get("/inference/status").status_code, 200)
                            self.assertEqual(client.post("/_terminal/stop").status_code, 200)
                    deadline = time.monotonic() + 20
                    while running() and time.monotonic() < deadline:
                        time.sleep(.1)
                    self.assertFalse(running())
                    self.assertFalse(self.path.exists())
                finally:
                    parent.kill()
                    parent.wait(5)
                    parent.stdout.close()
                    if running():
                        child.kill()

    @unittest.skipUnless(os.name == "posix", "POSIX graceful termination")
    def test_sigterm_cleans_up(self):
        with self.launch("serve") as (proc, owner, _, _):
            owner.terminate()
            proc.wait(20)
            self.assertFalse(self.path.exists())

    def test_crash_rotation(self):
        with self.launch("serve") as (proc, owner, first, _):
            owner.kill()
            proc.wait(10)
        with self.launch("serve") as (_, _, current, _):
            self.assertFalse(first["token"] == current["token"])
            from backend import endpoint
            endpoint.cleanup(self.path, first["pid"], first["token"])
            self.assertTrue(self.path.exists())
            with httpx.Client(base_url=current["url"], trust_env=False) as client:
                self.assertEqual(client.get("/health", headers={
                    "Authorization": "Bearer " + first["token"]}).status_code, 401)

    def test_launch_failure_reports_startup_without_secrets(self):
        self.command = [sys.executable, "-c", "print('RuntimeError: desktop-test'); raise SystemExit(75)"]
        with self.assertRaisesRegex(AssertionError, "exit 75, .*record PID None, startup log: RuntimeError:") as error:
            with self.launch("serve"):
                self.fail("unexpected startup")
        self.assertNotIn("desktop-test", str(error.exception))

    def test_redirector_and_failed_launch_release_home(self):
        # Reproduce the Windows venv process layout on every platform.
        wrapper = "import subprocess,sys; sys.exit(subprocess.call(sys.argv[1:]))"
        self.command = [sys.executable, "-c", wrapper, *self.command]
        with self.launch("desktop") as (proc, owner, record, _):
            self.assertNotEqual(proc.pid, owner.pid)
            self.assertEqual(record["pid"], owner.pid)
            # Leave without a shutdown request, as on a failed assertion.
        with self.launch("serve") as (proc, owner, current, _):
            self.assertNotEqual(record["pid"], current["pid"])
            owner.kill()
            proc.wait(10)

    @unittest.skipUnless(os.name == "posix", "POSIX permissions")
    def test_unsafe_publication(self):
        from backend import endpoint
        self.home.mkdir(mode=0o700)
        alias = self.home / "alias"
        alias.symlink_to(self.home)
        with self.assertRaises(OSError):
            endpoint.publish(alias / "nested", {})
        run = self.path.parent
        run.symlink_to(self.home)
        with self.assertRaises(OSError):
            endpoint.publish(self.home, {})
        run.unlink()
        run.mkdir()
        run.chmod(0o755)
        with self.assertRaises(OSError):
            endpoint.publish(self.home, {})
        run.chmod(0o700)
        self.path.symlink_to(self.home / "target")
        with self.assertRaises(OSError):
            endpoint.publish(self.home, {})
        self.assertFalse((self.home / "target").exists())


class StopTests(unittest.IsolatedAsyncioTestCase):
    async def test_busy_and_resume(self):
        started, release = asyncio.Event(), asyncio.Event()
        async def stream(scope, receive, send):
            started.set()
            await release.wait()
            await UpdateGate.respond(send, 200, "done")
        gate = UpdateGate(stream)
        stop = Mock()
        app = LocalAccessMiddleware(gate, "test", shutdown=stop, mode="serve")
        async with httpx.AsyncClient(transport=httpx.ASGITransport(app=app), base_url="http://127.0.0.1",
                                     headers={"Authorization": "Bearer test"}) as client:
            request = asyncio.create_task(client.get("/stream"))
            await started.wait()
            self.assertEqual((await client.post("/_terminal/stop")).status_code, 409)
            release.set()
            await request
            with patch("backend.routes.training._get_manager") as training:
                training.return_value.list.return_value = [Mock(status="queued")]
                self.assertEqual((await client.post("/_terminal/stop")).status_code, 409)
            with patch("backend.routes.training._get_manager") as training, \
                    patch("backend.routes.models._get_registry") as registry, \
                    patch("backend.routes.training._hub_datasets") as datasets, \
                    patch("backend.runtime_packages.get_manager") as packages:
                training.return_value.list.return_value = []
                packages.return_value.status.return_value = {"state": "running"}
                registry.return_value.has_active_pulls.return_value = False
                self.assertEqual((await client.post("/_terminal/stop")).status_code, 409)
                packages.return_value.status.return_value = {"state": "idle"}
                registry.return_value.has_active_pulls.return_value = True
                self.assertEqual((await client.post("/_terminal/stop")).status_code, 409)
                registry.return_value.has_active_pulls.return_value = False
                datasets.jobs.return_value = [{"state": "running"}]
                self.assertEqual((await client.post("/_terminal/stop")).status_code, 409)
            stop.assert_not_called()
            with patch.object(gate, "background_busy", return_value=""):
                self.assertEqual((await client.post("/_terminal/stop")).status_code, 200)
            stop.assert_called_once()
            self.assertEqual((await client.post("/updates/resume")).status_code, 503)
            self.assertEqual((await client.get("/models")).status_code, 503)

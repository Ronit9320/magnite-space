"""Exercise installed console scripts with no source paths or model downloads."""

import json
import os
import shutil
import socket
import subprocess
import sysconfig
import tempfile
import time
import unittest
from contextlib import suppress
from pathlib import Path
from unittest.mock import patch

import httpx
import psutil
from backend.paths import app_home
from magnite_terminal.service import home_path


class DiscoveryTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name).resolve() / "test home"
        self.path = self.home / "run/backend.json"
        scripts = sysconfig.get_path("scripts")
        self.cli = shutil.which("magnite", path=scripts)
        self.backend = shutil.which("magnite-backend", path=scripts)
        self.assertTrue(self.cli and self.backend)
        self.env = {
            **os.environ,
            "MAGNITE_HOME": str(self.home),
            "HF_HUB_OFFLINE": "1",
            "PATH": scripts + os.pathsep + os.environ["PATH"],
        }
        self.env.pop("PYTHONPATH", None)

    def test_paths(self):
        with patch.dict(os.environ):
            os.environ.pop("MAGNITE_HOME", None)
            self.assertEqual(home_path(), Path(app_home()).absolute())
            os.environ["MAGNITE_HOME"] = str(self.home)
            self.assertEqual(home_path(), Path(app_home()).absolute())
            self.assertEqual(home_path(self.home.parent), self.home.parent)

    def cleanup_owner(self, proc, launcher):
        if proc.poll() is None:
            with suppress(psutil.NoSuchProcess):
                children = launcher.children(recursive=True)
                for child in reversed(children):
                    with suppress(psutil.NoSuchProcess):
                        child.kill()
                psutil.wait_procs(children, timeout=5)
            proc.kill()
        proc.wait(10)

    def start(self, mode):
        command = (
            [self.cli, "serve"] if mode == "serve" else [self.backend, "--desktop"]
        )
        proc = subprocess.Popen(
            [*command, "--home", str(self.home)],
            cwd=self.home.parent,
            env={**self.env, "MAGNITE_API_TOKEN": "test-desktop-private"},
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        launcher = psutil.Process(proc.pid)
        self.addCleanup(self.cleanup_owner, proc, launcher)
        deadline = time.monotonic() + 60
        while time.monotonic() < deadline and proc.poll() is None:
            if self.path.exists():
                self.record = json.loads(self.path.read_text())
                self.assertIn(
                    self.record["pid"],
                    [proc.pid, *(p.pid for p in launcher.children(recursive=True))],
                )
                return proc
            time.sleep(0.05)
        self.fail(f"{mode} failed to publish, launcher exit {proc.poll()}")

    def command(self, name, expected=0):
        # Attachment must work without an installed backend on the client's PATH.
        result = subprocess.run(
            [self.cli, name, "--json"],
            cwd=self.home.parent,
            env={**self.env, "PATH": ""},
            timeout=60,
            capture_output=True,
            check=False,
        )
        self.assertFalse(self.record["token"].encode() in result.stderr + result.stdout)
        self.assertEqual(result.returncode, expected)
        self.assertFalse(result.stdout if expected else result.stderr)
        return json.loads(result.stderr if expected else result.stdout)[
            "error" if expected else "data"
        ]

    def test_serve(self):
        self.env["PATH"] = ""
        proc = self.start("serve")
        self.assertEqual(self.command("status")["mode"], "serve")
        doctor = self.command("doctor")
        self.assertTrue(doctor["local"]["backend_executable"])
        self.assertEqual(doctor["health"]["status"], "ok")
        self.assertIn("offload", doctor["gpu"]["build"])
        self.assertIn("llama.cpp", doctor["info"]["engines"])
        self.assertIn("training_ready", doctor["training"])
        second = subprocess.run(
            [self.cli, "serve"],
            env=self.env,
            timeout=60,
            cwd=self.home.parent,
            capture_output=True,
            check=False,
        )
        self.assertEqual(second.returncode, 75)
        self.assertTrue(json.loads(self.path.read_text()) == self.record)
        # Hold a read-only estimate open. 100 Continue proves the request entered UpdateGate.
        port = int(self.record["url"].rsplit(":", 1)[1])
        with socket.create_connection(("127.0.0.1", port), timeout=10) as stream:
            stream.sendall(
                (
                    "POST /training/estimate HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                    f"Authorization: Bearer {self.record['token']}\r\n"
                    "Expect: 100-continue\r\nContent-Type: application/json\r\n"
                    "Content-Length: 2\r\nConnection: close\r\n\r\n"
                ).encode()
            )
            with stream.makefile("rb") as reader:
                self.assertIn(b"100 Continue", reader.readline())
                self.assertEqual(self.command("stop", 6)["code"], "busy")
                stream.sendall(b"{}")
                reader.read()
        self.assertEqual(self.command("stop")["status"], "stopping")
        self.assertEqual(proc.wait(30), 0)
        self.assertFalse(self.path.exists())

    def test_desktop(self):
        proc = self.start("desktop")
        self.assertEqual(self.command("status")["mode"], "desktop")
        self.assertEqual(self.command("stop", 5)["code"], "desktop_owner")
        with httpx.Client(base_url=self.record["url"], trust_env=False) as client:
            self.assertEqual(client.get("/health").status_code, 401)
            client.headers["Authorization"] = "Bearer " + self.record["token"]
            self.assertEqual(client.post("/_desktop/shutdown").status_code, 200)
        self.assertEqual(proc.wait(30), 0)
        self.assertFalse(self.path.exists())

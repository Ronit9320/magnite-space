import contextlib
import io
import json
import os
import tempfile
import threading
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from unittest.mock import patch

from magnite_terminal.cli import main

SECRET = "private-launch-credential"


def invoke(*args):
    with contextlib.redirect_stdout(io.StringIO()) as out, contextlib.redirect_stderr(io.StringIO()) as err:
        code = main(list(args))
    if any(s in out.getvalue() + err.getvalue() for s in (SECRET, "new-token")):
        raise AssertionError("credential exposed")
    return code, out.getvalue(), err.getvalue()


class OfflineTests(unittest.TestCase):
    def test_implicit_working_directory_is_not_a_launcher(self):
        with (
            tempfile.TemporaryDirectory() as tmp,
            patch.dict(os.environ, PATH="."),
            patch("sysconfig.get_path", return_value=str(Path(tmp) / "empty")),
        ):
            previous = os.getcwd()
            try:
                os.chdir(tmp)
                launcher = Path("magnite-backend.exe" if os.name == "nt" else "magnite-backend")
                launcher.touch(mode=0o700)
                error = json.loads(invoke("doctor", "--json", "--home", tmp)[2])["error"]
                self.assertFalse(error["local"]["backend_executable"])
            finally:
                os.chdir(previous)

    def test_launcher_requires_exact_executable(self):
        from magnite_terminal.service import backend_executable

        with patch("shutil.which", side_effect=lambda path: path + ".cmd"):
            self.assertIsNone(backend_executable())

    def test_version_json(self):
        code, out, err = invoke("version", "--json")
        self.assertEqual(code, 0, err)
        self.assertEqual(json.loads(out), {"version": 1, "data": {"version": "0.1.0"}})

    def test_offline(self):
        with tempfile.TemporaryDirectory() as tmp:
            home = str(Path(tmp) / "missing")
            for name in ("status", "doctor", "stop"):
                code, out, err = invoke(name, "--home", home, "--json")
                self.assertEqual((code, out), (4, ""))
                error = json.loads(err)["error"]
                self.assertIn("Open Magnite or start magnite serve for this data folder.", error["message"])
                if name == "doctor":
                    self.assertIn("python", error["local"])
                    self.assertIn("unknown", error["message"])
            self.assertFalse(Path(home).exists())
            with patch("shutil.which", return_value=None):
                self.assertEqual(invoke("serve", "--home", home)[0], 3)

    def test_safe_output_and_usage(self):
        from magnite_terminal.output import safe_text

        self.assertEqual(safe_text("A\x1b\x07\x85\rB\n\t"), "AB\n\t")
        self.assertNotIn("sensitive", safe_text("Bearer sensitive"))
        code, out, err = invoke("status", "--json", "--typo")
        self.assertEqual((code, out), (2, ""))
        self.assertEqual(json.loads(err)["error"]["code"], "usage")
        with patch("magnite_terminal.commands.version.run", side_effect=KeyboardInterrupt):
            self.assertEqual(invoke("version")[0], 130)


# Windows private DACLs are exercised through the actual publisher in the paired suite.
@unittest.skipUnless(os.name == "posix", "POSIX endpoint fixtures")
class EndpointTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name).resolve()
        self.path = self.home / "run/backend.json"
        self.path.parent.mkdir(mode=0o700)
        self.path.touch(mode=0o600)
        self.calls = []
        self.status = {
            "engine": None,
            "backend_available": True,
            "loaded_model": "a\x1b]b\x07" + SECRET,
            "location": {"kind": "server", "name": "lab", "encrypted": True, "extra": 7},
        }
        self.responses = {"/inference/status": (200, self.status), "/_terminal/stop": (200, {"detail": "ok"})}
        self.rotate = False
        test = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):
                test.calls.append((self.command, self.path))
                code, data = test.responses.get(self.path, (404, {}))
                if self.headers.get("Authorization") != "Bearer " + test.record["token"]:
                    code = 401
                if test.rotate:
                    test.rotate = False
                    test.publish(token="new-token")
                    test.status["loaded_model"] += "new-token"
                if self.path == "/training/telemetry" and code == 410:
                    test.path.unlink()
                if code == 0:
                    return
                self.send_response(code)
                if code == 302:
                    self.send_header("Location", "/redirect")
                self.end_headers()
                if code != 204:
                    self.wfile.write(json.dumps(data).encode() if not isinstance(data, bytes) else data)

            do_POST = do_GET

        server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.addCleanup(server.server_close)
        threading.Thread(target=server.serve_forever, args=(0.02,), daemon=True).start()
        self.addCleanup(server.shutdown)
        self.url = f"http://127.0.0.1:{server.server_port}"
        self.record = {"url": self.url, "token": SECRET, "pid": os.getpid(), "version": "v1", "mode": "serve"}
        self.publish()

    def publish(self, **changes):
        self.record.update(changes)
        self.path.write_text(json.dumps(self.record))

    def cli(self, command, *args):
        with patch.dict(os.environ, HTTP_PROXY="http://127.0.0.1:1", NO_PROXY=""):
            return invoke(command, "--home", str(self.home), *args)

    def test_status_and_optional_probes(self):
        for mode in ("desktop", "serve"):
            self.publish(mode=mode)
            self.calls.clear()
            code, out, err = self.cli("status", "--json")
            self.assertEqual(code, 0, err)
            data = json.loads(out)["data"]
            self.assertEqual(data["mode"], mode)
            self.assertNotIn("\x1b", data["loaded_model"])
            self.assertEqual(data["location"], self.status["location"])
            self.assertEqual(self.calls.count(("GET", "/inference/status")), 1)
        code, out, err = self.cli("doctor", "--json")
        self.assertEqual(code, 0, err)
        self.assertIn("gpu", json.loads(out)["data"]["errors"])
        self.assertNotIn(("GET", "/system/huggingface"), self.calls)
        text = self.cli("status")[1]
        self.assertNotIn("\x1b", text)
        self.assertIn("lab", text)

    def test_future_record_fields(self):
        self.publish(extension={"future": "metadata"})
        code, out, err = self.cli("status", "--json")
        self.assertEqual(code, 0, err)
        self.assertNotIn("metadata", out)
        self.publish(pid=str(os.getpid()))
        self.assertEqual(self.cli("status")[0], 5)

    def test_real_values_and_diagnostic_secrets(self):
        path = "/data/hf_models/x.gguf"
        self.status.update(loaded_model=path, engine={"max_tokens": 42, "text": "Bearer example",
                                                      SECRET: [SECRET]})
        data = json.loads(self.cli("status", "--json")[1])["data"]
        self.assertEqual(data["loaded_model"], path)
        self.assertEqual(data["engine"], {"max_tokens": 42, "text": "Bearer example",
                                         "[redacted]": ["[redacted]"]})
        self.assertIn(path, self.cli("status")[1])
        self.responses["/training/telemetry"] = (500, {"detail": "Bearer sensitive hf_private"})
        message = json.loads(self.cli("status", "--json")[1])["data"]["errors"]["device"]
        self.assertEqual(message, "[redacted] [redacted]")

    def test_no_post_replay(self):
        self.responses["/_terminal/stop"] = (0, None)
        code, out, err = self.cli("stop", "--json")
        self.assertEqual((code, out), (4, ""))
        self.assertIn("unknown", json.loads(err)["error"]["message"])
        self.assertEqual(self.calls, [("GET", "/inference/status"), ("POST", "/_terminal/stop")])

    def test_rotation(self):
        self.rotate = True
        self.assertEqual(self.cli("stop")[0], 4)
        self.assertEqual(self.calls, [("GET", "/inference/status")])
        self.rotate = True
        self.record["token"] = SECRET
        self.publish()
        self.assertEqual(self.cli("status")[0], 0)
        self.assertEqual(self.calls.count(("GET", "/inference/status")), 3)

    def test_stop_and_errors(self):
        self.publish(mode="desktop")
        self.assertEqual(self.cli("stop")[0], 5)
        self.assertNotIn(("POST", "/_terminal/stop"), self.calls)
        self.publish(mode="serve")
        for http, expected in [(401, 5), (403, 5), (404, 3), (409, 6), (500, 1), (204, 0)]:
            self.responses["/_terminal/stop"] = (http, {"detail": SECRET})
            code, out, err = self.cli("stop", "--json")
            self.assertEqual(code, expected, err)
            self.assertEqual(json.loads(err or out)["version"], 1)

    def test_disappearing_owner(self):
        self.responses["/training/telemetry"] = (410, {})
        self.assertEqual(self.cli("status", "--json")[0], 4)

    def test_probe_timeout(self):
        import httpx

        with patch("httpx.AsyncClient.request", side_effect=httpx.ReadTimeout("delayed")):
            self.assertEqual(self.cli("stop")[0], 4)
        self.assertFalse(self.calls)

    def test_unsafe_ancestry_and_process_mismatch(self):
        self.path.parent.chmod(0o755)
        self.assertEqual(self.cli("stop")[0], 5)
        self.path.parent.chmod(0o700)
        self.publish(pid=os.getppid())
        self.assertIn(self.cli("stop")[0], (4, 5))
        self.publish(pid=os.getpid(), mode="standalone")
        self.assertEqual(self.cli("stop")[0], 5)
        self.assertFalse(self.calls)

    def test_credential_in_endpoint_metadata(self):
        self.publish(version=SECRET)
        self.assertEqual(self.cli("status", "--json")[0], 0)

    def test_rejected_probe(self):
        for http, expected in [(302, 4), (401, 5), (200, 4)]:
            self.calls.clear()
            self.responses["/inference/status"] = (http, b"not json")
            self.assertEqual(self.cli("stop")[0], expected)
            self.assertEqual(self.calls, [("GET", "/inference/status")])

    def test_invalid_record(self):
        for url in (
            "http://localhost:80",
            self.url + "/",
            self.url + "#",
            self.url + "?a",
            "http://127.0.0.1:65536",
            "http://user@127.0.0.1:80",
            "https://127.0.0.1:80",
        ):
            self.publish(url=url)
            self.assertEqual(self.cli("status")[0], 5)
        self.publish(url=self.url, pid=2147483647)
        self.assertEqual(self.cli("status")[0], 4)
        self.publish(pid=os.getpid())
        self.path.chmod(0o644)
        self.assertEqual(self.cli("stop")[0], 5)
        other = self.path.rename(self.home / "other")
        other.chmod(0o600)
        self.path.symlink_to(other)
        self.assertEqual(self.cli("status")[0], 5)
        self.assertEqual(self.calls, [])


class TransportTests(unittest.TestCase):
    def test_segments_and_runtime(self):
        import httpx

        from magnite_terminal.client import response_data, segment
        from magnite_terminal.output import Failure

        self.assertEqual(segment("local:a b"), "local%3Aa%20b")
        for value in ("..", "a/b", "a\\b", ""):
            with self.assertRaises(Failure):
                segment(value)
        with self.assertRaises(Failure) as raised:
            response_data(httpx.Response(409, headers={"X-Magnite-Runtime": "graphics"}, text=SECRET), SECRET)
        self.assertEqual(raised.exception.code, "runtime_required")
        self.assertNotIn(SECRET, str(raised.exception))

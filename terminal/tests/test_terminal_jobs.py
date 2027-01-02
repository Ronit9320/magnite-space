import io
import json
import tempfile
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest.mock import AsyncMock, patch

import httpx
from resource_cli import ResourceCLI

from magnite_terminal.cli import main

JOB = {
    "id": "j",
    "status": "queued",
    "base_model": "local:a",
    "dataset_id": "d",
    "name": "trial",
    "created_at": "2026-01-01",
    "message": "Bearer private",
}
START = ("POST", "/training/start")
EST = ("POST", "/training/estimate")
STATUS = ("GET", "/training/status/j")


class JobsTests(ResourceCLI):
    group = "train"

    def setUp(self):
        super().setUp()
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = Path(folder.name) / "config"
        self.path.write_text(
            "version: 1\nbase_model: A\ndataset_id: d\noptions: {name: trial, quantization: 4bit}"
        )
        self.args = ["--config", str(self.path)]
        self.status["training_guards"] = True
        self.model = {
            "id": "local:a",
            "name": "A",
            "ref": "org/A",
            "source": "local",
            "status": "ready",
            "path": "/hf_models",
            "trainable": True,
            "revision": "r",
        }
        self.data = {"id": "d", "rows": 2}
        self.caps = {"training_ready": True, "quantization": True}
        self.responses = {
            ("GET", "/models"): (200, [self.model]),
            ("GET", "/datasets"): (200, [self.data]),
            ("GET", "/training/capabilities"): (200, self.caps),
            EST: (200, {"steps": 6}),
            START: (202, dict(JOB, warnings=["hf_secret", "initial"])),
            ("GET", "/training/jobs"): (200, [JOB]),
        }

    def test_preflight(self):
        for field, changes, code in [
            (self.model, {"missing": True}, 3),
            (self.model, {"trainable": False}, 2),
            (self.model, {"name": "B"}, 3),
            (self.data, {"id": "other"}, 3),
            (self.data, {"missing": True}, 3),
            (self.caps, {"training_ready": False}, 1),
            (self.caps, {"quantization": False}, 1),
            (self.status, {"training_guards": False}, 1),
        ]:
            with patch.dict(field, changes):
                for extra in ([], ["--dry-run"]):
                    self.cli(*self.args, *extra, exit=code)
        self.assertFalse(any(m == "POST" for m, _, _ in self.calls))
        self.assertEqual(self.cli(*self.args, "--dry-run")["steps"], 6)
        self.assertFalse(any(p == START[1] for _, p, _ in self.calls))

    def invoke(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            code = main(list(args))
        for word in ("private", "hf_secret", "dummy-secret", "\\u001b"):
            self.assertNotIn(word, out.getvalue() + err.getvalue())
        return code, out.getvalue(), err.getvalue()

    def test_submit(self):
        self.status["loaded_model"] = "A"
        code, out, err = self.invoke("train", *self.args, "--json")
        self.assertEqual(code, 0, err)
        self.assertIn("memory", err)
        self.assertIn("initial", json.loads(out)["data"]["warnings"])
        estimate, start = [b for m, p, b in self.calls if m == "POST"]
        self.assertEqual(estimate, start)
        self.assertEqual(start["base_model"], "local:a")
        self.assertEqual(start["expected_revision"], "r")
        self.assertNotIn("options", start)

    def test_lost_start(self):
        def lost(body):
            raise httpx.ReadError("dummy-secret")

        self.responses[START] = lost
        error = self.cli(*self.args, exit=4)
        self.assertEqual(error["code"], "unknown_outcome")
        self.assertIn("j", error["message"])
        self.assertEqual(sum(p == START[1] for _, p, _ in self.calls), 1)
        self.assertEqual(self.calls[-1][1], "/training/jobs")

    def test_changed(self):
        def change(body):
            self.model["revision"] = "new"
            return httpx.Response(200, json={})

        self.responses[EST] = change
        self.cli(*self.args, exit=6)
        self.assertFalse(any(p == START[1] for _, p, _ in self.calls))

    def test_watch(self):
        for state in ("done", "cancelled", "error"):
            values = iter(
                [
                    JOB,
                    JOB,
                    dict(JOB, status="running", history=[{"step": 3, "message": "hf_secret"}]),
                    dict(JOB, status=state, error="Bearer private"),
                ]
            )
            self.responses[STATUS] = lambda _, values=values: httpx.Response(200, json=next(values))
            with patch("asyncio.sleep", new_callable=AsyncMock) as sleep:
                code, out, err = self.invoke("jobs", "watch", "j", "--jsonl")
            self.assertEqual(code, int(state != "done"), err)
            self.assertEqual(
                [json.loads(s)["data"]["status"] for s in out.splitlines()], ["queued", "running", state]
            )
            self.assertEqual(sleep.await_count, 3)

    def test_cancel_and_disconnect(self):
        self.group = "jobs"
        self.responses[STATUS] = (200, dict(JOB, status="done"))
        self.responses["POST", "/training/cancel/j"] = (404, {})
        self.assertEqual(self.cli("cancel", "j", exit=6)["code"], "already_finished")
        self.assertEqual(self.cli("status", "j")["status"], "done")
        self.assertEqual(self.cli("list")[0]["id"], "j")
        self.responses[STATUS] = (404, {})
        code, out, err = self.invoke("jobs", "watch", "j", "--jsonl")
        self.assertEqual(code, 3)
        self.assertFalse(out)
        self.assertEqual(json.loads(err)["error"]["code"], "not_found")
        self.calls.clear()
        self.responses[STATUS] = (200, JOB)
        with patch("asyncio.sleep", side_effect=KeyboardInterrupt):
            self.assertEqual(self.invoke("jobs", "watch", "j")[0], 130)
        self.assertFalse(any(m == "POST" for m, _, _ in self.calls))

    def test_uncertain_receipt(self):
        for status, data in [(200, JOB), (202, {}), (202, dict(JOB, dataset_id="other"))]:
            with self.subTest(data=data):
                self.responses[START] = (status, data)
                self.cli(*self.args, exit=4)

    def test_desktop_warning_before_start(self):
        def accept(body):
            import sys

            self.assertIn("Closing Magnite", sys.stderr.getvalue())
            return httpx.Response(202, json=JOB)

        self.responses[START] = accept
        from magnite_terminal import client

        client.discover.return_value["mode"] = "desktop"
        self.assertEqual(self.invoke("train", *self.args)[0], 0)

    def test_watch_does_not_follow_a_replacement_owner(self):
        from magnite_terminal import client

        initial = client.discover.return_value.copy()
        replacement = {**initial, "token": "replacement-private"}
        self.responses[STATUS] = (200, JOB)

        def rotate(_):
            client.discover.return_value = replacement

        with patch("asyncio.sleep", side_effect=rotate):
            # The replacement must never receive the previous owner's job ID.
            def status(_):
                return httpx.Response(
                    200, json=JOB if client.discover.return_value == initial else dict(JOB, status="done")
                )

            self.responses[STATUS] = status
            code, out, err = self.invoke("jobs", "watch", "j", "--jsonl")
        self.assertEqual(code, 4)
        self.assertEqual(len(out.splitlines()), 1)
        self.assertEqual(json.loads(err)["error"]["code"], "rotated")

    def test_failed_watch_has_error_channel(self):
        self.responses[STATUS] = (200, dict(JOB, status="error", error="failed"))
        code, out, err = self.invoke("jobs", "watch", "j", "--jsonl")
        self.assertEqual(code, 1)
        self.assertEqual(json.loads(out)["data"]["status"], "error")
        self.assertEqual(json.loads(err)["error"]["code"], "job_error")

    def test_config_error_before_attachment(self):
        from magnite_terminal import client

        self.path.write_text("version: 1\nbase_model: A\ndataset_id: d\noptions: {rank: true}")
        error = self.cli(*self.args, exit=2)
        self.assertIn("rank", error["message"])
        client.discover.assert_not_called()

    def test_history_and_config_redaction(self):
        self.group = "jobs"
        self.responses[STATUS] = (
            200,
            dict(
                JOB,
                config={"name": "hf_valid", "max_tokens": 8},
                history=[
                    {
                        "step": 3,
                        "error": "Bearer private",
                        "warnings": ["hf_secret"],
                        "message": "dummy-secret\x1b",
                    }
                ],
            ),
        )
        result = self.cli("status", "j")
        self.assertEqual(result["config"], {"name": "hf_valid", "max_tokens": 8})
        for secret in ("private", "hf_secret", "dummy-secret"):
            self.assertNotIn(secret, str(result))

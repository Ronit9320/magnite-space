import tempfile
from pathlib import Path

import httpx
from resource_cli import ResourceCLI


class DatasetTests(ResourceCLI):
    group = "datasets"

    def setUp(self):
        super().setUp()
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name).resolve() / "support.csv"
        self.path.write_text("question,answer\nWhy?,Because.\n")
        self.preview = {
            "format": "csv",
            "needs_mapping": True,
            "columns": ["question", "answer"],
            "error": "",
            "samples": [],
            "skipped": 0,
        }
        self.responses["POST", "/datasets/inspect"] = (200, self.preview)
        self.flags = ("--prompt-column", "question", "--response-column", "answer")
        self.row = {
            "messages": [{"role": "user", "content": "Why?"}, {"role": "assistant", "content": "Because."}]
        }

    def test_preview_before_ingest(self):
        self.cli("import", str(self.path), exit=2)
        self.assertEqual(self.calls[-1][1], "/datasets/inspect")
        self.preview.update(samples=[self.row], skipped=1)
        self.cli("inspect", str(self.path), *self.flags)
        self.assertNotIn("/datasets/ingest", [p for _, p, _ in self.calls])
        self.responses["POST", "/datasets/ingest"] = (201, {"id": "d", "rows": 1, "skipped": 2})
        data = self.cli("import", str(self.path), *self.flags)
        self.assertEqual(data["skipped"], 2)
        body = {
            "path": str(self.path),
            "mapping": {"kind": "prompt_response", "prompt": "question", "response": "answer"},
        }
        self.assertEqual(
            self.calls[-2:], [("POST", "/datasets/inspect", body), ("POST", "/datasets/ingest", body)]
        )

    def test_invalid_combinations(self):
        for flags in (
            ("--system-column", "a"),
            ("--prompt-column", "q"),
            ("--text-column", ""),
            ("--messages-column", "a", "--text-column", "b"),
            ("--text-column", "a" * 201),
            (*self.flags, "--messages-column", "m"),
        ):
            self.cli("import", str(self.path), *flags, exit=2)
        self.assertTrue(all(m == "GET" for m, _, _ in self.calls))

    def test_error_empty_and_plain_text(self):
        self.preview.update(error="bad column", samples=[self.row])
        self.cli("import", str(self.path), *self.flags, exit=2)
        self.preview.update(error="", samples=[], needs_mapping=False)
        self.cli("import", str(self.path), exit=2)
        self.preview.update(format="text", samples=[{"text": "\x1b]52;dummy-secret\x07"}])
        self.cli("inspect", str(self.path), "--text-column", "text")
        self.cli("import", str(self.path), "--text-column", "bad", exit=2)
        self.cli("import", str(self.path), *self.flags, exit=2)

    def test_preview_and_in_use(self):
        record = {"id": "d", "name": "Support", "rows": 1}
        self.responses["GET", "/datasets"] = (200, [record])
        self.responses["GET", "/datasets/d"] = (200, record)
        self.responses["GET", "/datasets/d/preview?limit=3"] = (200, {"rows": [self.row], "warnings": []})
        self.assertEqual(self.cli("list"), [record])
        self.assertEqual(self.cli("info", "d")["preview"]["rows"], [self.row])
        self.cli("remove", "d", exit=2)
        self.responses["DELETE", "/datasets/d"] = (409, {"detail": "in use"})
        self.cli("remove", "d", "--yes", exit=6)
        self.assertEqual(sum(m == "DELETE" for m, _, _ in self.calls), 1)

    def test_no_ingest_replay(self):
        def lose(body):
            raise httpx.ReadError("lost")

        self.preview.update(samples=[self.row])
        self.responses["POST", "/datasets/ingest"] = lose
        self.cli("import", str(self.path), *self.flags, exit=4)
        self.assertEqual(sum(p == "/datasets/ingest" for _, p, _ in self.calls), 1)

    def test_diagnostic_looking_sample_is_application_data(self):
        samples = [{"text": "Bearer example hf_models"}]
        self.preview.update(format="text", samples=samples, needs_mapping=False)
        self.assertEqual(self.cli("inspect", str(self.path))["samples"], samples)

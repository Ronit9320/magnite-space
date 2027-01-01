import httpx
from resource_cli import ResourceCLI


class ModelTests(ResourceCLI):
    group = "models"

    def setUp(self):
        super().setUp()
        self.a = {
            "id": "local:a",
            "source": "local",
            "ref": "example/a",
            "name": "A",
            "path": "/fixtures/a.gguf",
            "status": "ready",
            "meta": {},
        }
        self.records = [self.a]
        self.responses["GET", "/models"] = (200, self.records)

    def load(self, body):
        self.assertEqual(body["model"], "local:a")
        self.assertEqual(body["expected_selection"]["loaded_model"], self.status["loaded_model"])
        self.status.update(loaded_model=self.a["path"], engine={"name": "llamacpp"}, active_adapter_id=None)
        return httpx.Response(200, json=self.status)

    def test_variant_selection(self):
        self.responses["POST", "/inference/load"] = self.load
        for ref in ("A", "example/a", "local:a"):
            self.status["loaded_model"] = None
            self.cli("load", ref)
            self.assertEqual(self.calls[-1][1], "/inference/status")
        self.records.append(dict(self.a, id="local:b", name="local:a"))
        self.cli("load", "local:a")
        self.records[-1]["name"] = "A"
        self.cli("load", "A", exit=6)

    def test_no_fallback(self):
        for ref in ("A@lab", "server:lab:m"):
            self.cli("load", ref, exit=2)
        self.assertFalse(any(path == "/models" for _, path, _ in self.calls))
        self.cli("load", "unknown/new", exit=3)
        for field in ("missing", "adapter_only"):
            self.a[field] = True
            self.cli("load", "A", exit=3)
            del self.a[field]
        self.assertTrue(all(method == "GET" for method, _, _ in self.calls))

    def test_switch_and_busy(self):
        self.status.update(loaded_model="B", engine={"name": "torch"})
        self.cli("load", "A", exit=6)
        self.cli("load", "A", "--replace", exit=2)
        self.responses["POST", "/inference/load"] = self.load
        self.cli("load", "A", "--switch")
        self.status["active_adapter_id"] = "active"
        self.cli("load", "A", exit=6)
        self.responses["POST", "/inference/load"] = (409, {"code": "busy", "detail": "busy"})
        self.cli("load", "A", "--switch", exit=6)
        self.status["resource_guards"] = False
        self.cli("unload", exit=1)

    def test_pull_cancel_and_replacement(self):
        self.records.append(dict(self.a, source="huggingface", id="huggingface:org--a", ref="org/a"))
        self.cli("pull", "org/a", "--file", "a.gguf", exit=6)
        self.cli("pull", "org/a", "--switch", exit=2)
        job = {"id": "j", "status": "running", "message": "stopping"}
        self.responses["POST", "/models/pull"] = (202, job)
        self.cli("pull", "org/a", "--file", "a.gguf", "--replace")
        self.assertEqual(
            self.calls[-1][2], {"ref": "org/a", "source": "huggingface", "file": "a.gguf", "replace": True}
        )
        self.responses["GET", "/models/pull/j"] = (200, job)
        self.responses["POST", "/models/pull/j/cancel"] = (202, job)
        self.cli("progress", "j")
        self.assertEqual(self.cli("cancel", "j")["status"], "running")

    def test_safe_list_delete_and_lost_response(self):
        self.a["name"] = "\x1b]52;dummy-secret\x07"
        self.cli("list")
        self.cli("remove", "local:a", exit=2)

        def lose(body):
            raise httpx.ReadError("lost")

        self.responses["DELETE", "/models/local%3Aa"] = lose
        self.assertEqual(self.cli("remove", "local:a", "--yes", exit=4)["code"], "unknown_outcome")
        self.assertEqual(sum(m == "DELETE" for m, _, _ in self.calls), 1)

    def test_stale_change_and_wrong_source(self):
        self.cli("load", "A", "--engine", "ollama", exit=2)
        self.cli("pull", "org/a", "--file", "../a.gguf", exit=2)
        self.cli("load", "A", "--context", "4096", exit=2)
        self.cli("import", "/missing/no-such-file.gguf", exit=3)
        self.status.update(loaded_model="old", engine={"name": "torch"})

        def change(body):
            if sum(path == "/models" for _, path, _ in self.calls) >= 2:
                self.status["loaded_model"] = "new"
            return httpx.Response(200, json=self.records)

        self.calls.clear()
        self.responses["GET", "/models"] = change
        self.cli("load", "A", "--switch", exit=6)
        self.assertTrue(all(method == "GET" for method, _, _ in self.calls))

    def test_ollama_no_reload(self):
        self.records.append(dict(self.a, source="ollama", id="ollama:tiny:latest", ref="tiny:latest"))
        self.status.update(loaded_model="tiny:latest", engine={"name": "ollama"})
        self.cli("load", "tiny:latest")
        self.assertTrue(all(method == "GET" for method, _, _ in self.calls))

    def test_distinct_redacted_paths_do_not_reuse_or_corrupt_selection(self):
        self.a["path"] = "/fixtures/hf_one.gguf"
        self.status.update(loaded_model="/fixtures/hf_two.gguf", engine={"name": "llamacpp"})
        self.cli("load", "A", exit=6)
        self.responses["POST", "/inference/load"] = self.load
        self.cli("load", "A", "--switch")

    def test_variant_change_in_same_snapshot_requires_switch(self):
        self.a.update(
            source="huggingface",
            id="huggingface:example--a",
            path="/cache/snapshot",
            meta={"gguf_file": "Q8.gguf"},
            revision="new",
        )
        self.status.update(loaded_model=self.a["path"], engine={"name": "llamacpp"}, loaded_revision="old")
        self.cli("load", "A", exit=6)

    def test_no_abbreviated_consent(self):
        self.responses["DELETE", "/models/local%3Aa"] = (204, None)
        self.cli("remove", "local:a", "--y", exit=2)
        self.assertFalse(any(m == "DELETE" for m, _, _ in self.calls))

import io
import tempfile
import zipfile
from pathlib import Path
from unittest.mock import patch

import httpx
from resource_cli import ResourceCLI

ACT = ("POST", "/inference/adapter")
EXPORT = ("POST", "/adapters/export/p")
PATH = "/adapters/export/" + "a" * 32 + ".zip"


class AdaptersTests(ResourceCLI):
    group = "adapters"

    def setUp(self):
        super().setUp()
        self.status.update(adapter_guards=True)
        self.rec = {
            "id": "local:b",
            "source": "local",
            "name": "B",
            "ref": "org/B",
            "status": "ready",
            "revision": "r",
            "path": "/hf_one",
        }
        self.options = {
            "original": "ready",
            "adapter_revision": "adapter-v1",
            "original_path": "/hf_two",
            "original_revision": "orig",
            "models": [{"id": "local:b", "name": "B"}],
        }
        self.peft = {"id": "p", "status": "ready", "name": "P", "meta": {"model": "local:b"}}
        self.native = {
            "id": "g",
            "status": "ready",
            "name": "G",
            "meta": {"format": "gguf", "model": "local:b"},
        }

        def activate(body):
            original = body.get("model") == "original"
            if body["adapter_id"]:
                self.status.update(
                    active_adapter_id=body["adapter_id"],
                    active_adapter_revision=self.options["adapter_revision"],
                    engine={"name": "torch" if original else "llamacpp"},
                    loaded_revision="orig" if original else "r",
                    loaded_model="/hf_two" if original else "/hf_one",
                )
            else:
                self.status.update(
                    active_adapter_id=None,
                    active_adapter_revision=None,
                    loaded_revision=None,
                    engine=None,
                    loaded_model=None,
                )
            return httpx.Response(200, json=self.status)

        self.responses = {
            ("GET", "/models"): (200, [self.rec]),
            ("GET", "/adapters/p"): (200, self.peft),
            ("GET", "/adapters/g"): (200, self.native),
            ("GET", "/adapters/p/models"): (200, self.options),
            ("GET", "/adapters/g/models"): (200, self.options),
            ACT: activate,
            ("GET", "/adapters"): (200, [self.peft, self.native]),
            ("DELETE", "/adapters/p?require_inactive=true"): (204, None),
        }
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.dest = Path(folder.name) / "result.zip"

    def test_selection(self):
        self.assertEqual(len(self.cli("list")), 2)
        self.assertEqual(self.cli("info", "p")["targets"]["original"], "ready")
        self.cli("activate", "g", exit=2)
        self.cli("activate", "p")
        self.cli("activate", "g", "--model", "B", exit=6)
        self.cli("activate", "g", "--model", "B", "--switch")
        self.cli("activate", "p", "--model", "B", "--switch")
        posts = [b for m, p, b in self.calls if p == ACT[1]]
        self.assertEqual([b["model"] for b in posts], ["original", "local:b", "local:b"])
        self.assertEqual(posts[1]["expected_selection"]["loaded_model"], "/hf_two")
        self.assertEqual(posts[2]["expected_revision"], "r")
        self.assertEqual(posts[0]["expected_adapter_revision"], "adapter-v1")
        self.cli("remove", "p", "--yes", exit=6)
        self.cli("clear")
        self.cli("clear")
        self.assertEqual(sum(p == ACT[1] for _, p, _ in self.calls), 4)
        self.cli("remove", "p", "--y", exit=2)
        self.cli("remove", "p", "--yes")

    def test_refusals(self):
        self.cli("activate", "p", "--model", "unknown", exit=3)
        self.options.update(models=[], original="no_weights")
        self.cli("activate", "p", "--model", "B", exit=2)
        self.cli("activate", "p", exit=3)
        self.assertFalse(any(m == "POST" for m, _, _ in self.calls))
        self.status.update(adapter_guards=False)
        self.cli("clear", exit=1)

    def test_wrong_status(self):
        self.responses[ACT] = (200, {"active_adapter_id": "p"})
        self.cli("activate", "p", exit=6)

    def export(self, data, path=PATH, extra=0, code=1):
        self.responses[EXPORT] = (200, {"download_path": path, "size_bytes": len(data) + extra, "id": "p"})
        self.responses["GET", PATH] = lambda _: httpx.Response(200, content=data)
        self.cli("export", "p", "--out", str(self.dest), exit=code)
        if code:
            self.assertEqual(list(self.dest.parent.iterdir()), [])

    def test_verified_export(self):
        stream = io.BytesIO()
        with zipfile.ZipFile(stream, "w") as archive:
            for name in ("record.json", "weights/adapter_config.json", "weights/adapter_model.safetensors"):
                archive.writestr(name, b"weights")
        data = stream.getvalue()
        for path in [
            "//example.com/x",
            "https://example.com/",
            "/adapters/export/../x.zip",
            PATH + "?x",
            PATH + "#x",
            PATH + "%2f",
        ]:
            self.export(data, path)
        self.assertFalse(any(p == PATH for _, p, _ in self.calls))
        self.export(data, extra=1)
        self.export(data, extra=-1)
        self.export(b"not zip")
        damaged = io.BytesIO()
        with zipfile.ZipFile(damaged, "w") as archive:
            archive.writestr("é", b"x")
        self.export(damaged.getvalue().replace("é".encode(), b"\xff\xff"))
        self.export(data.replace(b"weights", b"changed", 1))
        with patch("zipfile.ZipFile.testzip", side_effect=KeyboardInterrupt):
            from magnite_terminal.cli import main

            self.assertEqual(main(["adapters", "export", "p", "--out", str(self.dest)]), 130)
        self.assertFalse(list(self.dest.parent.iterdir()))
        self.export(data, code=0)
        self.assertEqual(self.dest.read_bytes(), data)
        count = len(self.calls)
        self.cli("export", "p", "--out", str(self.dest), exit=2)
        self.assertFalse(any(m == "POST" for m, _, _ in self.calls[count:]))
        self.assertEqual(self.dest.read_bytes(), data)

    def test_import(self):
        self.dest.write_bytes(b"zip")
        key = ("POST", "/adapters/import")
        self.responses[key] = (201, self.peft)
        self.assertEqual(self.cli("import", str(self.dest))["id"], "p")
        self.assertEqual(self.calls[-1][-1], {"path": str(self.dest.resolve())})
        self.responses[key] = (409, {"detail": "duplicate"})
        self.cli("import", str(self.dest), exit=6)

    def test_unbuffered_missing_export(self):
        class Missing(httpx.AsyncByteStream):
            async def __aiter__(self):
                yield b'{"detail":"Gone"}'

        self.responses[EXPORT] = (200, {"download_path": PATH, "size_bytes": 1, "id": "p"})
        self.responses["GET", PATH] = lambda _: httpx.Response(404, stream=Missing())
        self.cli("export", "p", "--out", str(self.dest), exit=3)
        self.assertEqual(list(self.dest.parent.iterdir()), [])

    def test_replaced_copy_requires_consent_even_on_the_same_base(self):
        self.cli("activate", "p")
        self.options["adapter_revision"] = "adapter-v2"
        self.cli("activate", "p", exit=6)
        self.cli("activate", "p", "--switch")
        posts = [b for _, p, b in self.calls if p == ACT[1]]
        self.assertEqual(len(posts), 2)
        self.assertEqual(posts[-1]["expected_selection"]["active_adapter_revision"], "adapter-v1")
        self.assertEqual(posts[-1]["expected_adapter_revision"], "adapter-v2")

"""Run the real parser and HTTP client against an isolated service."""

import io
import json
import unittest
from contextlib import redirect_stderr, redirect_stdout
from unittest.mock import patch

import httpx

from magnite_terminal.cli import main


class ResourceCLI(unittest.TestCase):
    def setUp(self):
        self.calls = []
        self.status = {
            "backend_available": True,
            "loaded_model": None,
            "active_adapter_id": None,
            "engine": None,
            "resource_guards": True,
        }
        self.responses = {}
        client = httpx.AsyncClient
        record = {
            "token": "dummy-secret",
            "mode": "serve",
            "version": "test",
            "url": "http://127.0.0.1:12345",
        }
        for mock in (
            patch("magnite_terminal.client.discover", return_value=record),
            patch(
                "httpx.AsyncClient",
                side_effect=lambda **kw: client(transport=httpx.MockTransport(self.respond), **kw),
            ),
        ):
            mock.start()
            self.addCleanup(mock.stop)

    def respond(self, request):
        key = request.method, request.url.raw_path.decode()
        body = json.loads(request.content) if request.content else None
        self.calls.append((*key, body))
        if key == ("GET", "/inference/status"):
            return httpx.Response(200, json=self.status)
        result = self.responses[key]
        if callable(result):
            return result(body)
        return httpx.Response(result[0], json=result[1])

    def cli(self, *args, exit=0):
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err), patch("sys.stdin", io.StringIO()):
            code = main([self.group, *args, "--json"])
        self.assertEqual(code, exit, (out.getvalue(), err.getvalue()))
        self.assertFalse((out if exit else err).getvalue())
        raw = (err if exit else out).getvalue()
        self.assertNotIn("dummy-secret", raw)
        self.assertNotIn("\\u001b", raw)
        doc = json.loads(raw)
        self.assertEqual(doc["version"], 1)
        return doc["error" if exit else "data"]

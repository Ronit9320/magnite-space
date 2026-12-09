"""The Hugging Face account the backend downloads as.

The token arrives from the desktop (which keeps it in the system password store)
and lives only in this process's environment, where the Hub client reads it on
every request. These tests never reach the network: whoami is faked.
"""
import os
from pathlib import Path
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import patch

import httpx
from huggingface_hub.errors import HfHubHTTPError

from backend import hub_account
from backend.server import app
from backend.tooling import actions


def rejected(*_a, **_k):
    response = SimpleNamespace(status_code=401, headers={}, request=None)
    raise HfHubHTTPError("401 Invalid user token", response=response)


def offline(*_a, **_k):
    raise httpx.ConnectError("no network")


def user(name="ada", role="read"):
    return lambda token=None: {"name": name, "auth": {"accessToken": {"role": role}}}


class HubAccountTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.token_file = Path(directory.name) / "token"
        clean = {k: v for k, v in os.environ.items() if k not in (*hub_account.TOKEN_VARIABLES, hub_account.APP_FLAG)}
        for patcher in (patch.dict(os.environ, clean, clear=True),
                        patch.object(hub_account, "_token_file", lambda: self.token_file)):
            patcher.start()
            self.addCleanup(patcher.stop)

    def whoami(self, fake):
        patcher = patch.object(hub_account, "_whoami", fake)
        patcher.start()
        self.addCleanup(patcher.stop)

    def test_signed_out_without_any_token_and_never_calls_the_hub(self):
        self.whoami(lambda *a, **k: self.fail("no token, no request"))
        self.assertEqual(hub_account.account(), {"status": "signed_out", "source": None, "name": None,
                                                 "role": None, "detail": None})

    def test_sign_in_checks_the_token_then_uses_it_for_every_later_request(self):
        seen = []
        self.whoami(lambda token=None: seen.append(token) or user()())
        result = hub_account.sign_in("  hf_abc123  ")
        self.assertEqual(seen, ["hf_abc123"])
        self.assertEqual(result["status"], "signed_in")
        self.assertEqual((result["source"], result["name"], result["role"]), ("app", "ada", "read"))
        self.assertEqual(os.environ["HF_TOKEN"], "hf_abc123")
        self.assertNotIn("hf_abc123", repr(result), "the token is never echoed back")

    def test_a_rejected_token_is_refused_and_not_kept(self):
        self.whoami(rejected)
        with self.assertRaises(hub_account.HubAccountError) as caught:
            hub_account.sign_in("hf_bad")
        self.assertEqual(caught.exception.status, 400)
        self.assertNotIn("HF_TOKEN", os.environ)

    def test_an_unreachable_hub_refuses_the_token_without_blaming_it(self):
        self.whoami(offline)
        with self.assertRaises(hub_account.HubAccountError) as caught:
            hub_account.sign_in("hf_ok")
        self.assertEqual(caught.exception.status, 503)
        self.assertNotIn("HF_TOKEN", os.environ)

    def test_malformed_tokens_are_refused_before_any_request(self):
        self.whoami(lambda *a, **k: self.fail("refused locally"))
        for bad in ("", "   ", "hf abc", "hf_\nabc", "x" * (hub_account.MAX_TOKEN_LENGTH + 1)):
            with self.assertRaises(hub_account.HubAccountError, msg=repr(bad)) as caught:
                hub_account.sign_in(bad)
            self.assertEqual(caught.exception.status, 400)

    def test_sign_out_forgets_the_app_token_and_falls_back_to_a_cli_login(self):
        self.whoami(user("cli-user"))
        hub_account.sign_in("hf_app")
        self.token_file.write_text("hf_cli")
        result = hub_account.sign_out()
        self.assertNotIn("HF_TOKEN", os.environ)
        self.assertNotIn(hub_account.APP_FLAG, os.environ)
        self.assertEqual((result["status"], result["source"]), ("signed_in", "cli"))

    def test_a_token_set_in_the_environment_wins_and_cannot_be_replaced_or_removed(self):
        os.environ["HF_TOKEN"] = "hf_shell"
        self.whoami(user())
        self.assertEqual(hub_account.account()["source"], "environment")
        for change in (lambda: hub_account.sign_in("hf_app"), hub_account.sign_out):
            with self.assertRaises(hub_account.HubAccountError) as caught:
                change()
            self.assertEqual(caught.exception.status, 409)
        self.assertEqual(os.environ["HF_TOKEN"], "hf_shell")

    def test_a_saved_token_that_stopped_working_is_reported_as_invalid(self):
        os.environ.update({"HF_TOKEN": "hf_revoked", hub_account.APP_FLAG: "1"})
        self.whoami(rejected)
        result = hub_account.account()
        self.assertEqual((result["status"], result["source"]), ("invalid", "app"))

    def test_offline_status_keeps_the_token_and_says_it_is_unverified(self):
        os.environ.update({"HF_TOKEN": "hf_ok", hub_account.APP_FLAG: "1"})
        self.whoami(offline)
        self.assertEqual(hub_account.account()["status"], "unverified")
        self.assertEqual(os.environ["HF_TOKEN"], "hf_ok")

    def test_scrub_removes_every_hub_credential(self):
        env = {"HF_TOKEN": "a", "HUGGING_FACE_HUB_TOKEN": "b", hub_account.APP_FLAG: "1", "PATH": "/bin"}
        self.assertEqual(hub_account.scrub(env), {"PATH": "/bin"})

    def test_approved_tool_commands_never_see_the_token(self):
        os.environ.update({"HF_TOKEN": "hf_secret", hub_account.APP_FLAG: "1"})
        env = actions._command_environment()
        self.assertNotIn("HF_TOKEN", env)
        self.assertEqual(env.get("PATH"), os.environ.get("PATH"))


class HubAccountRouteTests(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        clean = {k: v for k, v in os.environ.items() if k not in (*hub_account.TOKEN_VARIABLES, hub_account.APP_FLAG)}
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        for patcher in (patch.dict(os.environ, clean, clear=True),
                        patch.object(hub_account, "_token_file", lambda: Path(directory.name) / "token"),
                        patch.object(hub_account, "_whoami", user())):
            patcher.start()
            self.addCleanup(patcher.stop)
        self.client = httpx.AsyncClient(transport=httpx.ASGITransport(app=app), base_url="http://test")
        self.addAsyncCleanup(self.client.aclose)

    async def test_sign_in_status_and_sign_out(self):
        r = await self.client.get("/system/huggingface")
        self.assertEqual((r.status_code, r.json()["status"]), (200, "signed_out"))
        r = await self.client.put("/system/huggingface/token", json={"token": "hf_route"})
        self.assertEqual(r.status_code, 200)
        self.assertEqual(r.json()["name"], "ada")
        self.assertNotIn("hf_route", r.text)
        r = await self.client.get("/system/huggingface")
        self.assertEqual(r.json()["source"], "app")
        r = await self.client.delete("/system/huggingface/token")
        self.assertEqual((r.status_code, r.json()["status"]), (200, "signed_out"))

    async def test_errors_carry_a_status_and_a_readable_detail(self):
        with patch.object(hub_account, "_whoami", rejected):
            r = await self.client.put("/system/huggingface/token", json={"token": "hf_bad"})
        self.assertEqual(r.status_code, 400)
        self.assertIn("rejected", r.json()["detail"])
        self.assertNotIn("hf_bad", r.text)


if __name__ == "__main__":
    unittest.main()

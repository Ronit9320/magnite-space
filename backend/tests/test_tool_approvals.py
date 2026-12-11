"""Exercise the shared authenticated broker and its real command dispatch."""

from contextlib import ExitStack
import json
import os
from pathlib import Path
import sqlite3
import sys
import tempfile
from threading import Event, Thread
from time import monotonic, sleep
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import psutil
from fastapi.testclient import TestClient

from backend.blueprints.runner import BlueprintRunner
from backend.blueprints.store import BlueprintStore
from backend.database import connection
from backend.local_access import LocalAccessMiddleware
from backend.routes.blueprints import blueprint_runner
from backend._features import BLUEPRINTS_AND_TOOLS

# These tests patch sys.platform to macOS/Linux, but paths and quoting still follow the real host.
# Windows prompts carry no file-command examples, so there is nothing to check there.
SIMULATES_POSIX = unittest.skipIf(os.name == "nt", "simulates a macOS/Linux host")
from backend.server import app
from backend.tooling import approvals, pi_bridge
from backend.tooling.actions import Rejected, prepare
from backend.tooling.approvals import ApprovalConflict, Decision, ToolBroker

TOKEN = "approval-test-token"
ROOT = "/blueprints/runs"


@unittest.skipUnless(BLUEPRINTS_AND_TOOLS, "Blueprints and Tool mode are switched off in this build")
class ToolApprovalTests(unittest.TestCase):
    def setUp(self):
        resources = ExitStack()
        self.addCleanup(resources.close)
        self.home = Path(resources.enter_context(tempfile.TemporaryDirectory())).resolve()
        self.marker = self.home / "literal; marker.txt"
        resources.enter_context(patch.dict(os.environ, {"MAGNITE_HOME": str(self.home)}))
        resources.enter_context(patch("backend.runtime_packages.activate"))
        resources.enter_context(patch("backend.tooling.pi_bridge.loaded_engine",
                                      return_value=SimpleNamespace(name="torch", model_ref="test")))
        resources.enter_context(patch("backend.tooling.pi_bridge.run", side_effect=self.fake_agent))
        self.client = resources.enter_context(TestClient(
            LocalAccessMiddleware(app, TOKEN), base_url="http://127.0.0.1",
            headers={"Authorization": f"Bearer {TOKEN}"},
        ))
        object_schema = {"type": "object"}
        blueprint = {
            "version": 1, "name": "Tool test", "nodes": [
                {"id": "action", "kind": "input", "operation": "input", "outputs": {"value": object_schema}},
                {"id": "review", "kind": "tool", "operation": "approval", "inputs": {"value": object_schema},
                 "outputs": {"receipt": object_schema}},
                {"id": "result", "kind": "output", "operation": "output", "inputs": {"value": object_schema},
                 "outputs": {"value": object_schema}},
            ],
            "edges": [
                {"source": {"node": "action", "port": "value"}, "target": {"node": "review", "port": "value"}},
                {"source": {"node": "review", "port": "receipt"}, "target": {"node": "result", "port": "value"}},
            ],
        }
        response = self.client.post("/blueprints", json=blueprint)
        self.assertEqual(response.status_code, 201, response.text)
        self.blueprint_id = response.json()["id"]

    @staticmethod
    def fake_agent(value, engine, approve, stop, **_options):
        proposals = json.loads(value[-1]["content"])
        receipt = None
        for proposal in proposals:
            try:
                receipt = approve(proposal)
            except (ValueError, OSError):
                receipt = {"status": "rejected"}
        return receipt["status"]

    def stored(self, run_id):
        with connection(blueprint_runner().store.path) as conn:
            rows = [row[0] for row in conn.execute("SELECT audit FROM tool_approvals WHERE run_id = ?", (run_id,))]
            rows += [row[0] for row in conn.execute(
                "SELECT payload FROM events WHERE run_id = ? AND kind = 'approval'", (run_id,))]
        return json.dumps(rows)

    def command(self):
        script = "from pathlib import Path; p=Path(__import__('sys').argv[1]); " \
                 "p.write_text((p.read_text() if p.exists() else '') + 'ran')"
        return {"action": "command", "executable": str(Path(sys.executable).resolve()),
                "arguments": ["-c", script, self.marker.name]}

    def start(self, surface, proposal, *, repeated=False):
        cwd = str(self.home)
        if surface == "chat":
            proposals = [proposal, proposal] if repeated else [proposal]
            response = self.client.post("/inference/tool-runs", json={
                "working_directory": cwd,
                "messages": [{"role": "user", "content": json.dumps(proposals)}],
            })
        else:
            response = self.client.post(f"/blueprints/{self.blueprint_id}/runs", json={
                "mode": "local", "working_directory": cwd, "inputs": {"action": proposal},
            })
        self.assertEqual(response.status_code, 202, response.text)
        self.assertEqual(response.json()["surface"], surface)
        self.assertEqual(response.json()["tool_chat"], surface == "chat")
        return f"{ROOT}/{response.json()['id']}"

    def wait_for(self, check):
        deadline = monotonic() + 8
        while monotonic() < deadline:
            result = check()
            if result is not None:
                return result
            sleep(0.02)
        self.fail("Timed out waiting for the tool run")

    def pending(self, path):
        def find_pending():
            records = self.client.get(path + "/approvals").json()
            return next((record for record in records if record["status"] == "pending"), None)
        return self.wait_for(find_pending)

    def terminal(self, path):
        def find_terminal():
            run = self.client.get(path).json()
            return run if run["status"] not in ("queued", "running") else None
        return self.wait_for(find_terminal)

    def decide(self, path, item, decision="approve_once", **fields):
        return self.client.post(f"{path}/approvals/{item['id']}/decision",
                                json={"decision": decision, "fingerprint": item["fingerprint"], **fields})

    def test_approve_once_is_exact_and_audit_is_redacted_on_both_surfaces(self):
        old_path, old_item = None, None
        for surface in ("blueprints", "chat"):
            with self.subTest(surface=surface):
                path = self.start(surface, self.command())
                pending = self.pending(path)
                self.assertEqual(pending["action"]["arguments"], self.command()["arguments"])
                self.assertEqual(pending["action"]["working_directory"], str(self.home))
                self.assertFalse(self.marker.exists())
                self.assertEqual(self.decide(path, pending, fingerprint="0" * 64).status_code, 409)
                self.assertEqual(self.decide(path, pending, arguments=["changed"]).status_code, 422)
                if old_item:
                    self.assertNotEqual(pending["fingerprint"], old_item["fingerprint"])
                    self.assertEqual(self.decide(path, old_item).status_code, 404)
                    self.assertEqual(self.decide(old_path, old_item).status_code, 409)
                self.assertEqual(self.decide(path, pending).status_code, 200)
                self.assertEqual(self.terminal(path)["status"], "passed")
                self.assertEqual(self.decide(path, pending).status_code, 409)
                self.assertEqual(self.marker.read_text(), "ran")
                self.marker.unlink()
                audit = self.client.get(path + "/approvals").json()[0]
                self.assertEqual((audit["status"], audit["decision"]), ("completed", "approve_once"))
                self.assertNotIn("action", audit)
                events = self.client.get(path + "/events").text
                self.assertIn("event: approval", events)
                self.assertNotIn(self.marker.name, events)
                old_path, old_item = path, pending

    def test_command_output_reaches_the_run_but_not_the_audit(self):
        proposal = {"action": "command", "executable": str(Path(sys.executable).resolve()),
                    "arguments": ["-c", "print('output-marker'); raise SystemExit(3)"]}
        path = self.start("blueprints", proposal)
        self.assertEqual(self.decide(path, self.pending(path)).status_code, 200)
        run = self.terminal(path)
        self.assertEqual(run["status"], "failed")
        audit = self.client.get(path + "/approvals").json()[0]
        self.assertEqual((audit["status"], audit["outcome"]), ("failed", "nonzero_exit"))
        self.assertNotIn("output-marker", self.stored(audit["run_id"]))

        path = self.start("blueprints", {**proposal, "arguments": ["-c", "print('x' * 40000)"]})
        self.assertEqual(self.decide(path, self.pending(path)).status_code, 200)
        receipt = self.terminal(path)["results"]["result"]
        self.assertEqual((receipt["exit_code"], receipt["outcome"]), (0, "completed"))
        self.assertIn("bytes omitted", receipt["output"])
        self.assertLess(len(receipt["output"]), 17_000)

    def test_output_is_listed_for_the_user_but_never_stored(self):
        for script, printed, code in (("print('output-marker'); raise SystemExit(3)", "output-marker", 3),
                                      ("pass", "", 0)):
            with self.subTest(code=code):
                path = self.start("blueprints", {"action": "command", "executable": str(Path(sys.executable).resolve()),
                                                 "arguments": ["-c", script]})
                self.assertEqual(self.decide(path, self.pending(path)).status_code, 200)
                self.terminal(path)
                record = self.client.get(path + "/approvals").json()[0]
                self.assertEqual((record["output"].strip(), record["exit_code"]), (printed, code))
                self.assertNotIn("output-marker", self.stored(record["run_id"]))

    def test_only_recent_runs_keep_output_and_writes_keep_none(self):
        python = str(Path(sys.executable).resolve())
        scratch = tempfile.TemporaryDirectory()  # Writes inside MAGNITE_HOME are refused.
        self.addCleanup(scratch.cleanup)
        target = str(Path(scratch.name).resolve() / "kept-none.txt")
        paths = []
        with patch("backend.tooling.approvals.MAX_OUTPUT_RUNS", 1):
            for proposal in ({"action": "command", "executable": python, "arguments": ["-c", "print(1)"]},
                             {"action": "command", "executable": python, "arguments": ["-c", "print(2)"]},
                             {"action": "write", "target": target, "content": "x"}):
                paths.append(self.start("blueprints", proposal))
                self.assertEqual(self.decide(paths[-1], self.pending(paths[-1])).status_code, 200)
                self.terminal(paths[-1])
        first, second, written = (self.client.get(path + "/approvals").json()[0] for path in paths)
        self.assertNotIn("output", first)
        self.assertEqual(second["output"].strip(), "2")
        self.assertNotIn("output", written)

    def todo(self, text):
        scratch = tempfile.TemporaryDirectory()  # Writes inside MAGNITE_HOME are refused.
        self.addCleanup(scratch.cleanup)
        target = Path(scratch.name).resolve() / "todo.txt"
        target.write_text(text)
        return target

    def test_a_replacement_can_be_approved_as_an_addition(self):
        target = self.todo("1. ship\n2. milk")
        path = self.start("blueprints", {"action": "write", "target": str(target), "content": "buy eggs",
                                         "overwrite": True})
        item = self.pending(path)
        self.assertTrue(item["action"]["can_append"])
        response = self.decide(path, item, "append_instead")
        self.assertEqual(response.status_code, 200, response.text)
        self.assertEqual((response.json()["decision"], response.json()["appended"]), ("approve_once", True))
        run = self.terminal(path)
        self.assertEqual(target.read_text(), "1. ship\n2. milk\nbuy eggs")
        settled = self.client.get(path + "/approvals").json()[0]
        self.assertEqual((settled["status"], settled["appended"]), ("completed", True))
        # The model is told what really happened, so it does not claim to have replaced the file.
        self.assertIn("chose to add the text to the end instead of replacing the file", json.dumps(run))

    def test_only_an_offered_replacement_can_be_turned_into_an_addition(self):
        target = self.todo("keep\n")
        for proposal in ({"action": "write", "target": str(target), "content": "keep\nmore", "overwrite": True},
                         self.command()):
            with self.subTest(action=proposal["action"]):
                path = self.start("blueprints", proposal)
                item = self.pending(path)
                self.assertNotIn("can_append", item["action"])
                self.assertEqual(self.decide(path, item, "append_instead").status_code, 409)
                self.assertEqual(self.pending(path)["id"], item["id"])
                self.assertEqual(self.decide(path, item, "deny").status_code, 200)
                self.terminal(path)
        self.assertEqual(target.read_text(), "keep\n")
        self.assertFalse(self.marker.exists())

    def test_adding_instead_leaves_a_file_that_changed_alone(self):
        target = self.todo("one\n")
        path = self.start("blueprints", {"action": "write", "target": str(target), "content": "two",
                                         "overwrite": True})
        item = self.pending(path)
        target.write_text("edited meanwhile\n")
        self.assertEqual(self.decide(path, item, "append_instead").status_code, 200)
        self.terminal(path)
        self.assertEqual(target.read_text(), "edited meanwhile\n")
        self.assertEqual(self.client.get(path + "/approvals").json()[0]["status"], "failed")

    def test_read_returns_file_text_and_folder_listing_after_approval(self):
        (self.home / "notes.md").write_text("todo: ship")
        (self.home / "sub").mkdir()
        for target, expected in (("notes.md", "todo: ship"), (".", "sub/")):
            path = self.start("blueprints", {"action": "read", "target": target})
            pending = self.pending(path)
            self.assertEqual(pending["kind"], "read")
            self.assertEqual(self.decide(path, pending).status_code, 200)
            receipt = self.terminal(path)["results"]["result"]
            self.assertIn(expected, receipt["output"])
            record = self.client.get(path + "/approvals").json()[0]
            self.assertIn(expected, record["output"])
            self.assertNotIn(expected, self.stored(record["run_id"]))

    def test_denial_expiry_cancellation_and_malformed_actions_never_dispatch(self):
        for surface in ("blueprints", "chat"):
            for expected in ("denied", "expired", "cancelled", "malformed"):
                with self.subTest(surface=surface, expected=expected):
                    runner = blueprint_runner()
                    ttl = 0.1 if expected == "expired" else runner.broker.ttl
                    proposal = self.command()
                    if expected == "malformed":
                        proposal["shell"] = True
                    with patch.object(runner.broker, "ttl", ttl):
                        path = self.start(surface, proposal)
                        if expected in ("denied", "cancelled"):
                            pending = self.pending(path)
                            if expected == "denied":
                                self.assertEqual(self.decide(path, pending, "deny").status_code, 200)
                            else:
                                self.assertEqual(self.client.post(path + "/cancel").json()["status"], "cancelled")
                            self.assertEqual(self.decide(path, pending).status_code, 409)
                        terminal = self.terminal(path)
                    audit = self.client.get(path + "/approvals").json()
                    if expected == "malformed":
                        self.assertEqual([record["status"] for record in audit], ["rejected"])
                    else:
                        self.assertEqual(audit[0]["status"], expected)
                    self.assertFalse(self.marker.exists())
                    if surface == "blueprints":
                        self.assertEqual(terminal["status"], "cancelled" if expected == "cancelled" else "failed")

    def test_a_rejected_action_is_listed_but_never_persisted(self):
        path = self.start("chat", {"action": "read", "target": "missing.md"})
        self.terminal(path)
        record = self.client.get(path + "/approvals").json()[0]
        self.assertEqual((record["status"], record["kind"], record["outcome"]), ("rejected", "read", "not_found"))
        self.assertEqual(record["action"], {"action": "read", "target": "missing.md"})
        self.assertNotIn("missing.md", self.client.get(path + "/events").text)
        self.assertEqual(self.client.post(f"{path}/approvals/{record['id']}/decision",
                                          json={"decision": "approve_once", "fingerprint": "0" * 64}).status_code, 404)
        with connection(blueprint_runner().store.path) as conn:
            self.assertEqual(conn.execute("SELECT COUNT(*) FROM tool_approvals WHERE run_id = ?",
                                          (record["run_id"],)).fetchone()[0], 0)

    def test_repeated_chat_proposal_needs_a_new_approval(self):
        path = self.start("chat", self.command(), repeated=True)
        first = self.pending(path)
        self.assertEqual(self.decide(path, first, "deny").status_code, 200)
        second = self.pending(path)
        self.assertNotEqual(first["id"], second["id"])
        self.assertEqual(self.decide(path, first).status_code, 409)
        self.assertEqual(self.decide(path, second, "deny").status_code, 200)
        self.assertEqual(self.terminal(path)["results"], {"reply": {"text": "denied"}})
        self.assertFalse(self.marker.exists())

    def full_disk(self):
        """Make every run-state write fail while the returned event is set."""
        full = Event()
        original = BlueprintStore.transition

        def transition(store, *args, **kwargs):
            if full.is_set():
                raise sqlite3.OperationalError("database or disk is full")
            return original(store, *args, **kwargs)

        patcher = patch.object(BlueprintStore, "transition", transition)
        patcher.start()
        self.addCleanup(patcher.stop)
        self.addCleanup(full.clear)
        retry = patch("backend.blueprints.runner.SAVE_RETRY_SECONDS", 0.1)
        retry.start()
        self.addCleanup(retry.stop)
        return full

    def run_agent(self, agent):
        with patch("backend.tooling.pi_bridge.run", side_effect=agent):
            path = self.start("chat", {})
            sleep(0.6)
        return path

    def test_a_full_disk_ends_the_run_once_it_can_be_saved(self):
        full = self.full_disk()

        def agent(*args, **kwargs):
            full.set()
            raise sqlite3.OperationalError("unable to open database file")

        path = self.run_agent(agent)
        # Said at once, while nothing can be written, and the event stream ends so the app asks again.
        waiting = self.terminal(path)
        self.assertEqual(waiting["status"], "failed")
        self.assertIn("disk is full", waiting["error"]["message"])
        self.assertEqual(self.client.get(path + "/events").status_code, 200)
        self.assertTrue(blueprint_runner().has_active())
        full.clear()
        self.wait_for(lambda: None if blueprint_runner().has_active() else True)
        run = self.client.get(path).json()
        self.assertEqual(run["status"], "failed")
        self.assertIn("disk is full", run["error"]["message"])

    def test_a_disk_that_fills_as_the_answer_arrives_ends_the_run_with_the_reason(self):
        full = self.full_disk()

        def agent(*args, **kwargs):
            full.set()
            return "the answer"

        path = self.run_agent(agent)
        self.assertEqual(self.terminal(path)["status"], "failed")
        full.clear()
        self.wait_for(lambda: None if blueprint_runner().has_active() else True)
        run = self.client.get(path).json()
        self.assertEqual(run["status"], "failed")
        self.assertIn("disk is full", run["error"]["message"])
        self.assertFalse(blueprint_runner().has_active())

    def test_an_action_that_ran_is_not_called_cancelled_when_its_result_cannot_be_saved(self):
        full = self.full_disk()
        original = approvals._write

        def write(conn, audit):
            if audit.status == "completed":
                full.set()  # The command itself filled the disk.
            if full.is_set():
                raise sqlite3.OperationalError("database or disk is full")
            return original(conn, audit)

        with patch("backend.tooling.approvals._write", side_effect=write):
            path = self.start("blueprints", self.command())
            self.assertEqual(self.decide(path, self.pending(path)).status_code, 200)
            self.terminal(path)
            full.clear()
            self.wait_for(lambda: None if blueprint_runner().has_active() else True)
        self.assertEqual(self.marker.read_text(), "ran")
        [record] = self.client.get(path + "/approvals").json()
        self.assertEqual((record["status"], record["outcome"]), ("interrupted", "result_not_saved"))

    def test_a_full_disk_is_named_when_a_task_or_decision_cannot_be_saved(self):
        path = self.start("chat", self.command())
        item = self.pending(path)
        error = sqlite3.OperationalError("database or disk is full")
        with patch("backend.tooling.approvals._write", side_effect=error):
            reply = self.decide(path, item)
        self.assertEqual(reply.status_code, 507)
        self.assertIn("disk is full", reply.json()["detail"])
        self.assertEqual(self.decide(path, item, "deny").status_code, 200)
        with patch.object(BlueprintStore, "create_run", side_effect=error):
            reply = self.client.post("/inference/tool-runs", json={"messages": [{"role": "user", "content": "[]"}]})
        self.assertEqual(reply.status_code, 507)
        self.assertIn("disk is full", reply.json()["detail"])
        self.assertFalse(self.marker.exists())

    def test_restart_closes_pending_approval_without_replaying_it(self):
        path = self.start("blueprints", self.command())
        item = self.pending(path)
        original = blueprint_runner()
        copied = str(self.home / "crash-snapshot.db")
        with connection(original.store.path) as src, connection(copied) as dst:
            src.backup(dst)
        restarted = BlueprintRunner(BlueprintStore(copied), original.resolver)
        try:
            run = restarted.store.run(item["run_id"])
            self.assertEqual(run.status, "failed")
            records = restarted.broker.list(run.id)
            self.assertEqual(records[0].status, "interrupted")
            self.assertIsNone(records[0].action)
            with self.assertRaises(ApprovalConflict):
                restarted.broker.decide(run.id, item["id"],
                                        Decision(decision="approve_once", fingerprint=item["fingerprint"]))
            events, terminal = restarted.store.events(run.id, 0)
            self.assertTrue(terminal)
            self.assertEqual([event["kind"] for event in events][-2:], ["approval", "run"])
            self.assertFalse(self.marker.exists())
        finally:
            restarted.shutdown()
            self.client.post(path + "/cancel")

    def test_external_actions_require_an_authenticated_launch(self):
        client = TestClient(LocalAccessMiddleware(app, None), base_url="http://127.0.0.1")
        self.addCleanup(client.close)
        self.assertEqual(client.get("/blueprints").status_code, 200)
        self.assertEqual(client.post("/inference/tool-runs", json={
            "messages": [{"role": "user", "content": "Open a folder"}],
        }).status_code, 403)
        self.assertEqual(client.post(f"{ROOT}/run/approvals/id/decision",
                                     json={"decision": "approve_once", "fingerprint": "0" * 64}).status_code, 403)
        self.assertEqual(client.post(f"/blueprints/{self.blueprint_id}/runs", json={
            "mode": "local", "inputs": {"action": self.command()},
        }).status_code, 403)

    def test_open_resolves_a_local_target_and_detects_file_replacement(self):
        self.marker.write_text("original")
        prepared = prepare({"action": "open", "target": self.marker.name}, self.home)
        self.assertEqual(prepared.display(), {"action": "open", "target": str(self.marker)})
        self.marker.write_text("different length after approval")
        with self.assertRaisesRegex(ValueError, "changed"):
            prepared.paths[0].verify()
        for target in ("file:///tmp/report", "https://user:secret@example.com", "http://invalid host"):
            with self.subTest(target=target), self.assertRaises(ValueError):
                prepare({"action": "open", "target": target}, self.home)


class FollowUpHistoryTests(unittest.TestCase):
    """A follow-up must show the model what actually ran, or it learns to answer without acting."""

    def setUp(self):
        try:
            pi_bridge.node_path()
        except (ValueError, OSError) as exc:
            if os.environ.get("MAGNITE_REQUIRE_PI"):
                self.fail(f"MAGNITE_REQUIRE_PI is set but the Pi runtime is unavailable: {exc}")
            self.skipTest("Install the optional pinned Pi runtime to exercise its subprocess")
        pi_bridge._REMEMBERED.clear()
        self.addCleanup(pi_bridge._REMEMBERED.clear)

    def say(self, messages, replies, receipt=None):
        """Run one task with scripted model replies; return the answer and what the model first read."""
        seen, replies = [], list(replies)

        def generate(history, tools, engine, stop, native):
            seen.append(history)
            return replies.pop(0)

        result = receipt or {"status": "completed", "outcome": "completed", "exit_code": 0, "output": "notes.txt"}
        with patch("backend.tooling.pi_bridge._generate", side_effect=generate):
            answer = pi_bridge.run(messages, object(), lambda proposal: result, Event(), working_directory="/work")
        return answer, seen[0]

    CALL = '<tool_call>{"name":"list_folder","arguments":{"path":"."}}</tool_call>'

    @staticmethod
    def turns(*texts):
        return [{"role": "user" if index % 2 == 0 else "assistant", "content": text}
                for index, text in enumerate(texts)]

    def test_a_follow_up_carries_the_earlier_calls_and_their_results(self):
        answer, _ = self.say(self.turns("what is here?"), [self.CALL, "Just notes.txt."])
        _, read = self.say(self.turns("what is here?", answer, "make a folder"), ["ok"])
        self.assertEqual([m["role"] for m in read], ["system", "user", "assistant", "tool", "assistant", "user"])
        self.assertEqual(read[2]["tool_calls"][0]["function"], {"name": "list_folder", "arguments": {"path": "."}})
        self.assertEqual(read[3]["name"], "list_folder")
        self.assertIn("notes.txt", read[3]["content"])
        self.assertNotIn(pi_bridge.STEP_REMINDER, read[3]["content"])
        self.assertEqual(read[4]["content"], answer)

    def test_every_earlier_task_keeps_its_own_actions(self):
        first, _ = self.say(self.turns("what is here?"), [self.CALL, "one"])
        denied = {"status": "denied", "outcome": "denied"}
        second, _ = self.say(self.turns("what is here?", first, "again"), [self.CALL, "two"], denied)
        _, read = self.say(self.turns("what is here?", first, "again", second, "hello"), ["hi"])
        results = [m["content"] for m in read if m["role"] == "tool"]
        self.assertEqual(len(results), 2)
        self.assertIn("notes.txt", results[0])
        self.assertIn("user denied", results[1])

    def test_only_the_same_conversation_gets_them(self):
        answer, _ = self.say(self.turns("what is here?"), [self.CALL, "Just notes.txt."])
        _, read = self.say(self.turns("something else", answer, "next"), ["ok"])
        self.assertEqual([m["role"] for m in read], ["system", "user", "assistant", "user"])

    def test_a_task_without_actions_or_that_failed_adds_nothing(self):
        answer, _ = self.say(self.turns("hello"), ["hi"])
        _, read = self.say(self.turns("hello", answer, "next"), ["ok"])
        self.assertEqual([m["role"] for m in read], ["system", "user", "assistant", "user"])
        kept = list(pi_bridge._REMEMBERED)
        with self.assertRaises((RuntimeError, IndexError)):
            self.say(self.turns("what is here?"), [self.CALL])  # No reply left for the answer.
        self.assertEqual(list(pi_bridge._REMEMBERED), kept)

    def test_long_results_are_cut_and_the_oldest_are_dropped_first(self):
        messages = self.turns("task 0")
        for number in range(1, 9):
            long = {"status": "completed", "outcome": "completed", "output": f"result {number} " + "x" * 5000}
            answer, _ = self.say(messages, [self.CALL, f"answer {number}"], long)
            messages += [{"role": "assistant", "content": answer}, {"role": "user", "content": f"task {number}"}]
        _, read = self.say(messages, ["ok"])
        results = [m["content"] for m in read if m["role"] == "tool"]
        self.assertTrue(results)
        self.assertTrue(all(len(text) <= pi_bridge.REMEMBERED_RESULT + len(pi_bridge._TRIM_MARK) for text in results))
        self.assertLessEqual(sum(map(len, results)), pi_bridge.REMEMBERED_TOTAL)
        self.assertIn("result 8", results[-1])


    def test_earlier_actions_are_given_up_before_the_context_overflows(self):
        user = lambda text: {"role": "user", "content": text}
        call = lambda number: {"role": "assistant", "content": "", "tool_calls": [{"id": str(number), "type": "function",
                               "function": {"name": "write_file", "arguments": {"path": "a", "content": "p" * 900}}}]}
        result = lambda number, text: {"role": "tool", "tool_call_id": str(number), "name": "write_file",
                                       "content": text}
        answer = {"role": "assistant", "content": "done"}
        messages = [user("one"), call(1), result(1, "old " * 100), answer, user("two"), call(2),
                    result(2, "newer " * 60), answer, user("three"), call(3), result(3, "current " * 400)]
        size = lambda items: len(json.dumps(items))
        fitted = pi_bridge._fit_tool_output(messages, size, size(messages) - 500)
        # The oldest task's actions go first, whole; its words and this task's result stay.
        self.assertEqual([m["role"] for m in fitted[:3]], ["user", "assistant", "user"])
        self.assertEqual(fitted[-1]["content"], messages[-1]["content"])
        # Only with every earlier action gone is this task's own result shortened.
        tight = pi_bridge._fit_tool_output(messages, size, 2600)
        self.assertEqual([m["role"] for m in tight], ["user", "assistant", "user", "assistant", "user", "assistant", "tool"])
        self.assertIn("truncated", tight[-1]["content"])
        self.assertEqual(len(messages), 11)

    def test_conversations_that_read_the_same_never_borrow_each_other_s_actions(self):
        for first, second in (([self.CALL, "Done."], ["Done."]), (["Done."], [self.CALL, "Done."])):
            with self.subTest(first=len(first)):
                pi_bridge._REMEMBERED.clear()
                self.say(self.turns("tidy up"), first)
                self.say(self.turns("tidy up"), second)
                _, read = self.say(self.turns("tidy up", "Done.", "and now?"), ["ok"])
                self.assertNotIn("tool", [m["role"] for m in read])
        pi_bridge._REMEMBERED.clear()
        for _ in range(2):  # The very same thing twice is not ambiguous.
            self.say(self.turns("tidy up"), [self.CALL, "Done."])
        _, read = self.say(self.turns("tidy up", "Done.", "and now?"), ["ok"])
        self.assertIn("tool", [m["role"] for m in read])

    def test_a_big_task_is_shortened_rather_than_forgotten(self):
        long = {"status": "completed", "outcome": "completed", "output": "line\n" * 2000}
        calls = [self.CALL.replace('"."', f'"{number}"') for number in range(4)]
        answer, _ = self.say(self.turns("read them"), ["".join(calls), "read"], long)
        with patch("backend.tooling.pi_bridge.REMEMBERED_TOTAL", 3000):
            _, read = self.say(self.turns("read them", answer, "next"), ["ok"])
        results = [m["content"] for m in read if m["role"] == "tool"]
        self.assertEqual(len(results), 4)
        self.assertLessEqual(sum(map(len, results)), 3000)

    def test_several_calls_in_one_reply_are_remembered_one_at_a_time(self):
        calls = self.CALL + self.CALL.replace('"."', '"b"')
        answer, _ = self.say(self.turns("list both"), [calls, "both"])
        _, read = self.say(self.turns("list both", answer, "next"), ["ok"])
        self.assertEqual([m["role"] for m in read],
                         ["system", "user", "assistant", "tool", "assistant", "tool", "assistant", "user"])
        self.assertEqual([len(m["tool_calls"]) for m in read if m.get("tool_calls")], [1, 1])
        self.assertEqual(read[2]["tool_calls"][0]["id"], read[3]["tool_call_id"])


class ReplyParsingTests(unittest.TestCase):
    def test_native_tags_fences_legacy_json_and_thinking(self):
        call = {"name": "run_command", "arguments": {"command": "ls -la"}}
        cases = {
            '<tool_call>\n{"name": "run_command", "arguments": {"executable": "ls", "arguments": ["-la"]}}\n</tool_call>':
                ("", [call]),
            '<think>\nI should list files.\n</think>\n\n<tool_call>{"name":"run_command","arguments":'
            '{"executable":"ls","arguments":["-la"]}}</tool_call>': ("", [call]),
            '```json\n{"name":"run_command","arguments":{"executable":"ls","arguments":["-la"]}}\n```': ("", [call]),
            '{"action":"command","executable":"ls","arguments":["-la"]}': ("", [call]),
            'Sure. {"name":"run_command","arguments":"{\\"executable\\":\\"ls\\",\\"arguments\\":[\\"-la\\"]}"}':
                ("", [call]),
            "[run_command(command='ls -la')]": ("", [call]),
            "read_file(path='notes.md')": ("", [{"name": "read_file", "arguments": {"path": "notes.md"}}]),
            "print(open('x').read())": ("print(open('x').read())", []),
            "None of the tools are needed for this. 17 times 23 is 391.": ("17 times 23 is 391.", []),
            '{"answer":"Paris"}': ("Paris", []),
            "<think>hmm</think>Paris is the capital.": ("Paris is the capital.", []),
            "<think>never finished": ("", []),
            '{"name":"delete_everything","arguments":{}}': ('{"name":"delete_everything","arguments":{}}', []),
        }
        for raw, expected in cases.items():
            with self.subTest(raw=raw):
                self.assertEqual(pi_bridge.parse_reply(raw, True), expected)

    def test_tools_off_keeps_calls_as_data(self):
        raw = '{"action":"open","target":"https://example.com"}'
        self.assertEqual(pi_bridge.parse_reply(raw, False), (raw, []))
        self.assertEqual(pi_bridge.parse_reply('Done.<tool_call>{"name":"open_target"}</tool_call>', False),
                         ("Done.", []))

    def test_tool_calls_become_exact_broker_actions(self):
        cases = [
            # Windows commands are split without POSIX quote rules (see pi_bridge.proposal).
            ({"name": "run_command", "arguments": {"command": "python3 -c 'print(1)'"}},
             {"action": "command", "executable": "python3",
              "arguments": ["-c", "print(1)" if os.name != "nt" else "'print(1)'"]}),
            ({"name": "read_file", "arguments": {"path": "notes.md"}}, {"action": "read", "target": "notes.md"}),
            ({"name": "list_folder", "arguments": {}}, {"action": "read", "target": "."}),
            ({"name": "open_target", "arguments": {"target": "https://example.com"}},
             {"action": "open", "target": "https://example.com"}),
        ]
        for call, expected in cases:
            with self.subTest(call=call):
                self.assertEqual(pi_bridge.proposal(call), expected)
        for call in ({"name": "run_command", "arguments": {"command": "  "}},
                     {"name": "run_command", "arguments": {"command": "echo 'open"}},
                     {"name": "delete", "arguments": {}}):
            with self.subTest(call=call), self.assertRaises(ValueError):
                pi_bridge.proposal(call)

    def test_a_tool_name_followed_by_its_arguments_is_a_call(self):
        # Seen from Qwen3 0.6B deep into a conversation; it was shown to the user as text.
        one = 'run_command\n{"command": "python3 --version"}'
        three = one + '\nrun_command\n{"command": "git --version"}\nrun_command\n{"command": "df -h"}'
        call = lambda command: {"name": "run_command", "arguments": {"command": command}}
        expected = {one: [call("python3 --version")],
                    three: [call("python3 --version"), call("git --version"), call("df -h")]}
        for raw, calls in expected.items():
            with self.subTest(raw=raw):
                self.assertEqual(pi_bridge.parse_reply(raw, True), ("", calls))
                self.assertEqual(pi_bridge.call_problem(raw, False), ("action_limit", "run_command"))
        for answer in ("To check, use:\n" + one, one + "\nThat is how the call looks.",
                       'delete_all\n{"path": "a"}'):
            with self.subTest(answer=answer):
                self.assertEqual(pi_bridge.parse_reply(answer, True), (answer, []))
                self.assertIsNone(pi_bridge.call_problem(answer, False))

    def test_every_call_in_a_reply_is_returned_once(self):
        tagged = lambda command: ('<tool_call>{"name":"run_command","arguments":{"command":"%s"}}</tool_call>'
                                  % command)
        text, calls = pi_bridge.parse_reply(tagged("a") + tagged("b") + tagged("a"), True)
        self.assertEqual((text, [call["arguments"]["command"] for call in calls]), ("", ["a", "b"]))
        self.assertEqual(pi_bridge.parse_reply("Use " + tagged("a"), False), ("Use", []))

    def test_a_list_of_python_style_calls_runs_each_and_never_crashes(self):
        call = lambda command: {"name": "run_command", "arguments": {"command": command}}
        raw = "[run_command(command='a'), run_command(command='b'), run_command(command='a')]"
        self.assertEqual(pi_bridge.parse_reply(raw, True), ("", [call("a"), call("b")]))
        for answer in ("run_command(command='a'), print('b')", "[run_command(command='a'), delete_all()]",
                       "run_command(command='a') then run_command(command='b')", "read_file(path={[]})"):
            with self.subTest(answer=answer):
                self.assertEqual(pi_bridge.parse_reply(answer, True), (answer, []))

    def test_several_json_calls_on_their_own_lines_are_each_a_call(self):
        # The form a model without a tool format sees for its own earlier calls.
        line = lambda command: json.dumps({"name": "run_command", "arguments": {"command": command}})
        call = lambda command: {"name": "run_command", "arguments": {"command": command}}
        two = line("a") + "\n" + line("b")
        for raw in (two, f"```json\n{two}\n```", two + "\n" + line("a")):
            with self.subTest(raw=raw):
                self.assertEqual(pi_bridge.parse_reply(raw, True), ("", [call("a"), call("b")]))
        for answer in ("Use these:\n" + two, two + "\nThat is how they look.", '{"name":"Alice"}\n{"name":"Bob"}'):
            with self.subTest(answer=answer):
                self.assertEqual(pi_bridge.parse_reply(answer, True), (answer, []))
                self.assertIsNone(pi_bridge.call_problem(answer, True))
        mixed = line("a") + '\n{"name":"delete_all","arguments":{}}'
        self.assertEqual(pi_bridge.parse_reply(mixed, True), (mixed, []))
        self.assertEqual(pi_bridge.call_problem(mixed, True), ("unknown_tool", "delete_all"))

    def test_the_examples_name_each_platform_s_own_commands(self):
        example = lambda ask, command: ('%s -> {"name": "run_command", "arguments": {"command": "%s"}}'
                                        % (ask, command))
        for platform, specs, memory in (("darwin", "system_profiler SPHardwareDataType", "top -l 1 -n 0"),
                                        ("linux", "lscpu", "free -h"), ("win32", "systeminfo", "systeminfo")):
            with self.subTest(platform=platform), patch("backend.tooling.pi_bridge.sys.platform", platform):
                self.assertEqual(pi_bridge.system_prompt("/work").splitlines()[-2:],
                                 [example("what are this computer's specs", specs),
                                  example("how much memory is in use", memory)])

    def test_write_file_becomes_a_write_action(self):
        self.assertEqual(pi_bridge.proposal({"name": "write_file", "arguments": {"path": "a.md", "content": "hi"}}),
                         {"action": "write", "target": "a.md", "content": "hi", "overwrite": True})

    def test_append_file_is_offered_and_becomes_an_appending_write(self):
        self.assertIn("append_file", [tool["function"]["name"] for tool in pi_bridge.TOOLS])
        self.assertIn("call append_file", pi_bridge.system_prompt(None))
        expected = {"name": "append_file", "arguments": {"path": "todo.txt", "content": "buy eggs"}}
        for reply in ('<tool_call>{"name":"append_file","arguments":{"path":"todo.txt","content":"buy eggs"}}</tool_call>',
                      '{"name":"append_file","arguments":{"target":"todo.txt","content":"buy eggs"}}',
                      "append_file(path='todo.txt', content='buy eggs')"):
            with self.subTest(reply=reply):
                self.assertEqual(pi_bridge.parse_reply(reply, True), ("", [expected]))
        self.assertEqual(pi_bridge.proposal(expected),
                         {"action": "write", "target": "todo.txt", "content": "buy eggs", "append": True})

    def test_the_prompt_shows_an_example_of_adding_to_a_file(self):
        self.assertIn('add bread to shopping.txt -> {"name": "append_file", '
                      '"arguments": {"path": "shopping.txt", "content": "bread"}}',
                      pi_bridge.system_prompt(None).splitlines())

    def _home(self, *folders, name="home"):
        home = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve() / name
        for folder in ("", *folders):
            (home / folder).mkdir(parents=True, exist_ok=True)
        self.enterContext(patch.object(pi_bridge.Path, "home", return_value=home))
        return home

    def test_the_prompt_names_the_user_s_home_desktop_and_documents_folders(self):
        home = self._home("Desktop", "Documents")
        with patch("backend.tooling.pi_bridge.sys.platform", "darwin"):
            prompt = pi_bridge.system_prompt("/work")
        self.assertIn(f"The user's home folder is {home}, their Desktop folder is {home / 'Desktop'} and their "
                      f"Documents folder is {home / 'Documents'}.", prompt)

    def test_only_folders_that_exist_are_named_and_they_are_looked_up_every_time(self):
        home = self._home()
        with patch("backend.tooling.pi_bridge.sys.platform", "darwin"):
            self.assertIn(f"The user's home folder is {home}.", pi_bridge.system_prompt(None))
            # Nothing, not even an example, points the model at a desktop that is not there.
            self.assertNotIn("desktop", pi_bridge.system_prompt(None).lower())
            (home / "Documents").mkdir()
            self.assertIn(f"The user's home folder is {home} and their Documents folder is "
                          f"{home / 'Documents'}.", pi_bridge.system_prompt(None))

    def test_linux_desktop_and_documents_come_from_the_xdg_user_dirs_file(self):
        home = self._home("Schreibtisch", "Dokumente", ".config")
        (home / ".config/user-dirs.dirs").write_text(
            '# written by xdg-user-dirs-update\nXDG_DESKTOP_DIR="$HOME/Schreibtisch"\n'
            'XDG_DOCUMENTS_DIR="$HOME/Dokumente"\nXDG_MUSIC_DIR="$HOME/Musik"\n')
        with patch("backend.tooling.pi_bridge.sys.platform", "linux"), \
                patch.dict(os.environ, {"XDG_CONFIG_HOME": ""}):
            self.assertEqual(pi_bridge.user_folders(),
                             [("home", home), ("Desktop", home / "Schreibtisch"), ("Documents", home / "Dokumente")])
        # An entry that points at the home folder itself (as xdg-user-dirs does for a disabled folder) is no Desktop.
        (home / ".config/user-dirs.dirs").write_text('XDG_DESKTOP_DIR="$HOME/"\n')
        (home / "Desktop").mkdir()
        with patch("backend.tooling.pi_bridge.sys.platform", "linux"), \
                patch.dict(os.environ, {"XDG_CONFIG_HOME": ""}):
            self.assertEqual(pi_bridge.user_folders(), [("home", home), ("Desktop", home / "Desktop")])

    def test_windows_uses_the_onedrive_desktop_and_documents_when_onedrive_moved_them(self):
        home = self._home("Documents", "OneDrive/Desktop")
        with patch("backend.tooling.pi_bridge.sys.platform", "win32"), \
                patch.dict(os.environ, {"OneDrive": str(home / "OneDrive")}):
            self.assertEqual(pi_bridge.user_folders(), [("home", home), ("Desktop", home / "OneDrive/Desktop"),
                                                        ("Documents", home / "Documents")])
        with patch("backend.tooling.pi_bridge.sys.platform", "win32"), patch.dict(os.environ, {"OneDrive": ""}):
            self.assertEqual(pi_bridge.user_folders(), [("home", home), ("Documents", home / "Documents")])

    @SIMULATES_POSIX
    def test_the_prompt_shows_commands_that_make_delete_and_copy_with_each_platform_s_commands(self):
        self._home("Desktop", "Documents")
        # Folders inside the home folder are written with ~, which keeps the prompt short; commands expand it.
        desk, docs = Path("~") / "Desktop", Path("~") / "Documents"
        for platform, mkdir, rm, cp in (("darwin", "mkdir", "rm", "cp"), ("linux", "mkdir", "rm", "cp")):
            with self.subTest(platform=platform), patch("backend.tooling.pi_bridge.sys.platform", platform), \
                    patch.dict(os.environ, {"XDG_CONFIG_HOME": ""}):
                lines = pi_bridge.system_prompt(None).splitlines()
                self.assertTrue(any(line.startswith("- To make a folder, or to delete, copy, move or rename a file, "
                                                    f"call run_command with {mkdir},") for line in lines), lines)
                example = lambda ask, command: f"{ask} -> " + json.dumps(
                    {"name": "run_command", "arguments": {"command": command}})
                self.assertIn(example("make a folder called Work on my desktop", f"{mkdir} {desk / 'Work'}"), lines)
                self.assertIn(example("delete old.txt from my desktop", f"{rm} {desk / 'old.txt'}"), lines)
                self.assertIn(example("copy report.txt from my desktop to my documents",
                                      f"{cp} {desk / 'report.txt'} {docs / 'report.txt'}"), lines)

    def test_windows_gets_no_file_command_examples_because_cmd_would_reread_the_approved_line(self):
        # cmd.exe parses its own line again, so an approved `cmd /c del "x & calc"` could start calc.
        self._home("Desktop", "Documents")
        with patch("backend.tooling.pi_bridge.sys.platform", "win32"):
            prompt = pi_bridge.system_prompt(None)
        self.assertNotIn("cmd /c", prompt)
        self.assertNotIn("To make a folder", prompt)
        self.assertNotIn("make a folder called Work", prompt)

    def test_a_folder_that_cannot_be_checked_is_left_out_instead_of_failing_the_request(self):
        home = self._home("Documents")
        locked = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve() / "locked"
        (locked / "Desk").mkdir(parents=True)
        (home / ".config").mkdir()
        (home / ".config/user-dirs.dirs").write_text(f'XDG_DESKTOP_DIR="{locked}/Desk"\n')
        locked.chmod(0)
        self.addCleanup(locked.chmod, 0o700)
        with patch("backend.tooling.pi_bridge.sys.platform", "linux"), patch.dict(os.environ, {"XDG_CONFIG_HOME": ""}):
            self.assertEqual(pi_bridge.user_folders(), [("home", home), ("Documents", home / "Documents")])
            pi_bridge.system_prompt(None)

    def test_a_relative_xdg_config_home_is_ignored_as_the_xdg_spec_says(self):
        home = self._home("Schreibtisch", ".config")
        (home / ".config/user-dirs.dirs").write_text('XDG_DESKTOP_DIR="$HOME/Schreibtisch"\n')
        with patch("backend.tooling.pi_bridge.sys.platform", "linux"), patch.dict(os.environ, {"XDG_CONFIG_HOME": "rel"}):
            self.assertEqual(pi_bridge.user_folders(), [("home", home), ("Desktop", home / "Schreibtisch")])

    @SIMULATES_POSIX
    def test_a_folder_name_with_shell_characters_is_quoted_so_its_example_is_not_refused(self):
        home = self._home()
        desk = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve() / "R&D"
        desk.mkdir()
        (home / ".config").mkdir()
        (home / ".config/user-dirs.dirs").write_text(f'XDG_DESKTOP_DIR="{desk}"\n')
        with patch("backend.tooling.pi_bridge.sys.platform", "linux"), patch.dict(os.environ, {"XDG_CONFIG_HOME": ""}):
            line = next(line for line in pi_bridge.system_prompt(None).splitlines()
                        if line.startswith("make a folder called Work"))
        self.assertEqual(pi_bridge.proposal(json.loads(line.split(" -> ", 1)[1]))["arguments"], [str(desk / "Work")])

    @SIMULATES_POSIX
    def test_without_a_documents_folder_the_copy_example_stays_in_a_folder_that_exists(self):
        self._home("Desktop")
        with patch("backend.tooling.pi_bridge.sys.platform", "darwin"):
            line = next(line for line in pi_bridge.system_prompt(None).splitlines() if line.startswith("copy "))
        self.assertEqual(line, 'copy report.txt on my desktop to report-copy.txt -> ' + json.dumps(
            {"name": "run_command", "arguments": {"command": "cp ~/Desktop/report.txt ~/Desktop/report-copy.txt"}}))

    @SIMULATES_POSIX
    def test_example_commands_parse_back_to_the_folders_they_name(self):
        home = self._home("Desktop")
        example = lambda: json.loads(next(line for line in pi_bridge.system_prompt(None).splitlines()
                                          if line.startswith("make a folder called Work")).split(" -> ", 1)[1])
        with patch("backend.tooling.pi_bridge.sys.platform", "darwin"), patch.dict(os.environ, {"HOME": str(home), "USERPROFILE": str(home)}):
            self.assertEqual(pi_bridge.proposal(example())["arguments"], [str(home / "Desktop/Work")])
        # A Desktop outside the home folder, with a space in its name, is written in full and quoted.
        elsewhere = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve() / "Jo Drive" / "Desk"
        elsewhere.mkdir(parents=True)
        (home / ".config").mkdir()
        (home / ".config/user-dirs.dirs").write_text(f'XDG_DESKTOP_DIR="{elsewhere}"\n')
        with patch("backend.tooling.pi_bridge.sys.platform", "linux"), patch.dict(os.environ, {"XDG_CONFIG_HOME": ""}):
            self.assertEqual(pi_bridge.proposal(example()), {"action": "command", "executable": "mkdir",
                                                             "arguments": [str(elsewhere / "Work")]})

    def test_the_prompt_shows_replacing_a_file_beside_adding_to_one(self):
        lines = pi_bridge.system_prompt(None).splitlines()
        self.assertIn('replace everything in plan.txt with done -> {"name": "write_file", '
                      '"arguments": {"path": "plan.txt", "content": "done"}}', lines)
        self.assertIn("- To add to a file and keep what is already in it, call append_file with only the new text.",
                      lines)
        self.assertIn("- To create a file, or to replace or overwrite what is in a file, call write_file with the "
                      "full new text.", lines)

    def test_unquoted_shell_syntax_is_refused_and_quoted_text_is_not(self):
        call = lambda command: {"name": "run_command", "arguments": {"command": command}}
        for command in ("ls | wc", "echo hi > ~/test.md", "a && b", "a;b", "sleep 1 &", "cat < x"):
            with self.subTest(command=command), self.assertRaises(Rejected) as caught:
                pi_bridge.proposal(call(command))
            self.assertEqual(caught.exception.reason, "shell_syntax")
        allowed = ["grep 'a|b' notes.txt", 'python3 -c "print(1>0)"']
        if os.name != "nt":
            allowed.append(r"find . -exec cat {} \;")
        for command in allowed:
            with self.subTest(command=command):
                self.assertEqual(pi_bridge.proposal(call(command))["action"], "command")

    def test_a_command_given_as_a_list_cannot_slip_shell_syntax_past_the_check(self):
        split = lambda *parts: ('<tool_call>{"name":"run_command","arguments":{"executable":"%s","arguments":%s}}'
                                "</tool_call>" % (parts[0], json.dumps(list(parts[1:]))))
        for parts in (("echo", "hi", ">", "f.txt"), ("ls", "|", "wc"), ("a", "&&", "b"), ("x", "2>&1"),
                      ("echo", "a", ";", "b")):
            with self.subTest(parts=parts), self.assertRaises(Rejected):
                pi_bridge.proposal(pi_bridge.parse_reply(split(*parts), True)[1][0])
        for parts in (("grep", "a|b", "notes.txt"), ("find", ".", "-exec", "cat", "{}", ";")):
            with self.subTest(parts=parts):
                action = pi_bridge.proposal(pi_bridge.parse_reply(split(*parts), True)[1][0])
                self.assertEqual(action["arguments"], list(parts[1:]))

    def test_a_leading_tilde_is_expanded_and_shown(self):
        action = pi_bridge.proposal({"name": "run_command", "arguments": {"command": "touch ~/x.txt a~b"}})
        self.assertEqual(action["arguments"], [os.path.expanduser("~/x.txt"), "a~b"])

    def test_a_missing_file_receipt_names_only_the_reason(self):
        # A hint meant for the model was repeated to the user.
        text = pi_bridge.receipt_text({"status": "rejected", "outcome": "not_found"})
        self.assertIn("not run", text)
        self.assertIn("does not exist", text)
        self.assertNotIn("write_file", text)

    def test_unknown_and_incomplete_calls_are_named(self):
        cases = [
            ('<tool_call>{"name":"delete_all","arguments":{}}</tool_call>', True, ("unknown_tool", "delete_all")),
            ('{"name":"delete_all","arguments":{}}', True, ("unknown_tool", "delete_all")),
            ('{"name":"list_folder","arguments":{}', True, ("incomplete_call", "")),
            ('<tool_call>\n{"name": "read_', True, ("incomplete_call", "")),
            ('{"name":"read_file","arguments":{"path":"a"}}', False, ("action_limit", "read_file")),
            ('{"name":"Alice","age":3}', True, None),
            ('{"name": "Alice", "age": 30}\n\nThat is the JSON object you asked for.', True, None),
            ('{"name":"Alice"}\n{"name":"Bob"}', True, None),
            ('{"name":"Alice","age":30,}', True, None),
            ('{"name": "magnite", "version": "1.0.0"}\nSave this as package.json.', True, None),
            ('{"answer":"hi"}', True, None),
            ('A call looks like {"name":"x","arguments":{}} in this format.', True, None),
            ("Paris is the capital.", True, None),
        ]
        for raw, offered, expected in cases:
            with self.subTest(raw=raw):
                self.assertEqual(pi_bridge.call_problem(raw, offered), expected)

    def test_receipts_describe_output_and_refusals(self):
        text = pi_bridge.receipt_text({"status": "completed", "outcome": "completed", "exit_code": 0,
                                       "output": "Python 3.13.1\n"})
        self.assertIn("Exit code: 0", text)
        self.assertIn("Python 3.13.1", text)
        self.assertIn("denied", pi_bridge.receipt_text({"status": "denied"}))
        self.assertIn("not run", pi_bridge.receipt_text({"status": "rejected", "outcome": "invalid_action"}))


class PiBridgeTests(unittest.TestCase):
    def setUp(self):
        try:
            pi_bridge.node_path()
        except (ValueError, OSError) as exc:
            # CI sets MAGNITE_REQUIRE_PI so a missing runtime is a failure, not a silent skip.
            if os.environ.get("MAGNITE_REQUIRE_PI"):
                self.fail(f"MAGNITE_REQUIRE_PI is set but the Pi runtime is unavailable: {exc}")
            self.skipTest("Install the optional pinned Pi runtime to exercise its subprocess")

    def test_native_tool_calls_round_trip_with_output_and_four_proposal_limit(self):
        seen = []

        def generate(messages, tools, engine, stop, native):
            seen.append((messages, tools))
            if len(seen) == 1:
                self.assertEqual(messages[0]["role"], "system")
                self.assertIn("/work", messages[0]["content"])
                return ('<tool_call>{"name":"run_command","arguments":{"executable":"python3",'
                        '"arguments":["--version"]}}</tool_call>')
            if len(seen) == 2:
                self.assertEqual(messages[-2]["tool_calls"][0]["function"],
                                 {"name": "run_command", "arguments": {"command": "python3 --version"}})
                self.assertEqual(messages[-1]["role"], "tool")
                self.assertIn("Python 3.13.1", messages[-1]["content"])
                return "You have Python 3.13.1."
            raise AssertionError("unexpected turn")

        calls = []

        def approve(proposal):
            calls.append(proposal)
            return {"status": "completed", "outcome": "completed", "exit_code": 0, "output": "Python 3.13.1"}

        with patch("backend.tooling.pi_bridge._generate", side_effect=generate):
            result = pi_bridge.run("Which Python do I have?", object(), approve, Event(), working_directory="/work")
        self.assertEqual(result, "You have Python 3.13.1.")
        self.assertEqual(calls, [{"action": "command", "executable": "python3", "arguments": ["--version"]}])

    def test_every_tool_turn_has_exactly_one_leading_system_message(self):
        # Pi adds its own empty system message unless it is given the prompt; templates
        # such as Mistral and Gemma reject a second system message.
        turns = []

        def generate(messages, tools, engine, stop, native):
            turns.append(messages)
            if len(turns) == 1:
                return '{"name":"read_file","arguments":{"path":"notes.md"}}'
            return "Done."

        approve = lambda proposal: {"status": "completed", "outcome": "completed", "output": "text"}
        with patch("backend.tooling.pi_bridge._generate", side_effect=generate):
            pi_bridge.run("Read my notes", object(), approve, Event(), working_directory="/work")
        self.assertEqual(len(turns), 2)
        for messages in turns:
            self.assertEqual(sum(m["role"] == "system" for m in messages), 1)
            self.assertEqual(messages[0]["role"], "system")
            self.assertIn("/work", messages[0]["content"])

    def test_a_tool_call_cut_off_at_the_token_cap_is_reported_not_answered(self):
        engine = SimpleNamespace(count_tokens=lambda text: pi_bridge.TURN_TOKENS)
        cut = '<tool_call>\n{"name": "run_command", "arguments": {"command": "python3 -'
        approve = lambda proposal: self.fail("a cut-off call must never be proposed")
        with patch("backend.tooling.pi_bridge._generate", return_value=cut):
            with self.assertRaisesRegex(RuntimeError, "cut off"):
                pi_bridge.run("Check Python", engine, approve, Event())

    def test_a_json_protocol_call_cut_off_at_the_token_cap_is_reported(self):
        engine = SimpleNamespace(count_tokens=lambda text: pi_bridge.TURN_TOKENS)
        with patch("backend.tooling.pi_bridge._generate", return_value='{"name":"read_file","arguments":{"pa'):
            with self.assertRaisesRegex(RuntimeError, "cut off"):
                pi_bridge.run("Read it", engine, lambda proposal: self.fail("no proposal"), Event())

    def test_a_long_answer_cut_off_at_the_token_cap_says_so(self):
        engine = SimpleNamespace(count_tokens=lambda text: pi_bridge.TURN_TOKENS)
        with patch("backend.tooling.pi_bridge._generate", return_value="The first half of a long answer"):
            result = pi_bridge.run("Explain", engine, lambda proposal: {}, Event())
        self.assertTrue(result.startswith("The first half of a long answer"))
        self.assertIn("cut off", result)

    def test_an_answer_under_the_cap_is_returned_unchanged(self):
        engine = SimpleNamespace(count_tokens=lambda text: 12)
        with patch("backend.tooling.pi_bridge._generate", return_value="Short answer."):
            self.assertEqual(pi_bridge.run("Explain", engine, lambda proposal: {}, Event()), "Short answer.")

    def test_denials_continue_until_the_action_budget_and_then_answer(self):
        turns = []

        def generate(messages, tools, engine, stop, native):
            turns.append(tools)
            if len(turns) <= 5:
                return '{"name":"open_target","arguments":{"target":"https://example.com"}}'
            self.assertIn("action limit", messages[-1]["content"])
            self.assertEqual(sum("denied" in m["content"] for m in messages if m["role"] == "tool"), 4)
            return "The proposed actions were denied."

        calls = []

        def deny(proposal):
            calls.append(proposal)
            return {"status": "denied"}

        refused = []
        with patch("backend.tooling.pi_bridge._generate", side_effect=generate):
            result = pi_bridge.run("Ask to open a website", object(), deny, Event(),
                                   reject=lambda *args: refused.append(args))
        self.assertEqual([(kind, reason) for kind, _, reason in refused], [("open", "action_limit")])
        self.assertIn("denied", result)
        self.assertEqual(calls, [{"action": "open", "target": "https://example.com"}] * 4)
        self.assertEqual(turns[-1], [])

    def test_several_calls_in_one_reply_are_each_proposed_up_to_the_limit(self):
        tagged = lambda n: '<tool_call>{"name":"run_command","arguments":{"command":"echo %d"}}</tool_call>' % n
        replies = iter(["".join(map(tagged, range(5))), "Done."])
        asked, refused = [], []

        def approve(proposal):
            asked.append(proposal["arguments"][0])
            return {"status": "denied" if len(asked) == 1 else "completed", "outcome": "completed"}

        with patch("backend.tooling.pi_bridge._generate", side_effect=lambda *args: next(replies)):
            result = pi_bridge.run("Echo", object(), approve, Event(),
                                   reject=lambda *args: refused.append(args[2]))
        self.assertEqual((asked, refused, result), (["0", "1", "2", "3"], ["action_limit"], "Done."))

    def test_a_call_that_cannot_run_beside_good_ones_is_still_shown(self):
        raw = ('<tool_call>{"name":"run_command","arguments":{"command":"echo 1"}}</tool_call>'
               '<tool_call>{"name":"delete_all","arguments":{}}</tool_call>'
               '<tool_call>{"name":"run_command","arguments":{"comm')
        replies = iter([raw, "Done."])
        asked, refused = [], []

        def approve(proposal):
            asked.append(proposal["arguments"][0])
            return {"status": "completed", "outcome": "completed"}

        with patch("backend.tooling.pi_bridge._generate", side_effect=lambda *args: next(replies)):
            pi_bridge.run("Echo", object(), approve, Event(),
                          reject=lambda kind, action, reason: refused.append((action["target"], reason)))
        self.assertEqual((asked, refused), (["1"], [("delete_all", "unknown_tool"), ("", "incomplete_call")]))

    def test_several_results_reach_a_model_without_a_tool_format_as_one_turn(self):
        # Templates such as Gemma and Mistral reject two user turns in a row.
        result = lambda text: {"role": "tool", "name": "run_command", "content": text}
        flat = pi_bridge._plain_messages(
            [{"role": "user", "content": "Check"}, {"role": "assistant", "content": "", "tool_calls": [
                {"function": {"name": "run_command", "arguments": {"command": "a"}}},
                {"function": {"name": "run_command", "arguments": {"command": "b"}}}]},
             result("first-output"), result("second-output")], [])
        self.assertEqual([message.role.value for message in flat], ["user", "assistant", "user"])
        self.assertEqual(flat[-1].content, "Tool result for run_command:\nfirst-output\n\n"
                                           "Tool result for run_command:\nsecond-output")

    def test_a_refusal_before_approval_is_reported_to_the_caller(self):
        replies = iter(['{"name":"run_command","arguments":{"command":"ls | wc"}}', "Done."])
        refused = []
        with patch("backend.tooling.pi_bridge._generate", side_effect=lambda *args: next(replies)):
            pi_bridge.run("List", object(), lambda proposal: self.fail("never proposed"), Event(),
                          reject=lambda *args: refused.append(args))
        self.assertEqual([(kind, reason) for kind, _, reason in refused], [("command", "shell_syntax")])

    def test_an_unknown_tool_gets_a_plain_message_and_a_record(self):
        refused = []
        with patch("backend.tooling.pi_bridge._generate",
                   return_value='<tool_call>{"name":"delete_all","arguments":{}}</tool_call>'):
            result = pi_bridge.run("Clean up", object(), lambda p: self.fail("never"), Event(),
                                   reject=lambda *args: refused.append(args))
        self.assertEqual(result, "Nothing ran: the model asked for a tool Magnite does not have (delete_all).")
        self.assertEqual([(kind, reason) for kind, _, reason in refused], [("unknown", "unknown_tool")])

    def test_reminders_reach_the_model_only(self):
        for status, reminded in (("completed", True), ("denied", False), ("failed", False)):
            turns = []
            replies = iter(['{"name":"read_file","arguments":{"path":"a"}}',
                            "Done. " + pi_bridge.STEP_REMINDER])

            def generate(messages, tools, engine, stop, native):
                turns.append([dict(message) for message in messages])
                return next(replies)

            with self.subTest(status=status), patch("backend.tooling.pi_bridge._generate", side_effect=generate):
                result = pi_bridge.run("Read my notes", object(),
                                       lambda p: {"status": status, "outcome": status}, Event())
                self.assertEqual(turns[0][-1]["content"], "Read my notes\n\n" + pi_bridge.REQUEST_REMINDER)
                self.assertEqual(turns[1][-1]["content"].endswith(pi_bridge.STEP_REMINDER), reminded)
                self.assertEqual(result, "Done.")

    def test_text_agent_passes_instructions_and_keeps_action_shaped_text_as_data(self):
        proposed = '{"action":"open","target":"https://example.com"}'

        def generate(messages, tools, engine, stop, native):
            self.assertEqual(messages, [{"role": "system", "content": "Summarize the request."},
                                        {"role": "user", "content": "A request"}])
            self.assertEqual((tools, native), ([], False))
            return proposed

        with patch("backend.tooling.pi_bridge._generate", side_effect=generate):
            self.assertEqual(pi_bridge.run("A request", object(), None, Event(),
                                           instructions="Summarize the request."), proposed)

    def test_cancelling_a_pi_proposal_stops_the_bridge(self):
        stop = Event()

        def generate(*args):
            return '{"name":"open_target","arguments":{"target":"https://example.com"}}'

        def cancel(_proposal):
            stop.set()
            return {"status": "cancelled"}

        with patch("backend.tooling.pi_bridge._generate", side_effect=generate):
            with self.assertRaisesRegex(RuntimeError, "cancelled"):
                pi_bridge.run("Ask to open a website", object(), cancel, stop)


def _kill_pi_bridge():
    """Kill the Node worker this test process started."""
    for child in psutil.Process().children(recursive=True):
        try:
            if any(part.endswith("worker.mjs") for part in child.cmdline()):
                child.kill()
                child.wait(5)
        except psutil.NoSuchProcess:
            pass


class BridgeDeathTests(unittest.TestCase):
    """The real bridge and the real broker; only execution and the model are replaced."""

    def setUp(self):
        PiBridgeTests.setUp(self)  # Skip, or fail in CI, without the Pi runtime.
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.home = Path(folder.name).resolve()
        environment = patch.dict(os.environ, {"MAGNITE_HOME": str(self.home)})
        environment.start()
        self.addCleanup(environment.stop)
        database = str(self.home / "runs.db")
        BlueprintStore(database)
        with connection(database) as conn:
            conn.execute("INSERT INTO runs (id, blueprint_id, status, created_at, summary, snapshot) "
                         "VALUES ('run', 'b', 'running', 't', '{}', '{}')")
        self.broker = ToolBroker(database)

    def start_task(self, generate):
        stop, alive, errors = Event(), [], []
        self.addCleanup(stop.set)

        def approve(proposal):
            return self.broker.perform("run", "assistant", proposal, self.home, stop,
                                       alive=alive[0] if alive else None)

        def work():
            try:
                pi_bridge.run("List the files", object(), approve, stop, working_directory=str(self.home),
                              watch=alive.append)
            except Exception as exc:
                errors.append(exc)

        patcher = patch("backend.tooling.pi_bridge._generate", side_effect=generate)
        patcher.start()
        self.addCleanup(patcher.stop)
        thread = Thread(target=work)
        thread.start()
        return thread, errors

    def pending(self):
        deadline = monotonic() + 20
        while monotonic() < deadline:
            for item in self.broker.list("run"):
                if item.status == "pending":
                    return item
            sleep(0.05)
        self.fail("no approval was offered")

    def decide(self, item):
        return self.broker.decide("run", item.id, Decision(decision="approve_once", fingerprint=item.fingerprint))

    def test_a_dead_bridge_withdraws_the_waiting_approval(self):
        with patch("backend.tooling.actions.execute") as execute:
            thread, errors = self.start_task(lambda *args: '{"name":"list_folder","arguments":{}}')
            item = self.pending()
            _kill_pi_bridge()
            thread.join(timeout=10)
            self.assertFalse(thread.is_alive())
            with self.assertRaises(ApprovalConflict):
                self.decide(item)
        execute.assert_not_called()
        [record] = self.broker.list("run")
        self.assertEqual((record.status, record.outcome), ("cancelled", "bridge_stopped"))
        self.assertRegex(str(errors[0]), "The Pi bridge stopped before answering")

    def test_approving_just_as_the_bridge_dies_runs_nothing(self):
        with patch("backend.tooling.actions.execute") as execute:
            thread, errors = self.start_task(lambda *args: '{"name":"list_folder","arguments":{}}')
            item = self.pending()
            _kill_pi_bridge()
            try:
                self.decide(item)
            except ApprovalConflict:
                pass
            thread.join(timeout=10)
            self.assertFalse(thread.is_alive())
        execute.assert_not_called()

    def test_a_bridge_that_dies_during_a_model_turn_is_named_in_the_error(self):
        def generate(*args):
            _kill_pi_bridge()
            return "An answer."

        thread, errors = self.start_task(generate)
        thread.join(timeout=20)
        self.assertRegex(str(errors[0]), "The Pi bridge stopped before answering")

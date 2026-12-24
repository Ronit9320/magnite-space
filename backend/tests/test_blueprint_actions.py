"""Run command and Open: explicit Tool steps that take their values from wires."""

from __future__ import annotations

import os
import stat
import sys
import time
import unittest
from unittest.mock import patch

from backend.blueprints import commands
from backend.tooling.actions import ActionResult
from test_blueprints import blueprint, edge, node
from test_blueprint_workflows import WorkflowTestCase

S = {"type": "string"}
I = {"type": "integer"}
O = {"type": "object"}

POSIX = os.name != "nt"


def command_graph(command, fields=("path",), **settings):
    nodes = [node(name, "input", "input", outputs={"value": S}) for name in fields]
    nodes.append(node("run", "tool", "run-command", inputs={name: S for name in fields}, outputs={"receipt": O},
                      command=command, **settings))
    nodes.append(node("result", "output", "output", inputs={"value": O}, outputs={"value": O}))
    edges = [edge(name, "run", in_port=name) for name in fields] + [edge("run", "result", out_port="receipt")]
    return blueprint(*nodes, edges=edges, name="Notify")


class CommandWordsTests(unittest.TestCase):
    def test_each_value_fills_only_its_own_word(self):
        hostile = "x; rm -rf ~ | cat $(id) `id` > out"
        program, arguments = commands.fill_command('notify.sh --file={path} "{path} done" -', {"path": hostile})
        self.assertEqual(program, "notify.sh")
        self.assertEqual(arguments, ["--file=" + hostile, hostile + " done", "-"])

    def test_non_text_values_are_json_and_braces_stay_literal(self):
        _, arguments = commands.fill_command("tool {n} {{literal}} {row}", {"n": 3, "row": {"a": 1}})
        self.assertEqual(arguments, ["3", "{literal}", '{"a": 1}'])

    def test_rejected_templates(self):
        for template, reason in (("", "Enter the command"), ("   ", "Enter the command"),
                                 ("{program} x", "first word"), ("run 'unclosed", "unmatched quote"),
                                 ("run " + " ".join(["a"] * 33), "at most 32"), ('"" {path}', "program to run"),
                                 ('sh -c "echo {msg}"', "runs its arguments"),
                                 ("/usr/bin/python3 -c {code}", "runs its arguments"),
                                 ("cmd.exe /c type {file}", "runs its arguments"),
                                 ("notify.sh\u00a0{path}", "first word")):
            with self.subTest(template=template), self.assertRaisesRegex(ValueError, reason):
                commands.command_words(template)

    def test_interpreters_without_fields_are_allowed(self):
        self.assertEqual(commands.command_words("python3 scripts/report.py"), ["python3", "scripts/report.py"])
        self.assertEqual(commands.command_words("scripts/sh-notify {path}")[0], "scripts/sh-notify")

    def test_a_value_with_a_newline_is_named(self):
        self.assertEqual(commands.field_of_bad_value("run {a} {b}", {"a": "ok", "b": "two\nlines"}), "b")
        self.assertIsNone(commands.field_of_bad_value("run {a}", {"a": "one line"}))


class ActionContractTests(WorkflowTestCase):
    def issues_of(self, graph):
        return self.client.post("/blueprints/validate", json=graph).json()["issues"]

    def test_ports_must_match_the_template_fields(self):
        self.assertEqual(self.issues_of(command_graph("notify.sh {path}")), [])
        unused = command_graph("notify.sh", fields=("path",))
        self.assertTrue(any(i["code"] == "invalid_ports" for i in self.issues_of(unused)))
        missing = command_graph("notify.sh {path} {other}")
        self.assertTrue(any(i["code"] == "invalid_ports" for i in self.issues_of(missing)))

    def test_bad_templates_fail_at_command(self):
        for template in ("{path}", "notify.sh 'x", ""):
            with self.subTest(template=template):
                issues = self.issues_of(command_graph(template, fields=("path",)))
                self.assertTrue(any(i["path"] == "command" for i in issues), issues)

    def test_only_run_command_takes_a_command(self):
        graph = blueprint(
            node("target", "input", "input", outputs={"value": S}),
            node("open", "tool", "open", inputs={"target": S}, outputs={"receipt": O}, command="x"),
            node("result", "output", "output", inputs={"value": O}, outputs={"value": O}),
            edges=[edge("target", "open", in_port="target"), edge("open", "result", out_port="receipt")])
        self.assertTrue(any(i["path"] == "command" for i in self.issues_of(graph)))
        del graph["nodes"][1]["command"]
        self.assertEqual(self.issues_of(graph), [])

    def test_time_limit_is_bounded(self):
        response = self.client.post("/blueprints/validate", json=command_graph("notify.sh {path}", timeout_s=601))
        self.assertEqual(response.status_code, 422)

    def test_fixture_receipts(self):
        saved = self.save(command_graph("notify.sh {path}"))
        approved = {"receipt": {"decision": "approved", "exit_code": 0}}
        response = self.client.post(f"/blueprints/{saved['id']}/runs", json={
            "mode": "fixture", "inputs": {"path": "a.csv"}, "revision": saved["revision"],
            "fixtures": {"run": {"outputs": approved}}})
        run = self.finish(response)
        self.assertEqual((run["status"], run["results"]["result"]["exit_code"]), ("passed", 0))
        response = self.client.post(f"/blueprints/{saved['id']}/runs", json={
            "mode": "fixture", "inputs": {"path": "a.csv"}, "revision": saved["revision"],
            "fixtures": {"run": {"outputs": {"receipt": {"decision": "denied"}}}}})
        self.assertEqual(self.finish(response)["error"]["code"], "tool_denied")


@unittest.skipUnless(POSIX, "uses a POSIX shell script")
class RunCommandTests(WorkflowTestCase):
    def setUp(self):
        super().setUp()
        self.work = self.home / "tool-workspace"
        (self.work / "scripts").mkdir(parents=True)
        self.script("args.sh", 'echo "count=$#"\nfor a in "$@"; do echo "arg=$a"; done\n')
        self.script("fail.sh", 'echo "bad input" >&2\nexit 3\n')
        self.script("slow.sh", "sleep 30\n")

    def script(self, name, body):
        path = self.work / "scripts" / name
        path.write_text("#!/bin/sh\n" + body)
        path.chmod(path.stat().st_mode | stat.S_IXUSR)

    def approve(self, response):
        self.assertEqual(response.status_code, 202, response.text)
        path = f"/blueprints/runs/{response.json()['id']}"
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            records = self.client.get(path + "/approvals").json()
            pending = next((item for item in records if item["status"] == "pending"), None)
            if pending is not None:
                decided = self.client.post(f"{path}/approvals/{pending['id']}/decision", json={
                    "decision": "approve_once", "fingerprint": pending["fingerprint"]})
                self.assertEqual(decided.status_code, 200, decided.text)
                return pending, response
            if self.client.get(path).json()["status"] not in ("queued", "running"):
                return None, response
            time.sleep(0.02)
        self.fail("No approval was requested")

    def test_hostile_value_is_one_argument_and_the_card_shows_the_exact_command(self):
        hostile = "a b; echo INJECTED $(id) `id` | cat > pwned"
        saved = self.save(command_graph('scripts/args.sh {path} "-- {path}"'))
        pending, response = self.approve(self.start(saved, {"path": hostile}))
        self.assertEqual(pending["action"]["arguments"], [hostile, "-- " + hostile])
        self.assertEqual(pending["action"]["timeout_s"], 60)
        self.assertTrue(pending["action"]["executable"].endswith("scripts/args.sh"))
        run = self.finish(response)
        self.assertEqual(run["status"], "passed", run.get("error"))
        receipt = run["results"]["result"]
        self.assertEqual((receipt["exit_code"], receipt["decision"]), (0, "approved"))
        self.assertEqual(receipt["output"].splitlines(), ["count=2", "arg=" + hostile, "arg=-- " + hostile])
        self.assertFalse((self.work / "pwned").exists())

    def test_newline_value_fails_before_any_approval(self):
        saved = self.save(command_graph("scripts/args.sh {path}"))
        response = self.start(saved, {"path": "one\ntwo"})
        run = self.finish(response)
        self.assertEqual((run["status"], run["error"]["path"]), ("failed", "inputs.path"))
        self.assertEqual(self.client.get(f"/blueprints/runs/{response.json()['id']}/approvals").json(), [])

    def test_missing_program_fails_without_approval(self):
        saved = self.save(command_graph("scripts/missing.sh {path}"))
        run = self.finish(self.start(saved, {"path": "x"}))
        self.assertEqual((run["status"], run["error"]["code"]), ("failed", "invalid_tool_action"))

    def test_nonzero_exit_fails_unless_allowed(self):
        saved = self.save(command_graph("scripts/fail.sh {path}"))
        _, response = self.approve(self.start(saved, {"path": "x"}))
        run = self.finish(response)
        self.assertEqual((run["status"], run["error"]["code"]), ("failed", "tool_nonzero_exit"))
        self.assertIn("code 3", run["error"]["message"])
        self.assertIn("bad input", run["error"]["message"])
        saved = self.save(command_graph("scripts/fail.sh {path}", allow_failure=True))
        _, response = self.approve(self.start(saved, {"path": "x"}))
        run = self.finish(response)
        self.assertEqual(run["status"], "passed", run.get("error"))
        self.assertEqual(run["results"]["result"]["exit_code"], 3)

    def test_timeout_stops_the_command(self):
        saved = self.save(command_graph("scripts/slow.sh {path}", timeout_s=1))
        pending, response = self.approve(self.start(saved, {"path": "x"}))
        self.assertEqual(pending["action"]["timeout_s"], 1)
        run = self.finish(response, timeout=15)
        self.assertEqual((run["status"], run["error"]["code"]), ("failed", "tool_timed_out"))
        self.assertIn("within 1 s", run["error"]["message"])

    def test_failure_path_receives_the_error(self):
        graph = command_graph("scripts/fail.sh {path}")
        graph["nodes"][1]["on_failure"] = {"then": "fallback"}
        graph["nodes"].append(node("rescued", "output", "output", inputs={"value": O}, outputs={"value": O}))
        graph["edges"].append(edge("run", "rescued", out_port="failed"))
        _, response = self.approve(self.start(self.save(graph), {"path": "x"}))
        run = self.finish(response)
        self.assertEqual(run["status"], "passed", run.get("error"))
        self.assertEqual(run["results"]["rescued"]["error"]["code"], "tool_nonzero_exit")


class OpenTests(WorkflowTestCase):
    def graph(self):
        return blueprint(
            node("target", "input", "input", outputs={"value": S}),
            node("open", "tool", "open", inputs={"target": S}, outputs={"receipt": O}),
            node("result", "output", "output", inputs={"value": O}, outputs={"value": O}),
            edges=[edge("target", "open", in_port="target"), edge("open", "result", out_port="receipt")], name="Open")

    def open_after_approval(self, target):
        saved = self.save(self.graph())
        response = self.start(saved, {"target": target})
        self.assertEqual(response.status_code, 202, response.text)
        path = f"/blueprints/runs/{response.json()['id']}"
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            run = self.client.get(path).json()
            if run["status"] not in ("queued", "running"):
                return run, None
            pending = [item for item in self.client.get(path + "/approvals").json() if item["status"] == "pending"]
            if pending:
                self.client.post(f"{path}/approvals/{pending[0]['id']}/decision", json={
                    "decision": "approve_once", "fingerprint": pending[0]["fingerprint"]})
                return self.finish(response), pending[0]
            time.sleep(0.02)
        self.fail("The run did not finish")

    def test_opens_a_url_and_a_file_after_approval(self):
        (self.home / "tool-workspace").mkdir(exist_ok=True)
        (self.home / "tool-workspace" / "report.md").write_text("# R")
        with patch("backend.tooling.actions.subprocess.Popen") as popen, \
                patch("backend.tooling.actions.shutil.which", return_value="/usr/bin/xdg-open"), \
                patch.object(sys, "platform", "linux"):
            popen.return_value.wait.return_value = 0
            for target in ("https://example.com/page", "report.md"):
                with self.subTest(target=target):
                    run, pending = self.open_after_approval(target)
                    self.assertEqual(run["status"], "passed", run.get("error"))
                    self.assertEqual(run["results"]["result"]["outcome"], "dispatched")
                    self.assertEqual(pending["kind"], "open")

    def test_refused_targets_fail_the_step(self):
        for target in ("javascript:alert(1)", "file:///etc/passwd", "https://user:pw@example.com", "../outside.md",
                       "missing.md", "a\nb", "x" * 5000):
            with self.subTest(target=target[:40]):
                run, pending = self.open_after_approval(target)
                self.assertIsNone(pending)
                self.assertEqual((run["status"], run["error"]["code"]), ("failed", "invalid_tool_action"))
                self.assertNotIn("pydantic", run["error"]["message"])


class ChildApprovalTests(WorkflowTestCase):
    """A child workflow's approvals are asked for, shown on the step that runs it, and obeyed."""

    def open_child(self):
        return self.save(blueprint(
            node("target", "input", "input", outputs={"value": S}),
            node("open", "tool", "open", inputs={"target": S}, outputs={"receipt": O}),
            node("result", "output", "output", inputs={"value": O}, outputs={"value": O}),
            edges=[edge("target", "open", in_port="target"), edge("open", "result", out_port="receipt")], name="Open"))

    def command_child(self):
        script = self.home / "tool-workspace" / ("notify.exe" if os.name == "nt" else "notify.sh")
        script.parent.mkdir(exist_ok=True)
        script.write_text("#!/bin/sh\n")  # Never run: the action itself is replaced.
        script.chmod(0o755)
        return self.save(command_graph(f'"{script.as_posix()}" {{path}}'))

    def agent_free_approval_child(self):
        return self.save(blueprint(
            node("target", "input", "input", outputs={"value": O}),
            node("ask", "tool", "approval", inputs={"value": O}, outputs={"receipt": O}),
            node("result", "output", "output", inputs={"value": O}, outputs={"value": O}),
            edges=[edge("target", "ask"), edge("ask", "result", out_port="receipt")], name="Ask"))

    def run_parent(self, child, entry, value, kind, decision="approve_once"):
        workflow = node("run", "workflow", "run-blueprint", inputs={entry: child["blueprint"]["nodes"][0]["outputs"]["value"]},
                        outputs={"result": O}, blueprint_id=child["id"], revision=1)
        parent = self.save(blueprint(
            node("request", "input", "input", outputs={"value": workflow["inputs"][entry]}), workflow,
            node("final", "output", "output", inputs={"value": O}, outputs={"value": O}),
            edges=[edge("request", "run", in_port=entry), edge("run", "final", out_port="result")], name="Parent"))
        with patch("backend.tooling.actions.execute", return_value=ActionResult("completed", 0, "done")) as execute:
            response = self.start(parent, {"request": value})
            path = f"/blueprints/runs/{response.json()['id']}"
            deadline = time.monotonic() + 8
            while not (items := self.client.get(path + "/approvals").json()):
                run = self.client.get(path).json()
                self.assertIn(run["status"], ("queued", "running"), run.get("error"))
                self.assertLess(time.monotonic(), deadline)
                time.sleep(0.02)
            self.assertEqual((items[0]["kind"], items[0]["node_id"]), (kind, "run"))
            self.client.post(f"{path}/approvals/{items[0]['id']}/decision",
                             json={"decision": decision, "fingerprint": items[0]["fingerprint"]})
            run = self.finish(response)
        return run, execute.call_count

    def test_open_command_and_approval_steps_run_inside_a_child(self):
        link = "https://example.com/"
        for child, entry, value, kind in ((self.open_child(), "target", link, "open"),
                                          (self.command_child(), "path", "x", "command"),
                                          (self.agent_free_approval_child(), "target",
                                           {"action": "open", "target": link}, "open")):
            with self.subTest(kind=kind, name=child["blueprint"]["name"]):
                run, executed = self.run_parent(child, entry, value, kind)
                self.assertEqual((run["status"], executed), ("passed", 1), run.get("error"))
                run, executed = self.run_parent(child, entry, value, kind, decision="deny")
                self.assertEqual((run["status"], executed), ("failed", 0))
                self.assertEqual(run["error"]["code"], "tool_denied")


if __name__ == "__main__":
    unittest.main()

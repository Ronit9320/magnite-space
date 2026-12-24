"""Reading folders and writing files through the approval broker, and the Files node."""

from __future__ import annotations

import json
import os
import tempfile
import tracemalloc
import unittest
from pathlib import Path
from threading import Event
from unittest.mock import patch

from backend.tooling import actions
from backend.tooling.approvals import fingerprint
import test_tool_approvals as _tools


class _BrokerRuns(unittest.TestCase):
    """Runs one approval node through the real API, as Test cases and the canvas do."""

    setUp = _tools.ToolApprovalTests.setUp
    fake_agent = staticmethod(_tools.ToolApprovalTests.fake_agent)
    start = _tools.ToolApprovalTests.start
    wait_for = _tools.ToolApprovalTests.wait_for
    pending = _tools.ToolApprovalTests.pending
    terminal = _tools.ToolApprovalTests.terminal
    decide = _tools.ToolApprovalTests.decide


class FileActionTests(_BrokerRuns):
    def test_read_files_returns_text_rows_after_one_approval(self):
        inbox = self.home / "inbox"
        inbox.mkdir()
        (inbox / "b.txt").write_text("second")
        (inbox / "a.md").write_text("# First")
        (inbox / "skip.bin").write_bytes(b"\0\1\2")
        path = self.start("blueprints", {"action": "read-files", "target": "inbox", "pattern": "*"})
        pending = self.pending(path)
        self.assertEqual(pending["kind"], "read-files")
        self.assertEqual((pending["action"]["files"], pending["action"]["sample"]), (3, ["a.md", "b.txt", "skip.bin"]))
        self.assertEqual(self.decide(path, pending).status_code, 200)
        run = self.terminal(path)
        self.assertEqual(len(self.client.get(path + "/approvals").json()), 1)
        rows = run["results"]["result"]["data"]
        self.assertEqual([row["name"] for row in rows], ["a.md", "b.txt", "skip.bin"])
        self.assertEqual(rows[0], {"path": str(inbox / "a.md"), "name": "a.md", "text": "# First"})
        self.assertEqual((rows[2]["text"], rows[2]["skipped"]), ("", "binary"))

    def test_file_data_is_not_in_audit(self):
        (self.home / "secret.txt").write_text("audit-marker")
        path = self.start("blueprints", {"action": "read-files", "target": ".", "pattern": "*.txt"})
        self.assertEqual(self.decide(path, self.pending(path)).status_code, 200)
        self.assertIn("audit-marker", json.dumps(self.terminal(path)["results"]))
        self.assertNotIn("audit-marker", json.dumps(self.client.get(path + "/approvals").json()))

    def test_write_creates_the_file_after_approval(self):
        # Magnite's own data folder is never written, apart from its tool workspace.
        target = "tool-workspace/out/report.md"
        path = self.start("blueprints", {"action": "write", "target": target, "content": "# Report"})
        self.assertEqual(self.terminal(path)["status"], "failed")  # The parent folder must exist.
        out = self.home / "tool-workspace" / "out"
        out.mkdir(parents=True)
        path = self.start("blueprints", {"action": "write", "target": target, "content": "# Report"})
        pending = self.pending(path)
        self.assertEqual((pending["kind"], pending["action"]["bytes"], pending["action"]["preview"]),
                         ("write", 8, "# Report"))
        self.assertEqual(self.decide(path, pending).status_code, 200)
        receipt = self.terminal(path)["results"]["result"]
        self.assertEqual(receipt["status"], "completed")
        self.assertEqual((out / "report.md").read_text(), "# Report")
        self.assertEqual([p.name for p in out.iterdir()], ["report.md"])  # No temp file left.


class FileActionPrepareTests(unittest.TestCase):
    def setUp(self):
        self.folder = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()

    def test_read_files_over_limit_fails_before_approval(self):
        for name in ("a.txt", "b.txt", "c.txt"):
            (self.folder / name).write_text(name)
        with self.assertRaisesRegex(ValueError, "3 files match"):
            actions.prepare({"action": "read-files", "target": ".", "limit": 2}, self.folder)

    def test_read_files_requires_a_folder(self):
        (self.folder / "a.txt").write_text("a")
        with self.assertRaisesRegex(ValueError, "folder"):
            actions.prepare({"action": "read-files", "target": "a.txt"}, self.folder)

    def test_write_refuses_existing_file_without_overwrite(self):
        (self.folder / "report.md").write_text("old")
        with self.assertRaisesRegex(ValueError, "already exists"):
            actions.prepare({"action": "write", "target": "report.md", "content": "new"}, self.folder)
        prepared = actions.prepare({"action": "write", "target": "report.md", "content": "new", "overwrite": True},
                                   self.folder)
        self.assertEqual(actions.execute(prepared, _never()).outcome, "completed")
        self.assertEqual((self.folder / "report.md").read_text(), "new")

    def test_read_files_skips_links_that_leave_the_folder(self):
        inbox, outside = self.folder / "inbox", self.folder / "outside"
        inbox.mkdir()
        outside.mkdir()
        (outside / "secret.txt").write_text("secret")
        (inbox / "note.txt").write_text("note")
        (inbox / "link.txt").symlink_to(outside / "secret.txt")
        (inbox / "sub").symlink_to(outside, target_is_directory=True)
        for pattern in ("*", "sub/*", "**/*.txt"):
            prepared = actions.prepare({"action": "read-files", "target": "inbox", "pattern": pattern}, self.folder)
            rows = actions.execute(prepared, _never()).data
            self.assertNotIn("secret", json.dumps(rows), pattern)
        for pattern in ("../outside/*", "/etc/*"):
            with self.assertRaisesRegex(ValueError, "inside the folder"):
                actions.prepare({"action": "read-files", "target": "inbox", "pattern": pattern}, self.folder)

    def test_read_files_reads_the_file_it_pinned(self):
        inbox = self.folder / "inbox"
        inbox.mkdir()
        (inbox / "a.txt").write_text("approved")
        (inbox / "b.txt").write_text("other")
        link = inbox / "pick.txt"
        link.symlink_to(inbox / "a.txt")
        prepared = actions.prepare({"action": "read-files", "target": "inbox", "pattern": "pick.txt"}, self.folder)
        link.unlink()
        link.symlink_to(inbox / "b.txt")  # Retargeted after approval: the pinned file is still a.txt.
        rows = actions.execute(prepared, _never()).data
        self.assertEqual([row["text"] for row in rows], ["approved"])

    def test_unreadable_documents_become_rows(self):
        (self.folder / "scan.pdf").write_bytes(b"%PDF-1.4 not really a pdf")
        (self.folder / "ok.txt").write_text("fine")
        prepared = actions.prepare({"action": "read-files", "target": ".", "pattern": "*"}, self.folder)
        rows = {row["name"]: row for row in actions.execute(prepared, _never()).data}
        self.assertEqual(rows["ok.txt"]["text"], "fine")
        self.assertEqual((rows["scan.pdf"]["text"], rows["scan.pdf"]["skipped"]), ("", "unreadable"))
        self.assertTrue(rows["scan.pdf"]["error"])

    def test_huge_matches_stop_counting(self):
        with patch.object(actions, "MATCH_SCAN_LIMIT", 5):
            for index in range(8):
                (self.folder / f"{index}.txt").write_text("x")
            with self.assertRaisesRegex(ValueError, "More than 5 files match"):
                actions.prepare({"action": "read-files", "target": ".", "limit": 1000}, self.folder)

    def test_write_never_deletes_a_file_it_did_not_create(self):
        stale = self.folder / f".report.md.{os.getpid()}.part"
        stale.write_text("someone else's")
        prepared = actions.prepare({"action": "write", "target": "report.md", "content": "new"}, self.folder)
        self.assertEqual(actions.execute(prepared, _never()).outcome, "completed")
        self.assertEqual((self.folder / "report.md").read_text(), "new")
        self.assertEqual(stale.read_text(), "someone else's")
        self.assertEqual(sorted(p.name for p in self.folder.iterdir()), sorted([stale.name, "report.md"]))

    def test_write_without_overwrite_never_replaces_a_file_that_appears(self):
        prepared = actions.prepare({"action": "write", "target": "report.md", "content": "new"}, self.folder)
        (self.folder / "report.md").write_text("theirs")  # Created after approval.
        with self.assertRaisesRegex(ValueError, "appeared"):
            actions.execute(prepared, _never())
        self.assertEqual((self.folder / "report.md").read_text(), "theirs")
        self.assertEqual([p.name for p in self.folder.iterdir()], ["report.md"])

    def test_without_hard_links_a_new_file_is_still_never_replaced(self):
        with patch.object(actions.os, "link", side_effect=PermissionError("no hard links here")):
            prepared = actions.prepare({"action": "write", "target": "a.md", "content": "new"}, self.folder)
            self.assertEqual(actions.execute(prepared, _never()).outcome, "completed")
            self.assertEqual((self.folder / "a.md").read_text(), "new")
            prepared = actions.prepare({"action": "write", "target": "b.md", "content": "new"}, self.folder)
            (self.folder / "b.md").write_text("theirs")
            with self.assertRaisesRegex(ValueError, "appeared"):
                actions.execute(prepared, _never())
            self.assertEqual((self.folder / "b.md").read_text(), "theirs")
        self.assertEqual(sorted(p.name for p in self.folder.iterdir()), ["a.md", "b.md"])

    def test_replacing_warns_and_keeps_permissions(self):
        target = self.folder / "report.md"
        target.write_text("old text")
        target.chmod(0o600)
        prepared = actions.prepare({"action": "write", "target": "report.md", "content": "new", "overwrite": True},
                                   self.folder)
        replaces = prepared.display()["replaces"]
        self.assertEqual(replaces["bytes"], 8)
        self.assertIn("modified", replaces)
        actions.execute(prepared, _never())
        self.assertEqual(target.read_text(), "new")
        if os.name != "nt":  # Windows has no owner-only mode bits; chmod only sets read-only there.
            self.assertEqual(target.stat().st_mode & 0o777, 0o600)

    def test_keep_both_saves_under_a_new_name(self):
        (self.folder / "report.md").write_text("first")
        (self.folder / "report (2).md").write_text("second")
        prepared = actions.prepare({"action": "write", "target": "report.md", "content": "third", "keep_both": True},
                                   self.folder)
        self.assertEqual(Path(prepared.display()["target"]).name, "report (3).md")
        self.assertEqual(prepared.display()["renamed_from"], "report.md")
        actions.execute(prepared, _never())
        self.assertEqual((self.folder / "report (3).md").read_text(), "third")
        self.assertEqual((self.folder / "report.md").read_text(), "first")

    def test_write_limits_content_to_16_mib(self):
        with self.assertRaisesRegex(ValueError, "16 MiB"):
            actions.prepare({"action": "write", "target": "big.txt", "content": "x" * (16 * 1024**2 + 1)},
                            self.folder)

    def test_write_fingerprint_covers_content(self):
        prepare = lambda content: actions.prepare({"action": "write", "target": "r.txt", "content": content},
                                                  self.folder)
        # The approval card shows only the first 400 characters; the fingerprint must cover all of it.
        same_preview = "x" * 400
        first = fingerprint("run", "node", "id", prepare(same_preview + "a"))
        second = fingerprint("run", "node", "id", prepare(same_preview + "b"))
        self.assertNotEqual(first, second)
        self.assertEqual(first, fingerprint("run", "node", "id", prepare(same_preview + "a")))


S = {"type": "string"}
A = {"type": "array"}
O = {"type": "object"}


def files_graph(fmt="json", pattern="*.md"):
    return {"version": 1, "name": "Folder report", "nodes": [
        {"id": "folder", "kind": "input", "operation": "input", "outputs": {"value": S}},
        {"id": "read", "kind": "files", "operation": "read-files", "inputs": {"folder": S},
         "outputs": {"files": A}, "pattern": pattern, "max_files": 10},
        {"id": "name", "kind": "transform", "operation": "constant", "outputs": {"value": S},
         "parameters": {"value": "report." + fmt}},
        {"id": "write", "kind": "files", "operation": "write-file", "inputs": {"value": A, "path": S},
         "outputs": {"receipt": O}, "format": fmt},
        {"id": "result", "kind": "output", "operation": "output", "inputs": {"value": O}, "outputs": {"value": O}},
    ], "edges": [
        {"source": {"node": "folder", "port": "value"}, "target": {"node": "read", "port": "folder"}},
        {"source": {"node": "read", "port": "files"}, "target": {"node": "write", "port": "value"}},
        {"source": {"node": "name", "port": "value"}, "target": {"node": "write", "port": "path"}},
        {"source": {"node": "write", "port": "receipt"}, "target": {"node": "result", "port": "value"}},
    ]}


class FilesNodeTests(_BrokerRuns):
    def run_graph(self, graph, inputs, mode="local", working_directory=None):
        saved = self.client.post("/blueprints", json=graph)
        self.assertEqual(saved.status_code, 201, saved.text)
        return self.client.post(f"/blueprints/{saved.json()['id']}/runs", json={
            "mode": mode, "working_directory": str(working_directory or self.home), "inputs": inputs})

    def test_read_then_write_pipeline(self):
        work = self.home / "tool-workspace"  # Magnite's own data folder is never written, apart from this.
        work.mkdir(exist_ok=True)
        inbox = work / "inbox"
        inbox.mkdir()
        (inbox / "one.md").write_text("first")
        (inbox / "two.md").write_text("second")
        response = self.run_graph(files_graph(), {"folder": "inbox"}, working_directory=work)
        self.assertEqual(response.status_code, 202, response.text)
        path = f"/blueprints/runs/{response.json()['id']}"
        read = self.pending(path)
        self.assertEqual((read["kind"], read["node_id"]), ("read-files", "read"))
        self.assertEqual(self.decide(path, read).status_code, 200)
        write = self.wait_for(lambda: next((item for item in self.client.get(path + "/approvals").json()
                                            if item["status"] == "pending" and item["kind"] == "write"), None))
        self.assertEqual(self.decide(path, write).status_code, 200)
        run = self.terminal(path)
        self.assertEqual(run["status"], "passed", run.get("error"))
        rows = json.loads((work / "report.json").read_text())
        self.assertEqual([row["name"] for row in rows], ["one.md", "two.md"])
        self.assertEqual(run["results"]["result"]["status"], "completed")

    def test_file_steps_require_an_authenticated_launch(self):
        from fastapi.testclient import TestClient
        from backend.local_access import LocalAccessMiddleware
        from backend.server import app

        saved = self.client.post("/blueprints", json=files_graph()).json()
        client = TestClient(LocalAccessMiddleware(app, None), base_url="http://127.0.0.1")
        self.addCleanup(client.close)
        self.assertEqual(client.post(f"/blueprints/{saved['id']}/runs", json={
            "mode": "local", "inputs": {"folder": "."}}).status_code, 403)
        read = files_graph()["nodes"][1]
        self.assertEqual(client.post(f"/blueprints/{saved['id']}/node-tests", json={
            "name": "Read", "node": read, "inputs": {"folder": "."}}).status_code, 403)

    def test_a_failed_read_says_why(self):
        inbox = self.home / "inbox"
        inbox.mkdir()
        (inbox / "big.md").write_text("x" * 50)
        with patch.object(actions, "READ_FILES_LIMIT", 10):
            response = self.run_graph(files_graph(), {"folder": "inbox"})
            path = f"/blueprints/runs/{response.json()['id']}"
            self.assertEqual(self.decide(path, self.pending(path)).status_code, 200)
            run = self.terminal(path)
        self.assertEqual(run["status"], "failed")
        self.assertIn("more than", run["error"]["message"])

    def test_files_nodes_run_only_locally(self):
        response = self.run_graph(files_graph(), {"folder": "inbox"}, mode="fixture")
        self.assertEqual(response.status_code, 422)
        self.assertIn("local_only", response.text)

    def test_files_node_contracts(self):
        graph = files_graph()
        graph["nodes"][1]["outputs"] = {"rows": A}
        graph["edges"][1]["source"]["port"] = "rows"
        issues = self.client.post("/blueprints/validate", json=graph).json()["issues"]
        self.assertTrue(any(issue["code"] == "invalid_ports" and issue["node_id"] == "read" for issue in issues))
        graph = files_graph()
        graph["nodes"][1]["max_files"] = 1001
        self.assertEqual(self.client.post("/blueprints/validate", json=graph).status_code, 422)

    def test_too_many_files_fails_the_step_with_the_count(self):
        for name in ("a.md", "b.md"):
            (self.home / name).write_text(name)
        graph = files_graph()
        graph["nodes"][1]["max_files"] = 1
        response = self.run_graph(graph, {"folder": "."})
        run = self.terminal(f"/blueprints/runs/{response.json()['id']}")
        self.assertEqual(run["status"], "failed")
        self.assertIn("2 files match", run["error"]["message"])


class FormatContentTests(unittest.TestCase):
    def test_format_content_csv_union_header(self):
        from backend.blueprints.files import format_content

        self.assertEqual(format_content([{"a": 1}, {"b": 2, "a": 3}], "csv"), "a,b\r\n1,\r\n3,2\r\n")
        self.assertEqual(format_content([{"a": {"x": 1}, "b": "q,\"r"}], "csv"), 'a,b\r\n"{""x"": 1}","q,""r"\r\n')
        with self.assertRaisesRegex(ValueError, "array of objects"):
            format_content(["a"], "csv")

    def test_format_content_markdown_table(self):
        from backend.blueprints.files import format_content

        table = format_content([{"name": "a|b", "n": 1}, {"name": "c", "n": 2}], "markdown")
        self.assertEqual(table.splitlines(), ["| name | n |", "| --- | --- |", "| a\\|b | 1 |", "| c | 2 |"])
        self.assertEqual(format_content("# Title", "markdown"), "# Title")
        self.assertEqual(format_content({"k": 1}, "markdown"), '```json\n{\n  "k": 1\n}\n```')

    def test_format_content_text_and_json(self):
        from backend.blueprints.files import format_content

        self.assertEqual(format_content("plain", "text"), "plain")
        self.assertEqual(format_content({"k": "é"}, "text"), '{"k": "é"}')
        self.assertEqual(format_content([1], "json"), "[\n  1\n]")


def _never():
    from threading import Event

    return Event()


class ReadLimitTests(unittest.TestCase):
    def setUp(self):
        self.folder = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()

    def read_files(self):
        action = actions.prepare({"action": "read-files", "target": str(self.folder), "pattern": "*"}, self.folder)
        return actions.execute(action, Event())

    @unittest.skipIf(os.name == "nt", "needs symbolic links")
    def test_listing_a_folder_survives_broken_and_looping_links(self):
        (self.folder / "kept.txt").write_text("hello")
        (self.folder / "sub").mkdir()
        (self.folder / "gone").symlink_to(self.folder / "missing")
        (self.folder / "loop").symlink_to(self.folder / "loop")
        action = actions.prepare({"action": "read", "target": str(self.folder)}, self.folder)
        self.assertEqual(actions.execute(action, Event()).output.splitlines(),
                         ["sub/", "gone  (broken link)", "kept.txt  (5 bytes)", "loop  (broken link)"])

    @unittest.skipIf(os.name == "nt" or getattr(os, "geteuid", lambda: 1)() == 0, "needs folder permissions")
    def test_listing_a_folder_whose_entries_cannot_be_opened(self):
        locked = self.folder / "locked"
        locked.mkdir()
        (locked / "a.txt").write_text("x")
        locked.chmod(0o444)  # Names can be read, the entries cannot.
        self.addCleanup(locked.chmod, 0o755)
        self.assertEqual(actions._read(locked), "a.txt  (cannot be read)")

    def test_a_huge_file_is_refused_without_loading_it(self):
        with (self.folder / "huge.log").open("wb") as handle:
            handle.write(b"text")
            handle.truncate(400 * 1024**2)   # Sparse: takes no disk space.
            handle.seek(4)
            handle.write(b"x" * 5000)        # No NUL near the start, so it counts as text.
        tracemalloc.start()
        self.addCleanup(tracemalloc.stop)
        with self.assertRaisesRegex(ValueError, "more than 8 MiB"):
            self.read_files()
        self.assertLess(tracemalloc.get_traced_memory()[1], 32 * 1024**2)

    def test_the_limit_counts_all_files_together(self):
        (self.folder / "a.txt").write_text("x" * 6)
        (self.folder / "b.txt").write_text("y" * 4)
        with patch.object(actions, "READ_FILES_LIMIT", 10):
            self.assertEqual([row["text"] for row in self.read_files().data], ["x" * 6, "y" * 4])
            (self.folder / "c.txt").write_text("z")
            with self.assertRaisesRegex(ValueError, "more than"):
                self.read_files()

    def test_a_document_too_large_to_extract_is_one_unreadable_row(self):
        (self.folder / "a.html").write_text("<p>" + "x" * 50 + "</p>")
        (self.folder / "b.txt").write_text("fine")
        with patch.object(actions, "EXTRACT_LIMIT", 20):
            rows = self.read_files().data
        self.assertEqual((rows[0]["skipped"], rows[0]["text"]), ("unreadable", ""))
        self.assertIn("larger than", rows[0]["error"])
        self.assertEqual(rows[1]["text"], "fine")


if __name__ == "__main__":
    unittest.main()

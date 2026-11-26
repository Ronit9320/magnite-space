"""Reading folders and writing files through the approval broker, and the Files node."""

from __future__ import annotations

import json
import tempfile
import unittest
from pathlib import Path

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
        path = self.start("blueprints", {"action": "write", "target": "out/report.md", "content": "# Report"})
        self.assertEqual(self.terminal(path)["status"], "failed")  # The parent folder must exist.
        (self.home / "out").mkdir()
        path = self.start("blueprints", {"action": "write", "target": "out/report.md", "content": "# Report"})
        pending = self.pending(path)
        self.assertEqual((pending["kind"], pending["action"]["bytes"], pending["action"]["preview"]),
                         ("write", 8, "# Report"))
        self.assertEqual(self.decide(path, pending).status_code, 200)
        receipt = self.terminal(path)["results"]["result"]
        self.assertEqual(receipt["status"], "completed")
        self.assertEqual((self.home / "out/report.md").read_text(), "# Report")
        self.assertEqual([p.name for p in (self.home / "out").iterdir()], ["report.md"])  # No temp file left.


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


def _never():
    from threading import Event

    return Event()


if __name__ == "__main__":
    unittest.main()

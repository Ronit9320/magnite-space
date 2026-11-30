"""The approved file-write action and the reasons given for refused actions."""

from contextlib import ExitStack
import os
from pathlib import Path
import tempfile
from threading import Event, Thread
import unittest
from unittest.mock import patch

from backend.tooling.actions import Rejected, appended, execute, prepare
from backend.tooling.pi_bridge import proposal as model_proposal


class WriteActionTests(unittest.TestCase):
    def setUp(self):
        resources = ExitStack()
        self.addCleanup(resources.close)
        root = Path(resources.enter_context(tempfile.TemporaryDirectory())).resolve()
        self.home, self.work = root / "app", root / "work"
        (self.home / "tool-workspace").mkdir(parents=True)
        self.work.mkdir()
        resources.enter_context(patch.dict(os.environ, {"MAGNITE_HOME": str(self.home)}))

    def write(self, target, content="from magnite space"):
        # As Tool mode's write_file asks: replace the file if it is there.
        return prepare({"action": "write", "target": target, "content": content, "overwrite": True}, self.work)

    def reason(self, proposal):
        with self.assertRaises(Rejected) as caught:
            prepare(proposal, self.work)
        return caught.exception.reason

    def test_creates_a_file_with_exactly_the_approved_bytes(self):
        action = self.write("test.md", "a\r\n\tb")
        self.assertEqual(action.display(), {"action": "write", "target": str(self.work / "test.md"), "bytes": 5,
                                            "preview": "a\r\n\tb", "overwrite": True, "content": "a\r\n\tb"})
        self.assertFalse((self.work / "test.md").exists())
        self.assertEqual(execute(action, Event()).outcome, "completed")
        self.assertEqual((self.work / "test.md").read_bytes(), b"a\r\n\tb")

    def test_replacing_is_declared_and_keeps_permissions(self):
        target = self.work / "n.txt"
        target.write_text("old")
        target.chmod(0o600)
        action = self.write("n.txt", "")
        self.assertEqual((action.display()["replaces"]["bytes"], action.display()["existing_bytes"]), (3, 3))
        execute(action, Event())
        self.assertEqual(target.read_bytes(), b"")
        if os.name != "nt":
            self.assertEqual(target.stat().st_mode & 0o777, 0o600)
        self.assertEqual(sorted(p.name for p in self.work.iterdir()), ["n.txt"])

    def test_a_target_that_changed_after_approval_is_left_alone(self):
        target = self.work / "new.txt"
        created = self.write("new.txt")
        target.write_text("someone else")
        with self.assertRaises((ValueError, OSError)):
            execute(created, Event())
        self.assertEqual(target.read_text(), "someone else")
        replacing = self.write("new.txt")
        target.write_text("edited after approval")
        with self.assertRaisesRegex(ValueError, "changed"):
            execute(replacing, Event())
        self.assertEqual(target.read_text(), "edited after approval")

    def test_app_data_is_protected_except_the_tool_workspace(self):
        targets = [self.home / "blueprints.db"]
        if os.name != "nt":
            (self.work / "link").symlink_to(self.home, target_is_directory=True)
            targets.append(self.work / "link" / "models.db")
        if (self.home.parent / "APP").exists():  # case-insensitive volume
            targets.append(self.home.parent / "APP" / "models.db")
        for target in targets:
            with self.subTest(target=target):
                self.assertEqual(self.reason({"action": "write", "target": str(target), "content": "x"}),
                                 "protected_location")
        self.assertNotIn("replaces", self.write(str(self.home / "tool-workspace" / "ok.txt")).display())

    def test_a_path_cannot_disguise_its_name_with_direction_overrides(self):
        for proposal in ({"action": "write", "target": "invoice\u202etxt.sh", "content": "x"},
                         {"action": "read", "target": "a\u2066.txt"},
                         {"action": "command", "executable": "ls", "arguments": ["a\u202eb"]}):
            with self.subTest(action=proposal["action"]):
                self.assertEqual(self.reason(proposal), "invalid_request")

    def test_refusals_carry_a_reason(self):
        cases = [
            ({"action": "write", "target": "missing/x.txt", "content": "x"}, "folder_not_found"),
            ({"action": "write", "target": str(self.work), "content": "x"}, "not_a_file"),
            ({"action": "read", "target": "missing.md"}, "not_found"),
        ]
        for proposal, expected in cases:
            with self.subTest(expected=expected, target=proposal["target"]):
                self.assertEqual(self.reason(proposal), expected)

    def test_text_a_model_writes_is_short_and_shows_as_itself(self):
        for name in ("write_file", "append_file"):
            for content in ("a\x00b", "a\u202eb", "é" * 8001):
                with self.subTest(name=name, content=content[:4]), self.assertRaises(Rejected) as caught:
                    model_proposal({"name": name, "arguments": {"path": "a.txt", "content": content}})
                self.assertEqual(caught.exception.reason, "invalid_request")


    def append(self, target, content="buy eggs"):
        return prepare({"action": "write", "target": target, "content": content, "append": True}, self.work)

    def test_appending_adds_to_the_end_and_keeps_what_was_there(self):
        target = self.work / "todo.txt"
        target.write_bytes(b"1. ship\n2. milk\n")
        action = self.append("todo.txt")
        self.assertEqual(action.display(), {"action": "write", "target": str(target), "bytes": 8,
                                            "preview": "buy eggs", "overwrite": False, "content": "buy eggs",
                                            "append": True, "existing_bytes": 16})
        result = execute(action, Event())
        self.assertEqual(result.outcome, "completed")
        self.assertEqual(result.output, f"Added 8 bytes to the end of {target}.")
        self.assertEqual(target.read_bytes(), b"1. ship\n2. milk\nbuy eggs")

    def test_appending_to_an_unfinished_line_starts_a_new_one_and_says_so(self):
        target = self.work / "todo.txt"
        target.write_bytes(b"buy eggs")
        action = self.append("todo.txt", "buy milk")
        self.assertTrue(action.display()["newline_first"])
        execute(action, Event())
        self.assertEqual(target.read_bytes(), b"buy eggs\nbuy milk")

    def test_appending_to_a_missing_file_is_an_ordinary_create(self):
        action = self.append("new.txt")
        self.assertEqual(action.display(), {"action": "write", "target": str(self.work / "new.txt"), "bytes": 8,
                                            "preview": "buy eggs", "overwrite": False, "content": "buy eggs"})
        execute(action, Event())
        self.assertEqual((self.work / "new.txt").read_bytes(), b"buy eggs")

    def test_appending_follows_the_same_limits_as_writing(self):
        (self.work / "todo.txt").write_text("a\n")
        (self.home / "blueprints.db").write_text("x")
        self.assertEqual(self.reason({"action": "write", "target": str(self.home / "blueprints.db"),
                                      "content": "x", "append": True}), "protected_location")
        action = self.append("todo.txt")
        (self.work / "todo.txt").write_text("changed after approval\n")
        with self.assertRaisesRegex(ValueError, "changed"):
            execute(action, Event())
        self.assertEqual((self.work / "todo.txt").read_text(), "changed after approval\n")

    def test_replacing_shows_the_lines_that_would_be_lost(self):
        (self.work / "todo.txt").write_text("1. ship\n2. milk\n")
        shown = self.write("todo.txt", "buy eggs").display()
        self.assertEqual((shown["removed_lines"], shown["total_lines"], shown["removed"]),
                         (2, 2, "1. ship\n2. milk"))
        kept = self.write("todo.txt", "1. ship\n2. milk\nbuy eggs\n").display()
        self.assertEqual((kept["removed_lines"], kept["removed"]), (0, ""))

    def test_the_lost_lines_preview_is_bounded_and_cannot_disguise_itself(self):
        (self.work / "odd.txt").write_text("a\u202egpj.exe\x1b\n" + "line\n" * 5000, encoding="utf-8")
        shown = self.write("odd.txt", "x").display()
        self.assertEqual(shown["total_lines"], 5001)
        self.assertEqual(shown["removed_lines"], 5001)
        self.assertLessEqual(len(shown["removed"]), 2100)
        self.assertIn("a\\u202egpj.exe\\x1b", shown["removed"])
        (self.work / "data.bin").write_bytes(b"\x00\x01" * 10)
        self.assertNotIn("removed", self.write("data.bin", "x").display())

    def test_a_failed_append_leaves_the_file_as_it_was(self):
        target = self.work / "todo.txt"
        target.write_bytes(b"1. ship\n")
        action = self.append("todo.txt", "buy eggs")
        real_write = os.write

        def partly(descriptor, data):
            real_write(descriptor, bytes(data)[:3])
            raise OSError(28, "No space left on device")

        with patch("backend.tooling.actions.os.write", side_effect=partly), self.assertRaises(OSError):
            execute(action, Event())
        self.assertEqual(target.read_bytes(), b"1. ship\n")

    @unittest.skipIf(os.name == "nt", "symlinks need privileges on Windows")
    def test_an_append_never_follows_a_link_swapped_in_after_the_check(self):
        target, outside = self.work / "todo.txt", self.home.parent / "outside.txt"
        target.write_text("mine\n")
        outside.write_text("not yours\n")
        action = self.append("todo.txt")
        target.unlink()
        target.symlink_to(outside)
        with patch("backend.tooling.actions.PathIdentity.verify"), self.assertRaises((ValueError, OSError)):
            execute(action, Event())
        self.assertEqual(outside.read_text(), "not yours\n")

    @unittest.skipIf(os.name == "nt" or os.geteuid() == 0, "needs an unreadable file")
    def test_a_file_that_cannot_be_read_can_still_be_changed(self):
        target = self.work / "write-only.txt"
        target.write_text("secret\n")
        target.chmod(0o200)
        self.addCleanup(target.chmod, 0o600)
        self.assertNotIn("removed", self.write("write-only.txt", "new").display())
        self.assertTrue(self.append("write-only.txt").display()["append"])

    def test_the_preview_limit_applies_to_what_is_shown(self):
        (self.work / "esc.txt").write_text("\x1b" * 3000)
        self.assertLessEqual(len(self.write("esc.txt", "x").display()["removed"]), 2100)

    def test_removed_blank_lines_and_trailing_spaces_can_be_seen(self):
        (self.work / "n.txt").write_text("a\n\nb  \n")
        shown = self.write("n.txt", "a\nb\n").display()
        self.assertEqual((shown["removed_lines"], shown["removed"]), (2, "(blank line)\nb  (ends in spaces)"))

    def test_a_byte_order_mark_is_not_a_lost_line(self):
        (self.work / "bom.txt").write_bytes(b"\xef\xbb\xbfalpha\n")
        self.assertEqual(self.write("bom.txt", "alpha\nbeta\n").display()["removed_lines"], 0)

    def test_an_added_line_break_matches_the_file(self):
        target = self.work / "dos.txt"
        target.write_bytes(b"one\r\ntwo")
        action = self.append("dos.txt", "three")
        execute(action, Event())
        self.assertEqual(target.read_bytes(), b"one\r\ntwo\r\nthree")

    def test_adding_instead_is_offered_only_when_replacing_would_lose_every_line(self):
        target = self.work / "todo.txt"
        offered = lambda content: self.write("todo.txt", content).display().get("can_append", False)
        target.write_text("a\nb\n")
        self.assertEqual([offered("x"), offered(""), offered("a\nx"), offered("a\nb\n")],
                         [True, False, False, False])
        self.assertNotIn("can_append", self.append("todo.txt").display())
        target.write_text("line\n" * 20000)  # Too large to compare, so adding is the careful choice.
        self.assertTrue(offered("x"))
        target.write_text("")
        self.assertFalse(offered("x"))
        self.assertNotIn("can_append", self.write("new.txt").display())

    def test_text_that_is_not_utf8_is_never_reported_as_kept(self):
        target = self.work / "latin.txt"
        target.write_bytes(b"caf\xe9 au lait\nna\xefve\n")
        # What the model gets back from read_file, plus a line.
        shown = self.write("latin.txt", "caf\ufffd au lait\nna\ufffdve\nnew line").display()
        self.assertNotIn("removed_lines", shown)

    def test_adding_instead_is_offered_only_for_files_that_are_utf8_text(self):
        target = self.work / "odd.txt"
        offered = lambda: self.write("odd.txt", "x").display().get("can_append", False)
        for data in ("hello\r\nworld\r\n".encode("utf-16"), b"caf\xe9\n", b"\x00\x01" * 40_000):
            with self.subTest(start=data[:6]):
                target.write_bytes(data)
                self.assertFalse(offered())
        # A large file whose first and last blocks cut a two byte character in half is still text.
        target.write_bytes(("x" + "\u00e9" * 70_000).encode("utf-8"))
        self.assertTrue(offered())
        if os.name != "nt" and os.geteuid() != 0:
            target.write_text("secret\n")
            target.chmod(0o200)
            self.addCleanup(target.chmod, 0o600)
            self.assertFalse(offered())

    @unittest.skipIf(os.name == "nt", "no named pipes in the file system")
    def test_a_file_swapped_for_a_pipe_is_refused_without_waiting(self):
        target = self.work / "todo.txt"
        target.write_text("mine\n")
        action = self.write("todo.txt")
        target.unlink()
        os.mkfifo(target)
        refused = []

        def add():
            try:
                appended(action)
            except (ValueError, OSError) as exc:
                refused.append(exc)

        worker = Thread(target=add, daemon=True)
        worker.start()
        worker.join(2)
        waiting = worker.is_alive()
        if waiting:
            target.open("w").close()  # Let the stuck reader go.
            worker.join(2)
        self.assertFalse(waiting, "the pipe was opened before the file was checked")
        self.assertEqual(len(refused), 1)

if __name__ == "__main__":
    unittest.main()

import contextlib
import importlib
import io
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch


class EntryTests(unittest.TestCase):
    def test_base_install(self):
        probe = """
import sys
from magnite_terminal.cli import main
for args in ([], ['--help'], ['version']):
    assert main(args) == 0
assert not {'backend','torch','textual','PyQt6','PySide6','llama_cpp'}.intersection(sys.modules)
"""
        result = subprocess.run(
            [sys.executable, "-I", "-c", probe], check=False, capture_output=True, text=True, timeout=15
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("usage:", result.stdout.lower())
        self.assertIn("0.1.0", result.stdout)

    def test_reserved_groups(self):
        from magnite_terminal.cli import main

        for name in ("servers", "connect", "tools", "mcp", "knowledge"):
            with self.subTest(name=name), contextlib.redirect_stderr(io.StringIO()) as errors:
                self.assertEqual(main([name, "list"]), 2)
                self.assertIn("unavailable", errors.getvalue())

    def test_extension_and_duplicate(self):
        from magnite_terminal import commands
        from magnite_terminal.cli import main

        with tempfile.TemporaryDirectory() as folder, patch.object(commands, "__path__", [folder]):
            self.addCleanup(sys.modules.pop, "magnite_terminal.commands.servers", None)
            self.addCleanup(sys.modules.pop, "magnite_terminal.commands.other", None)
            source = """
def register(subparsers):
    parser = subparsers.add_parser("servers")
    parser.add_argument("action")
    parser.set_defaults(handler=lambda args: 42 if args.action == "list" else 1)
"""
            Path(folder, "servers.py").write_text(source)
            self.assertEqual(main(["servers", "list"]), 42)
            Path(folder, "other.py").write_text(source)
            # Both writes can share a directory timestamp on Windows.
            importlib.invalidate_caches()
            with contextlib.redirect_stderr(io.StringIO()) as errors:
                self.assertEqual(main(["servers"]), 2)
                self.assertIn("servers", errors.getvalue())

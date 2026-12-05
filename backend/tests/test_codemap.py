"""The desktop client's backend paths match FastAPI's routes, and CODEMAP.md is current."""
import importlib.util
import io
from contextlib import redirect_stderr
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
_spec = importlib.util.spec_from_file_location("codemap", ROOT / "tools" / "codemap.py")
codemap = importlib.util.module_from_spec(_spec)
sys.modules["codemap"] = codemap   # dataclasses resolve their module by name
_spec.loader.exec_module(codemap)


class CodemapTests(unittest.TestCase):
    def test_desktop_paths_match_backend_routes_and_map_is_current(self):
        errors = io.StringIO()
        with redirect_stderr(errors):
            status = codemap.main(["--check"])
        self.assertEqual(status, 0, errors.getvalue()
                         + "\nFix the path, or regenerate: PYTHONPATH=backend/src .venv/bin/python tools/codemap.py")

    def test_path_templates_follow_cpp_concatenation(self):
        cases = {
            '"/models/pull/" + job + "/cancel"': "/models/pull/{}/cancel",
            'QString("/adapters/export/%1").arg(id)': "/adapters/export/{}",
            'runPath(id) + "/approvals/" + segment(approval) + "/decision"':
                "/blueprints/runs/{}/approvals/{}/decision",
            '"/models/partials?" + query.toString()': "/models/partials",
        }
        for expression, template in cases.items():
            with self.subTest(expression=expression):
                self.assertEqual(codemap._template(expression)[0], template)

    def test_unknown_path_is_reported(self):
        routes = codemap.backend_routes()
        call = codemap.Call("app/src/x.cpp", 1, "POST", "/inference/context_usage", False)
        self.assertEqual(codemap.match(call, routes), [])
        call = codemap.Call("app/src/x.cpp", 1, "POST", "/inference/context-usage", False)
        self.assertTrue(codemap.match(call, routes))


if __name__ == "__main__":
    unittest.main()

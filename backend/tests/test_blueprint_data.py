"""Phase 3 data helpers: paths, picking, summarizing, text, patterns, arithmetic and the run clock."""

from __future__ import annotations

import unittest

from backend.blueprints.data import get_path, parse_path
from backend.blueprints.schemas import Problems
from test_blueprints import blueprint, edge, node
from test_blueprint_workflows import WorkflowTestCase

S = {"type": "string"}
I = {"type": "integer"}
N = {"type": "number"}
B = {"type": "boolean"}
O = {"type": "object"}
A = {"type": "array"}


def one_step(operation, parameters, inputs, outputs, *, extra_inputs=None):
    """Input(s) → one transform → Output, keyed by the transform's ports."""
    nodes, edges = [], []
    for port, schema in inputs.items():
        nodes.append(node(f"in_{port}", "input", "input", outputs={"value": schema}))
        edges.append(edge(f"in_{port}", "step", in_port=port))
    nodes.append(node("step", "transform", operation, inputs=inputs, outputs=outputs, parameters=parameters))
    for port, schema in outputs.items():
        nodes.append(node(f"out_{port}", "output", "output", inputs={"value": schema}, outputs={"value": schema}))
        edges.append(edge("step", f"out_{port}", out_port=port))
    return blueprint(*nodes, edges=edges, name=operation)


class DataTestCase(WorkflowTestCase):
    def run_step(self, operation, parameters, inputs, outputs, values):
        graph = one_step(operation, parameters, {port: schema for port, schema in inputs.items()}, outputs)
        saved = self.client.post("/blueprints", json=graph)
        self.assertEqual(saved.status_code, 201, saved.text)
        run = self.finish(self.start(saved.json(), {f"in_{port}": value for port, value in values.items()},
                                     mode="fixture"))
        return run

    def result(self, *args):
        run = self.run_step(*args)
        self.assertEqual(run["status"], "passed", run.get("error"))
        return run["results"]

    def failure(self, *args):
        run = self.run_step(*args)
        self.assertEqual(run["status"], "failed")
        return run["error"]

    def invalid(self, operation, parameters, inputs, outputs):
        response = self.client.post("/blueprints/validate", json=one_step(operation, parameters, inputs, outputs))
        return [issue for issue in response.json().get("issues", []) if issue.get("node_id") == "step"] \
            if response.status_code == 200 else response.json()


class PathTests(unittest.TestCase):
    def test_paths_parse_and_read(self):
        self.assertEqual(parse_path("items[1].name"), ["items", 1, "name"])
        self.assertEqual(parse_path("a"), ["a"])
        for bad in ("", "a..b", "a[", "a[-1]", "a[x]", ".a"):
            with self.assertRaises(ValueError, msg=bad):
                parse_path(bad)
        record = {"items": [{"name": "a"}, {"name": "b"}]}
        self.assertEqual(get_path(record, parse_path("items[1].name"), "n"), "b")
        with self.assertRaises(Problems) as raised:
            get_path(record, parse_path("items[1].nmae"), "n")
        self.assertEqual(raised.exception.issues[0].path, "inputs.value.items[1].nmae")
        with self.assertRaises(Problems) as raised:
            get_path(record, parse_path("items[3]"), "n")
        self.assertEqual(raised.exception.issues[0].path, "inputs.value.items[3]")


class PickingTests(DataTestCase):
    def test_field_default_and_legacy_field(self):
        record = {"customer": {"city": "Pune"}}
        self.assertEqual(self.result("field", {"path": "customer.city"}, {"value": O}, {"value": S},
                                     {"value": record})["out_value"], "Pune")
        self.assertEqual(self.result("field", {"path": "customer.zip", "default": "none"}, {"value": O}, {"value": S},
                                     {"value": record})["out_value"], "none")
        self.assertEqual(self.result("field", {"field": "customer"}, {"value": O}, {"value": O},
                                     {"value": record})["out_value"], {"city": "Pune"})
        error = self.failure("field", {"path": "customer.zip"}, {"value": O}, {"value": S}, {"value": record})
        self.assertEqual(error["path"], "inputs.value.customer.zip")

    def test_pick_positions_and_out_of_range(self):
        items = {"value": ["a", "b", "c"]}
        for parameters, expected in (({"position": "first"}, "a"), ({"position": "last"}, "c"),
                                     ({"position": "index", "index": 1}, "b"),
                                     ({"position": "index", "index": -1}, "c"),
                                     ({"position": "index", "index": 9, "default": "-"}, "-")):
            self.assertEqual(self.result("pick", parameters, {"value": A}, {"value": S}, items)["out_value"], expected)
        error = self.failure("pick", {"position": "index", "index": 9}, {"value": A}, {"value": S}, items)
        self.assertEqual(error["path"], "inputs.value[9]")

    def test_pluck_skip_missing(self):
        rows = {"rows": [{"t": "a"}, {"x": 1}, {"t": "c"}]}
        self.assertEqual(self.result("pluck", {"path": "t", "skip_missing": True}, {"rows": A}, {"values": A},
                                     rows)["out_values"], ["a", "c"])
        self.assertEqual(self.failure("pluck", {"path": "t"}, {"rows": A}, {"values": A}, rows)["path"],
                         "inputs.rows[1].t")

    def test_merge_objects_later_wins(self):
        results = self.result("merge-objects", {}, {"a": O, "b": O}, {"value": O},
                              {"a": {"x": 1, "y": 1}, "b": {"y": 2}})
        self.assertEqual(results["out_value"], {"x": 1, "y": 2})
        self.assertTrue(self.invalid("merge-objects", {}, {"a": O}, {"value": O}))


if __name__ == "__main__":
    unittest.main()

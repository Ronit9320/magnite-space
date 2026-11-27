"""Evaluations: labeled cases, per-field scores, and reports kept with the revision."""

from __future__ import annotations

import time
import unittest

from backend.blueprints import evaluate as ev
from test_blueprints import blueprint, edge, node
from test_blueprint_workflows import WorkflowTestCase

S = {"type": "string"}
O = {"type": "object"}


def router_graph(path="queue"):
    return blueprint(
        node("ticket", "input", "input", outputs={"value": O}),
        node("queue", "transform", "field", inputs={"value": O}, outputs={"value": S}, parameters={"path": path}),
        node("route", "transform", "build-object", inputs={"queue": S}, outputs={"value": O}),
        node("result", "output", "output", inputs={"value": O}, outputs={"value": O}),
        edges=[edge("ticket", "queue"), edge("queue", "route", in_port="queue"), edge("route", "result")],
        name="Router")


CASES = [
    {"id": "billing", "inputs": {"ticket": {"queue": "Billing", "team": "finance"}},
     "expected": {"result": {"queue": "billing "}}},
    {"id": "access", "inputs": {"ticket": {"queue": "identity", "team": "it"}},
     "expected": {"result": {"queue": "access"}}},
    {"id": "broken", "inputs": {"ticket": {"other": 1}}, "expected": {"result": {"queue": "x"}}},
]


class CompareTests(unittest.TestCase):
    def test_text_is_trimmed_and_case_insensitive_and_booleans_are_strict(self):
        self.assertTrue(ev.same(" Billing ", "billing"))
        self.assertFalse(ev.same(True, 1))
        self.assertTrue(ev.same(2, 2.0))
        self.assertEqual(list(ev.leaves({"a": {"b": 1, "c": [1]}}, ("out",))),
                         [(("out", "a", "b"), 1), (("out", "a", "c"), [1])])


class EvaluationTests(WorkflowTestCase):
    def wait(self, report_id, timeout=8):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            report = self.client.get(f"/blueprints/evaluations/{report_id}").json()
            if report["status"] != "running":
                return report
            time.sleep(0.02)
        self.fail("The evaluation did not finish")

    def test_scores_cases_per_field_and_keeps_the_revision(self):
        saved = self.save(router_graph())
        response = self.client.put(f"/blueprints/{saved['id']}/evaluation-cases", json={"cases": CASES})
        self.assertEqual(response.status_code, 200, response.text)
        started = self.client.post(f"/blueprints/{saved['id']}/evaluations", json={})
        self.assertEqual(started.status_code, 202, started.text)
        report = self.wait(started.json()["id"])
        self.assertEqual((report["status"], report["revision"], report["done"], report["passed"]), ("finished", 1, 3, 1))
        self.assertEqual(report["fields"]["result.queue"], {"passed": 1, "total": 3})
        by_id = {case["id"]: case for case in report["cases"]}
        self.assertTrue(by_id["billing"]["passed"])
        self.assertEqual(by_id["access"]["fields"][0]["actual"], "identity")
        self.assertIn("queue", by_id["broken"]["error"])
        # A second revision is measured on its own, and both reports stay listed.
        second = self.save(router_graph("team"), saved["id"], 1)
        report2 = self.wait(self.client.post(f"/blueprints/{saved['id']}/evaluations", json={}).json()["id"])
        self.assertEqual((report2["revision"], report2["passed"]), (second["revision"], 0))
        listed = self.client.get(f"/blueprints/{saved['id']}/evaluations").json()
        self.assertEqual(sorted(r["revision"] for r in listed), [1, 2])

    def test_cases_must_fit_the_blueprint(self):
        saved = self.save(router_graph())
        bad = [{"id": "x", "inputs": {}, "expected": {"nowhere": 1}}]
        response = self.client.put(f"/blueprints/{saved['id']}/evaluation-cases", json={"cases": bad})
        self.assertEqual(response.status_code, 422)
        self.assertIn("ticket", response.text)
        self.assertIn("nowhere", response.text)
        self.assertEqual(self.client.post(f"/blueprints/{saved['id']}/evaluations", json={}).status_code, 422)

    def test_keys_with_dots_and_save_to_dataset(self):
        result = ev.score(ev.EvalCase(id="a", inputs={}, expected={"out": {"a.b": 1}}), {"out": {"a.b": 1}})
        self.assertTrue(result.passed, result)
        graph = blueprint(
            node("rows", "input", "input", outputs={"value": {"type": "array", "items": O}}),
            node("save", "dataset", "append-rows", inputs={"rows": {"type": "array", "items": O}},
                 outputs={"receipt": O}, dataset_name="Eval"),
            node("result", "output", "output", inputs={"value": O}, outputs={"value": O}),
            edges=[edge("rows", "save", in_port="rows"), edge("save", "result", out_port="receipt")])
        saved = self.save(graph)
        self.client.put(f"/blueprints/{saved['id']}/evaluation-cases", json={"cases": [
            {"id": "a", "inputs": {"rows": [{"text": "x"}]}, "expected": {"result": {"rows_added": 1}}}]})
        response = self.client.post(f"/blueprints/{saved['id']}/evaluations", json={})
        self.assertEqual(response.status_code, 422)
        self.assertIn("Save to dataset", response.text)

    def test_blueprints_that_ask_for_approval_are_refused(self):
        graph = blueprint(
            node("path", "input", "input", outputs={"value": S}),
            node("write", "files", "write-file", inputs={"value": S, "path": S}, outputs={"receipt": O}),
            node("result", "output", "output", inputs={"value": O}, outputs={"value": O}),
            edges=[edge("path", "write", in_port="path"), edge("path", "write"),
                   edge("write", "result", out_port="receipt")])
        saved = self.save(graph)
        self.client.put(f"/blueprints/{saved['id']}/evaluation-cases", json={"cases": [
            {"id": "a", "inputs": {"path": "x"}, "expected": {"result": {"bytes": 1}}}]})
        response = self.client.post(f"/blueprints/{saved['id']}/evaluations", json={})
        self.assertEqual(response.status_code, 422)
        self.assertIn("approval", response.text)


if __name__ == "__main__":
    unittest.main()

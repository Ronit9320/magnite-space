"""Workflow nodes: Run a blueprint and For each item over saved child revisions."""

from __future__ import annotations

import os
import tempfile
import time
import unittest
from contextlib import ExitStack
from pathlib import Path
from unittest.mock import patch

from fastapi.testclient import TestClient

from backend.local_access import LocalAccessMiddleware
from backend.server import app
from test_blueprints import TOKEN, blueprint, edge, node

S = {"type": "string"}
A = {"type": "array"}
O = {"type": "object"}


def child_graph(template="<{item}>", name="Label item"):
    """Input "item" → Template → Output "label"."""
    return blueprint(
        node("item", "input", "input", outputs={"value": S}),
        node("fill", "transform", "template", inputs={"item": S}, outputs={"value": S},
             parameters={"template": template}),
        node("label", "output", "output", inputs={"value": S}, outputs={"value": S}),
        edges=[edge("item", "fill", in_port="item"), edge("fill", "label")], name=name)


def run_node(child_id, revision, *, inputs=None, outputs=None, node_id="run"):
    return node(node_id, "workflow", "run-blueprint", inputs=inputs or {"item": S},
                outputs=outputs or {"label": S}, blueprint_id=child_id, revision=revision)


def parent_graph(workflow, *, value_in="item", value_out="label", name="Parent"):
    return blueprint(
        node("request", "input", "input", outputs={"value": workflow["inputs"][value_in]}),
        workflow,
        node("result", "output", "output", inputs={"value": workflow["outputs"][value_out]},
             outputs={"value": workflow["outputs"][value_out]}),
        edges=[edge("request", workflow["id"], in_port=value_in), edge(workflow["id"], "result", out_port=value_out)],
        name=name)


class WorkflowTestCase(unittest.TestCase):
    def setUp(self):
        resources = ExitStack()
        self.addCleanup(resources.close)
        self.home = Path(resources.enter_context(tempfile.TemporaryDirectory())).resolve()
        resources.enter_context(patch.dict(os.environ, {"MAGNITE_HOME": str(self.home)}))
        resources.enter_context(patch("backend.runtime_packages.activate"))
        self.client = resources.enter_context(TestClient(
            LocalAccessMiddleware(app, TOKEN), base_url="http://127.0.0.1",
            headers={"Authorization": f"Bearer {TOKEN}"}))

    def save(self, graph, blueprint_id=None, revision=None):
        if blueprint_id is None:
            response = self.client.post("/blueprints", json=graph)
            self.assertEqual(response.status_code, 201, response.text)
        else:
            response = self.client.put(f"/blueprints/{blueprint_id}?expected_revision={revision}", json=graph)
            self.assertEqual(response.status_code, 200, response.text)
        return response.json()

    def start(self, saved, inputs, mode="local"):
        return self.client.post(f"/blueprints/{saved['id']}/runs",
                                json={"mode": mode, "inputs": inputs, "revision": saved["revision"]})

    def issues(self, response):
        self.assertEqual(response.status_code, 422, response.text)
        detail = response.json()["detail"]
        return detail if isinstance(detail, list) else [detail]

    def finish(self, response, timeout=8):
        self.assertEqual(response.status_code, 202, response.text)
        path = f"/blueprints/runs/{response.json()['id']}"
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            run = self.client.get(path).json()
            if run["status"] not in ("queued", "running"):
                return run
            time.sleep(0.02)
        self.fail("The run did not finish")


class ChildResolutionTests(WorkflowTestCase):
    def test_run_node_ports_must_match_child(self):
        child = self.save(child_graph())
        workflow = run_node(child["id"], 1, inputs={"text": S})
        parent = self.save(parent_graph(workflow, value_in="text"))
        issues = self.issues(self.start(parent, {"request": "a"}))
        issue = next(issue for issue in issues if issue["code"] == "child_contract")
        self.assertEqual(issue["node_id"], "run")
        self.assertIn("item", issue["message"])

    def test_child_revision_is_pinned(self):
        child = self.save(child_graph())
        parent = self.save(parent_graph(run_node(child["id"], 1)))
        self.save(child_graph("[{item}]"), child["id"], 1)
        run = self.finish(self.start(parent, {"request": "a"}))
        self.assertEqual(run["snapshot"]["children"]["run"]["revision"], 1)

    def test_deleted_child_fails_admission(self):
        child = self.save(child_graph())
        parent = self.save(parent_graph(run_node(child["id"], 1)))
        self.assertEqual(self.client.delete(f"/blueprints/{child['id']}?expected_revision=1").status_code, 204)
        issues = self.issues(self.start(parent, {"request": "a"}))
        self.assertTrue(any(issue["code"] == "child_unavailable" and issue["node_id"] == "run" for issue in issues))

    def test_cycle_and_depth_are_rejected(self):
        # A parent's own interface is its Input "request" and Output "result".
        wrap = lambda child_id: parent_graph(
            run_node(child_id, 1, inputs={"request": S}, outputs={"result": S}), value_in="request",
            value_out="result")
        first = self.save(child_graph())
        second = self.save(parent_graph(run_node(first["id"], 1), name="Second"))
        # The first blueprint's next revision calls the second, which calls the first again.
        first = self.save(wrap(second["id"]), first["id"], 1)
        issues = self.issues(self.start(first, {"request": "a"}))
        self.assertTrue(any(issue["code"] == "workflow_cycle" for issue in issues), issues)

        chain = self.save(parent_graph(run_node(self.save(child_graph())["id"], 1), name="Level 1"))
        for level in range(3):
            chain = self.save(wrap(chain["id"]))
        issues = self.issues(self.start(chain, {"request": "a"}))
        self.assertTrue(any(issue["code"] == "workflow_depth" for issue in issues), issues)

    def test_for_each_requires_single_output_and_item_input(self):
        graph = child_graph()
        graph["nodes"].append(node("extra", "output", "output", inputs={"value": S}, outputs={"value": S}))
        graph["edges"].append(edge("fill", "extra"))
        child = self.save(graph)
        workflow = node("each", "workflow", "for-each", inputs={"items": {"type": "array", "items": S}},
                        outputs={"results": A, "errors": A}, blueprint_id=child["id"], revision=1, item_input="item")
        parent = self.save(parent_graph(workflow, value_in="items", value_out="results"))
        issues = self.issues(self.start(parent, {"request": ["a"]}))
        self.assertTrue(any(issue["code"] == "child_contract" and "one Output" in issue["message"] for issue in issues))

    def test_workflow_nodes_run_only_locally(self):
        child = self.save(child_graph())
        parent = self.save(parent_graph(run_node(child["id"], 1)))
        issues = self.issues(self.start(parent, {"request": "a"}, mode="fixture"))
        self.assertTrue(any(issue["code"] == "local_only" for issue in issues))



class RunBlueprintTests(WorkflowTestCase):
    def test_run_workflow_returns_child_outputs_and_trace(self):
        child = self.save(child_graph())
        parent = self.save(parent_graph(run_node(child["id"], 1)))
        run = self.finish(self.start(parent, {"request": "a"}))
        self.assertEqual(run["status"], "passed", run.get("error"))
        self.assertEqual(run["results"], {"result": "<a>"})
        step = next(step for step in run["steps"] if step["node_id"] == "run")
        self.assertEqual([(s["node_id"], s["status"]) for s in step["children"]],
                         [("item", "passed"), ("fill", "passed"), ("label", "passed")])
        self.assertEqual(step["children"][1]["outputs"], {"value": "<a>"})

    def test_child_failure_reports_child_node(self):
        graph = child_graph()
        graph["nodes"].insert(1, node("check", "transform", "validate", inputs={"value": S}, outputs={"value": S},
                                      parameters={"schema": {"type": "string", "minLength": 3}}))
        graph["edges"] = [edge("item", "check"), edge("check", "fill", in_port="item"), edge("fill", "label")]
        child = self.save(graph)
        parent = self.save(parent_graph(run_node(child["id"], 1)))
        run = self.finish(self.start(parent, {"request": "a"}))
        self.assertEqual(run["status"], "failed")
        self.assertEqual((run["error"]["code"], run["error"]["node_id"]), ("invalid_value", "run"))
        self.assertTrue(run["error"]["path"].startswith("child:check"), run["error"])
        step = next(step for step in run["steps"] if step["node_id"] == "run")
        self.assertEqual([(s["node_id"], s["status"]) for s in step["children"]],
                         [("item", "passed"), ("check", "failed")])

    def test_nested_workflows_run_inline(self):
        inner = self.save(child_graph())
        middle = self.save(parent_graph(run_node(inner["id"], 1), name="Middle"))
        outer = self.save(parent_graph(run_node(middle["id"], 1, inputs={"request": S}, outputs={"result": S}),
                                       value_in="request", value_out="result", name="Outer"))
        run = self.finish(self.start(outer, {"request": "b"}))
        self.assertEqual((run["status"], run["results"]), ("passed", {"result": "<b>"}))
        middle_steps = next(step for step in run["steps"] if step["node_id"] == "run")["children"]
        self.assertEqual(next(s for s in middle_steps if s["node_id"] == "run")["children"][1]["outputs"],
                         {"value": "<b>"})

    def test_cancel_during_child_stops_run(self):
        from backend.blueprints import graph as graph_module

        graph = child_graph()
        graph["nodes"].insert(2, node("again", "transform", "template", inputs={"item": S}, outputs={"value": S},
                                      parameters={"template": "{item}!"}))
        graph["edges"] = [edge("item", "fill", in_port="item"), edge("fill", "again", in_port="item"),
                          edge("again", "label")]
        child = self.save(graph)
        parent = self.save(parent_graph(run_node(child["id"], 1)))
        original = graph_module.render_template
        started = __import__("threading").Event()

        def slow(template, values):
            started.set()
            time.sleep(0.6)
            return original(template, values)

        with patch("backend.blueprints.execute.render_template", side_effect=slow):
            response = self.start(parent, {"request": "a"})
            self.assertTrue(started.wait(5))
            self.client.post(f"/blueprints/runs/{response.json()['id']}/cancel")
            run = self.finish(response)
        self.assertEqual(run["status"], "cancelled")
        self.assertNotEqual(next(step for step in run["steps"] if step["node_id"] == "result")["status"], "passed")


if __name__ == "__main__":
    unittest.main()

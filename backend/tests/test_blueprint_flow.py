"""Branch, Merge and skipped steps; On failure retries and failure paths."""

from __future__ import annotations

import unittest

from test_blueprints import blueprint, edge, node
from test_blueprint_workflows import WorkflowTestCase, for_each_node

S = {"type": "string"}
I = {"type": "integer"}
B = {"type": "boolean"}
O = {"type": "object"}


def template(node_id, text, key="v"):
    return node(node_id, "transform", "template", inputs={key: I}, outputs={"value": S},
                parameters={"template": text})


def output(node_id, schema=S):
    return node(node_id, "output", "output", inputs={"value": schema}, outputs={"value": schema})


def branch_graph(merge=False):
    """n > 10 ? "big {n}" : "small {n}", into two Outputs or through a Merge into one."""
    nodes = [
        node("n", "input", "input", outputs={"value": I}),
        node("ten", "transform", "constant", outputs={"value": I}, parameters={"value": 10}),
        node("over", "transform", "compare", inputs={"left": I, "right": I}, outputs={"value": B},
             parameters={"operator": "greater"}),
        node("split", "flow", "branch", inputs={"condition": B, "value": I}, outputs={"true": I, "false": I}),
        template("big", "big {v}"), template("small", "small {v}"),
    ]
    edges = [edge("n", "over", in_port="left"), edge("ten", "over", in_port="right"),
             edge("over", "split", in_port="condition"), edge("n", "split"),
             edge("split", "big", out_port="true", in_port="v"), edge("split", "small", out_port="false", in_port="v")]
    if merge:
        nodes += [node("join", "flow", "merge", inputs={"a": S, "b": S}, outputs={"value": S}), output("label")]
        edges += [edge("big", "join", in_port="a"), edge("small", "join", in_port="b"), edge("join", "label")]
    else:
        nodes += [output("big_out"), output("small_out")]
        edges += [edge("big", "big_out"), edge("small", "small_out")]
    return blueprint(*nodes, edges=edges, name="Size")


class BranchMergeTests(WorkflowTestCase):
    def run_graph(self, graph, inputs):
        return self.finish(self.start(self.save(graph), inputs, mode="fixture"))

    def test_branch_runs_only_the_taken_path(self):
        run = self.run_graph(branch_graph(), {"n": 20})
        self.assertEqual(run["status"], "passed", run.get("error"))
        self.assertEqual(run["results"], {"big_out": "big 20"})
        steps = {step["node_id"]: step["status"] for step in run["steps"]}
        self.assertEqual((steps["small"], steps["small_out"], steps["big"]), ("skipped", "skipped", "passed"))
        split = next(step for step in run["steps"] if step["node_id"] == "split")
        self.assertEqual(split["outputs"], {"true": 20})

    def test_merge_takes_the_path_that_ran(self):
        self.assertEqual(self.run_graph(branch_graph(merge=True), {"n": 3})["results"], {"label": "small 3"})
        self.assertEqual(self.run_graph(branch_graph(merge=True), {"n": 30})["results"], {"label": "big 30"})

    def test_merge_contract(self):
        graph = branch_graph(merge=True)
        join = next(n for n in graph["nodes"] if n["id"] == "join")
        join["inputs"] = {"a": S}
        graph["edges"] = [e for e in graph["edges"] if e["target"] != {"node": "join", "port": "b"}]
        issues = self.client.post("/blueprints/validate", json=graph).json()["issues"]
        self.assertTrue(any(i["code"] == "invalid_ports" and i["node_id"] == "join" for i in issues), issues)
        graph = branch_graph(merge=True)
        next(n for n in graph["nodes"] if n["id"] == "join")["inputs"] = {"a": S, "b": I}
        issues = self.client.post("/blueprints/validate", json=graph).json()["issues"]
        self.assertTrue(any(i["code"] == "incompatible_ports" and i["node_id"] == "join" for i in issues), issues)

    def test_skipped_output_in_a_child_fails_the_item(self):
        # The child labels only items longer than one character; a short item reaches no Output.
        child = blueprint(
            node("item", "input", "input", outputs={"value": S}),
            node("long", "transform", "compare", inputs={"left": S, "right": S}, outputs={"value": B},
                 parameters={"operator": "not-equals"}),
            node("short", "transform", "constant", outputs={"value": S}, parameters={"value": "x"}),
            node("pick", "flow", "branch", inputs={"condition": B, "value": S}, outputs={"true": S, "false": S}),
            node("fill", "transform", "template", inputs={"item": S}, outputs={"value": S},
                 parameters={"template": "<{item}>"}),
            output("label"),
            edges=[edge("item", "long", in_port="left"), edge("short", "long", in_port="right"),
                   edge("long", "pick", in_port="condition"), edge("item", "pick"),
                   edge("pick", "fill", out_port="true", in_port="item"), edge("fill", "label")],
            name="Label long items")
        saved = self.save(child)
        workflow = for_each_node(saved["id"], on_error="skip")
        graph = blueprint(
            node("request", "input", "input", outputs={"value": workflow["inputs"]["items"]}), workflow,
            node("result", "output", "output", inputs={"value": workflow["outputs"]["results"]},
                 outputs={"value": workflow["outputs"]["results"]}),
            node("problems", "output", "output", inputs={"value": workflow["outputs"]["errors"]},
                 outputs={"value": workflow["outputs"]["errors"]}),
            edges=[edge("request", "each", in_port="items"), edge("each", "result", out_port="results"),
                   edge("each", "problems", out_port="errors")])
        run = self.finish(self.start(self.save(graph), {"request": ["ab", "x", "cd"]}))
        self.assertEqual(run["status"], "passed", run.get("error"))
        self.assertEqual(run["results"]["result"], ["<ab>", "<cd>"])
        self.assertEqual([(e["index"], e["code"]) for e in run["results"]["problems"]], [(1, "no_result")])


ANSWER = {"type": "object", "properties": {"n": {"type": "integer"}}, "required": ["n"]}


class ScriptedSession:
    """Stands in for the model session: returns scripted answers and records the feedback it got."""
    answers: list = []
    calls: list = []
    gate = None

    def generate(self, node, inputs, bindings, stop, feedback=None):
        ScriptedSession.calls.append(list(feedback or []))
        if ScriptedSession.gate is not None:
            ScriptedSession.gate(stop)
        answer = ScriptedSession.answers[min(len(ScriptedSession.calls) - 1, len(ScriptedSession.answers) - 1)]
        return {"value": answer}

    def close(self):
        pass


def model_graph(on_failure=None, rescue=False):
    ask = node("ask", "model", "generate", inputs={"prompt": S}, outputs={"value": ANSWER},
               binding={"model_id": "local:m"})
    if on_failure is not None:
        ask["on_failure"] = on_failure
    nodes = [node("q", "input", "input", outputs={"value": S}), ask, output("answer", ANSWER)]
    edges = [edge("q", "ask", in_port="prompt"), edge("ask", "answer")]
    if rescue:
        nodes += [node("why", "transform", "field", inputs={"value": O}, outputs={"value": O},
                       parameters={"field": "error"}), output("rescued", O)]
        edges += [edge("ask", "why", out_port="failed"), edge("why", "rescued")]
    return blueprint(*nodes, edges=edges, name="Ask")


class OnFailureTests(WorkflowTestCase):
    def setUp(self):
        super().setUp()
        from unittest.mock import patch

        from backend.blueprints.schemas import ModelSnapshot

        ScriptedSession.answers, ScriptedSession.calls, ScriptedSession.gate = [], [], None
        self.enterContext(patch("backend.blueprints.runner.BlueprintSession", ScriptedSession))
        self.enterContext(patch("backend.blueprints.runner.check_runtime", return_value={}))
        self.enterContext(patch("backend.blueprints.bindings.BindingResolver.model",
                                return_value=ModelSnapshot(id="local:m", ref="m", path="/m")))

    def run_ask(self, graph):
        return self.finish(self.start(self.save(graph), {"q": "count"}))

    def test_retry_feeds_the_error_back(self):
        ScriptedSession.answers = [{"n": "x"}, {"n": 3}]
        run = self.run_ask(model_graph({"retries": 2}))
        self.assertEqual(run["status"], "passed", run.get("error"))
        self.assertEqual(run["results"], {"answer": {"n": 3}})
        ask = next(step for step in run["steps"] if step["node_id"] == "ask")
        self.assertEqual([issue["path"] for issue in ask["attempts"]], ["outputs.value.n"])
        self.assertEqual(ScriptedSession.calls[0], [])
        self.assertIn("Your previous answer was rejected: outputs.value.n", ScriptedSession.calls[1][0])

    def test_failure_path_runs_instead_of_stopping(self):
        ScriptedSession.answers = [{"n": "x"}]
        run = self.run_ask(model_graph({"retries": 1, "then": "fallback"}, rescue=True))
        self.assertEqual(run["status"], "passed", run.get("error"))
        self.assertEqual(run["results"]["rescued"]["path"], "outputs.value.n")
        self.assertNotIn("answer", run["results"])
        steps = {step["node_id"]: step for step in run["steps"]}
        self.assertEqual(steps["answer"]["status"], "skipped")
        self.assertEqual(len(steps["ask"]["attempts"]), 2)
        self.assertEqual(steps["ask"]["diverted"]["code"], "invalid_value")
        self.assertEqual(len(ScriptedSession.calls), 2)

    def test_failure_path_step_failing_fails_the_run(self):
        ScriptedSession.answers = [{"n": "x"}]
        graph = model_graph({"then": "fallback"}, rescue=True)
        next(n for n in graph["nodes"] if n["id"] == "why")["parameters"] = {"field": "missing"}
        run = self.run_ask(graph)
        self.assertEqual((run["status"], run["error"]["node_id"]), ("failed", "why"))
        self.assertEqual(len(ScriptedSession.calls), 1)

    def test_cancel_stops_retries(self):
        import threading
        import time as clock

        started = threading.Event()

        def hold(stop):
            started.set()
            stop.wait(2)

        ScriptedSession.answers = [{"n": "x"}]
        ScriptedSession.gate = hold
        response = self.start(self.save(model_graph({"retries": 3})), {"q": "count"})
        self.assertTrue(started.wait(5))
        self.client.post(f"/blueprints/runs/{response.json()['id']}/cancel")
        run = self.finish(response)
        clock.sleep(0.2)
        self.assertEqual(run["status"], "cancelled")
        self.assertEqual(len(ScriptedSession.calls), 1)

    def test_on_failure_contract(self):
        graph = branch_graph()
        next(n for n in graph["nodes"] if n["id"] == "big")["on_failure"] = {"retries": 1}
        issues = self.client.post("/blueprints/validate", json=graph).json()["issues"]
        self.assertTrue(any(i["code"] == "invalid_parameters" and i["node_id"] == "big" for i in issues), issues)
        issues = self.client.post("/blueprints/validate", json=model_graph({"then": "stop"}, rescue=True)).json()["issues"]
        self.assertTrue(any(i["code"] == "unknown_port" for i in issues), issues)
        graph = branch_graph()
        next(n for n in graph["nodes"] if n["id"] == "split")["on_failure"] = {"then": "fallback"}
        issues = self.client.post("/blueprints/validate", json=graph).json()["issues"]
        self.assertTrue(any(i["code"] == "invalid_parameters" and i["node_id"] == "split" for i in issues), issues)


class WorkflowFallbackTests(WorkflowTestCase):
    def test_a_failing_child_takes_the_workflow_steps_failure_path(self):
        from test_blueprint_workflows import parent_graph, run_node, strict_child

        child = self.save(strict_child())
        workflow = run_node(child["id"], 1)
        workflow["on_failure"] = {"then": "fallback"}
        graph = parent_graph(workflow)
        graph["nodes"] += [node("why", "transform", "field", inputs={"value": O}, outputs={"value": O},
                                parameters={"field": "error"}), output("rescued", O)]
        graph["edges"] += [edge("run", "why", out_port="failed"), edge("why", "rescued")]
        run = self.finish(self.start(self.save(graph), {"request": "a"}))
        self.assertEqual(run["status"], "passed", run.get("error"))
        self.assertTrue(run["results"]["rescued"]["path"].startswith("child:check"))
        step = next(s for s in run["steps"] if s["node_id"] == "run")
        self.assertEqual(step["diverted"]["code"], "invalid_value")
        self.assertTrue(step["children"])

    def test_fixture_denials_take_the_failure_path_too(self):
        graph = blueprint(
            node("action", "input", "input", outputs={"value": O}),
            node("review", "tool", "approval", inputs={"value": O}, outputs={"receipt": O},
                 on_failure={"then": "fallback"}),
            output("done", O), output("rescued", O),
            edges=[edge("action", "review"), edge("review", "done", out_port="receipt"),
                   edge("review", "rescued", out_port="failed")])
        saved = self.save(graph)
        response = self.client.post(f"/blueprints/{saved['id']}/runs", json={
            "mode": "fixture", "inputs": {"action": {"action": "open", "target": "."}},
            "fixtures": {"review": {"outputs": {"receipt": {"decision": "denied"}}}}})
        run = self.finish(response)
        self.assertEqual(run["status"], "passed", run.get("error"))
        self.assertIn("rescued", run["results"])

    def test_a_declared_failed_port_is_rejected_with_fallback(self):
        graph = branch_graph()
        big = next(n for n in graph["nodes"] if n["id"] == "big")
        big["on_failure"] = {"then": "fallback"}
        big["outputs"]["failed"] = O
        issues = self.client.post("/blueprints/validate", json=graph).json()["issues"]
        self.assertTrue(any(i["code"] == "invalid_ports" and i["node_id"] == "big" for i in issues), issues)


if __name__ == "__main__":
    unittest.main()

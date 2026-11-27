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


if __name__ == "__main__":
    unittest.main()

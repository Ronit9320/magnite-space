"""Settings that come from wires: an input port named after a setting replaces it for the run."""

from __future__ import annotations

import time
import unittest

from test_blueprints import blueprint, edge, node
from test_blueprint_workflows import WorkflowTestCase

S = {"type": "string"}
I = {"type": "integer"}
O = {"type": "object"}
A = {"type": "array"}


def field_graph(path_schema=S):
    return blueprint(
        node("record", "input", "input", outputs={"value": O}),
        node("which", "input", "input", outputs={"value": path_schema}),
        node("get", "transform", "field", inputs={"value": O, "path": path_schema}, outputs={"value": S},
             parameters={"path": "unused"}),
        node("result", "output", "output", inputs={"value": S}, outputs={"value": S}),
        edges=[edge("record", "get"), edge("which", "get", in_port="path"), edge("get", "result")], name="Wired path")


class WiredSettingTests(WorkflowTestCase):
    def test_wired_path_drives_get_field(self):
        saved = self.save(field_graph())
        record = {"customer": {"city": "Pune", "zip": "411001"}}
        run = self.finish(self.start(saved, {"record": record, "which": "customer.zip"}, mode="fixture"))
        self.assertEqual((run["status"], run["results"]), ("passed", {"result": "411001"}))
        run = self.finish(self.start(saved, {"record": record, "which": "customer..zip"}, mode="fixture"))
        self.assertEqual((run["status"], run["error"]["path"]), ("failed", "inputs.path"))

    def test_wired_pattern_and_limit_drive_read_files(self):
        folder = self.home / "tool-workspace" / "papers"
        folder.mkdir(parents=True)
        (folder / "a.md").write_text("# A")
        (folder / "b.txt").write_text("B")
        graph = blueprint(
            node("folder", "input", "input", outputs={"value": S}),
            node("pattern", "input", "input", outputs={"value": S}),
            node("limit", "input", "input", outputs={"value": I}),
            node("read", "files", "read-files", inputs={"folder": S, "pattern": S, "max_files": I},
                 outputs={"files": A}),
            node("result", "output", "output", inputs={"value": A}, outputs={"value": A}),
            edges=[edge("folder", "read", in_port="folder"), edge("pattern", "read", in_port="pattern"),
                   edge("limit", "read", in_port="max_files"), edge("read", "result", out_port="files")])
        saved = self.save(graph)
        run = self.finish(self.start(saved, {"folder": "papers", "pattern": "*.md", "limit": 5000}))
        self.assertEqual((run["status"], run["error"]["path"]), ("failed", "inputs.max_files"))
        response = self.start(saved, {"folder": "papers", "pattern": "*.md", "limit": 5})
        path = f"/blueprints/runs/{response.json()['id']}"
        deadline = time.monotonic() + 5
        pending = []
        while not pending and time.monotonic() < deadline:
            pending = [item for item in self.client.get(path + "/approvals").json() if item["status"] == "pending"]
            time.sleep(0.05)
        self.assertEqual((pending[0]["action"]["pattern"], pending[0]["action"]["files"]), ("*.md", 1))
        self.client.post(path + "/cancel")

    def test_wired_index_must_be_an_integer(self):
        graph = blueprint(
            node("items", "input", "input", outputs={"value": A}),
            node("which", "input", "input", outputs={"value": S}),
            node("pick", "transform", "pick", inputs={"value": A, "index": S}, outputs={"value": S},
                 parameters={"position": "index", "index": 0}),
            node("result", "output", "output", inputs={"value": S}, outputs={"value": S}),
            edges=[edge("items", "pick"), edge("which", "pick", in_port="index"), edge("pick", "result")])
        issues = self.client.post("/blueprints/validate", json=graph).json()["issues"]
        self.assertTrue(any(i["code"] == "invalid_ports" and i["path"] == "inputs.index" for i in issues), issues)

    def test_unlisted_setting_port_is_still_an_error(self):
        graph = field_graph()
        graph["nodes"][2]["operation"] = "sort"
        graph["nodes"][2]["inputs"] = {"rows": A, "descending": S}
        graph["nodes"][2]["outputs"] = {"rows": A}
        graph["nodes"][2]["parameters"] = {"field": "x", "descending": False}
        graph["nodes"][0]["outputs"] = {"value": A}
        graph["nodes"][3]["inputs"] = graph["nodes"][3]["outputs"] = {"value": A}
        graph["edges"] = [edge("record", "get", in_port="rows"), edge("which", "get", in_port="descending"),
                          edge("get", "result", out_port="rows")]
        issues = self.client.post("/blueprints/validate", json=graph).json()["issues"]
        self.assertTrue(any(i["code"] == "invalid_ports" for i in issues), issues)


class WiredReviewFixTests(WorkflowTestCase):
    def test_a_bad_wired_value_takes_the_failure_path(self):
        graph = field_graph()
        graph["nodes"][2]["on_failure"] = {"then": "fallback"}
        graph["nodes"].append(node("rescued", "output", "output", inputs={"value": O}, outputs={"value": O}))
        graph["edges"].append(edge("get", "rescued", out_port="failed"))
        run = self.finish(self.start(self.save(graph), {"record": {"a": 1}, "which": "a..b"}, mode="fixture"))
        self.assertEqual(run["status"], "passed", run.get("error"))
        self.assertEqual(run["results"]["rescued"]["error"]["path"], "inputs.path")
        self.assertEqual(run["results"]["rescued"]["inputs"]["path"], "a..b")

    def test_placeholders_fit_the_mode(self):
        groups = blueprint(
            node("text", "input", "input", outputs={"value": S}),
            node("which", "input", "input", outputs={"value": S}),
            node("find", "transform", "extract", inputs={"value": S, "pattern": S}, outputs={"value": O},
                 parameters={"pattern": "(?P<a>a)", "mode": "groups"}),
            node("result", "output", "output", inputs={"value": O}, outputs={"value": O}),
            edges=[edge("text", "find"), edge("which", "find", in_port="pattern"), edge("find", "result")])
        self.assertEqual(self.client.post("/blueprints/validate", json=groups).json()["issues"], [])
        chunks = blueprint(
            node("text", "input", "input", outputs={"value": S}),
            node("size", "input", "input", outputs={"value": I}),
            node("cut", "transform", "split", inputs={"value": S, "size": I}, outputs={"pieces": A},
                 parameters={"mode": "chunks", "size": 4000, "overlap": 1500}),
            node("result", "output", "output", inputs={"value": A}, outputs={"value": A}),
            edges=[edge("text", "cut"), edge("size", "cut", in_port="size"), edge("cut", "result", out_port="pieces")])
        self.assertEqual(self.client.post("/blueprints/validate", json=chunks).json()["issues"], [])


if __name__ == "__main__":
    unittest.main()

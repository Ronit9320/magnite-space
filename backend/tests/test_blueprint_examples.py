"""The bundled examples: saved once, valid, and A, B and C run end to end with a scripted model."""

from __future__ import annotations

import json
import os
from pathlib import Path
import re
import tempfile
import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from backend.blueprints.examples import DEFAULT_MODEL, pick_model
from backend.blueprints.graph import graph_for
from backend.blueprints.schemas import Blueprint, ModelSnapshot
from test_blueprint_workflows import WorkflowTestCase


class ExampleSession:
    """Answers like a well-behaved small model, by step."""

    def generate(self, node, inputs, bindings, stop, feedback=()):
        prompt = next(iter(inputs.values()))
        port = next(iter(node.outputs))
        if port == "triage":
            refund = re.search(r"(\d+(?:\.\d+)?) (?:euros|$)", prompt) or re.search(r"payment of (\d+(?:\.\d+)?)", prompt)
            order = re.search(r"order ([A-Z]-\d+)", prompt)
            queue = ("billing" if "charged" in prompt or "refund" in prompt else
                     "access" if "sign in" in prompt else "delivery")
            return {"triage": {"queue": queue, "priority": 5 if "blocked" in prompt else 3,
                               "customer": prompt.strip().split()[-1], "order_id": order.group(1) if order else "",
                               "refund_amount": float(refund.group(1)) if refund else 0,
                               "summary": f"A {queue} request."}}
        if port == "paper":
            title = re.search(r"# (.+) \((\d{4})\)", prompt)
            return {"paper": {"title": title.group(1), "year": int(title.group(2)), "method": "study",
                              "data": "scores", "results": "an effect", "limits": "small"}}
        if port == "draft":
            return {"draft": "Thanks for writing. A person will follow up [1]."}
        return {port: "- point one\n- point two"}

    def close(self):
        pass


class PickModelTests(unittest.TestCase):
    def test_an_embedding_model_is_never_chosen_to_write(self):
        with tempfile.TemporaryDirectory() as root:
            def record(name, architecture, size):
                folder = Path(root, name)
                folder.mkdir()
                (folder / "config.json").write_text(json.dumps({"architectures": [architecture]}), encoding="utf-8")
                (folder / "model.safetensors").write_bytes(b"0" * size)
                return SimpleNamespace(id=name, status="ready", path=str(folder))

            embedding = record("minilm", "BertModel", 1)
            chat, larger = record("chat", "Qwen3ForCausalLM", 20), record("larger", "LlamaForCausalLM", 30)

            def pick(*records):
                return pick_model(SimpleNamespace(list_models=lambda: list(records)))

            self.assertEqual(pick(embedding, larger, chat), "chat")
            self.assertEqual(pick(embedding), DEFAULT_MODEL)


class ExampleTests(WorkflowTestCase):
    def setUp(self):
        super().setUp()
        self.enterContext(patch("backend.blueprints.runner.BlueprintSession", ExampleSession))
        self.enterContext(patch("backend.blueprints.runner.check_runtime", return_value={}))
        self.enterContext(patch("backend.blueprints.bindings.BindingResolver.model",
                                return_value=ModelSnapshot(id="local:m", ref="m", path="/m")))

    def seeded(self):
        response = self.client.post("/blueprints/examples")
        self.assertEqual(response.status_code, 200, response.text)
        return response.json()["saved"]

    def by_name(self):
        return {item["name"]: item for item in self.client.get("/blueprints").json()}

    def run_approving(self, saved, inputs, timeout=20):
        response = self.client.post(f"/blueprints/{saved['id']}/runs",
                                    json={"mode": "local", "inputs": inputs, "revision": saved["revision"]})
        self.assertEqual(response.status_code, 202, response.text)
        path = f"/blueprints/runs/{response.json()['id']}"
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            run = self.client.get(path).json()
            if run["status"] not in ("queued", "running"):
                return run
            for item in self.client.get(path + "/approvals").json():
                if item["status"] == "pending":
                    self.client.post(f"{path}/approvals/{item['id']}/decision", json={
                        "decision": "approve_once", "fingerprint": item["fingerprint"]})
            time.sleep(0.02)
        self.fail("The example did not finish")

    def test_saved_once_valid_and_not_brought_back(self):
        names = self.seeded()
        self.assertEqual(len(names), 9)
        listed = self.by_name()
        self.assertEqual(len([name for name in listed if name.startswith("Example")]), 9)
        for item in listed.values():
            revision = self.client.get(f"/blueprints/{item['id']}").json()
            graph_for(Blueprint.model_validate(revision["blueprint"]))
        self.assertEqual(self.seeded(), [])
        rules = listed["Example C · Apply rules"]
        self.client.delete(f"/blueprints/{rules['id']}?expected_revision=1")
        self.assertEqual(self.seeded(), [])
        self.assertNotIn("Example C · Apply rules", self.by_name())
        workspace = self.home / "tool-workspace" / "examples"
        self.assertEqual(len(list((workspace / "inbox").glob("*.txt"))), 4)
        self.assertTrue(os.access(workspace / "scripts" / "notify.sh", os.X_OK))
        cases = self.client.get(f"/blueprints/{listed['Example C · Triage one email']['id']}/evaluation-cases").json()
        self.assertEqual(len(cases["cases"]), 3)

    def test_a_summarizes_one_file(self):
        self.seeded()
        saved = self.by_name()["Example A · Summarize one file"]
        run = self.run_approving(saved, {"folder": "examples/documents", "pattern": "report.md"})
        self.assertEqual(run["status"], "passed", run.get("error"))
        self.assertIn("point one", (self.home / "tool-workspace" / "summary.md").read_text())

    def test_b_writes_the_literature_table_and_synthesis(self):
        self.seeded()
        saved = self.by_name()["Example B · Literature table"]
        run = self.run_approving(saved, {"folder": "examples/papers"})
        self.assertEqual(run["status"], "passed", run.get("error"))
        table = (self.home / "tool-workspace" / "literature.csv").read_text()
        self.assertEqual(table.splitlines()[0].split(",")[:2], ["title", "year"])
        self.assertLess(table.index("2023"), table.index("2019"))  # Newest first.
        self.assertTrue((self.home / "tool-workspace" / "synthesis.md").exists())

    @unittest.skipIf(os.name == "nt", "the example notify script is a shell script")
    def test_c_morning_inbox_triages_reports_and_notifies(self):
        self.seeded()
        saved = self.by_name()["Example C · Morning inbox"]
        run = self.run_approving(saved, {"folder": "examples/inbox", "only": []}, timeout=40)
        self.assertEqual(run["status"], "passed", run.get("error"))
        workspace = self.home / "tool-workspace"
        table = next(workspace.glob("triage-*.csv")).read_text()
        self.assertEqual(table.count("\n"), 5)  # Header and four emails.
        report = next(workspace.glob("triage-*.md")).read_text()
        self.assertIn("004-big-refund.txt", report)   # 640 is over the refund limit.
        self.assertIn("002-locked-out.txt", report)   # Priority 5.
        self.assertNotIn("003-late-parcel.txt", report.split("## Needs a person")[1].split("##")[0])
        notified = run["results"]["notified"]
        self.assertEqual(notified["exit_code"], 0)
        self.assertIn("Morning inbox finished", notified["output"])

    def test_c_apply_rules_runs_without_a_model(self):
        self.seeded()
        saved = self.by_name()["Example C · Apply rules"]
        triage = {"queue": "billing", "priority": 2, "customer": "Tom", "order_id": "D-900", "refund_amount": 640,
                  "summary": "Broken machine."}
        run = self.run_approving(saved, {"triage": triage})
        self.assertEqual(run["results"]["rules"], {"review": True, "reason": "Needs review: Broken machine."})


if __name__ == "__main__":
    unittest.main()

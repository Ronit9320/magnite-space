"""Save to dataset, Train adapter, file and folder inputs, and Read files' names."""

from __future__ import annotations

import time
import unittest
from types import SimpleNamespace
from unittest.mock import patch

from backend.models.schemas import ModelRecord
from backend.routes.models import _get_registry
from backend.routes.training import _get_datasets
from backend.tooling.actions import TrainingHooks
from test_blueprints import MODEL_ID, blueprint, edge, node
from test_blueprint_workflows import WorkflowTestCase

S = {"type": "string"}
O = {"type": "object"}
A = {"type": "array"}
ROWS = {"type": "array", "items": {"type": "object"}}


def save_graph(**target):
    return blueprint(
        node("rows", "input", "input", outputs={"value": ROWS}),
        node("save", "dataset", "append-rows", inputs={"rows": ROWS}, outputs={"receipt": O}, **target),
        node("result", "output", "output", inputs={"value": O}, outputs={"value": O}),
        edges=[edge("rows", "save", in_port="rows"), edge("save", "result", out_port="receipt")], name="Save")


def train_graph():
    return blueprint(
        node("dataset", "input", "input", outputs={"value": S}),
        node("train", "training", "train-lora", inputs={"dataset_id": S}, outputs={"receipt": O},
             binding={"model_id": MODEL_ID}, epochs=2, rank=4),
        node("result", "output", "output", inputs={"value": O}, outputs={"value": O}),
        edges=[edge("dataset", "train", in_port="dataset_id"), edge("train", "result", out_port="receipt")],
        name="Train")


class LearningTestCase(WorkflowTestCase):
    def register_model(self):
        weights = self.home / "model-snapshot"
        weights.mkdir()
        (weights / "config.json").write_text("{}", encoding="utf-8")
        (weights / "model.safetensors").write_bytes(b"fixture")
        _get_registry()._store.upsert(ModelRecord(id=MODEL_ID, name="Test checkpoint", source="huggingface",
                                                  path=str(weights), ref="local-test/checkpoint"))
        return weights

    def approve_next(self, response, kind):
        path = f"/blueprints/runs/{response.json()['id']}"
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            pending = [item for item in self.client.get(path + "/approvals").json() if item["status"] == "pending"]
            if pending:
                self.assertEqual(pending[0]["kind"], kind)
                decided = self.client.post(f"{path}/approvals/{pending[0]['id']}/decision", json={
                    "decision": "approve_once", "fingerprint": pending[0]["fingerprint"]})
                self.assertEqual(decided.status_code, 200, decided.text)
                return pending[0]
            if self.client.get(path).json()["status"] not in ("queued", "running"):
                self.fail(self.client.get(path).json().get("error"))
            time.sleep(0.02)
        self.fail("No approval was requested")


class SaveToDatasetTests(LearningTestCase):
    def test_creates_by_name_then_appends(self):
        saved = self.save(save_graph(dataset_name="Triage examples"))
        rows = [{"prompt": "Refund please", "response": "billing"}, {"text": "A plain sample"}]
        run = self.finish(self.start(saved, {"rows": rows}))
        self.assertEqual(run["status"], "passed", run.get("error"))
        first = run["results"]["result"]
        self.assertEqual((first["name"], first["rows_added"], first["total"]), ("Triage examples", 2, 2))
        run = self.finish(self.start(saved, {"rows": rows[:1]}))
        second = run["results"]["result"]
        self.assertEqual((second["dataset_id"], second["total"]), (first["dataset_id"], 3))
        record = _get_datasets().get(first["dataset_id"])
        self.assertEqual(record.rows, 3)
        with open(record.path, encoding="utf-8") as handle:
            self.assertEqual(len([line for line in handle if line.strip()]), 3)

    def test_a_row_that_fits_no_sample_shape_fails_at_its_index(self):
        saved = self.save(save_graph(dataset_name="Bad"))
        run = self.finish(self.start(saved, {"rows": [{"text": "ok"}, {"queue": "billing"}]}))
        self.assertEqual((run["status"], run["error"]["path"]), ("failed", "inputs.rows[1]"))
        self.assertEqual([r for r in _get_datasets().list() if r.name == "Bad"], [])

    def test_unknown_dataset_and_exactly_one_target(self):
        run = self.finish(self.start(self.save(save_graph(dataset_id="missing")), {"rows": [{"text": "x"}]}))
        self.assertEqual((run["status"], run["error"]["path"]), ("failed", "dataset_id"))
        issues = self.client.post("/blueprints/validate", json=save_graph()).json()["issues"]
        self.assertTrue(any(i["path"] == "dataset_id" for i in issues))
        both = save_graph(dataset_id="a", dataset_name="b")
        self.assertTrue(self.client.post("/blueprints/validate", json=both).json()["issues"])

    def test_local_only(self):
        saved = self.save(save_graph(dataset_name="X"))
        issues = self.issues(self.start(saved, {"rows": [{"text": "x"}]}, mode="fixture"))
        self.assertTrue(any(i["code"] == "local_only" for i in issues))

    def test_in_use_dataset_is_refused(self):
        record = _get_datasets().ingest_content("Busy", '{"text": "a"}\n', fmt="jsonl")
        _get_datasets().acquire(record.id)
        self.addCleanup(_get_datasets().release, record.id)
        run = self.finish(self.start(self.save(save_graph(dataset_id=record.id)), {"rows": [{"text": "x"}]}))
        self.assertIn("being read", run["error"]["message"])


class TrainAdapterTests(LearningTestCase):
    def test_queues_a_job_after_approval_with_the_card_details(self):
        self.register_model()
        record = _get_datasets().ingest_content("Triage examples", '{"text": "a"}\n{"text": "b"}\n', fmt="jsonl")
        queued = []

        def start(action, checkpoint):
            queued.append((action, checkpoint))
            return SimpleNamespace(id="job-1", name="Triage adapter")

        with patch.object(TrainingHooks, "start", staticmethod(start)):
            response = self.start(self.save(train_graph()), {"dataset": record.id})
            card = self.approve_next(response, "train")
            run = self.finish(response)
        self.assertEqual((card["action"]["rows"], card["action"]["dataset"], card["action"]["epochs"]),
                         (2, "Triage examples", 2))
        self.assertEqual(card["action"]["base_model"], MODEL_ID)
        self.assertEqual(run["status"], "passed", run.get("error"))
        self.assertEqual(run["results"]["result"]["job_id"], "job-1")
        action, checkpoint = queued[0]
        self.assertEqual((action.dataset_id, action.rank), (record.id, 4))
        self.assertEqual(checkpoint, card["action"]["checkpoint"])
        self.assertTrue(checkpoint.endswith("model-snapshot"))

    def test_unknown_dataset_fails_before_approval(self):
        self.register_model()
        response = self.start(self.save(train_graph()), {"dataset": "missing"})
        run = self.finish(response)
        self.assertEqual((run["status"], run["error"]["code"]), ("failed", "invalid_training"))
        self.assertEqual(self.client.get(f"/blueprints/runs/{response.json()['id']}/approvals").json(), [])

    def test_not_allowed_inside_for_each(self):
        self.register_model()
        child = self.save(blueprint(
            node("item", "input", "input", outputs={"value": S}),
            node("train", "training", "train-lora", inputs={"dataset_id": S}, outputs={"receipt": O},
                 binding={"model_id": MODEL_ID}),
            node("result", "output", "output", inputs={"value": O}, outputs={"value": O}),
            edges=[edge("item", "train", in_port="dataset_id"), edge("train", "result", out_port="receipt")],
            name="Child"))
        parent = self.save(blueprint(
            node("items", "input", "input", outputs={"value": {"type": "array", "items": S}}),
            node("each", "workflow", "for-each", inputs={"items": {"type": "array", "items": S}},
                 outputs={"results": A, "errors": A}, blueprint_id=child["id"], revision=1, item_input="item"),
            node("result", "output", "output", inputs={"value": A}, outputs={"value": A}),
            edges=[edge("items", "each", in_port="items"), edge("each", "result", out_port="results")]))
        issues = self.issues(self.start(parent, {"items": ["a"]}))
        self.assertTrue(any(i["code"] == "child_contract" for i in issues), issues)


class ReviewFixTests(LearningTestCase):
    def test_rows_added_after_approval_stop_the_training(self):
        self.register_model()
        record = _get_datasets().ingest_content("Grows", '{"text": "a"}\n', fmt="jsonl")
        with patch.object(TrainingHooks, "start", staticmethod(lambda action, checkpoint: self.fail("queued"))):
            response = self.start(self.save(train_graph()), {"dataset": record.id})
            path = f"/blueprints/runs/{response.json()['id']}"
            deadline = time.monotonic() + 8
            pending = []
            while not pending and time.monotonic() < deadline:
                pending = [a for a in self.client.get(path + "/approvals").json() if a["status"] == "pending"]
                time.sleep(0.02)
            _get_datasets().append_rows([{"text": "late"}], dataset_id=record.id)
            self.client.post(f"{path}/approvals/{pending[0]['id']}/decision", json={
                "decision": "approve_once", "fingerprint": pending[0]["fingerprint"]})
            run = self.finish(response)
        self.assertEqual(run["status"], "failed")
        self.assertIn("changed after it was approved", run["error"]["message"])

    def test_the_legacy_approval_step_cannot_train(self):
        graph = blueprint(
            node("action", "input", "input", outputs={"value": O}),
            node("ask", "tool", "approval", inputs={"value": O}, outputs={"receipt": O}),
            node("result", "output", "output", inputs={"value": O}, outputs={"value": O}),
            edges=[edge("action", "ask"), edge("ask", "result", out_port="receipt")])
        run = self.finish(self.start(self.save(graph), {"action": {
            "action": "train", "dataset_id": "x", "model_id": MODEL_ID}}))
        self.assertEqual((run["status"], run["error"]["code"]), ("failed", "invalid_tool_action"))

    def test_a_requested_name_that_is_missing_fails(self):
        inbox = self.home / "tool-workspace" / "inbox"
        inbox.mkdir(parents=True)
        (inbox / "a.txt").write_text("a")
        graph = blueprint(
            node("folder", "input", "input", outputs={"value": S}),
            node("only", "input", "input", outputs={"value": {"type": "array", "items": S}}),
            node("read", "files", "read-files", inputs={"folder": S, "names": {"type": "array", "items": S}},
                 outputs={"files": A}),
            node("result", "output", "output", inputs={"value": A}, outputs={"value": A}),
            edges=[edge("folder", "read", in_port="folder"), edge("only", "read", in_port="names"),
                   edge("read", "result", out_port="files")])
        run = self.finish(self.start(self.save(graph), {"folder": "inbox", "only": ["gone.txt"]}))
        self.assertEqual(run["status"], "failed")
        self.assertIn("gone.txt", run["error"]["message"])

    def test_a_new_dataset_keeps_rows_with_line_separators(self):
        record, added = _get_datasets().append_rows([{"text": "a\u2028b"}], name="Separators")
        self.assertEqual((record.rows, added), (1, 1))


class InputTypeTests(LearningTestCase):
    def test_file_and_folder_inputs_take_text(self):
        graph = blueprint(node("folder", "input", "input", outputs={"value": O}, input_type="folder"),
                          node("result", "output", "output", inputs={"value": O}, outputs={"value": O}),
                          edges=[edge("folder", "result")])
        issues = self.client.post("/blueprints/validate", json=graph).json()["issues"]
        self.assertTrue(any(i["code"] == "invalid_ports" for i in issues))
        graph["nodes"][0]["outputs"] = {"value": S}
        graph["nodes"][1]["inputs"] = graph["nodes"][1]["outputs"] = {"value": S}
        self.assertEqual(self.client.post("/blueprints/validate", json=graph).json()["issues"], [])

    def test_read_files_names_reads_only_those_files(self):
        inbox = self.home / "tool-workspace" / "inbox"
        inbox.mkdir(parents=True)
        for name in ("a.txt", "b.txt", "c.txt"):
            (inbox / name).write_text(name)
        graph = blueprint(
            node("folder", "input", "input", outputs={"value": S}, input_type="folder"),
            node("only", "input", "input", outputs={"value": {"type": "array", "items": S}}),
            node("read", "files", "read-files", inputs={"folder": S, "names": {"type": "array", "items": S}},
                 outputs={"files": A}, pattern="*.txt"),
            node("result", "output", "output", inputs={"value": A}, outputs={"value": A}),
            edges=[edge("folder", "read", in_port="folder"), edge("only", "read", in_port="names"),
                   edge("read", "result", out_port="files")])
        saved = self.save(graph)
        for names, expected in ((["b.txt", "c.txt"], ["b.txt", "c.txt"]),
                                ([], ["a.txt", "b.txt", "c.txt"])):
            with self.subTest(names=names):
                response = self.start(saved, {"folder": "inbox", "only": names})
                card = self.approve_next(response, "read-files")
                run = self.finish(response)
                self.assertEqual(card["action"]["files"], len(expected))
                self.assertEqual([row["name"] for row in run["results"]["result"]], expected)


if __name__ == "__main__":
    unittest.main()

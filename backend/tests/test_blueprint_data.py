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



SALES = [{"queue": "billing", "amount": 10, "priority": 2}, {"queue": "returns", "amount": 5, "priority": 4},
         {"queue": "billing", "amount": 7, "priority": 3}]


class SummarizeCalculateNowTests(DataTestCase):
    def test_summarize_totals_and_groups(self):
        measures = [{"op": "count", "as": "n"}, {"op": "sum", "field": "amount", "as": "total"},
                    {"op": "average", "field": "priority", "as": "mean"}, {"op": "max", "field": "amount", "as": "top"}]
        totals = self.result("summarize", {"measures": measures}, {"rows": A}, {"value": O}, {"rows": SALES})
        self.assertEqual(totals["out_value"], {"n": 3, "total": 22, "mean": 3, "top": 10})
        groups = self.result("summarize", {"group_by": "queue", "measures": measures[:2]}, {"rows": A}, {"value": A},
                             {"rows": SALES})
        self.assertEqual(groups["out_value"], [{"queue": "billing", "n": 2, "total": 17},
                                               {"queue": "returns", "n": 1, "total": 5}])

    def test_summarize_rejects_text_in_sum(self):
        rows = SALES + [{"queue": "x", "amount": "ten"}]
        error = self.failure("summarize", {"measures": [{"op": "sum", "field": "amount", "as": "t"}]},
                             {"rows": A}, {"value": O}, {"rows": rows})
        self.assertEqual(error["path"], "inputs.rows[3].amount")

    def test_calculate_arithmetic_and_logic(self):
        self.assertEqual(self.result("calculate", {"expression": "round(price * qty * 1.18, 2)"},
                                     {"price": N, "qty": I}, {"value": N}, {"price": 2.5, "qty": 4})["out_value"], 11.8)
        self.assertIs(self.result("calculate", {"expression": "refund > 100 or priority >= 4"},
                                  {"refund": N, "priority": I}, {"value": B}, {"refund": 20, "priority": 5})["out_value"],
                      True)
        self.assertEqual(self.result("calculate", {"expression": "max(a, b) // 2"}, {"a": I, "b": I}, {"value": I},
                                     {"a": 9, "b": 4})["out_value"], 4)
        self.assertEqual(self.failure("calculate", {"expression": "a / b"}, {"a": I, "b": I}, {"value": N},
                                      {"a": 1, "b": 0})["code"], "invalid_value")

    def test_calculate_rejects_code(self):
        for expression in ('__import__("os")', "a.real", "a[0]", "(lambda: 1)()", "b", "open"):
            issues = self.invalid("calculate", {"expression": expression}, {"a": I}, {"value": N})
            self.assertTrue(any(issue["code"] == "invalid_parameters" for issue in issues), expression)
        error = self.failure("calculate", {"expression": "a ** a ** a"}, {"a": I}, {"value": N}, {"a": 9})
        self.assertIn("too large", error["message"])

    def test_now_uses_the_run_clock_everywhere(self):
        from test_blueprint_workflows import for_each_node

        child = self.save(blueprint(
            node("item", "input", "input", outputs={"value": S}),
            node("clock", "transform", "now", outputs={"value": S}, parameters={"format": "iso", "zone": "utc"}),
            node("pair", "transform", "template", inputs={"item": S, "at": S}, outputs={"value": S},
                 parameters={"template": "{at}"}),
            node("label", "output", "output", inputs={"value": S}, outputs={"value": S}),
            edges=[edge("item", "pair", in_port="item"), edge("clock", "pair", in_port="at"), edge("pair", "label")],
            name="Stamp"))
        workflow = for_each_node(child["id"])
        graph = blueprint(
            node("request", "input", "input", outputs={"value": workflow["inputs"]["items"]}), workflow,
            node("clock", "transform", "now", outputs={"value": S}, parameters={"format": "iso", "zone": "utc"}),
            node("result", "output", "output", inputs={"value": workflow["outputs"]["results"]},
                 outputs={"value": workflow["outputs"]["results"]}),
            node("started", "output", "output", inputs={"value": S}, outputs={"value": S}),
            edges=[edge("request", "each", in_port="items"), edge("each", "result", out_port="results"),
                   edge("clock", "started")])
        run = self.finish(self.start(self.save(graph), {"request": ["a", "b", "c"]}))
        self.assertEqual(run["status"], "passed", run.get("error"))
        stamps = run["results"]["result"]
        self.assertEqual(len(set(stamps)), 1)
        self.assertEqual(stamps[0], run["results"]["started"])
        self.assertTrue(stamps[0].endswith("+00:00"))
        date = self.result("now", {"format": "YYYY-MM-DD", "zone": "utc"}, {}, {"value": S}, {})["out_value"]
        self.assertRegex(date, r"^\d{4}-\d{2}-\d{2}$")



class TextTests(DataTestCase):
    def test_split_modes_and_limits(self):
        text = "One. Two!\nThree?\n\nFour"
        split = lambda params, value=text: self.result("split", params, {"value": S}, {"pieces": A},
                                                       {"value": value})["out_pieces"]
        self.assertEqual(split({"mode": "lines"}), ["One. Two!", "Three?", "Four"])
        self.assertEqual(split({"mode": "paragraphs"}), ["One. Two!\nThree?", "Four"])
        self.assertEqual(split({"mode": "sentences"}), ["One.", "Two!", "Three?", "Four"])
        self.assertEqual(split({"mode": "separator", "separator": "?"}), ["One. Two!\nThree", "\n\nFour"])
        words = " ".join(f"w{index:03d}" for index in range(60))  # 299 characters
        chunks = split({"mode": "chunks", "size": 100, "overlap": 20}, words)
        self.assertTrue(all(len(chunk) <= 100 for chunk in chunks))
        self.assertIn(chunks[1].split(" ")[0], chunks[0])  # Chunks overlap by up to 20 characters.
        self.assertEqual(" ".join(chunks).count("w059"), 1)
        error = self.failure("split", {"mode": "lines"}, {"value": S}, {"pieces": A}, {"value": "x\n" * 10_001})
        self.assertIn("10,000", error["message"])
        self.assertTrue(self.invalid("split", {"mode": "chunks", "size": 50}, {"value": S}, {"pieces": A}))

    def test_join_with_and_without_template(self):
        join = lambda params, items: self.result("join", params, {"items": A}, {"value": S},
                                                 {"items": items})["out_value"]
        self.assertEqual(join({"separator": ", "}, ["a", 1, {"k": 2}]), 'a, 1, {"k": 2}')
        self.assertEqual(join({"separator": "\n", "item_template": "- {title} ({year})"},
                              [{"title": "A", "year": 2020}, {"title": "B", "year": 2021}]),
                         "- A (2020)\n- B (2021)")
        self.assertEqual(join({"separator": "|", "item_template": "<{item}>"}, ["x", "y"]), "<x>|<y>")
        error = self.failure("join", {"separator": "", "item_template": "{title}"}, {"items": A}, {"value": S},
                             {"items": [{"name": "A"}]})
        self.assertEqual(error["path"], "inputs.items[0].title")

    def test_extract_modes(self):
        kinds = {"all": A, "first": S, "groups": O}
        extract = lambda params, value: self.result("extract", params, {"value": S}, {"value": kinds[params["mode"]]},
                                                    {"value": value})["out_value"]
        text = "Cites [1] and [12]. Order ORD-42 for Pune."
        self.assertEqual(extract({"pattern": r"\[(\d+)\]", "mode": "all"}, text), ["1", "12"])
        self.assertEqual(extract({"pattern": r"ORD-\d+", "mode": "first"}, text), "ORD-42")
        self.assertEqual(extract({"pattern": r"order (?P<id>\S+) for (?P<city>\w+)", "mode": "groups",
                                  "ignore_case": True}, text), {"id": "ORD-42", "city": "Pune"})
        self.assertEqual(extract({"pattern": r"zzz", "mode": "first", "default": ""}, text), "")
        self.assertEqual(self.failure("extract", {"pattern": "zzz", "mode": "first"}, {"value": S}, {"value": S},
                                      {"value": text})["code"], "no_match")
        self.assertTrue(self.invalid("extract", {"pattern": "(", "mode": "first"}, {"value": S}, {"value": S}))

    def test_extract_times_out(self):
        import time

        started = time.monotonic()
        # The regex package defuses classic (a+)+$; alternation that overlaps still runs away.
        error = self.failure("extract", {"pattern": "(a|aa)+$", "mode": "first"}, {"value": S}, {"value": S},
                             {"value": "a" * 60 + "b"})
        self.assertEqual(error["code"], "pattern_timeout")
        self.assertLess(time.monotonic() - started, 8)



class FilterAndKnowledgeTests(DataTestCase):
    def test_filter_all_and_any(self):
        rows = {"rows": SALES}
        conditions = [{"path": "queue", "operator": "equals", "value": "billing"},
                      {"path": "amount", "operator": "greater", "value": 8}]
        keep = lambda match: self.result("filter", {"conditions": conditions, "match": match}, {"rows": A},
                                         {"rows": A}, rows)["out_rows"]
        self.assertEqual(keep("all"), [SALES[0]])
        self.assertEqual(keep("any"), [SALES[0], SALES[2]])
        self.assertTrue(self.invalid("filter", {"conditions": [], "match": "all"}, {"rows": A}, {"rows": A}))

    def test_filter_legacy_parameters_still_run(self):
        self.assertEqual(self.result("filter", {"field": "amount", "operator": "less", "value": 8}, {"rows": A},
                                     {"rows": A}, {"rows": SALES})["out_rows"], [SALES[1], SALES[2]])

    def test_knowledge_scope_is_passed_to_the_store(self):
        from types import SimpleNamespace
        from unittest.mock import patch

        from backend.blueprints import knowledge

        calls = {}

        class Store:
            def count_chunks(self):
                return 3

            def get_config(self):
                return SimpleNamespace(model="m", truncate_dim=None, top_k=4, min_score=0.0, search_mode="hybrid")

            def list_documents(self):
                return [SimpleNamespace(id="doc-1"), SimpleNamespace(id="doc-2")]

            def search(self, vector, model, **options):
                calls.update(options)
                return []

        with patch("backend.rag.store.get_rag_store", return_value=Store()), \
                patch("backend.rag.embeddings.is_available", return_value=True), \
                patch("backend.rag.embeddings.embed_query", return_value=[0.0]):
            knowledge.search("refunds", None, None, ["doc-2"])
            self.assertEqual(calls["document_ids"], ["doc-2"])
            with self.assertRaisesRegex(ValueError, "no longer in Knowledge .*doc-9.*again"):
                knowledge.search("refunds", None, None, ["doc-9"])

    def test_a_limited_search_never_returns_another_documents_text(self):
        """Through the real store, where the other document matches the query better in both search legs."""
        import shutil
        import tempfile
        from unittest.mock import patch

        import numpy as np

        from backend.blueprints import knowledge
        from backend.rag.store import RagStore

        folder = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, folder, ignore_errors=True)
        store = RagStore(folder)
        store.update_config({"model": "m"})
        near, far = np.array([[1.0, 0.0]], dtype=np.float32), np.array([[0.0, 1.0]], dtype=np.float32)
        store.add_document("other", "pdf", "", "m", ["The end date is 31 March 2027."], near, 1.0, 64, 8)
        contract = store.add_document("contract", "pdf", "", "m", ["Payment is due in 30 days."], far, 1.0, 64, 8)
        with patch("backend.rag.store.get_rag_store", return_value=store), \
                patch("backend.rag.embeddings.is_available", return_value=True), \
                patch("backend.rag.embeddings.embed_query", return_value=near[0]):
            everything, _ = knowledge.search("end date", 5, None)
            self.assertIn("other", {row["document"] for row in everything})
            limited, context = knowledge.search("end date", 5, None, [contract.id])
            self.assertEqual({row["document"] for row in limited}, {"contract"})
            self.assertNotIn("31 March", context)
            store.delete_document(contract.id)
            with self.assertRaisesRegex(ValueError, "no longer in Knowledge"):
                knowledge.search("end date", 5, None, [contract.id])


class ReviewFixTests(DataTestCase):
    def test_calculate_round_and_literals_are_bounded(self):
        import time

        started = time.monotonic()
        for expression in ("round(a, -100000000)", "round(a, -a)"):
            error = self.failure("calculate", {"expression": expression}, {"a": I}, {"value": N}, {"a": 10 ** 9})
            self.assertEqual(error["code"], "invalid_value", expression)
        self.assertLess(time.monotonic() - started, 10)
        self.assertTrue(self.invalid("calculate", {"expression": "a + 1" + "0" * 400}, {"a": I}, {"value": N}))
        self.assertEqual(self.result("calculate", {"expression": "round(a, 1)"}, {"a": N}, {"value": N},
                                     {"a": 2.26})["out_value"], 2.3)

    def test_calculate_argument_counts_are_checked(self):
        for expression in ("abs(a, 1)", "min(a)", "round(a, 1, 2)", "floor()"):
            self.assertTrue(self.invalid("calculate", {"expression": expression}, {"a": N}, {"value": N}), expression)
        error = self.failure("calculate", {"expression": "round(a, b)"}, {"a": N, "b": N}, {"value": N},
                             {"a": 1.5, "b": 1.5})
        self.assertEqual(error["code"], "invalid_value")

    def test_calculate_and_or_stop_early(self):
        self.assertIs(self.result("calculate", {"expression": "b == 0 or a / b > 2"}, {"a": I, "b": I}, {"value": B},
                                  {"a": 1, "b": 0})["out_value"], True)

    def test_nested_repeats_are_rejected_before_compiling(self):
        import time

        started = time.monotonic()
        issues = self.invalid("extract", {"pattern": "((((a{100}){100}){100}){100})", "mode": "first"},
                              {"value": S}, {"value": S})
        self.assertTrue(issues and "repeat" in issues[0]["message"], issues)
        self.assertLess(time.monotonic() - started, 5)

    def test_quoted_path_segments(self):
        self.assertEqual(parse_path('["First Name"]'), ["First Name"])
        self.assertEqual(parse_path('rows[0]["Unit Price"].value'), ["rows", 0, "Unit Price", "value"])
        record = {"First Name": "Ada"}
        self.assertEqual(self.result("field", {"path": '["First Name"]'}, {"value": O}, {"value": S},
                                     {"value": record})["out_value"], "Ada")

    def test_summarize_measure_cannot_reuse_the_group_name(self):
        self.assertTrue(self.invalid("summarize", {"group_by": "queue", "measures": [{"op": "count", "as": "queue"}]},
                                     {"rows": A}, {"value": A}))

    def test_date_patterns_replace_whole_tokens(self):
        from datetime import datetime, timezone
        from types import SimpleNamespace

        from backend.blueprints.data import _now_run

        node = SimpleNamespace(parameters={"format": "Pass DD at HH:mm (MMmm)", "zone": "utc"})
        clock = datetime(2026, 11, 27, 9, 5, tzinfo=timezone.utc)
        self.assertEqual(_now_run(node, {}, SimpleNamespace(clock=clock))["value"], "Pass 27 at 09:05 (1105)")

    def test_extract_all_skips_groups_that_did_not_take_part(self):
        self.assertEqual(self.result("extract", {"pattern": r"(x)?\d", "mode": "all"}, {"value": S}, {"value": A},
                                     {"value": "1 x2 3"})["out_value"], ["x"])


if __name__ == "__main__":
    unittest.main()

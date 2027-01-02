"""Turning a person's words into a plan: splitting, the keyword rules, and the two ways of asking a model."""

from __future__ import annotations

import json
from threading import Event
import unittest

from backend.blueprints.constrain import JsonPrefix
from backend.blueprints.draft import DraftFailed, plan_by_rules, plan_by_step, plan_whole, split_steps, step_schema
from backend.blueprints.plan import VERBS, compile_plan
from backend.blueprints.schemas import Issue, ModelSnapshot, Problems

MODEL = ModelSnapshot(id="local:m", ref="m", path="/m")


class ScriptedSession:
    """Answers in order, and keeps what it was asked."""

    def __init__(self, *answers):
        self.answers = list(answers)
        self.asked = []

    def generate(self, node, inputs, bindings, stop, feedback=(), schema=None):
        self.asked.append((next(iter(inputs.values())), schema))
        answer = self.answers.pop(0)
        if isinstance(answer, Exception):
            raise answer
        if not JsonPrefix(schema).complete(json.dumps(answer)):
            raise AssertionError(f"The schema does not allow {answer}")
        return {"plan": answer}


def step(use, needs=(), text=""):
    return {"use": use, "needs": list(needs), "text": text}


def verbs(plan):
    return [item.use for item in plan.steps]


class SplitTests(unittest.TestCase):
    def test_numbered_lines_sentences_and_one_line_lists(self):
        for text in ("1. Take text 2. Make it short 3. Show it", "1) Take text\n2) Make it short\n3) Show it",
                     "- Take text\n- Make it short\n\n- Show it", "Take text. Make it short. Show it",
                     "  Take text\r\nMake it short\n Show it "):
            self.assertEqual([part.rstrip(".") for part in split_steps(text)], ["Take text", "Make it short", "Show it"], text)

    def test_numbers_that_are_not_a_list_stay(self):
        self.assertEqual(split_steps("Keep version 2. It is newer."), ["Keep version 2.", "It is newer."])
        self.assertEqual(split_steps("the 40 page pdf and 3.5 more"), ["the 40 page pdf and 3.5 more"])

    def test_other_scripts_and_empty_text(self):
        self.assertEqual(split_steps("मैं लिखता हूँ। यह उत्तर देता है।"), ["मैं लिखता हूँ।", "यह उत्तर देता है।"])
        self.assertEqual(split_steps(" \n "), [])


class SchemaTests(unittest.TestCase):
    def test_only_known_verbs_and_earlier_steps(self):
        check = JsonPrefix(step_schema(3))
        self.assertTrue(check.complete(json.dumps({"steps": [step("model", [1, 3], "x")]})))
        for bad in (step("banana"), step("model", [4]), {**step("input"), "port": "value"}):
            self.assertFalse(check.accepts(json.dumps({"steps": [bad]})), bad)
        for verb in VERBS:
            self.assertTrue(check.complete(json.dumps({"steps": [step(verb)]})))


class ModelPlanTests(unittest.TestCase):
    def test_one_call_for_all_steps(self):
        session = ScriptedSession({"steps": [step("documents"), step("input", [], "Question"),
                                             step("model", [1, 2], "Answer")]})
        plan = plan_whole("Read my PDF. I ask a question. It answers.", session, MODEL, Event())
        self.assertEqual(verbs(plan), ["documents", "input", "model"])
        self.assertEqual(len(session.asked), 1)
        self.assertIn("2. I ask a question.", session.asked[0][0])

    def test_one_call_per_step_keeps_counting(self):
        session = ScriptedSession({"steps": [step("documents")]}, {"steps": [step("input", [], "Question")]},
                                  {"steps": [step("model", [1, 2], "Answer"), step("output", [3], "Answer")]})
        plan = plan_by_step("Read my PDF. I ask a question. It answers.", session, MODEL, Event())
        self.assertEqual(verbs(plan), ["documents", "input", "model", "output"])
        self.assertEqual(len(session.asked), 3)
        self.assertIn("2. input", session.asked[2][0])   # It sees the plan so far.

    def test_a_step_may_add_nothing(self):
        session = ScriptedSession({"steps": [step("input", [], "Text"), step("model", [1], "Shorten")]}, {"steps": []})
        self.assertEqual(verbs(plan_by_step("Shorten my text. Thanks.", session, MODEL, Event())), ["input", "model"])

    def test_no_plan_is_a_clear_failure(self):
        for answer in ({"steps": []}, {"steps": [step("input")] * 25}):
            with self.assertRaises(DraftFailed):
                plan_whole("Do it", ScriptedSession(answer), MODEL, Event())
        cut = Problems([Issue(code="invalid_model_output", message="Could not read the model answer")])
        with self.assertRaises(DraftFailed):
            plan_whole("Do it", ScriptedSession(cut), MODEL, Event())
        with self.assertRaises(DraftFailed):
            plan_whole("  ", ScriptedSession(), MODEL, Event())

    def test_a_memory_refusal_is_not_a_bad_plan(self):
        refused = Problems([Issue(code="runtime_failed", message="Approximately 1746 MiB is needed")])
        with self.assertRaises(Problems):
            plan_whole("Do it", ScriptedSession(refused), MODEL, Event())


class RulesTests(unittest.TestCase):
    def kinds(self, text):
        draft = compile_plan(plan_by_rules(text), model_id="local:m", documents=["d"])
        return None if draft.blueprint is None else sorted(node.kind for node in draft.blueprint.nodes)

    def test_plain_steps(self):
        self.assertEqual(self.kinds("1. Take a recipe from the user 2. Change it so it has no meat 3. Show the recipe"),
                         ["input", "model", "output"])
        self.assertEqual(self.kinds("1. Take a word 2. Find the matching parts of my lease 3. Show those parts"),
                         ["input", "knowledge", "output"])

    def test_it_asks_about_what_it_does_not_know(self):
        for text in ("Fix everything.", "Rename all the photos in my folder.", "Read my whole book. List everyone in it."):
            self.assertIsNone(self.kinds(text), text)


if __name__ == "__main__":
    unittest.main()

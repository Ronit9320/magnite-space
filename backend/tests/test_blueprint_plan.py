"""Plans (a list of plain steps) and the compiler that turns them into blueprints. No model is needed."""

from __future__ import annotations

import unittest

from pydantic import ValidationError

from backend.blueprints.examples import ask_documents
from backend.blueprints.graph import graph_for
from backend.blueprints.plan import Plan, compile_plan
from backend.blueprints.schemas import Blueprint

MODEL = "huggingface:Qwen--Qwen3-0.6B"


def plan(*steps):
    return Plan.model_validate({"steps": [{"use": use, "needs": needs, "text": text} for use, needs, text in steps]})


def compiled(*steps, documents=("doc-1",)):
    return compile_plan(plan(*steps), model_id=MODEL, documents=list(documents))


def shape(blueprint):
    """The blueprint without names, ids and prompts: each node by what it is, and every wire by its ports."""
    blueprint = blueprint if isinstance(blueprint, Blueprint) else Blueprint.model_validate(blueprint)
    label = {node.id: f"{node.kind}:{node.operation}" for node in blueprint.nodes}
    nodes = sorted((label[node.id], tuple(getattr(node, "documents", None) or ()), tuple(sorted(node.inputs)),
                    tuple(sorted(node.outputs))) for node in blueprint.nodes)
    wires = sorted((label[edge.source.node], edge.source.port, label[edge.target.node], edge.target.port)
                   for edge in blueprint.edges)
    return nodes, wires


CLEAR = (("input", [], "Question"), ("search_documents", [1], "Find the matching parts"),
         ("model", [2], "Answer using only those parts"), ("output", [3], "Answer"))
BEGINNER = (("documents", [], "My PDF"), ("input", [], "Question"), ("model", [1, 2], "Answer the question"))


class AskMyDocumentsTests(unittest.TestCase):
    """The two hand-written plans give the "Ask my documents" template's blueprint, which has no warnings."""

    def test_clear_steps_give_the_template(self):
        draft = compiled(*CLEAR)
        self.assertEqual(draft.questions, [])
        self.assertEqual(shape(draft.blueprint), shape(ask_documents(MODEL, ["doc-1"])))
        graph_for(draft.blueprint)

    def test_beginner_wording_gives_the_template(self):
        draft = compiled(*BEGINNER)
        self.assertEqual(draft.questions, [])
        self.assertEqual(shape(draft.blueprint), shape(ask_documents(MODEL, ["doc-1"])))
        graph_for(draft.blueprint)

    def test_what_magnite_added_is_labelled(self):
        added = {note.node: note.reason for note in compiled(*BEGINNER).added}
        kinds = {node.id: node.kind for node in compiled(*BEGINNER).blueprint.nodes}
        self.assertEqual(sorted(kinds[node] for node in added), ["knowledge", "output"])
        clear = compiled(*CLEAR)
        self.assertEqual([note.node for note in clear.added], ["step3"])  # Only the question wire into the model.
        self.assertIn("question", clear.added[0].reason)

    def test_nodes_remember_their_steps(self):
        draft = compiled(*BEGINNER)
        by_kind = {node.kind: draft.steps.get(node.id) for node in draft.blueprint.nodes}
        self.assertEqual(by_kind, {"input": 2, "model": 3, "knowledge": None, "output": None})

    def test_the_instruction_keeps_the_words_and_stays_with_the_passages(self):
        model = next(node for node in compiled(*CLEAR).blueprint.nodes if node.kind == "model")
        self.assertIn("Answer using only those parts", model.system_prompt)
        self.assertIn("I could not find that in your documents", model.system_prompt)
        self.assertEqual(model.response, "text")


class CompilerTests(unittest.TestCase):
    def asks(self, *steps, step=None, about="", **options):
        draft = compiled(*steps, **options)
        self.assertIsNone(draft.blueprint)
        self.assertTrue(draft.questions)
        if step is not None:
            self.assertIn(step, [question.step for question in draft.questions])
        self.assertIn(about.lower(), " ".join(question.message for question in draft.questions).lower())
        return draft

    def test_text_without_documents_gets_no_search(self):
        draft = compiled(("input", [], "Text"), ("model", [1], "Make it shorter"), documents=())
        self.assertEqual(sorted(node.kind for node in draft.blueprint.nodes), ["input", "model", "output"])
        prompt = next(node.system_prompt for node in draft.blueprint.nodes if node.kind == "model")
        self.assertNotIn("documents", prompt)

    def test_models_in_a_row_and_a_listed_document_twice(self):
        draft = compiled(("documents", [], ""), ("input", [], "Question"), ("model", [1, 2], "Answer"),
                         ("model", [1, 3], "Say it politely"), ("output", [4], ""))
        # The second model searches with the question again, not with the first answer, and reuses that search.
        self.assertEqual(sum(node.kind == "knowledge" for node in draft.blueprint.nodes), 1)
        graph_for(draft.blueprint)

    def test_a_listed_search_is_used_when_the_model_names_the_documents(self):
        draft = compiled(("documents", [], ""), ("input", [], "Question"), ("search_documents", [1, 2], ""),
                         ("model", [1, 2], "Answer"))
        self.assertEqual(sum(node.kind == "knowledge" for node in draft.blueprint.nodes), 1)

    def test_the_same_search_written_twice_is_one_search(self):
        draft = compiled(("input", [], "Question"), ("search_documents", [1], ""), ("search_documents", [1], ""),
                         ("model", [3], "Answer"))
        self.assertEqual(shape(draft.blueprint), shape(ask_documents(MODEL, ["doc-1"])))

    def test_search_without_a_model(self):
        draft = compiled(("input", [], "Topic"), ("search_documents", [1], ""), ("output", [2], "Passages"))
        wires = {(edge.source.port, edge.target.port) for edge in draft.blueprint.edges}
        self.assertEqual(wires, {("value", "query"), ("context", "value")})

    def test_a_search_gets_the_only_question(self):
        draft = compiled(("input", [], "Question"), ("search_documents", [], ""), ("model", [2], "Answer"))
        self.assertEqual(shape(draft.blueprint), shape(ask_documents(MODEL, ["doc-1"])))

    def test_two_inputs_get_their_own_names(self):
        draft = compiled(("input", [], "Email"), ("input", [], "Tone"), ("model", [1, 2], "Rewrite it"), documents=())
        model = next(node for node in draft.blueprint.nodes if node.kind == "model")
        self.assertEqual(list(model.inputs), ["email", "tone"])
        same = compiled(("input", [], "Text"), ("input", [], "Text"), ("model", [1, 2], "Compare"), documents=())
        self.assertEqual(len(next(n for n in same.blueprint.nodes if n.kind == "model").inputs), 2)

    def test_names_in_other_scripts(self):
        draft = compiled(("input", [], "मेरा सवाल"), ("input", [], "भाषा"), ("model", [1, 2], "अनुवाद"), documents=())
        graph_for(draft.blueprint)
        self.assertIn("मेरा सवाल", [node.name for node in draft.blueprint.nodes])

    def test_one_output_step_showing_two_results(self):
        draft = compiled(("input", [], "Notes"), ("model", [1], "Summarize"), ("model", [1], "List the tasks"),
                         ("output", [2, 3], "Both"), documents=())
        self.assertEqual(sum(node.kind == "output" for node in draft.blueprint.nodes), 2)

    def test_an_output_without_a_source_takes_the_only_result(self):
        draft = compiled(("input", [], "Text"), ("model", [1], "Shorten"), ("output", [], "Result"), documents=())
        self.assertEqual(sum(node.kind == "output" for node in draft.blueprint.nodes), 1)

    def test_needing_an_output_means_needing_what_it_shows(self):
        draft = compiled(("input", [], "Text"), ("model", [1], "Summarize"), ("output", [2], "Summary"),
                         ("model", [3], "Translate it"), ("output", [4], "Translation"), documents=())
        self.assertEqual(sum(node.kind == "output" for node in draft.blueprint.nodes), 2)
        self.asks(("input", [], "Text"), ("model", [1], "Summarize"), ("output", [], ""), ("model", [3], "Go on"),
                  step=4)

    def test_it_asks_instead_of_guessing(self):
        question = ("input", [], "Question")
        self.asks(question, ("model", [1], "A"), ("model", [1], "B"), about="show")
        self.asks(question, ("model", [1], "A"), ("model", [1], "B"), ("output", [], ""), step=4)
        self.asks(("unclear", [], "What should happen to the files?"), about="what should happen to the files?")
        self.asks(("unclear", [], ""), step=1)
        self.asks(("documents", [], ""), ("model", [1], "Summarize"), step=2, about="question")
        self.asks(question, ("input", [], "Other"), ("documents", [], ""), ("model", [1, 2, 3], "Answer"), step=4)
        self.asks(question, ("input", [], "Other"), ("search_documents", [1, 2], ""), step=3)
        self.asks(question, ("search_documents", [1], ""), ("search_documents", [2], ""), step=3)
        self.asks(question, ("model", [], "Answer"), step=2)
        self.asks(question, ("model", [1], ""), step=2)
        self.asks(("documents", [], ""), question, ("model", [1, 2], "Answer"), ("output", [1, 3], ""), step=4)
        self.asks(*BEGINNER, documents=(), about="choose the documents")

    def test_it_reports_steps_that_lead_nowhere(self):
        self.asks(("input", [], "Email"), ("input", [], "Tone"), ("model", [1], "Rewrite it"), step=2, about="tone")
        self.asks(("documents", [], "My PDF"), ("input", [], "Question"), ("model", [2], "Answer"), step=1)

    def test_it_does_not_show_what_was_typed_as_a_result(self):
        self.asks(("input", [], "Question"), ("output", [1], "Answer"), step=2)
        self.asks(("input", [], "Question"), step=1)
        self.asks(("input", [], "Question"), ("output", [], "Answer"), step=2)
        self.asks(("input", [], "Text"), ("model", [1], "Shorten"), ("output", [1], "Result"), step=3)

    def test_an_input_needs_no_other_step(self):
        draft = compiled(("documents", [], ""), ("input", [1], "Question"), ("model", [1, 2], "Answer"))
        self.assertEqual(shape(draft.blueprint), shape(ask_documents(MODEL, ["doc-1"])))

    def test_bad_references_are_questions(self):
        self.asks(("input", [], ""), ("model", [3], "A"), ("output", [2], ""), step=2)
        self.asks(("input", [], ""), ("model", [2], "A"), step=2)
        self.asks(("input", [], ""), ("model", [0, 1], "A"), step=2)

    def test_a_question_is_asked_once(self):
        draft = self.asks(("input", [], ""), ("model", [7, 8], "A"))
        self.assertEqual(len(draft.questions), 1)

    def test_every_model_that_reads_passages_gets_the_searched_question(self):
        draft = compiled(("input", [], "Question"), ("model", [1], "Make it a short query"),
                         ("search_documents", [2], ""), ("model", [3], "Answer"))
        nodes = {node.id: node for node in draft.blueprint.nodes}
        search = next(node for node in nodes.values() if node.kind == "knowledge")
        searched = next(edge.source.node for edge in draft.blueprint.edges if edge.target.node == search.id)
        reader = next(edge.target.node for edge in draft.blueprint.edges if edge.source.node == search.id)
        self.assertIn(searched, [edge.source.node for edge in draft.blueprint.edges if edge.target.node == reader])

    def test_the_format_is_strict(self):
        for steps in ([], [{"use": "banana"}], [{"use": "input", "needs": ["1"]}], [{"use": "input", "port": "x"}],
                      [{"use": "input"}] * 25):
            with self.assertRaises(ValidationError):
                Plan.model_validate({"steps": steps})


if __name__ == "__main__":
    unittest.main()

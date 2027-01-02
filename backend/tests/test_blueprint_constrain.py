"""Constrained JSON: the prefix checker, the answer schema, and both engines' use of it."""

from __future__ import annotations

import importlib.util
import unittest

from backend.blueprints.constrain import JsonPrefix, answer_schema
from backend.blueprints.schemas import ModelNode

needs_torch = unittest.skipUnless(importlib.util.find_spec("torch"), "torch is not installed (ml extra)")

TRIAGE = {"type": "object", "properties": {"queue": {"type": "string"}, "priority": {"type": "integer"}},
          "required": ["queue", "priority"], "additionalProperties": False}


def model(outputs, **fields):
    return ModelNode(id="ask", kind="model", operation="generate", inputs={"prompt": {"type": "string"}},
                     outputs=outputs, binding={"model_id": "local:m"}, **fields)


class JsonPrefixTests(unittest.TestCase):
    def test_prefixes(self):
        check = JsonPrefix(TRIAGE)
        for text in ('', '{', '{"qu', '{"queue": "bil', '{"queue": "billing", "priority": 4'):
            self.assertTrue(check.accepts(text), text)
        for text in ('[', '{"queue": 3', '{"other"', '{"queue": "a", "priority": 4.5', '{"queue": "a"}x'):
            self.assertFalse(check.accepts(text), text)

    def test_complete_needs_required_keys(self):
        check = JsonPrefix(TRIAGE)
        self.assertFalse(check.complete('{"queue": "a"}'))
        self.assertFalse(check.accepts('{"queue": "a"}'))
        self.assertTrue(check.complete('{"queue": "a", "priority": 2}'))
        self.assertTrue(check.complete(' {"priority": 2, "queue": "a"} '))

    def test_scalars_arrays_and_literals(self):
        self.assertTrue(JsonPrefix({"type": "integer"}).complete("42"))
        self.assertTrue(JsonPrefix({"type": "integer"}).accepts("4"))
        self.assertFalse(JsonPrefix({"type": "integer"}).accepts("4."))
        self.assertTrue(JsonPrefix({"type": "number"}).complete("-4.5e2"))
        self.assertTrue(JsonPrefix({"type": "boolean"}).accepts("tr"))
        self.assertFalse(JsonPrefix({"type": "boolean"}).accepts("tx"))
        items = JsonPrefix({"type": "array", "items": {"type": "string"}})
        self.assertTrue(items.complete('["a", "b\\"c"]'))
        self.assertFalse(items.accepts('["a", 1'))
        self.assertTrue(JsonPrefix({}).complete('{"any": [1, null]}'))


    def test_lists_of_allowed_values(self):
        verb = JsonPrefix({"type": "object", "properties": {"use": {"type": "string", "enum": ["input", "in put"]}}})
        for text in ('{"use": "', '{"use": "in', '{"use": "input"', '{"use": "input"}', '{"use": "in put"}'):
            self.assertTrue(verb.accepts(text), text)
        for text in ('{"use": "banana"}', '{"use": "b', '{"use": "inputs', '{"use": "in"', '{"use": 1'):
            self.assertFalse(verb.accepts(text), text)
        self.assertTrue(verb.complete('{"use": "input"}'))
        self.assertFalse(verb.complete('{"use": "inp'))
        steps = JsonPrefix({"type": "array", "items": {"type": "integer", "enum": [1, 12]}})
        for text in ("[1", "[12", "[1,", "[1, 12]"):
            self.assertTrue(steps.accepts(text), text)
        for text in ("[2", "[13", "[1, 3", '["1"', "[121"):
            self.assertFalse(steps.accepts(text), text)
        self.assertTrue(JsonPrefix({"enum": ["a", None, True]}).complete("null"))
        self.assertTrue(JsonPrefix({"enum": [1, 12]}).complete("1"))
        self.assertTrue(JsonPrefix({"enum": [1, 12]}).accepts("12"))
        self.assertFalse(JsonPrefix({"enum": ["a"]}).accepts("nul"))


class AnswerSchemaTests(unittest.TestCase):
    def test_one_port_is_its_schema(self):
        self.assertEqual(answer_schema(model({"value": TRIAGE})), TRIAGE)

    def test_several_ports_form_an_object(self):
        schema = answer_schema(model({"queue": {"type": "string"}, "priority": {"type": "integer"}}))
        self.assertEqual(schema["required"], ["queue", "priority"])
        self.assertFalse(schema["additionalProperties"])

    def test_text_replies_and_opt_out_are_not_constrained(self):
        self.assertIsNone(answer_schema(model({"value": {"type": "string"}}, response="text")))
        self.assertIsNone(answer_schema(model({"value": TRIAGE}, constrain=False)))


@needs_torch
class TorchConstraintTests(unittest.TestCase):
    def test_processor_masks_tokens_that_break_the_schema(self):
        import torch

        from backend.blueprints.constrain import JsonConstraint

        vocab = ['{"priority": ', '3', '"x"', ', "queue": "a"}', "<eos>"]

        class Tokenizer:
            eos_token_id = 4

            def decode(self, ids, skip_special_tokens=True):
                return "".join(vocab[i] for i in ids if i != 4)

        processor = JsonConstraint(Tokenizer(), TRIAGE, prompt_length=1, reasoning=False)
        prompt = [9]
        scores = torch.tensor([[0.0, 1.0, 5.0, 0.5, 0.2]])  # '"x"' scores highest but breaks priority.
        chosen = processor(torch.tensor([prompt + [0]]), scores.clone()).argmax().item()
        self.assertEqual(chosen, 1)
        done = processor(torch.tensor([prompt + [0, 1, 3]]), torch.tensor([[0.0, 3.0, 2.0, 1.0, 0.5]]))
        self.assertEqual(done.argmax().item(), 4)  # Only end of text keeps a complete answer valid.


class ReviewFixTests(unittest.TestCase):
    def test_negative_integers_can_start(self):
        for text in ("-", "[-", '{"n": -'):
            schema = {"type": "integer"} if text == "-" else (
                {"type": "array", "items": {"type": "integer"}} if text.startswith("[")
                else {"type": "object", "properties": {"n": {"type": "integer"}}})
            self.assertTrue(JsonPrefix(schema).accepts(text), text)
        self.assertTrue(JsonPrefix({"type": "integer"}).complete("-5"))
        self.assertFalse(JsonPrefix({"type": "integer"}).complete("-"))

    def _processor(self, vocab, special=(), reasoning=False):
        from backend.blueprints.constrain import JsonConstraint

        decoded = []

        class Tokenizer:
            eos_token_id = len(vocab) - 1
            all_special_ids = list(special) + [len(vocab) - 1]

            def decode(self, ids, skip_special_tokens=True):
                decoded.append(len(ids))
                return "".join(vocab[i] for i in ids if i not in self.all_special_ids)

        return JsonConstraint(Tokenizer(), TRIAGE, prompt_length=1, reasoning=reasoning), decoded

    @needs_torch
    def test_other_stop_tokens_cannot_end_an_incomplete_answer(self):
        import torch

        vocab = ['{"queue": "a", ', '"priority": 2}', "<end_of_turn>", "<eos>"]
        processor, _ = self._processor(vocab, special=[2])
        chosen = processor(torch.tensor([[9, 0]]), torch.tensor([[0.0, 1.0, 9.0, 0.0]])).argmax().item()
        self.assertEqual(chosen, 1)

    @needs_torch
    def test_a_finished_answer_ends_when_the_model_wants_to_go_on(self):
        import torch

        # After a finished answer and a blank line, the 64 likeliest tokens may all be more writing.
        vocab = ['{"queue": "a", "priority": 2}', "\n\n", *(f"word{i}" for i in range(80)), "<eos>"]
        processor, _ = self._processor(vocab)
        scores = torch.tensor([[-9.0, -9.0, *([5.0] * 80), -9.0]])
        chosen = processor(torch.tensor([[9, 0, 1]]), scores.clone()).argmax().item()
        self.assertEqual(vocab[chosen], "<eos>")
        unfinished = processor(torch.tensor([[9]]), scores.clone())   # Nothing fits, and ending would be wrong too.
        self.assertEqual(unfinished.argmax().item(), scores.argmax().item())

    @needs_torch
    def test_reasoning_decodes_only_the_answer_once_thinking_ends(self):
        import torch

        vocab = ["think ", "</think>", '{"queue": "a", "priority": 2}', "<eos>"]
        processor, decoded = self._processor(vocab, reasoning=True)
        thinking = [0] * 200 + [1]
        processor(torch.tensor([[9] + thinking]), torch.tensor([[0.0, 0.0, 5.0, 0.0]]))
        decoded.clear()
        processor(torch.tensor([[9] + thinking + [2]]), torch.tensor([[0.0, 0.0, 0.0, 5.0]]))
        self.assertLess(max(decoded), 10)  # Not the 200 thinking tokens again.


if __name__ == "__main__":
    unittest.main()

"""Constrained JSON: the prefix checker, the answer schema, and both engines' use of it."""

from __future__ import annotations

import unittest

from backend.blueprints.constrain import JsonPrefix, answer_schema
from backend.blueprints.schemas import ModelNode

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


if __name__ == "__main__":
    unittest.main()

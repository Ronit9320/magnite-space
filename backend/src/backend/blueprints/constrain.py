"""Constrained JSON: keep a model's answer a valid prefix of JSON that matches its output ports.

Type and shape are enforced while generating (types, required keys, unknown keys when
`additionalProperties` is false, array items), and so are lists of allowed values (`enum`). Value rules
such as `minimum` and `minLength` are left to output validation, which retries like any other failure."""

from __future__ import annotations

import json
import re

_NUMBER = re.compile(r"-?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?")
_NUMBER_PREFIX = re.compile(r"-?(0|[1-9][0-9]*)?(\.[0-9]*)?([eE][+-]?[0-9]*)?")
_INTEGER = re.compile(r"-?(0|[1-9][0-9]*)")
_INTEGER_PREFIX = re.compile(r"-?(0|[1-9][0-9]*)?")


def answer_schema(node) -> dict | None:
    """The JSON Schema a Model or Reasoning answer must match, or None when it is not constrained."""
    if node.response == "text" or node.constrain is False:
        return None
    ports = {name: schema.model_dump(exclude_none=True) for name, schema in node.outputs.items()}
    if len(ports) == 1:
        return next(iter(ports.values()))
    return {"type": "object", "properties": ports, "required": list(ports), "additionalProperties": False}


class _Partial(Exception):
    """The text ended inside a value that could still become valid."""


class _Invalid(Exception):
    pass


class _Parser:
    def __init__(self, text: str):
        self.text = text
        self.at = 0

    def end(self) -> bool:
        return self.at >= len(self.text)

    def peek(self) -> str:
        if self.end():
            raise _Partial
        return self.text[self.at]

    def space(self) -> None:
        while not self.end() and self.text[self.at] in " \t\r\n":
            self.at += 1

    def value(self, schema: dict, top: bool = False) -> None:
        kind = schema.get("type")
        char = self.peek()
        if "enum" in schema:
            self.allowed(schema["enum"])
        elif char == '"':
            self.expect_type(kind, "string")
            self.string()
        elif char == "{":
            self.expect_type(kind, "object")
            self.object(schema)
        elif char == "[":
            self.expect_type(kind, "array")
            self.array(schema)
        elif char in "-0123456789":
            if kind not in (None, "number", "integer"):
                raise _Invalid
            self.number(kind == "integer", top)
        elif char in "tf":
            self.expect_type(kind, "boolean")
            self.literal("true" if char == "t" else "false")
        elif char == "n":
            self.expect_type(kind, "null")
            self.literal("null")
        else:
            raise _Invalid

    def allowed(self, values: list) -> None:
        """One of the values exactly as JSON writes them. Callers refuse whatever follows a shorter match, such
        as the 2 in 12 when only 1 is allowed."""
        rest = self.text[self.at:]
        options = [json.dumps(value, ensure_ascii=False) for value in values]
        found = [option for option in options if rest.startswith(option)]
        if found:
            self.at += len(max(found, key=len))
        else:
            raise _Partial if any(option.startswith(rest) for option in options) else _Invalid

    @staticmethod
    def expect_type(kind, actual: str) -> None:
        if kind is not None and kind != actual:
            raise _Invalid

    def literal(self, word: str) -> None:
        rest = self.text[self.at:self.at + len(word)]
        if not word.startswith(rest):
            raise _Invalid
        if len(rest) < len(word):
            raise _Partial
        self.at += len(word)

    def number(self, integer: bool, top: bool) -> None:
        start = self.at
        while not self.end() and self.text[self.at] in "-+0123456789.eE":
            self.at += 1
        token = self.text[start:self.at]
        if not _NUMBER_PREFIX.fullmatch(token) or (integer and not _INTEGER_PREFIX.fullmatch(token)):
            raise _Invalid
        if integer and any(char in token for char in ".eE"):
            raise _Invalid
        if self.end() and not (top and (_INTEGER if integer else _NUMBER).fullmatch(token)):
            raise _Partial  # A number at the end of the text may still grow.
        if not (_INTEGER if integer else _NUMBER).fullmatch(token):
            raise _Partial if self.end() else _Invalid

    def string(self) -> str:
        self.at += 1
        out = []
        while True:
            char = self.peek()
            self.at += 1
            if char == '"':
                return "".join(out)
            if char == "\\":
                escape = self.peek()
                self.at += 1
                if escape == "u":
                    digits = self.text[self.at:self.at + 4]
                    if not re.fullmatch(r"[0-9a-fA-F]*", digits):
                        raise _Invalid
                    if len(digits) < 4:
                        raise _Partial
                    self.at += 4
                elif escape not in '"\\/bfnrt':
                    raise _Invalid
                out.append(escape)
            elif ord(char) < 0x20:
                raise _Invalid
            else:
                out.append(char)

    def key(self, allowed: set[str] | None) -> str:
        start = self.at
        try:
            return self.string()
        except _Partial:
            if allowed is not None:
                typed = self.text[start + 1:]
                if not any(name.startswith(typed) for name in allowed):
                    raise _Invalid from None
            raise

    def object(self, schema: dict) -> None:
        self.at += 1
        properties = schema.get("properties") or {}
        closed = schema.get("additionalProperties") is False
        allowed = set(properties) if closed else None
        seen: set[str] = set()
        self.space()
        if self.peek() == "}":
            self.at += 1
            self.finish_object(schema, seen)
            return
        while True:
            self.space()
            if self.peek() != '"':
                raise _Invalid
            name = self.key(allowed)
            if name in seen or (allowed is not None and name not in allowed):
                raise _Invalid
            seen.add(name)
            self.space()
            if self.peek() != ":":
                raise _Invalid
            self.at += 1
            self.space()
            self.value(properties.get(name, {}))
            self.space()
            char = self.peek()
            self.at += 1
            if char == "}":
                self.finish_object(schema, seen)
                return
            if char != ",":
                raise _Invalid

    @staticmethod
    def finish_object(schema: dict, seen: set[str]) -> None:
        if set(schema.get("required") or ()) - seen:
            raise _Invalid

    def array(self, schema: dict) -> None:
        self.at += 1
        items = schema.get("items") or {}
        self.space()
        if self.peek() == "]":
            self.at += 1
            return
        while True:
            self.space()
            self.value(items)
            self.space()
            char = self.peek()
            self.at += 1
            if char == "]":
                return
            if char != ",":
                raise _Invalid


class JsonPrefix:
    def __init__(self, schema: dict):
        self.schema = schema or {}

    def _state(self, text: str) -> str:
        parser = _Parser(text)
        try:
            parser.space()
            parser.value(self.schema, top=True)
            parser.space()
        except _Partial:
            return "partial"
        except _Invalid:
            return "invalid"
        return "complete" if parser.end() else "invalid"

    def accepts(self, text: str) -> bool:
        """Text can still become (or already is) a JSON value matching the schema."""
        return self._state(text) != "invalid"

    def complete(self, text: str) -> bool:
        return self._state(text) == "complete"


class JsonConstraint:
    """A Torch LogitsProcessor: of the 64 highest-scoring tokens, keep the best one that leaves the answer a
    valid prefix (end of text only once the answer is complete). With none, a complete answer ends and an
    incomplete one keeps its scores unchanged."""

    CANDIDATES = 64

    def __init__(self, tokenizer, schema: dict, prompt_length: int, reasoning: bool, stop_ids=()):
        self.tokenizer = tokenizer
        self.check = JsonPrefix(schema)
        self.prompt_length = prompt_length
        self.reasoning = reasoning
        # Every token that can end generation (EOS and other special tokens, such as <end_of_turn>) may
        # only be chosen once the answer is complete.
        self.enders = {tokenizer.eos_token_id, *getattr(tokenizer, "all_special_ids", ()), *stop_ids} - {None}
        # Where the answer starts among the generated tokens: 0, or just after </think> once seen.
        self.answer_start = None if reasoning else 0

    def _find_answer(self, generated: list[int]) -> None:
        # Look only at the newest tokens, so long thinking is not decoded again on every step.
        tail = generated[-8:]
        if "</think>" in self.tokenizer.decode(tail, skip_special_tokens=False):
            self.answer_start = len(generated)

    def __call__(self, input_ids, scores):
        import torch

        generated = input_ids[0, self.prompt_length:].tolist()
        if self.answer_start is None:
            self._find_answer(generated)
            if self.answer_start is None:
                return scores  # Thinking is free text; only the final answer is constrained.
        answer = generated[self.answer_start:]
        current = self.tokenizer.decode(answer, skip_special_tokens=True)
        top = torch.topk(scores[0], min(self.CANDIDATES, scores.shape[-1])).indices.tolist()
        for token in top:
            if token in self.enders:
                allowed = self.check.complete(current)
            else:
                allowed = self.check.accepts(self.tokenizer.decode(answer + [token], skip_special_tokens=True))
            if allowed:
                masked = torch.full_like(scores, float("-inf"))
                masked[0, token] = scores[0, token]
                return masked
        if self.tokenizer.eos_token_id is not None and self.check.complete(current):
            # The answer is finished but the model would rather write on, which would make it unreadable.
            masked = torch.full_like(scores, float("-inf"))
            masked[0, self.tokenizer.eos_token_id] = 0
            return masked
        return scores

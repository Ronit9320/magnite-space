"""Data helper operations (Phase 3): each is a `transform` operation with a contract check and a run step.

Every helper reads values by path, fails at the exact path, and never runs code from a document."""

from __future__ import annotations

from dataclasses import dataclass
import json
import re
from typing import Callable

from backend.blueprints.schemas import Issue, Problems

MERGE_PORTS = ("a", "b", "c", "d", "e", "f", "g", "h")
_SEGMENT = re.compile(r"([A-Za-z_][A-Za-z0-9_-]*)|\[(\d+)\]")


# ---- paths -------------------------------------------------------------------------------------------

def parse_path(text: str) -> list[str | int]:
    """`a.b[0].c` → ["a", "b", 0, "c"]. Keys start with a letter or underscore; indexes are 0 or more."""
    if not isinstance(text, str) or not text or len(text) > 512:
        raise ValueError("Enter a path such as customer.address.city or items[0].price")
    parts: list[str | int] = []
    at = 0
    while at < len(text):
        if parts and text[at] == ".":
            at += 1
            if at >= len(text) or text[at] in ".[":
                raise ValueError(f"The path '{text}' has an empty part")
        elif parts and text[at] != "[":
            raise ValueError(f"Separate the parts of '{text}' with dots")
        match = _SEGMENT.match(text, at)
        if not match:
            raise ValueError(f"'{text}' is not a valid path; use names and [0]-style indexes")
        parts.append(match.group(1) if match.group(1) else int(match.group(2)))
        at = match.end()
    if isinstance(parts[0], int):
        raise ValueError(f"The path '{text}' must start with a field name")
    return parts


def path_text(parts: list[str | int]) -> str:
    out = ""
    for part in parts:
        out += f"[{part}]" if isinstance(part, int) else (f".{part}" if out else part)
    return out


def get_path(value, parts: list[str | int], node_id: str, where: str = "inputs.value"):
    """Follow parts into value, failing at the first part that is missing or of the wrong kind."""
    current = value
    for depth, part in enumerate(parts):
        here = _join(where, parts[:depth + 1])
        if isinstance(part, int):
            if not isinstance(current, list):
                _fail(node_id, here, "Expected a list here")
            if part >= len(current):
                _fail(node_id, here, f"There are only {len(current)} items")
            current = current[part]
        else:
            if not isinstance(current, dict):
                _fail(node_id, here, "Expected an object here")
            if part not in current:
                _fail(node_id, here, "This field is missing")
            current = current[part]
    return current


def _join(where: str, parts: list[str | int]) -> str:
    out = where
    for part in parts:
        out += f"[{part}]" if isinstance(part, int) else f".{part}"
    return out


def _fail(node_id: str, path: str, message: str, code: str = "invalid_value"):
    raise Problems([Issue(code=code, node_id=node_id, path=path, message=message)])


# ---- the registry ------------------------------------------------------------------------------------

@dataclass(frozen=True)
class Operation:
    inputs: Callable          # node -> expected input names (None: any named inputs) and types
    outputs: dict             # output name -> JSON type or None
    check: Callable           # node -> message or None (the parameters)
    run: Callable             # (node, inputs, ctx) -> outputs


def _issue(node, path: str, message: str) -> Issue:
    return Issue(code="invalid_parameters", node_id=node.id, path=path, message=message)


def _path_setting(node, key: str = "path", required: bool = True) -> str | None:
    value = node.parameters.get(key)
    if value is None and not required:
        return None
    try:
        parse_path(value)
    except ValueError as exc:
        return str(exc)
    return None


def _allowed(node, keys: set[str]) -> str | None:
    extra = set(node.parameters) - keys
    return f"Unknown settings: {', '.join(sorted(extra))}" if extra else None


# Get field

def _field_check(node):
    if "field" in node.parameters and "path" not in node.parameters:  # Graphs saved before paths.
        field = node.parameters["field"]
        return None if isinstance(field, str) and field.strip() and len(node.parameters) == 1 else \
            "Get field requires a path"
    return _allowed(node, {"path", "default"}) or _path_setting(node)


def _field_run(node, inputs, ctx):
    parts = [node.parameters["field"]] if "path" not in node.parameters else parse_path(node.parameters["path"])
    try:
        return {"value": get_path(inputs["value"], parts, node.id)}
    except Problems:
        if "default" in node.parameters:
            return {"value": node.parameters["default"]}
        raise


# Pick item

def _pick_check(node):
    position = node.parameters.get("position")
    if position not in ("first", "last", "index"):
        return "Pick item takes first, last or index"
    if position == "index" and type(node.parameters.get("index")) is not int:
        return "Enter the index of the item to pick (0 is the first, -1 the last)"
    return _allowed(node, {"position", "index", "default"})


def _pick_run(node, inputs, ctx):
    items = inputs["value"]
    position = node.parameters["position"]
    index = 0 if position == "first" else -1 if position == "last" else node.parameters["index"]
    if -len(items) <= index < len(items):
        return {"value": items[index]}
    if "default" in node.parameters:
        return {"value": node.parameters["default"]}
    _fail(node.id, f"inputs.value[{index}]", f"There are only {len(items)} items")


# Pluck field

def _pluck_check(node):
    if not isinstance(node.parameters.get("skip_missing", False), bool):
        return "Skip missing must be true or false"
    return _allowed(node, {"path", "skip_missing"}) or _path_setting(node)


def _pluck_run(node, inputs, ctx):
    parts = parse_path(node.parameters["path"])
    values = []
    for index, row in enumerate(inputs["rows"]):
        try:
            values.append(get_path(row, parts, node.id, f"inputs.rows[{index}]"))
        except Problems:
            if not node.parameters.get("skip_missing", False):
                raise
    return {"values": values}


# Merge objects

def _merge_inputs(node):
    names = list(node.inputs)
    if not 2 <= len(names) <= 8 or any(name not in MERGE_PORTS for name in names):
        return "Merge objects takes 2 to 8 object inputs named a to h"
    if any(port.type != "object" for port in node.inputs.values()):
        return "Merge objects takes objects"
    return None


def _merge_run(node, inputs, ctx):
    merged = {}
    for name in MERGE_PORTS:
        if name in inputs:
            merged.update(inputs[name])
    return {"value": merged}


OPERATIONS: dict[str, Operation] = {
    "field": Operation(lambda node: {"value": None}, {"value": None}, _field_check, _field_run),
    "pick": Operation(lambda node: {"value": "array"}, {"value": None}, _pick_check, _pick_run),
    "pluck": Operation(lambda node: {"rows": "array"}, {"values": "array"}, _pluck_check, _pluck_run),
    "merge-objects": Operation(lambda node: None, {"value": "object"},
                               lambda node: _merge_inputs(node) or _allowed(node, set()), _merge_run),
}


def check(node, signature) -> list[Issue]:
    """Contract issues for a data helper node. `signature(issues, node, inputs, outputs)` checks ports."""
    issues: list[Issue] = []
    operation = OPERATIONS[node.operation]
    expected_inputs = operation.inputs(node)
    signature(issues, node, dict.fromkeys(node.inputs) if expected_inputs is None else expected_inputs,
              operation.outputs)
    message = operation.check(node)
    if message:
        issues.append(_issue(node, "parameters", message))
    return issues


def run(node, inputs: dict, ctx) -> dict:
    return OPERATIONS[node.operation].run(node, inputs, ctx)


def to_json(value) -> str:
    return value if isinstance(value, str) else json.dumps(value, ensure_ascii=False)

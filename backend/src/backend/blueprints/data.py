"""Data helper operations (Phase 3): each is a `transform` operation with a contract check and a run step.

Every helper reads values by path, fails at the exact path, and never runs code from a document."""

from __future__ import annotations

import ast
from dataclasses import dataclass
from datetime import timezone
import json
import math
import re
from typing import Callable

from backend.blueprints.schemas import Issue, Problems

MERGE_PORTS = ("a", "b", "c", "d", "e", "f", "g", "h")
_SEGMENT = re.compile(r'([A-Za-z_][A-Za-z0-9_-]*)|\[(\d+)\]|\["((?:[^"\\]|\\.)*)"\]')
_PLAIN_KEY = re.compile(r"^[A-Za-z_][A-Za-z0-9_-]*$")


# ---- paths -------------------------------------------------------------------------------------------

def parse_path(text: str) -> list[str | int]:
    """`a.b[0].c` → ["a", "b", 0, "c"]. Plain keys start with a letter or underscore; any other key is
    written in quotes and brackets, such as ["First Name"]; indexes are 0 or more."""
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
        if match.group(1):
            parts.append(match.group(1))
        elif match.group(2) is not None:
            parts.append(int(match.group(2)))
        else:  # ["First Name"]: any key, written as a JSON string.
            parts.append(json.loads(f'"{match.group(3)}"'))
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
        if isinstance(part, int):
            out += f"[{part}]"
        elif _PLAIN_KEY.match(part):
            out += f".{part}"
        else:
            out += f"[{json.dumps(part, ensure_ascii=False)}]"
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


# Summarize rows

_MEASURES = ("count", "sum", "average", "min", "max")
_NAME = re.compile(r"^[A-Za-z][A-Za-z0-9_-]{0,63}$")


def _summarize_check(node):
    measures = node.parameters.get("measures")
    if not isinstance(measures, list) or not 1 <= len(measures) <= 16:
        return "Add 1 to 16 measures, such as count or sum amount as total"
    names = set()
    for measure in measures:
        if not isinstance(measure, dict) or measure.get("op") not in _MEASURES or set(measure) - {"op", "field", "as"}:
            return "Each measure is count, sum, average, min or max, with a field and a name"
        if measure["op"] != "count":
            try:
                parse_path(measure.get("field"))
            except ValueError as exc:
                return str(exc)
        name = measure.get("as")
        if not isinstance(name, str) or not _NAME.match(name) or name in names:
            return "Give each measure a distinct name that starts with a letter"
        names.add(name)
    if "group_by" in node.parameters:
        if _path_setting(node, "group_by"):
            return _path_setting(node, "group_by")
        key = next(part for part in reversed(parse_path(node.parameters["group_by"])) if isinstance(part, str))
        if key in names:
            return f"A measure is named '{key}' like the group; give it another name"
    return _allowed(node, {"measures", "group_by"})


def _measure(measure, rows, node_id, indexes):
    if measure["op"] == "count":
        return len(rows)
    parts = parse_path(measure["field"])
    values = []
    for row, index in zip(rows, indexes):
        value = get_path(row, parts, node_id, f"inputs.rows[{index}]")
        if type(value) not in (int, float):
            _fail(node_id, _join(f"inputs.rows[{index}]", parts), f"{measure['op'].capitalize()} needs numbers")
        values.append(value)
    if not values:
        return None
    if measure["op"] == "sum":
        return sum(values)
    if measure["op"] == "average":
        return sum(values) / len(values)
    return min(values) if measure["op"] == "min" else max(values)


def _summarize_run(node, inputs, ctx):
    rows = inputs["rows"]
    for index, row in enumerate(rows):
        if not isinstance(row, dict):
            _fail(node.id, f"inputs.rows[{index}]", "Each row must be an object")
    measures = node.parameters["measures"]
    if "group_by" not in node.parameters:
        indexes = list(range(len(rows)))
        return {"value": {m["as"]: _measure(m, rows, node.id, indexes) for m in measures}}
    parts = parse_path(node.parameters["group_by"])
    key_name = next(part for part in reversed(parts) if isinstance(part, str))
    groups: dict[str, tuple] = {}
    for index, row in enumerate(rows):
        key = get_path(row, parts, node.id, f"inputs.rows[{index}]")
        slot = json.dumps(key, sort_keys=True)
        groups.setdefault(slot, (key, [], []))
        groups[slot][1].append(row)
        groups[slot][2].append(index)
    return {"value": [{key_name: key, **{m["as"]: _measure(m, members, node.id, indexes) for m in measures}}
                      for key, members, indexes in groups.values()]}


# Calculate: a small arithmetic and logic language, checked node by node, never run as Python.

_FUNCTIONS = {"min": min, "max": max, "abs": abs, "round": lambda *args: _round(*args), "floor": math.floor,
              "ceil": math.ceil}
_BINARY = {ast.Add: lambda a, b: a + b, ast.Sub: lambda a, b: a - b, ast.Mult: lambda a, b: a * b,
           ast.Div: lambda a, b: a / b, ast.FloorDiv: lambda a, b: a // b, ast.Mod: lambda a, b: a % b,
           ast.Pow: lambda a, b: a ** b}
_COMPARE = {ast.Eq: lambda a, b: a == b, ast.NotEq: lambda a, b: a != b, ast.Lt: lambda a, b: a < b,
            ast.LtE: lambda a, b: a <= b, ast.Gt: lambda a, b: a > b, ast.GtE: lambda a, b: a >= b}
_LIMIT = 1e308
_ARITY = {"abs": (1, 1), "floor": (1, 1), "ceil": (1, 1), "round": (1, 2), "min": (2, 32), "max": (2, 32)}
_ARITY_TEXT = {"abs": "one value", "floor": "one value", "ceil": "one value",
               "round": "a value and, optionally, a number of places", "min": "two or more values",
               "max": "two or more values"}


class _Problem(Exception):
    """A value Calculate cannot produce, with the message to show."""


def _bounded(value):
    if isinstance(value, complex):
        raise _Problem("The result is not a real number")
    if isinstance(value, float) and not math.isfinite(value):
        raise _Problem("The result is too large")
    if isinstance(value, (int, float)) and not isinstance(value, bool) and abs(value) > _LIMIT:
        raise _Problem("The result is too large")
    return value


def _round(value, places=0):
    # round(x, -10**9) would build a huge power of ten in one uninterruptible step.
    if type(places) is not int or abs(places) > 308:
        raise _Problem("round takes a whole number of places from -308 to 308")
    return round(value, places)


def _parse_expression(expression, names: set[str]):
    if not isinstance(expression, str) or not expression.strip() or len(expression) > 512:
        raise ValueError("Enter an expression of at most 512 characters, such as price * qty")
    try:
        tree = ast.parse(expression.strip(), mode="eval")
    except SyntaxError as exc:
        raise ValueError(f"The expression is not valid: {exc.msg}") from exc

    def visit(item, called=False):
        if isinstance(item, ast.Expression):
            return visit(item.body)
        if isinstance(item, ast.Constant):
            if type(item.value) not in (int, float, bool):
                raise ValueError("Only numbers, true and false can be written in an expression")
            if abs(item.value) > _LIMIT:
                raise ValueError("A number in the expression is too large")
            return
        if isinstance(item, ast.Name):
            if item.id not in names and not (called and item.id in _FUNCTIONS):
                raise ValueError(f"'{item.id}' is not an input of this step")
            return
        if isinstance(item, ast.BinOp) and type(item.op) in _BINARY:
            return visit(item.left), visit(item.right)
        if isinstance(item, ast.UnaryOp) and isinstance(item.op, (ast.USub, ast.UAdd, ast.Not)):
            return visit(item.operand)
        if isinstance(item, ast.BoolOp):
            return [visit(value) for value in item.values]
        if isinstance(item, ast.Compare) and all(type(op) in _COMPARE for op in item.ops):
            return visit(item.left), [visit(value) for value in item.comparators]
        if isinstance(item, ast.Call) and isinstance(item.func, ast.Name) and item.func.id in _FUNCTIONS \
                and not item.keywords and item.args:
            low, high = _ARITY[item.func.id]
            if not low <= len(item.args) <= high:
                raise ValueError(f"{item.func.id} takes {_ARITY_TEXT[item.func.id]}")
            return visit(item.func, called=True), [visit(arg) for arg in item.args]
        raise ValueError(f"'{ast.unparse(item)}' is not allowed in an expression")

    visit(tree)
    return tree


def _calculate_check(node):
    try:
        _parse_expression(node.parameters.get("expression"), set(node.inputs))
    except ValueError as exc:
        return str(exc)
    if any(port.type not in ("number", "integer", "boolean") for port in node.inputs.values()):
        return "Calculate takes numbers and true/false values"
    if "value" in node.outputs and node.outputs["value"].type not in ("number", "integer", "boolean"):
        return "Calculate returns a number or true/false"
    return _allowed(node, {"expression"})


def _evaluate(item, values: dict):
    return _bounded(_evaluate_unbounded(item, values))


def _evaluate_unbounded(item, values: dict):
    if isinstance(item, ast.Expression):
        return _evaluate(item.body, values)
    if isinstance(item, ast.Constant):
        return item.value
    if isinstance(item, ast.Name):
        return values[item.id]
    if isinstance(item, ast.UnaryOp):
        operand = _evaluate(item.operand, values)
        return not operand if isinstance(item.op, ast.Not) else (-operand if isinstance(item.op, ast.USub) else operand)
    if isinstance(item, ast.BoolOp):
        # Stop at the first value that decides it, so "b == 0 or a / b > 2" is safe.
        want = not isinstance(item.op, ast.And)
        for value in item.values:
            if bool(_evaluate(value, values)) == want:
                return want
        return not want
    if isinstance(item, ast.Compare):
        left = _evaluate(item.left, values)
        for op, comparator in zip(item.ops, item.comparators):
            right = _evaluate(comparator, values)
            if not _COMPARE[type(op)](left, right):
                return False
            left = right
        return True
    if isinstance(item, ast.Call):
        return _FUNCTIONS[item.func.id](*[_evaluate(arg, values) for arg in item.args])
    left, right = _evaluate(item.left, values), _evaluate(item.right, values)
    if isinstance(item.op, ast.Pow) and abs(right) > 64:
        raise _Problem("The result is too large")
    return _BINARY[type(item.op)](left, right)


def _calculate_run(node, inputs, ctx):
    tree = _parse_expression(node.parameters["expression"], set(node.inputs))
    try:
        result = _evaluate(tree, inputs)
    except ZeroDivisionError:
        _fail(node.id, "parameters.expression", "The expression divides by zero")
    except _Problem as exc:
        _fail(node.id, "parameters.expression", str(exc))
    except (OverflowError, ValueError):
        _fail(node.id, "parameters.expression", "The result is too large")
    except TypeError as exc:
        _fail(node.id, "parameters.expression", f"The expression cannot be worked out with these values: {exc}")
    if node.outputs["value"].type == "integer" and isinstance(result, float) and result.is_integer():
        result = int(result)
    return {"value": result}


# Current date

_DATE_TOKENS = (("YYYY", "%Y"), ("MM", "%m"), ("DD", "%d"), ("HH", "%H"), ("mm", "%M"), ("ss", "%S"))
_DATE_PATTERN = re.compile("|".join(token for token, _ in _DATE_TOKENS))
_DATE_WORD = re.compile(f"(?:{_DATE_PATTERN.pattern})+")


def _now_check(node):
    if node.parameters.get("zone", "local") not in ("local", "utc"):
        return "The time zone is local or utc"
    form = node.parameters.get("format", "iso")
    if not isinstance(form, str) or not form or len(form) > 64:
        return "Choose iso, date, time or a pattern such as YYYY-MM-DD"
    return _allowed(node, {"format", "zone"})


def _now_run(node, inputs, ctx):
    clock = ctx.clock.astimezone(timezone.utc if node.parameters.get("zone", "local") == "utc" else None)
    form = node.parameters.get("format", "iso")
    if form == "iso":
        return {"value": clock.isoformat(timespec="seconds")}
    pattern = {"date": "%Y-%m-%d", "time": "%H:%M"}.get(form)
    if pattern is None:
        # A run of letters is a date only when it is made entirely of tokens (MMmm, YYYY), so words such
        # as "Pass" stay as written.
        codes = dict(_DATE_TOKENS)

        def date(match):
            word = match.group(0)
            if not _DATE_WORD.fullmatch(word):
                return word
            return _DATE_PATTERN.sub(lambda token: codes[token.group(0)], word)
        pattern = re.sub(r"[A-Za-z]+", date, form.replace("%", "%%"))
    return {"value": clock.strftime(pattern)}


# Split text

_SPLIT_MODES = ("lines", "paragraphs", "sentences", "chunks", "separator")
MAX_PIECES = 10_000


def _split_check(node):
    params = node.parameters
    mode = params.get("mode")
    if mode not in _SPLIT_MODES:
        return "Split by lines, paragraphs, sentences, chunks or a separator"
    if mode == "chunks":
        size, overlap = params.get("size"), params.get("overlap", 0)
        if type(size) is not int or not 100 <= size <= 100_000:
            return "Chunks are 100 to 100,000 characters"
        if type(overlap) is not int or not 0 <= overlap <= size // 2:
            return "Overlap is at most half the chunk size"
    if mode == "separator" and (not isinstance(params.get("separator"), str) or not params["separator"]):
        return "Enter the separator to split on"
    return _allowed(node, {"mode", "size", "overlap", "separator"})


def _chunks(text: str, size: int, overlap: int) -> list[str]:
    pieces, start = [], 0
    while start < len(text):
        end = min(start + size, len(text))
        if end < len(text):
            cut = text.rfind(" ", start + 1, end)
            if cut > start:
                end = cut  # Break between words when the chunk has a space.
        pieces.append(text[start:end].strip())
        if end >= len(text):
            break
        next_start = max(end - overlap, start + 1)
        if overlap:
            space = text.find(" ", next_start, end)
            next_start = space + 1 if space != -1 else next_start
        start = next_start
    return pieces


def _split_run(node, inputs, ctx):
    text, params = inputs["value"], node.parameters
    mode = params["mode"]
    if mode == "lines":
        pieces = [line.strip() for line in text.splitlines()]
    elif mode == "paragraphs":
        pieces = [part.strip() for part in re.split(r"\n\s*\n", text)]
    elif mode == "sentences":
        pieces = [part.strip() for part in re.split(r"(?<=[.!?])\s+", text)]
    elif mode == "separator":
        pieces = text.split(params["separator"])
    else:
        pieces = _chunks(text, params["size"], params.get("overlap", 0))
    pieces = [piece for piece in pieces if piece.strip()]
    if len(pieces) > MAX_PIECES:
        _fail(node.id, "inputs.value", f"The text splits into {len(pieces):,} pieces; the limit is 10,000")
    return {"pieces": pieces}


# Join

_PLACEHOLDER = re.compile(r"\{\{|\}\}|\{([A-Za-z_][A-Za-z0-9_-]{0,63})\}")


def _join_check(node):
    if not isinstance(node.parameters.get("separator", "\n"), str):
        return "The separator is text"
    template = node.parameters.get("item_template")
    if template is not None and (not isinstance(template, str) or not template):
        return "The item template is text such as - {title}"
    return _allowed(node, {"separator", "item_template"})


def _join_run(node, inputs, ctx):
    template = node.parameters.get("item_template")
    parts = []
    for index, item in enumerate(inputs["items"]):
        if template is None:
            parts.append(to_json(item))
            continue

        def fill(match, item=item, index=index):
            name = match.group(1)
            if name is None:
                return match.group(0)[0]
            if isinstance(item, dict):
                if name not in item:
                    _fail(node.id, f"inputs.items[{index}].{name}", "This field is missing")
                return to_json(item[name])
            if name == "item":
                return to_json(item)
            _fail(node.id, f"inputs.items[{index}]", "Only {item} can be used for items that are not objects")
        parts.append(_PLACEHOLDER.sub(fill, template))
    return {"value": node.parameters.get("separator", "\n").join(parts)}


# Extract with pattern

MAX_PATTERN_INPUT = 1024 * 1024
PATTERN_TIMEOUT = 1.0


_COUNTED = re.compile(r"(?<!\\)\{(\d+)(?:,(\d*))?\}")
MAX_REPEAT = 100_000


def _check_repeats(pattern: str) -> None:
    """Counted repeats are expanded when a pattern compiles, so nested {100} quickly needs gigabytes.
    Their counts multiplied together must stay under 100,000 (a cautious bound: it also multiplies
    repeats that sit side by side)."""
    total = 1
    for low, high in _COUNTED.findall(pattern):
        total *= max(int(low), int(high) if high else 0, 1)
        if total > MAX_REPEAT:
            raise ValueError("The pattern repeats too much; use smaller {n} counts or + and *")


def _compile(params):
    import regex

    pattern = params.get("pattern")
    if not isinstance(pattern, str) or not pattern or len(pattern) > 512:
        raise ValueError("Enter a pattern of at most 512 characters")
    _check_repeats(pattern)
    try:
        return regex.compile(pattern, regex.IGNORECASE if params.get("ignore_case") else 0)
    except regex.error as exc:
        raise ValueError(f"The pattern is not valid: {exc}") from exc
    except (MemoryError, RecursionError, OverflowError) as exc:
        raise ValueError("The pattern is too complex") from exc


def _extract_check(node):
    if node.parameters.get("mode") not in ("first", "all", "groups"):
        return "Extract the first match, all matches, or named groups"
    if not isinstance(node.parameters.get("ignore_case", False), bool):
        return "Ignore case is true or false"
    try:
        compiled = _compile(node.parameters)
    except ValueError as exc:
        return str(exc)
    if node.parameters["mode"] == "groups" and not compiled.groupindex:
        return "Name the groups to extract, such as (?P<city>\\w+)"
    return _allowed(node, {"pattern", "mode", "ignore_case", "default"})


def _extract_run(node, inputs, ctx):
    text, params = inputs["value"], node.parameters
    if len(text) > MAX_PATTERN_INPUT:
        _fail(node.id, "inputs.value", "Extract reads at most 1 MiB of text")
    compiled = _compile(params)
    try:
        if params["mode"] == "all":
            found = [match.group(1) if compiled.groups else match.group(0)
                     for match in compiled.finditer(text, timeout=PATTERN_TIMEOUT)]
            return {"value": [item for item in found if item is not None]}  # A group may not take part.
        match = compiled.search(text, timeout=PATTERN_TIMEOUT)
    except TimeoutError:
        _fail(node.id, "parameters.pattern", "The pattern took longer than 1 second; make it more specific",
              code="pattern_timeout")
    if match is None:
        if "default" in params:
            return {"value": params["default"]}
        _fail(node.id, "inputs.value", "The pattern did not match", code="no_match")
    if params["mode"] == "groups":
        return {"value": {name: match.group(name) for name in compiled.groupindex}}
    return {"value": match.group(0)}


OPERATIONS: dict[str, Operation] = {
    "field": Operation(lambda node: {"value": None}, {"value": None}, _field_check, _field_run),
    "pick": Operation(lambda node: {"value": "array"}, {"value": None}, _pick_check, _pick_run),
    "pluck": Operation(lambda node: {"rows": "array"}, {"values": "array"}, _pluck_check, _pluck_run),
    "merge-objects": Operation(lambda node: None, {"value": "object"},
                               lambda node: _merge_inputs(node) or _allowed(node, set()), _merge_run),
    "summarize": Operation(lambda node: {"rows": "array"}, {"value": None}, _summarize_check, _summarize_run),
    "calculate": Operation(lambda node: None, {"value": None}, _calculate_check, _calculate_run),
    "now": Operation(lambda node: {}, {"value": "string"}, _now_check, _now_run),
    "split": Operation(lambda node: {"value": "string"}, {"pieces": "array"}, _split_check, _split_run),
    "join": Operation(lambda node: {"items": "array"}, {"value": "string"}, _join_check, _join_run),
    "extract": Operation(lambda node: {"value": "string"}, {"value": None}, _extract_check, _extract_run),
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

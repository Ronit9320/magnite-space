"""Settings that come from wires.

An operation lists the settings that may be wired. When a node has an input port named after one, the
value on that port replaces the stored setting for the run and is checked against the setting's rules
then. The port's type is fixed by the setting."""

from __future__ import annotations

from typing import Annotated, Callable

from pydantic import TypeAdapter, ValidationError

from backend.blueprints.schemas import Issue, Problems

# operation → setting key → (port type, a valid placeholder used to check the rest of the node statically)
WIRED: dict[str, dict[str, tuple[str, object]]] = {
    "field": {"path": ("string", "a"), "default": ("string", "")},
    "pick": {"position": ("string", "first"), "index": ("integer", 0)},
    "pluck": {"path": ("string", "a")},
    "split": {"size": ("integer", 1000), "separator": ("string", ",")},
    "join": {"separator": ("string", "\n")},
    "extract": {"pattern": ("string", "x")},
    "filter": {"match": ("string", "all")},
    "sort": {"field": ("string", "a")},
    "search": {"top_k": ("integer", 5)},
    "read-files": {"pattern": ("string", "*"), "max_files": ("integer", 200)},
    "write-file": {"format": ("string", "text")},
    "for-each": {"max_items": ("integer", 200)},
}

_TYPES = {"string": (str,), "integer": (int,)}


def wired_ports(node) -> dict[str, tuple[str, object]]:
    """The wireable settings this node takes from input ports."""
    listed = WIRED.get(node.operation, {})
    return {key: listed[key] for key in node.inputs if key in listed}


def _with(node, values: dict, keys) -> object:
    inputs = {name: port for name, port in node.inputs.items() if name not in keys}
    if node.kind == "transform":
        return node.model_copy(update={"inputs": inputs, "parameters": {**node.parameters, **values}})
    return node.model_copy(update={"inputs": inputs, **values})


def _placeholder(node, key: str, placeholder):
    # Some settings are checked against others: pick a stand-in that fits the step's other settings.
    parameters = getattr(node, "parameters", {}) or {}
    if node.operation == "extract" and key == "pattern" and parameters.get("mode") == "groups":
        return "(?P<x>x)"
    if node.operation == "split" and key == "size":
        overlap = parameters.get("overlap", 0)
        return min(max(placeholder, 2 * overlap if type(overlap) is int else 0), 100_000)
    return placeholder


def placeholder_node(node, ports: dict) -> object:
    """The node with wired ports removed and valid placeholders in their settings, for static checks."""
    return _with(node, {key: _placeholder(node, key, placeholder) for key, (_, placeholder) in ports.items()}, ports)


def port_issues(node, ports: dict) -> list[Issue]:
    return [Issue(code="invalid_ports", node_id=node.id, path=f"inputs.{key}",
                  message=f"A wired '{key}' setting takes {'a whole number' if kind == 'integer' else 'text'}")
            for key, (kind, _) in ports.items() if node.inputs[key].type != kind]


def apply_wired(node, inputs: dict, contract: Callable) -> tuple[object, dict]:
    """The node with wired values in its settings, and the inputs without them. A wired value that breaks
    the setting's rules fails at inputs.<key> with the setting's own message."""
    ports = wired_ports(node)
    if not ports:
        return node, inputs
    values = {}
    for key, (kind, _) in ports.items():
        value = inputs[key]
        if type(value) not in _TYPES[kind]:
            raise Problems([Issue(code="invalid_value", node_id=node.id, path=f"inputs.{key}",
                                  message=f"Expected {'a whole number' if kind == 'integer' else 'text'}")])
        values[key] = value
    first_key = next(iter(ports))
    if node.kind != "transform":
        # Node fields (Files, Knowledge, Workflow) keep their declared limits, such as 1–1000 files.
        for key, value in values.items():
            try:
                declared = type(node).model_fields[key]
                values[key] = TypeAdapter(Annotated[(declared.annotation, *declared.metadata)]).validate_python(value)
            except ValidationError as exc:
                raise Problems([Issue(code="invalid_value", node_id=node.id, path=f"inputs.{key}",
                                      message=exc.errors()[0]["msg"])]) from exc
    updated = _with(node, values, ports)
    issues: list[Issue] = []
    contract(updated, issues)
    if issues:
        issue = issues[0]
        key = next((key for key in ports if issue.path and key in issue.path), first_key)
        raise Problems([issue.model_copy(update={"code": "invalid_value", "path": f"inputs.{key}"})])
    return updated, {name: value for name, value in inputs.items() if name not in ports}

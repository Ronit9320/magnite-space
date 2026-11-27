from __future__ import annotations

from collections import deque
from dataclasses import dataclass
import json
import re

from pydantic import ValidationError

from backend.blueprints import data as helpers
from backend.blueprints import wired

from backend.blueprints.schemas import (
    AdapterNode, AgentNode, Blueprint, BlueprintNode, DatasetNode, FilesNode, GenerationNode, InlineRows, Issue,
    FlowNode, KnowledgeNode, WorkflowNode,
    Problems, RunRequest, ToolNode, TrainingNode, TransformNode, ValueSchema,
)


@dataclass
class Graph:
    nodes: dict[str, BlueprintNode]
    order: list[str]
    sources: dict[str, dict[str, tuple[str, str]]]


def _compatible(source: ValueSchema, target: ValueSchema) -> bool:
    if source.type != target.type:
        return source.type == "integer" and target.type == "number"
    if source.items and target.items:
        return _compatible(source.items, target.items)
    if source.properties and target.properties:
        return all(_compatible(source.properties[key], target.properties[key])
                   for key in source.properties.keys() & target.properties.keys())
    return True


def _signature(issues, node, inputs, outputs):
    for direction, expected in (("inputs", inputs), ("outputs", outputs)):
        ports = getattr(node, direction)
        if ports.keys() != expected.keys():
            names = ", ".join(expected) or "none"
            issues.append(Issue(code="invalid_ports", node_id=node.id, path=direction,
                                message=f"Expected {direction}: {names}"))
            continue
        for name, expected_type in expected.items():
            if expected_type is not None and ports[name].type != expected_type:
                issues.append(Issue(code="invalid_ports", node_id=node.id,
                                    path=f"{direction}.{name}",
                                    message=f"Port must have type '{expected_type}'"))


# A step whose On failure is "fallback" produces this port instead of its outputs when it fails.
FAILED_PORT = "failed"
FAILED_SCHEMA = ValueSchema(type="object")


def _fails_over(node) -> bool:
    return node is not None and node.on_failure is not None and node.on_failure.then == "fallback"


MERGE_INPUTS = ("a", "b", "c", "d", "e", "f", "g", "h")
COMPARISONS = ("equals", "not-equals", "greater", "greater-or-equal", "less", "less-or-equal", "contains")
_ORDERED = {"greater", "greater-or-equal", "less", "less-or-equal"}
_TEMPLATE_FIELD = re.compile(r"\{\{|\}\}|\{([A-Za-z][A-Za-z0-9_-]{0,63})\}")


def template_fields(template: str) -> set[str]:
    return {match.group(1) for match in _TEMPLATE_FIELD.finditer(template) if match.group(1)}


def render_template(template: str, values: dict) -> str:
    """Fill ``{name}`` with the input value; ``{{`` and ``}}`` are literal braces."""
    def fill(match):
        name = match.group(1)
        if name is None:
            return match.group(0)[0]
        value = values[name]
        return value if isinstance(value, str) else json.dumps(value, ensure_ascii=False)
    return _TEMPLATE_FIELD.sub(fill, template)


_TRANSFORM_PORTS = {
    "pass": (None, None),
    "parse-json": ("string", None),
    "field": ("object", None),
    "first": ("array", None),
    "count": ("array", "integer"),
    "format": (None, "string"),
}


def _failure_contract(node, issues):
    if node.on_failure is None:
        return
    if node.on_failure.then == "fallback" and FAILED_PORT in node.outputs:
        issues.append(Issue(code="invalid_ports", node_id=node.id, path=f"outputs.{FAILED_PORT}",
                            message="'failed' is the failure path's port; rename this output"))
    if node.kind in ("input", "output", "flow"):
        issues.append(Issue(code="invalid_parameters", node_id=node.id, path="on_failure",
                            message="Input, Output, Branch and Merge steps have no On failure setting"))
    elif node.on_failure.retries and not isinstance(node, GenerationNode):
        issues.append(Issue(code="invalid_parameters", node_id=node.id, path="on_failure.retries",
                            message="Retries apply to Model and Reasoning steps"))


def _conditions_error(parameters: dict) -> str | None:
    conditions = parameters.get("conditions")
    if parameters.keys() != {"conditions", "match"} or parameters["match"] not in ("all", "any"):
        return "Filter rows takes conditions and whether rows must match all or any of them"
    if not isinstance(conditions, list) or not 1 <= len(conditions) <= 16:
        return "Add 1 to 16 conditions"
    for condition in conditions:
        if not isinstance(condition, dict) or condition.keys() != {"path", "operator", "value"} \
                or condition["operator"] not in COMPARISONS:
            return "Each condition has a path, a comparison and a value"
        try:
            helpers.parse_path(condition["path"])
        except ValueError as exc:
            return str(exc)
    return None


def checked_contract(node, issues):
    """The node's contract, with any settings it takes from wires checked as ports and filled in."""
    ports = wired.wired_ports(node)
    if not ports:
        _node_contract(node, issues)
        return
    issues.extend(wired.port_issues(node, ports))
    _node_contract(wired.placeholder_node(node, ports), issues)


def _node_contract(node, issues):
    _failure_contract(node, issues)
    if node.kind == "input":
        _signature(issues, node, {}, {"value": "string" if node.input_type != "json" else None})
    elif isinstance(node, DatasetNode) and node.operation == "append-rows":
        _signature(issues, node, {"rows": "array"}, {"receipt": "object"})
        if node.binding is not None or (node.dataset_id is None) == (node.dataset_name is None):
            issues.append(Issue(code="invalid_parameters", node_id=node.id, path="dataset_id",
                                message="Choose a Training dataset, or name a new one"))
    elif isinstance(node, TrainingNode):
        _signature(issues, node, {"dataset_id": "string"}, {"receipt": "object"})
        if node.binding.adapter_id is not None:
            issues.append(Issue(code="invalid_parameters", node_id=node.id, path="binding.adapter_id",
                                message="Train adapter starts from the base model alone"))
    elif isinstance(node, DatasetNode):
        _signature(issues, node, {}, {"rows": "array"})
        if node.binding is None or node.dataset_id is not None or node.dataset_name is not None:
            issues.append(Issue(code="invalid_parameters", node_id=node.id, path="binding",
                                message="Provide JSON rows inline or choose a dataset"))
        rows = node.outputs.get("rows")
        if rows is not None and rows.items is None:
            issues.append(Issue(code="missing_row_schema", node_id=node.id, path="outputs.rows.items",
                                message="Dataset output must declare its row schema"))
    elif isinstance(node, AdapterNode):
        _signature(issues, node, {}, {"adapter": "string"})
        if "adapter" in node.outputs:
            try:
                validate_value(node.adapter_id, node.outputs["adapter"], node.id, "outputs.adapter")
            except Problems as exc:
                issues.extend(exc.issues)
    elif isinstance(node, KnowledgeNode):
        _signature(issues, node, {"query": "string"}, {"results": "array", "context": "string"})
    elif isinstance(node, FlowNode):
        if node.operation == "branch":
            _signature(issues, node, {"condition": "boolean", "value": None}, {"true": None, "false": None})
            if "value" in node.inputs:
                for path in ("true", "false"):
                    if path in node.outputs and not _compatible(node.inputs["value"], node.outputs[path]):
                        issues.append(Issue(code="incompatible_ports", node_id=node.id, path=f"outputs.{path}",
                                            message="Both paths carry the Branch value's type"))
        else:
            names = list(node.inputs)
            if not 2 <= len(names) <= 8 or any(name not in MERGE_INPUTS for name in names) \
                    or node.outputs.keys() != {"value"}:
                issues.append(Issue(code="invalid_ports", node_id=node.id, path="inputs",
                                    message="Merge takes 2 to 8 inputs named a to h and one output 'value'"))
            elif any(not _compatible(port, node.outputs["value"]) for port in node.inputs.values()):
                issues.append(Issue(code="incompatible_ports", node_id=node.id, path="inputs",
                                    message="Every Merge input must match the output type"))
    elif isinstance(node, WorkflowNode):
        # The ports mirror the child revision; children.resolve_children checks them against it.
        if node.operation == "for-each":
            if node.outputs.keys() != {"results", "errors"} or any(
                    port.type != "array" for port in node.outputs.values()):
                issues.append(Issue(code="invalid_ports", node_id=node.id, path="outputs",
                                    message="For each outputs 'results' and 'errors' arrays"))
            if "items" not in node.inputs or node.inputs["items"].type != "array":
                issues.append(Issue(code="invalid_ports", node_id=node.id, path="inputs.items",
                                    message="For each needs an 'items' array input"))
            if node.item_input is None:
                issues.append(Issue(code="invalid_parameters", node_id=node.id, path="item_input",
                                    message="Choose which child Input receives each item"))
    elif isinstance(node, FilesNode):
        if node.operation == "read-files":
            # names (optional): read only these file names in the folder, as a folder trigger passes new files.
            names = {"names": "array"} if "names" in node.inputs else {}
            _signature(issues, node, {"folder": "string", **names}, {"files": "array"})
        else:
            _signature(issues, node, {"value": None, "path": "string"}, {"receipt": "object"})
    elif isinstance(node, AgentNode):
        # Kept parseable so older graphs open and can be repaired in the editor.
        issues.append(Issue(code="retired_node", node_id=node.id,
                            message="The Pi Agent node was removed. Replace it with a Model node that has "
                                    "Plain text responses and put its instructions in the system prompt."))
    elif isinstance(node, TransformNode) and node.operation in helpers.OPERATIONS:
        issues.extend(helpers.check(node, _signature))
    elif isinstance(node, TransformNode):
        if node.operation == "constant":
            _signature(issues, node, {}, {"value": None})
            if node.parameters.keys() != {"value"}:
                issues.append(Issue(code="invalid_parameters", node_id=node.id, path="parameters",
                                    message="Constant requires one JSON value"))
            elif "value" in node.outputs:
                try:
                    validate_value(node.parameters["value"], node.outputs["value"], node.id, "parameters.value")
                except Problems as exc:
                    issues.extend(exc.issues)
            return
        if node.operation == "build-object":
            _signature(issues, node, dict.fromkeys(node.inputs), {"value": "object"})
            if not node.inputs or node.parameters:
                issues.append(Issue(code="invalid_parameters", node_id=node.id, path="inputs",
                                    message="Build object requires one or more named input fields and no parameters"))
            return
        if node.operation == "template":
            _signature(issues, node, dict.fromkeys(node.inputs), {"value": "string"})
            template = node.parameters.get("template")
            if node.parameters.keys() != {"template"} or not isinstance(template, str) or not template.strip():
                issues.append(Issue(code="invalid_parameters", node_id=node.id, path="parameters.template",
                                    message="Text template requires nonempty template text"))
            elif unknown := sorted(template_fields(template) - node.inputs.keys()):
                issues.append(Issue(code="invalid_parameters", node_id=node.id, path="parameters.template",
                                    message="The template uses fields without an input port: "
                                            + ", ".join("{" + name + "}" for name in unknown)))
            return
        if node.operation == "compare":
            _signature(issues, node, {"left": None, "right": None}, {"value": "boolean"})
            operator = node.parameters.get("operator")
            if node.parameters.keys() != {"operator"} or operator not in COMPARISONS:
                issues.append(Issue(code="invalid_parameters", node_id=node.id, path="parameters.operator",
                                    message="Compare requires one of: " + ", ".join(COMPARISONS)))
            elif {"left", "right"} <= node.inputs.keys():
                left, right = node.inputs["left"], node.inputs["right"]
                numeric = {"integer", "number"}
                if operator in _ORDERED and not {left.type, right.type} <= numeric:
                    issues.append(Issue(code="invalid_ports", node_id=node.id, path="inputs",
                                        message=f"'{operator}' compares two numbers"))
                elif operator == "contains" and left.type not in ("string", "array"):
                    issues.append(Issue(code="invalid_ports", node_id=node.id, path="inputs.left",
                                        message="'contains' looks inside text or an array"))
                elif operator == "contains" and left.type == "string" and right.type != "string":
                    issues.append(Issue(code="invalid_ports", node_id=node.id, path="inputs.right",
                                        message="Text can only contain text"))
            return
        if node.operation == "choose":
            _signature(issues, node, {"condition": "boolean", "if_true": None, "if_false": None}, {"value": None})
            if node.parameters:
                issues.append(Issue(code="invalid_parameters", node_id=node.id, path="parameters",
                                    message="Choose value takes no parameters"))
            if {"if_true", "if_false"} <= node.inputs.keys() and "value" in node.outputs:
                for name in ("if_true", "if_false"):
                    if not _compatible(node.inputs[name], node.outputs["value"]):
                        issues.append(Issue(code="incompatible_ports", node_id=node.id, path=f"inputs.{name}",
                                            message="Both choices must match the output type"))
            return
        if node.operation == "validate":
            _signature(issues, node, {"value": None}, {"value": None})
            try:
                rules = ValueSchema.model_validate(node.parameters.get("schema"))
            except ValidationError as exc:
                detail = exc.errors()[0]["msg"] if node.parameters.get("schema") is not None else "missing"
                issues.append(Issue(code="invalid_parameters", node_id=node.id, path="parameters.schema",
                                    message=f"Validate data requires a valid schema ({detail})"))
                return
            if node.parameters.keys() != {"schema"}:
                issues.append(Issue(code="invalid_parameters", node_id=node.id, path="parameters",
                                    message="Validate data takes only a schema"))
            for direction in ("inputs", "outputs"):
                port = getattr(node, direction).get("value")
                if port is not None and port.type != rules.type:
                    issues.append(Issue(code="invalid_ports", node_id=node.id, path=f"{direction}.value",
                                        message=f"Port must have the schema's type '{rules.type}'"))
            return
        if node.operation in ("filter", "sort"):
            _signature(issues, node, {"rows": "array"}, {"rows": "array"})
            if "rows" in node.inputs and "rows" in node.outputs and not _compatible(node.inputs["rows"],
                                                                                    node.outputs["rows"]):
                issues.append(Issue(code="incompatible_ports", node_id=node.id, path="outputs.rows",
                                    message="Filtered or sorted rows keep the input row type"))
            if node.operation == "filter" and "conditions" in node.parameters:
                message = _conditions_error(node.parameters)
                if message:
                    issues.append(Issue(code="invalid_parameters", node_id=node.id, path="parameters.conditions",
                                        message=message))
                return
            field = node.parameters.get("field")
            expected = {"field", "operator", "value"} if node.operation == "filter" else {"field", "descending"}
            if node.parameters.keys() != expected or not isinstance(field, str) or not field.strip():
                issues.append(Issue(code="invalid_parameters", node_id=node.id, path="parameters",
                                    message="Filter rows needs a field, comparison, and value" if node.operation == "filter"
                                    else "Sort rows needs a field and a direction"))
            elif node.operation == "filter" and node.parameters["operator"] not in COMPARISONS:
                issues.append(Issue(code="invalid_parameters", node_id=node.id, path="parameters.operator",
                                    message="Filter rows requires one of: " + ", ".join(COMPARISONS)))
            elif node.operation == "sort" and not isinstance(node.parameters["descending"], bool):
                issues.append(Issue(code="invalid_parameters", node_id=node.id, path="parameters.descending",
                                    message="Sort direction must be true or false"))
            return
        if node.operation in ("order-clause", "order-price"):
            inputs = ({"message": "string", "index": "integer"} if node.operation == "order-clause"
                      else {"clause": "string", "fields": "object"})
            _signature(issues, node, inputs, {"value": "string" if node.operation == "order-clause" else "object"})
            if node.parameters:
                issues.append(Issue(code="invalid_parameters", node_id=node.id, path="parameters",
                                    message=f"'{node.operation}' takes no parameters"))
            return
        input_type, output_type = _TRANSFORM_PORTS[node.operation]
        _signature(issues, node, {"value": input_type}, {"value": output_type})
        field = node.parameters.get("field")
        if node.operation == "field":
            if node.parameters.keys() != {"field"} or not isinstance(field, str) or not field.strip():
                issues.append(Issue(code="invalid_parameters", node_id=node.id, path="parameters",
                                    message="Get object field requires one nonempty 'field' string"))
        elif node.parameters:
            issues.append(Issue(code="invalid_parameters", node_id=node.id, path="parameters",
                                message=f"'{node.operation}' takes no parameters"))
    elif node.kind == "output":
        _signature(issues, node, {"value": None}, {"value": None})
    elif isinstance(node, ToolNode):
        _tool_contract(node, issues)
    elif not node.inputs or not node.outputs:
        issues.append(Issue(code="invalid_ports", node_id=node.id,
                            message="Model and Reasoning nodes require named inputs and outputs"))
    elif isinstance(node, GenerationNode) and node.response == "text":
        if len(node.outputs) != 1 or next(iter(node.outputs.values())).type != "string":
            issues.append(Issue(code="invalid_ports", node_id=node.id, path="outputs",
                                message="A text response requires exactly one string output"))

    if node.operation in ("pass", "output") and "value" in node.inputs and "value" in node.outputs:
        if not _compatible(node.inputs["value"], node.outputs["value"]):
            issues.append(Issue(code="incompatible_ports", node_id=node.id, path="outputs.value",
                                message="A forwarded value must have a compatible output schema"))


def _tool_contract(node: ToolNode, issues) -> None:
    from backend.blueprints.commands import command_fields

    if node.operation != "run-command" and (node.command is not None or node.allow_failure or node.timeout_s != 60):
        issues.append(Issue(code="invalid_parameters", node_id=node.id, path="command",
                            message="Only Run command steps take a command, time limit or failure setting"))
    if node.operation == "open":
        _signature(issues, node, {"target": "string"}, {"receipt": "object"})
    elif node.operation == "run-command":
        try:
            fields = command_fields(node.command or "")
        except ValueError as exc:
            issues.append(Issue(code="invalid_parameters", node_id=node.id, path="command", message=str(exc)))
            return
        _signature(issues, node, dict.fromkeys(fields), {"receipt": "object"})
    else:
        _signature(issues, node, {"value": None}, {"receipt": "object"})


def node_test_graph(node: BlueprintNode) -> Graph:
    issues = []
    checked_contract(node, issues)
    if issues:
        raise Problems(issues)
    return Graph({node.id: node}, [node.id], {node.id: {}})


def graph_for(blueprint: Blueprint, *, allow_agent: bool = False) -> Graph:
    """Check a blueprint and order its nodes. Only Tool mode's own graph may hold the agent step."""
    issues = []
    nodes = {}
    for node in blueprint.nodes:
        if node.id in nodes:
            issues.append(Issue(code="duplicate_node", node_id=node.id, message="Node ID must be unique"))
        nodes[node.id] = node
        checked_contract(node, issues)
        if isinstance(node, ToolNode) and node.operation == "agent" and not allow_agent:
            issues.append(Issue(code="retired_node", node_id=node.id,
                                message="The Blueprint agent step was removed. Use Tool mode in Conversation "
                                        "for agent tasks."))
        if isinstance(node, DatasetNode) and isinstance(node.binding, InlineRows) and "rows" in node.outputs:
            try:
                validate_value(node.binding.rows, node.outputs["rows"], node.id, "binding.rows")
            except Problems as exc:
                issues.extend(exc.issues)
    if not any(node.kind == "output" for node in nodes.values()):
        issues.append(Issue(code="missing_output", message="A blueprint needs at least one Output node"))

    sources: dict[str, dict[str, tuple[str, str]]] = {node: {} for node in nodes}
    children: dict[str, list[str]] = {node: [] for node in nodes}
    for index, edge in enumerate(blueprint.edges):
        src, dest = edge.source, edge.target
        source, target = nodes.get(src.node), nodes.get(dest.node)
        path = f"edges[{index}]"
        adapter_link = (isinstance(source, AdapterNode) and isinstance(target, GenerationNode)
                        and src.port == "adapter" and dest.port == "adapter" and dest.port not in target.inputs)
        failure_link = _fails_over(source) and src.port == FAILED_PORT and src.port not in source.outputs
        if (not adapter_link and (isinstance(source, AdapterNode) or source is None or target is None
                                 or (src.port not in source.outputs and not failure_link)
                                 or dest.port not in target.inputs)):
            issues.append(Issue(code="unknown_port", node_id=dest.node, path=path,
                                message="Edge must connect a declared output to a declared input"))
            continue
        if dest.port in sources[dest.node]:
            issues.append(Issue(code="duplicate_connection", node_id=dest.node, path=path,
                                message="An input port can only have one source"))
            continue
        if adapter_link and target.binding.adapter_id:
            issues.append(Issue(code="conflicting_adapter", node_id=dest.node, path=path,
                                message="Use one adapter per checkpoint node. Clear its direct adapter binding."))
        source_schema = FAILED_SCHEMA if failure_link else None if adapter_link else source.outputs[src.port]
        if not adapter_link and not _compatible(source_schema, target.inputs[dest.port]):
            issues.append(Issue(code="incompatible_ports", node_id=dest.node, path=path,
                                message=f"'{src.node}.{src.port}' is incompatible with '{dest.node}.{dest.port}'"))
        sources[dest.node][dest.port] = (src.node, src.port)
        children[src.node].append(dest.node)

    for node in nodes.values():
        for port in node.inputs.keys() - sources[node.id].keys():
            issues.append(Issue(code="unconnected_input", node_id=node.id, path=f"inputs.{port}",
                                message=f"Connect input port '{port}'"))
    pending = {node: len(ports) for node, ports in sources.items()}
    ready = deque(node for node, count in pending.items() if count == 0)
    order = []
    while ready:
        node_id = ready.popleft()
        order.append(node_id)
        for child in children[node_id]:
            pending[child] -= 1
            if pending[child] == 0:
                ready.append(child)
    if len(order) != len(nodes):
        issues.append(Issue(code="cycle", message="Blueprint connections must be acyclic"))
    if issues:
        raise Problems(issues)
    return Graph(nodes, order, sources)


def validate_request(graph: Graph, request: RunRequest) -> None:
    def check_keys(received, expected, path):
        issues = [
            Issue(code="missing_value", node_id=node, path=path, message=f"Provide {path} for '{node}'")
            for node in sorted(expected - received.keys())
        ]
        issues.extend(
            Issue(code="unexpected_value", node_id=node, path=path, message=f"Unexpected {path} for '{node}'")
            for node in sorted(received.keys() - expected)
        )
        return issues

    issues = check_keys(request.inputs, {n.id for n in graph.nodes.values() if n.kind == "input"}, "inputs")
    if request.mode == "fixture":
        fixture_nodes = {n.id for n in graph.nodes.values() if isinstance(n, (AgentNode, GenerationNode, ToolNode))}
    else:
        fixture_nodes = set()
    issues.extend(check_keys(request.fixtures, fixture_nodes, "fixtures"))
    if request.mode != "local":
        issues.extend(Issue(code="local_only", node_id=node.id,
                            message="Files steps read and write real files, so they run only locally")
                      for node in graph.nodes.values() if isinstance(node, FilesNode))
        issues.extend(Issue(code="local_only", node_id=node.id,
                            message="Workflow steps run saved blueprints, so they run only locally")
                      for node in graph.nodes.values() if isinstance(node, WorkflowNode))
        issues.extend(Issue(code="local_only", node_id=node.id,
                            message="Save to dataset and Train adapter change the app's data, so they run only locally")
                      for node in graph.nodes.values()
                      if isinstance(node, TrainingNode) or (isinstance(node, DatasetNode) and node.operation == "append-rows"))
    if issues:
        raise Problems(issues)


_VALUE_TYPES = {
    "string": (str,), "integer": (int,), "number": (int, float), "boolean": (bool,),
    "object": (dict,), "array": (list,), "null": (type(None),),
}


def _shape_error(value, schema: ValueSchema, path: str) -> tuple[str, str] | None:
    if type(value) not in _VALUE_TYPES[schema.type]:
        return path, f"Expected {schema.type}"
    if schema.minimum is not None and value < schema.minimum:
        return path, f"Expected a number greater than or equal to {schema.minimum}"
    if schema.minLength is not None and len(value) < schema.minLength:
        return path, f"Expected at least {schema.minLength} characters"
    if schema.items is not None:
        for index, item in enumerate(value):
            if error := _shape_error(item, schema.items, f"{path}[{index}]"):
                return error
    if schema.type == "object":
        properties = schema.properties or {}
        for name in schema.required or ():
            if name not in value:
                return f"{path}.{name}", "Required property is missing"
        for name, item in value.items():
            if name in properties:
                if error := _shape_error(item, properties[name], f"{path}.{name}"):
                    return error
            elif schema.additionalProperties is False:
                return f"{path}.{name}", "Undeclared property"
    return None


def validate_value(value, schema: ValueSchema, node_id: str, path: str) -> None:
    if error := _shape_error(value, schema, path):
        raise Problems([Issue(code="invalid_value", node_id=node_id, path=error[0], message=error[1])])


def validate_ports(values, ports, node_id: str, path: str) -> None:
    missing = ports.keys() - values.keys()
    extra = values.keys() - ports.keys()
    if missing or extra:
        issues = [Issue(code="missing_value", node_id=node_id, path=f"{path}.{port}",
                        message="Required port value is missing") for port in sorted(missing)]
        issues.extend(Issue(code="unexpected_value", node_id=node_id, path=f"{path}.{port}",
                            message="Undeclared port value") for port in sorted(extra))
        raise Problems(issues)
    for name, schema in ports.items():
        validate_value(values[name], schema, node_id, f"{path}.{name}")

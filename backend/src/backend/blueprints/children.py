"""Resolve the saved child revisions that Workflow nodes run, before a run is queued."""

from __future__ import annotations

from backend.blueprints.graph import Graph, _compatible, graph_for
from backend.blueprints.schemas import (
    Blueprint, ChildSnapshot, Issue, Problems, ValueSchema, WorkflowNode,
)

MAX_DEPTH = 3
# The run snapshot repeats a child each time a graph uses it; cap the copies stored with one run.
MAX_CHILDREN_BYTES = 32 * 1024**2
_PORT_NAME = __import__("re").compile(r"^[A-Za-z][A-Za-z0-9_-]{0,63}$")


def child_ports(blueprint: Blueprint, operation: str, item_input: str | None) -> tuple[dict, dict]:
    """The (inputs, outputs) port schemas a Workflow node must declare for this child.

    run-blueprint: one input per child Input node and one output per child Output node, keyed by node id.
    for-each: `items` (array of the item Input's type) plus the other child Inputs, and `results`
    (array of the single Output's type) and `errors` (array of objects)."""
    inputs = {node.id: node.outputs["value"] for node in blueprint.nodes if node.kind == "input"}
    outputs = {node.id: node.outputs["value"] for node in blueprint.nodes if node.kind == "output"}
    for name in list(inputs) + list(outputs):
        if not _PORT_NAME.match(name):
            raise ValueError(f"Rename the child's '{name}' node: its id becomes a port name, which must start "
                             "with a letter")
    if operation == "run-blueprint":
        return inputs, outputs
    if len(outputs) != 1:
        raise ValueError("For each needs a child with exactly one Output node")
    if item_input not in inputs:
        raise ValueError("Choose which child Input receives each item")
    shared = {name: schema for name, schema in inputs.items() if name != item_input}
    if "items" in shared:
        raise ValueError("Rename the child Input 'items': For each uses that name for the list")
    item = inputs[item_input]
    result = next(iter(outputs.values()))
    return ({"items": ValueSchema(type="array", items=item), **shared},
            {"results": ValueSchema(type="array", items=result),
             "errors": ValueSchema(type="array", items=ValueSchema(type="object"))})


def _check_ports(node: WorkflowNode, expected_in: dict, expected_out: dict) -> list[Issue]:
    issues = []
    for direction, expected, declared in (("inputs", expected_in, node.inputs),
                                          ("outputs", expected_out, node.outputs)):
        if expected.keys() != declared.keys():
            missing = sorted(expected.keys() - declared.keys())
            extra = sorted(declared.keys() - expected.keys())
            parts = []
            if missing:
                parts.append("missing " + ", ".join(missing))
            if extra:
                parts.append("not in the child: " + ", ".join(extra))
            issues.append(Issue(code="child_contract", node_id=node.id, path=direction,
                                message=f"The {direction} no longer match the child revision ({'; '.join(parts)}). "
                                        "Choose the child's latest revision in the inspector to update them."))
            continue
        for name, schema in expected.items():
            ok = (_compatible(declared[name], schema) if direction == "inputs"
                  else _compatible(schema, declared[name]))
            if not ok:
                issues.append(Issue(code="child_contract", node_id=node.id, path=f"{direction}.{name}",
                                    message=f"Port '{name}' must have the child's type '{schema.type}'"))
    return issues


def _asks_for_approval(blueprint: Blueprint, store, seen: set) -> bool:
    """Whether a blueprint, or any child revision it runs, has a Tool or Files step."""
    for node in blueprint.nodes:
        if node.kind in ("tool", "files", "training"):
            return True
        if isinstance(node, WorkflowNode) and (node.blueprint_id, node.revision) not in seen:
            seen.add((node.blueprint_id, node.revision))
            saved = store.revision(node.blueprint_id, node.revision)
            if saved is not None and _asks_for_approval(saved.blueprint, store, seen):
                return True
    return False


def resolve_children(graph: Graph, store, resolver, *, path: tuple[str, ...] = (),
                     depth: int = 1) -> dict[str, ChildSnapshot]:
    """Load, check and bind every child revision under graph. `path` holds the calling blueprint ids."""
    children: dict[str, ChildSnapshot] = {}
    issues: list[Issue] = []
    for node in graph.nodes.values():
        if not isinstance(node, WorkflowNode):
            continue

        def fail(code, message):
            issues.append(Issue(code=code, node_id=node.id, path="blueprint_id", message=message))

        if node.blueprint_id in path:
            fail("workflow_cycle", "This blueprint is already running further up; a workflow cannot call itself")
            continue
        if depth > MAX_DEPTH:
            fail("workflow_depth", f"Workflows can be nested at most {MAX_DEPTH} levels deep")
            continue
        saved = store.revision(node.blueprint_id, node.revision)
        if saved is None:
            fail("child_unavailable", f"Revision {node.revision} of the chosen blueprint no longer exists")
            continue
        try:
            child_graph = graph_for(saved.blueprint)
            expected_in, expected_out = child_ports(saved.blueprint, node.operation, node.item_input)
        except Problems as exc:
            fail("child_contract", f"'{saved.blueprint.name}' has problems: {exc.issues[0].message}")
            continue
        except ValueError as exc:
            fail("child_contract", str(exc))
            continue
        if node.operation == "for-each" and _asks_for_approval(saved.blueprint, store, set()):
            fail("child_contract", f"'{saved.blueprint.name}' reads or writes files or runs tools, which would ask "
                                   "for approval once per item. Move file and tool steps outside For each.")
            continue
        port_issues = _check_ports(node, expected_in, expected_out)
        if port_issues:
            issues.extend(port_issues)
            continue
        try:
            bindings = resolver.resolve(child_graph)
            grandchildren = resolve_children(child_graph, store, resolver,
                                             path=path + (node.blueprint_id,), depth=depth + 1)
        except Problems as exc:
            # Report the child's problem on this node, so the editor can point at it.
            first = exc.issues[0]
            code = first.code if first.code in ("workflow_cycle", "workflow_depth", "child_unavailable") \
                else "child_contract"
            fail(code, f"'{saved.blueprint.name}': {first.message}")
            continue
        children[node.id] = ChildSnapshot(blueprint_id=node.blueprint_id, revision=node.revision,
                                          blueprint=saved.blueprint, bindings=bindings, children=grandchildren)
    if issues:
        raise Problems(issues)
    return children


def check_children_size(children: dict[str, ChildSnapshot]) -> None:
    size = sum(len(child.model_dump_json()) for child in children.values())
    if size > MAX_CHILDREN_BYTES:
        raise Problems([Issue(code="workflow_too_large", message=(
            f"The blueprints this run calls take {size / 1024**2:.0f} MiB together, over the "
            f"{MAX_CHILDREN_BYTES // 1024**2} MiB limit. Call fewer copies, or move large datasets out of the children."))])


def child_graphs(children: dict[str, ChildSnapshot]):
    """Every child graph with its bindings, depth first."""
    for child in children.values():
        yield graph_for(child.blueprint), child.bindings
        yield from child_graphs(child.children)

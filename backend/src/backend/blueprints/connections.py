"""How saved blueprints call each other, and re-pinning one call to another child revision.

A link is a Run blueprint or For each step in a blueprint's latest revision, pointing at the child revision
it pins. Re-pinning saves a new revision of the calling blueprint: the step's ports follow the new child,
wires to ports that no longer exist are removed, and the result must still be a valid graph.
"""

from __future__ import annotations

import json

from backend.blueprints.children import MAX_DEPTH, _asks_for_approval, child_ports
from backend.blueprints.graph import FAILED_PORT, graph_for
from backend.blueprints.schemas import Blueprint, Issue, Problems, WorkflowNode

MAX_BLUEPRINTS = 5000


def connections(store) -> dict:
    """Read in three queries: every latest revision, every (id, revision) pair, and the triggers."""
    rows = store.latest_rows(MAX_BLUEPRINTS)
    existing = store.revision_keys()
    latest = {row["id"]: row["revision"] for row in rows}
    blueprints, links = [], []
    callers: dict[str, set] = {row["id"]: set() for row in rows}
    for row in rows:
        entry = {"id": row["id"], "name": row["name"], "revision": row["revision"], "calls": 0, "called_by": 0,
                 "trigger": None}
        try:
            blueprint = Blueprint.model_validate_json(row["blueprint"])
        except ValueError:
            # One unreadable revision must not hide the rest of the map.
            entry["unreadable"] = True
            blueprints.append(entry)
            continue
        children = set()
        for node in blueprint.nodes:
            if not isinstance(node, WorkflowNode):
                continue
            child_latest = latest.get(node.blueprint_id)
            if child_latest is None:
                status = "missing"           # The child blueprint was deleted.
            elif (node.blueprint_id, node.revision) not in existing:
                status = "missing_revision"  # The child exists, but not the pinned revision.
            else:
                status = "outdated" if node.revision < child_latest else "current"
            links.append({"parent_id": row["id"], "parent_revision": row["revision"], "node_id": node.id,
                          "node_name": node.name or node.id, "operation": node.operation,
                          "child_id": node.blueprint_id, "pinned": node.revision, "latest": child_latest,
                          "status": status})
            children.add(node.blueprint_id)
            if node.blueprint_id in callers:
                callers[node.blueprint_id].add(row["id"])
        entry["calls"] = len(children)
        blueprints.append(entry)
    for entry in blueprints:
        entry["called_by"] = len(callers[entry["id"]])
    triggers = {}
    for record in store.triggers():
        data = json.loads(record)
        settings = data.get("settings", {})
        if settings.get("enabled", True):
            triggers[data.get("blueprint_id")] = settings.get("kind")
    for entry in blueprints:
        entry["trigger"] = triggers.get(entry["id"])
    blueprints.sort(key=lambda item: item["name"].casefold())
    return {"blueprints": blueprints, "links": links}


def _reaches(store, start_id: str, revision: int, target_id: str) -> bool:
    """Whether start_id at revision calls target_id, directly or through the revisions its children pin."""
    stack, seen = [(start_id, revision)], set()
    while stack:
        key = stack.pop()
        if key in seen:
            continue
        seen.add(key)
        saved = store.revision(*key)
        if saved is None:
            continue
        for node in saved.blueprint.nodes:
            if isinstance(node, WorkflowNode):
                if node.blueprint_id == target_id:
                    return True
                stack.append((node.blueprint_id, node.revision))
    return False


def _depth(store, blueprint_id: str, revision: int) -> int:
    """How many Workflow levels a revision nests below itself (0 when it runs no blueprints)."""
    saved = store.revision(blueprint_id, revision)
    if saved is None:
        return 0
    deepest = 0
    for node in saved.blueprint.nodes:
        if isinstance(node, WorkflowNode):
            deepest = max(deepest, 1 + _depth(store, node.blueprint_id, node.revision))
            if deepest > MAX_DEPTH:
                break
    return deepest


class Unchanged(Exception):
    """The step already runs that revision: nothing to save."""


def repin(store, parent_id: str, parent_revision: int, node_id: str, child_id: str, child_revision: int) -> Blueprint:
    """The calling blueprint (as of parent_revision, the one the person saw) with one Workflow step pointed at
    another child revision; not saved. Raises Unchanged when the step already runs that revision."""
    def fail(message, path="blueprint_id"):
        raise Problems([Issue(code="child_contract", node_id=node_id, path=path, message=message)])

    parent = store.revision(parent_id, parent_revision)
    if parent is None:
        fail("That revision of the calling blueprint does not exist")
    node = next((item for item in parent.blueprint.nodes if item.id == node_id), None)
    if not isinstance(node, WorkflowNode):
        fail("This step does not run a blueprint")
    if (node.blueprint_id, node.revision) == (child_id, child_revision):
        raise Unchanged
    child = store.revision(child_id, child_revision)
    if child is None:
        fail(f"Revision {child_revision} of that blueprint does not exist")
    if child_id == parent_id or _reaches(store, child_id, child_revision, parent_id):
        fail("That blueprint calls this one, so the two would call each other forever")
    if 1 + _depth(store, child_id, child_revision) > MAX_DEPTH:
        fail(f"Workflows can be nested at most {MAX_DEPTH} levels deep")
    item_input = node.item_input
    if node.operation == "for-each":
        if _asks_for_approval(child.blueprint, store, set()):
            fail(f"'{child.blueprint.name}' reads or writes files or runs tools, which would ask for approval once "
                 "per item. Move file and tool steps outside For each.")
        child_inputs = [item.id for item in child.blueprint.nodes if item.kind == "input"]
        if item_input not in child_inputs:
            if not child_inputs:
                fail("The new blueprint has no Input to receive each item", "item_input")
            if len(child_inputs) > 1:
                fail("The new blueprint has several Inputs; open the step to choose which one gets each item",
                     "item_input")
            item_input = child_inputs[0]
    try:
        inputs, outputs = child_ports(child.blueprint, node.operation, item_input)
    except ValueError as exc:
        fail(str(exc))
    kept_out = set(outputs) | ({FAILED_PORT} if node.on_failure and node.on_failure.then == "fallback" else set())
    edges = [edge for edge in parent.blueprint.edges
             if not (edge.target.node == node_id and edge.target.port not in inputs)
             and not (edge.source.node == node_id and edge.source.port not in kept_out)]
    data = parent.blueprint.model_dump(mode="json", exclude_none=True)
    for item in data["nodes"]:
        if item["id"] == node_id:
            item.update(blueprint_id=child_id, revision=child_revision, item_input=item_input,
                        inputs={key: value.model_dump(mode="json", exclude_none=True) for key, value in inputs.items()},
                        outputs={key: value.model_dump(mode="json", exclude_none=True) for key, value in outputs.items()})
    data["edges"] = [edge.model_dump(mode="json") for edge in edges]
    try:
        # Validate the whole revision, so a limit (such as 16 ports per step) is checked before it is saved.
        blueprint = Blueprint.model_validate(data)
    except ValueError as exc:
        first = exc.errors()[0]["msg"] if hasattr(exc, "errors") else str(exc)
        fail(f"The step cannot run that blueprint: {first}")
    try:
        graph_for(blueprint)
    except Problems as exc:
        issue = exc.issues[0]
        more = f" ({len(exc.issues) - 1} more)" if len(exc.issues) > 1 else ""
        raise Problems([Issue(code="child_contract", node_id=issue.node_id or node_id, path=issue.path,
                              message="Open the blueprint to finish connecting the new child: " + issue.message + more)])
    return blueprint

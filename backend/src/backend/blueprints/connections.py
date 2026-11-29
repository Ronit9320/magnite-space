"""How saved blueprints call each other, and re-pinning one call to another child revision.

A link is a Run blueprint or For each step in a blueprint's latest revision, pointing at the child revision
it pins. Re-pinning saves a new revision of the calling blueprint: the step's ports follow the new child,
wires to ports that no longer exist are removed, and the result must still be a valid graph.
"""

from __future__ import annotations

import json

from backend.blueprints.children import child_ports
from backend.blueprints.graph import FAILED_PORT, graph_for
from backend.blueprints.schemas import Blueprint, Issue, Problems, WorkflowNode

MAX_BLUEPRINTS = 2000


def _latest(store) -> dict:
    revisions = {}
    for summary in store.revisions(MAX_BLUEPRINTS, 0):
        revision = store.revision(summary.id)
        if revision is not None:
            revisions[summary.id] = revision
    return revisions


def connections(store) -> dict:
    latest = _latest(store)
    links = []
    calls = {key: 0 for key in latest}
    callers = {key: 0 for key in latest}
    for parent_id, revision in latest.items():
        for node in revision.blueprint.nodes:
            if not isinstance(node, WorkflowNode):
                continue
            child = latest.get(node.blueprint_id)
            pinned = store.revision(node.blueprint_id, node.revision) if child is not None else None
            status = "missing" if pinned is None else "outdated" if node.revision < child.revision else "current"
            links.append({"parent_id": parent_id, "parent_revision": revision.revision, "node_id": node.id,
                          "node_name": node.name or node.id, "operation": node.operation,
                          "child_id": node.blueprint_id, "pinned": node.revision,
                          "latest": child.revision if child is not None else None, "status": status})
            calls[parent_id] += 1
            if node.blueprint_id in callers:
                callers[node.blueprint_id] += 1
    blueprints = []
    for key, revision in latest.items():
        record = store.trigger(key)
        trigger = None
        if record is not None:
            settings = json.loads(record).get("settings", {})
            trigger = settings.get("kind") if settings.get("enabled", True) else None
        blueprints.append({"id": key, "name": revision.blueprint.name, "revision": revision.revision,
                           "calls": calls[key], "called_by": callers[key], "trigger": trigger})
    blueprints.sort(key=lambda item: item["name"].casefold())
    return {"blueprints": blueprints, "links": links}


def _reaches(store, start_id: str, target_id: str, revision: int | None, seen: set) -> bool:
    """Whether the blueprint start_id (at revision) calls target_id, directly or through its children."""
    saved = store.revision(start_id, revision)
    if saved is None:
        return False
    for node in saved.blueprint.nodes:
        if isinstance(node, WorkflowNode):
            if node.blueprint_id == target_id:
                return True
            key = (node.blueprint_id, node.revision)
            if key not in seen:
                seen.add(key)
                if _reaches(store, node.blueprint_id, target_id, node.revision, seen):
                    return True
    return False


def repin(store, parent_id: str, node_id: str, child_id: str, child_revision: int) -> Blueprint:
    """The calling blueprint with one Workflow step pointed at another child revision (not saved)."""
    def fail(message, path="blueprint_id"):
        raise Problems([Issue(code="child_contract", node_id=node_id, path=path, message=message)])

    parent = store.revision(parent_id)
    if parent is None:
        fail("The calling blueprint no longer exists")
    node = next((item for item in parent.blueprint.nodes if item.id == node_id), None)
    if not isinstance(node, WorkflowNode):
        fail("This step does not run a blueprint")
    child = store.revision(child_id, child_revision)
    if child is None:
        fail(f"Revision {child_revision} of that blueprint does not exist")
    if child_id == parent_id or _reaches(store, child_id, parent_id, child_revision, set()):
        fail("That blueprint calls this one, so the two would call each other forever")
    item_input = node.item_input
    if node.operation == "for-each":
        child_inputs = [item.id for item in child.blueprint.nodes if item.kind == "input"]
        if item_input not in child_inputs:
            if len(child_inputs) != 1:
                fail("The new blueprint has several Inputs; open the step to choose which one gets each item",
                     "item_input")
            item_input = child_inputs[0]
    try:
        inputs, outputs = child_ports(child.blueprint, node.operation, item_input)
    except ValueError as exc:
        fail(str(exc))
    updated = node.model_copy(update={"blueprint_id": child_id, "revision": child_revision, "item_input": item_input,
                                      "inputs": inputs, "outputs": outputs})
    nodes = [updated if item.id == node_id else item for item in parent.blueprint.nodes]
    kept_out = set(outputs) | ({FAILED_PORT} if node.on_failure and node.on_failure.then == "fallback" else set())
    edges = [edge for edge in parent.blueprint.edges
             if not (edge.target.node == node_id and edge.target.port not in inputs)
             and not (edge.source.node == node_id and edge.source.port not in kept_out)]
    blueprint = parent.blueprint.model_copy(update={"nodes": nodes, "edges": edges})
    try:
        graph_for(blueprint)
    except Problems as exc:
        issue = exc.issues[0]
        raise Problems([Issue(code="child_contract", node_id=issue.node_id or node_id, path=issue.path,
                              message="Open the blueprint to finish connecting the new child: " + issue.message)])
    return blueprint

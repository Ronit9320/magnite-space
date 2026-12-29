"""Run one Blueprint step, or a whole child workflow inline, for the runner's single worker."""

from __future__ import annotations

from dataclasses import dataclass, field, replace
from datetime import datetime, timezone
import json
import sqlite3
from threading import Event
from time import monotonic
from typing import Callable

from backend.blueprints import data as helpers
from backend.blueprints.files import format_content
from backend.blueprints.graph import (
    MERGE_INPUTS, Graph, graph_for, render_template, validate_ports, validate_value,
)
from backend.blueprints.knowledge import filter_conditions, filter_rows, search, sort_rows
from backend.blueprints.order import order_clause, price_order
from backend.blueprints.schemas import (
    AdapterNode, Bindings, ChildSnapshot, DatasetNode, FilesNode, FlowNode, GenerationNode, InlineRows, Issue,
    ItemSummary, KnowledgeNode, TrainingNode, Problems, RunRequest, Step, ToolNode, ValueSchema, WorkflowNode, checked_json,
)
from backend.blueprints.store import now
from backend.blueprints.wired import apply_wired
from pydantic import ValidationError

from backend.blueprints import commands
from backend.training.datasets import RowError
from backend.tooling import pi_bridge

MAX_TRACE_BYTES = 32 * 1024**2


@dataclass
class ExecutionContext:
    """What a step needs from its run: the request and bindings of the graph it belongs to, the shared
    model session and stop event, and the approval broker (node id, proposal → receipt)."""
    request: RunRequest
    bindings: Bindings
    children: dict[str, ChildSnapshot]
    session: object | None
    stop: Event
    # (node id, proposal, **broker options) → receipt; see ToolBroker.perform.
    approve: Callable[..., dict]
    progress: Callable[[int, int], None] = lambda done, total: None
    tool_engine: object | None = None
    # (node id, kind, action, reason): records an agent's attempt refused before it reached the broker.
    reject: Callable[[str, str, dict, str], None] | None = None
    # The Training dataset store, for Save to dataset steps.
    datasets: object | None = None
    clock: datetime = field(default_factory=lambda: datetime.now(timezone.utc))
    # Bytes of inputs and outputs recorded so far, shared by a run and all its child workflows.
    trace: list[int] = field(default_factory=lambda: [0])

    def count(self, values, node_id: str, path: str) -> None:
        self.trace[0] += len(_json(values).encode("utf-8"))
        if self.trace[0] > MAX_TRACE_BYTES:
            raise Problems([Issue(code="trace_limit", node_id=node_id, path=path,
                                  message="Run inputs and outputs exceed the 32 MiB trace limit")])


def storage_message(error: Exception) -> str:
    return (f"Magnite could not save to its data folder ({error}). "
            "If the disk is full, free some space and try again.")


def storage_issue(error: Exception, node_id: str | None = None) -> Issue:
    return Issue(code="storage_unavailable", node_id=node_id, message=storage_message(error))


def _invalid_input(exc: Exception) -> bool:
    """Whether a proposal failed validation, directly or as the cause of a refused action."""
    return isinstance(exc, ValidationError) or isinstance(exc.__cause__, ValidationError)


def _json(value) -> str:
    return json.dumps(value, ensure_ascii=False, allow_nan=False, separators=(",", ":"))


def _transform(node, value):
    match node.operation:
        case "pass":
            return value
        case "parse-json":
            try:
                return checked_json(json.loads(value))
            except (ValueError, RecursionError) as exc:
                raise ValueError(f"Cannot parse JSON: {exc}") from exc
        case "field":
            name = node.parameters["field"]
            if name not in value:
                raise ValueError(f"Object has no field '{name}'")
            return value[name]
        case "first":
            if not value:
                raise ValueError("Cannot get the first item of an empty array")
            return value[0]
        case "count":
            return len(value)
        case "format":
            return value if isinstance(value, str) else _json(value)
    raise RuntimeError(f"Unsupported transform '{node.operation}'")


def compare(operator: str, left, right) -> bool:
    match operator:
        case "equals" | "not-equals":
            # JSON equality: true is not 1, and 1 equals 1.0.
            same = type(left) is bool or type(right) is bool
            equal = left == right and (not same or type(left) is type(right))
            return equal if operator == "equals" else not equal
        case "greater":
            return left > right
        case "greater-or-equal":
            return left >= right
        case "less":
            return left < right
        case "less-or-equal":
            return left <= right
        case "contains":
            return right in left
    raise RuntimeError(f"Unsupported comparison '{operator}'")


def step_inputs(graph: Graph, node_id: str, outputs: dict[str, dict]) -> dict | None:
    """A step's inputs from the outputs produced so far, or None when it must be skipped: an input is wired
    from a port that was not produced (a Branch path not taken, a skipped step). Merge runs while any of
    its inputs is present, and leaves the absent ones out."""
    node = graph.nodes[node_id]
    present, absent = {}, False
    for port, (source, source_port) in graph.sources[node_id].items():
        if port not in node.inputs:
            continue
        produced = outputs.get(source, {})
        if source_port in produced:
            present[port] = produced[source_port]
        else:
            absent = True
    if isinstance(node, FlowNode) and node.operation == "merge":
        return present or None
    return None if absent else present


def validate_outputs(node, outputs: dict, node_id: str) -> None:
    """Branch produces exactly one path, Run a blueprint the Outputs its child reached, others every port."""
    if isinstance(node, FlowNode) and node.operation == "branch":
        if len(outputs) != 1 or not outputs.keys() <= {"true", "false"}:
            raise Problems([Issue(code="invalid_value", node_id=node_id, path="outputs",
                                  message="A Branch produces exactly one path")])
        validate_ports(outputs, {key: node.outputs[key] for key in outputs}, node_id, "outputs")
    elif isinstance(node, WorkflowNode) and node.operation == "run-blueprint":
        validate_ports(outputs, {key: node.outputs[key] for key in outputs if key in node.outputs},
                       node_id, "outputs")
    else:
        validate_ports(outputs, node.outputs, node_id, "outputs")


def _execute(node, inputs, ctx: ExecutionContext, feedback=()):
    if node.kind == "input":
        return {"value": ctx.request.inputs[node.id]}
    if isinstance(node, DatasetNode) and node.operation == "append-rows":
        return {"receipt": _append_rows(node, inputs["rows"], ctx)}
    if isinstance(node, DatasetNode):
        data = node.binding
        rows = data.rows if isinstance(data, InlineRows) else ctx.bindings.datasets[data.dataset_id].rows
        return {"rows": rows}
    if node.kind == "output":
        return {"value": inputs["value"]}
    if isinstance(node, FlowNode):
        if node.operation == "branch":
            return {"true" if inputs["condition"] else "false": inputs["value"]}
        return {"value": next(inputs[name] for name in MERGE_INPUTS if name in inputs)}
    if isinstance(node, AdapterNode):
        return {"adapter": node.adapter_id}
    if isinstance(node, KnowledgeNode):
        try:
            results, context = search(inputs["query"], node.top_k, node.min_score, node.documents)
        except (RuntimeError, ValueError) as exc:
            raise Problems([Issue(code="knowledge_unavailable", node_id=node.id, message=str(exc))]) from exc
        return {"results": results, "context": context}
    if node.kind == "transform" and node.operation in helpers.OPERATIONS:
        return helpers.run(node, inputs, ctx)
    if node.kind == "transform":
        if node.operation == "constant":
            return {"value": node.parameters["value"]}
        if node.operation == "build-object":
            return {"value": inputs}
        if node.operation == "template":
            return {"value": render_template(node.parameters["template"], inputs)}
        if node.operation == "compare":
            return {"value": compare(node.parameters["operator"], inputs["left"], inputs["right"])}
        if node.operation == "choose":
            return {"value": inputs["if_true"] if inputs["condition"] else inputs["if_false"]}
        if node.operation == "filter":
            rules = node.parameters
            if "conditions" in rules:
                return {"rows": filter_conditions(inputs["rows"], rules["conditions"], rules["match"], node.id)}
            return {"rows": filter_rows(inputs["rows"], rules["field"], rules["operator"], rules["value"], node.id)}
        if node.operation == "sort":
            return {"rows": sort_rows(inputs["rows"], node.parameters["field"], node.parameters["descending"], node.id)}
        if node.operation == "validate":
            validate_value(inputs["value"], ValueSchema.model_validate(node.parameters["schema"]), node.id, "inputs.value")
            return {"value": inputs["value"]}
        if node.operation == "order-clause":
            return {"value": order_clause(inputs["message"], inputs["index"])}
        if node.operation == "order-price":
            return {"value": price_order(inputs["clause"], inputs["fields"])}
        return {"value": _transform(node, inputs["value"])}
    if isinstance(node, GenerationNode) and ctx.session is not None:
        return ctx.session.generate(node, inputs, ctx.bindings, ctx.stop, feedback)
    fixture = ctx.request.fixtures[node.id]
    ctx.stop.wait(fixture.delay_ms / 1000)
    return fixture.outputs



def _run_tool(node: ToolNode, value, ctx: ExecutionContext) -> dict:
    bridge = []  # An agent node's check for whether its Pi process is still there.

    def approve(proposal):
        # An approval or agent step lists refused proposals, as Tool mode shows them.
        options = {"alive": bridge[0]} if bridge else {}
        return ctx.approve(node.id, proposal, record_refusal=node.operation != "open", **options)

    if node.operation == "agent":
        reject = None
        if ctx.reject is not None:
            def reject(kind, action, reason):
                ctx.reject(node.id, kind, action, reason)
        try:
            return {"receipt": {"text": pi_bridge.run(value, ctx.tool_engine, approve, ctx.stop,
                                                      working_directory=ctx.request.working_directory,
                                                      watch=bridge.append, reject=reject)}}
        except sqlite3.Error as exc:
            raise Problems([storage_issue(exc, node.id)]) from exc
        except (ValueError, OSError, RuntimeError) as exc:
            raise Problems([Issue(code="pi_failed", node_id=node.id, message=str(exc))]) from exc
    if node.operation == "run-command":
        return _run_command(node, value, ctx)
    if node.operation == "open":
        value = {"action": "open", "target": value["target"]}
    elif isinstance(value, dict) and value.get("action") == "train":
        # Training is queued only by a Train adapter step, whose checkpoint comes from its binding.
        raise Problems([Issue(code="invalid_tool_action", node_id=node.id,
                              message="Use a Train adapter step to train an adapter")])
    try:
        result = approve(value)
    except sqlite3.Error as exc:
        raise Problems([storage_issue(exc, node.id)]) from exc
    except (ValueError, OSError, RuntimeError) as exc:
        message = "Invalid tool action or unavailable target"
        if node.operation == "open" and _invalid_input(exc):
            message = "Enter one line of text, at most 4,096 characters: a file or an http(s) address"
        elif node.operation == "open" and isinstance(exc, ValueError) and str(exc):
            message = str(exc)
        raise Problems([Issue(code="invalid_tool_action", node_id=node.id, message=message)]) from exc
    if result["status"] != "completed":
        outcome = result.get("outcome")
        detail = f" ({outcome})" if outcome else ""
        raise Problems([Issue(code="tool_" + result["status"], node_id=node.id,
                              message=result.get("reason") or "Tool action ended with status "
                              + result["status"] + detail)])
    if node.operation == "open":
        return {"receipt": {"decision": "approved", "target": value["target"], "outcome": result.get("outcome")}}
    return {"receipt": {"decision": "approved", **result}}


def _run_command(node: ToolNode, inputs: dict, ctx: ExecutionContext) -> dict:
    """Fill the template word by word, then ask for approval of the exact program and arguments."""
    bad = commands.field_of_bad_value(node.command, inputs)
    if bad is not None:
        raise Problems([Issue(code="invalid_value", node_id=node.id, path=f"inputs.{bad}",
                              message="A command argument must be one line of text without control characters")])
    program, arguments = commands.fill_command(node.command, inputs)
    proposal = {"action": "command", "executable": program, "arguments": arguments, "timeout": node.timeout_s}
    try:
        result = ctx.approve(node.id, proposal)
    except (ValueError, OSError, RuntimeError) as exc:
        if _invalid_input(exc):
            invalid = exc if isinstance(exc, ValidationError) else exc.__cause__
            where = invalid.errors()[0]["loc"] if invalid.errors() else ()
            message = ("Start the command with the program to run" if "executable" in where
                       else "Each command argument can be at most 4,096 characters of valid text")
        elif isinstance(exc, ValueError) and str(exc):
            message = str(exc)
        else:
            message = "The program is not available or not executable"
        raise Problems([Issue(code="invalid_tool_action", node_id=node.id, path="command",
                              message=message)]) from exc
    receipt = {"decision": "approved", "outcome": result.get("outcome"), "exit_code": result.get("exit_code"),
               "output": result.get("output", "")}
    if result["status"] == "completed" or (node.allow_failure and result.get("outcome") == "nonzero_exit"):
        return {"receipt": receipt}
    if result.get("outcome") == "nonzero_exit":
        message = f"The command exited with code {result.get('exit_code')}"
        tail = (result.get("output") or "").strip()[-400:]
        if tail:
            message += ": " + tail
    elif result.get("outcome") == "timed_out":
        message = f"The command did not finish within {node.timeout_s} s and was stopped"
    else:
        message = result.get("reason") or "The command ended with status " + result["status"]
    raise Problems([Issue(code="tool_" + (result.get("outcome") or result["status"]), node_id=node.id,
                          message=message)])


def _append_rows(node: DatasetNode, rows, ctx: ExecutionContext) -> dict:
    if ctx.datasets is None:
        raise Problems([Issue(code="datasets_unavailable", node_id=node.id,
                              message="Training datasets are unavailable")])
    try:
        record, added = ctx.datasets.append_rows(rows, dataset_id=node.dataset_id, name=node.dataset_name)
    except RowError as exc:
        raise Problems([Issue(code="invalid_value", node_id=node.id, path=f"inputs.rows[{exc.index}]",
                              message=str(exc))]) from exc
    except ValueError as exc:
        raise Problems([Issue(code="invalid_binding", node_id=node.id, path="dataset_id", message=str(exc))]) from exc
    return {"dataset_id": record.id, "name": record.name, "rows_added": added, "total": record.rows}


def _run_training(node: TrainingNode, inputs: dict, ctx: ExecutionContext) -> dict:
    model = ctx.bindings.training[node.id]
    proposal = {"action": "train", "dataset_id": inputs["dataset_id"], "model_id": model.id,
                "epochs": node.epochs, "rank": node.rank,
                "learning_rate": float(node.learning_rate), "name": node.adapter_name}
    try:
        result = ctx.approve(node.id, proposal)
    except (ValueError, OSError, RuntimeError) as exc:
        message = str(exc) if isinstance(exc, ValueError) and not _invalid_input(exc) and str(exc) \
            else "The training request is invalid"
        raise Problems([Issue(code="invalid_training", node_id=node.id, path="inputs.dataset_id",
                              message=message)]) from exc
    if result["status"] != "completed":
        raise Problems([Issue(code="tool_" + result["status"], node_id=node.id,
                              message=result.get("reason") or "Training request ended with status " + result["status"])])
    return {"receipt": {"decision": "approved", **result.get("data", {})}}


def _run_files(node: FilesNode, inputs: dict, ctx: ExecutionContext) -> dict:
    if node.operation == "read-files":
        proposal = {"action": "read-files", "target": inputs["folder"], "pattern": node.pattern,
                    "limit": node.max_files}
        if inputs.get("names"):
            names = inputs["names"]
            if not all(isinstance(name, str) and name for name in names):
                raise Problems([Issue(code="invalid_value", node_id=node.id, path="inputs.names",
                                      message="Names must be file names as text")])
            proposal["names"] = names
    else:
        proposal = {"action": "write", "target": inputs["path"],
                    "content": format_content(inputs["value"], node.format), "overwrite": node.overwrite,
                    "keep_both": node.keep_both}
    try:
        result = ctx.approve(node.id, proposal)
    except (ValueError, OSError, RuntimeError) as exc:
        message = str(exc) if isinstance(exc, ValueError) and str(exc) else "The file or folder is unavailable"
        raise Problems([Issue(code="invalid_file_action", node_id=node.id, message=message)]) from exc
    if result["status"] != "completed":
        raise Problems([Issue(code="tool_" + result["status"], node_id=node.id,
                              message=result.get("reason") or "File action ended with status " + result["status"])])
    if node.operation == "read-files":
        return {"files": result.get("data", [])}
    receipt = {key: value for key, value in result.items() if key != "data"}
    return {"receipt": {"decision": "approved", "path": proposal["target"], **receipt}}


def execute_node(node, inputs: dict, ctx: ExecutionContext, feedback=()) -> dict:
    """One step's outputs. Workflow steps go through run_workflow, which also returns their child trace."""
    if isinstance(node, ToolNode) and ctx.request.mode == "local":
        return _run_tool(node, inputs if node.operation in ("run-command", "open") else inputs["value"], ctx)
    if isinstance(node, FilesNode):
        return _run_files(node, inputs, ctx)
    if isinstance(node, TrainingNode) and ctx.request.mode == "local":
        return _run_training(node, inputs, ctx)
    if isinstance(node, WorkflowNode):
        return run_workflow(node, inputs, ctx)[0]
    return _execute(node, inputs, ctx, feedback)


@dataclass
class StepResult:
    outputs: dict
    attempts: list[Issue] = field(default_factory=list)
    diverted: Issue | None = None


def _issue(exc: Exception, node_id: str) -> Issue:
    return exc.issues[0] if isinstance(exc, Problems) else Issue(code="operation_failed", node_id=node_id,
                                                                  message=str(exc))


def failure_outputs(node, inputs: dict, issue: Issue) -> dict | None:
    """The `failed` port value when the node takes its failure path, or None when it stops the run."""
    if node.on_failure is None or node.on_failure.then != "fallback":
        return None
    return {"failed": {"error": {"code": issue.code, "path": issue.path, "message": issue.message},
                       "inputs": inputs}}


def validate_receipt(node_id: str, receipt: dict) -> None:
    """A fixture Tool approval records its decision; a denial fails the step like a real one."""
    path = "outputs.receipt.decision"
    decision = receipt.get("decision") if isinstance(receipt, dict) else None
    if decision == "denied":
        raise Problems([Issue(code="tool_denied", node_id=node_id, path=path,
                              message="Fixture tool request was denied")])
    if decision != "approved":
        raise Problems([Issue(code="invalid_value", node_id=node_id, path=path,
                              message="Expected a recorded 'approved' or 'denied' fixture decision")])


def run_step(node, inputs: dict, ctx: ExecutionContext) -> StepResult:
    """Execute a (non-Workflow) step and validate its outputs, applying its On failure setting: retry a
    model with the reasons earlier answers failed, then raise, or return only the `failed` port."""
    try:
        node, inputs = _wired(node, inputs)
    except Problems as exc:
        # A bad value from a wired setting is a failure like any other: it may take the failure path.
        diverted = failure_outputs(node, inputs, exc.issues[0])
        if diverted is None:
            raise
        return StepResult(diverted, [], diverted=exc.issues[0])
    policy = node.on_failure
    retries = policy.retries if policy is not None and isinstance(node, GenerationNode) else 0
    attempts: list[Issue] = []
    feedback: list[str] = []
    while True:
        outputs = None
        try:
            outputs = execute_node(node, inputs, ctx, feedback)
            if ctx.stop.is_set():
                return StepResult(outputs, attempts)
            validate_outputs(node, outputs, node.id)
            if isinstance(node, ToolNode) and node.operation != "agent" and ctx.request.mode == "fixture":
                validate_receipt(node.id, outputs["receipt"])
            return StepResult(outputs, attempts)
        except (Problems, ValueError) as exc:
            issue = _issue(exc, node.id)
            attempts.append(issue)
            if ctx.stop.is_set():
                return StepResult({}, attempts)
            if len(attempts) <= retries:
                where = f"{issue.path}: " if issue.path else ""
                feedback.append(f"Your previous answer was rejected: {where}{issue.message}. "
                                "Return only the corrected answer.")
                continue
            diverted = failure_outputs(node, inputs, issue)
            if diverted is not None:
                return StepResult(diverted, attempts if retries else [], diverted=issue)
            problem = exc if isinstance(exc, Problems) else Problems([issue])
            problem.attempts = attempts if retries else None  # Attempts are only news when it retried.
            problem.outputs = outputs  # What the step produced, so the trace shows the invalid answer.
            if problem is exc:
                raise
            raise problem from exc


def _wired(node, inputs: dict):
    from backend.blueprints.graph import _node_contract

    return apply_wired(node, inputs, _node_contract)


def run_workflow(node: WorkflowNode, inputs: dict, ctx: ExecutionContext) -> tuple[dict, list[Step]]:
    """A Workflow step's outputs and its child steps."""
    node, inputs = _wired(node, inputs)
    if node.operation == "for-each":
        outputs, _items, steps = run_for_each(node, inputs, ctx)
        return outputs, steps
    return run_subgraph(ctx.children[node.id], inputs, ctx, owner=node.id)


def run_for_each(node: WorkflowNode, inputs: dict, ctx: ExecutionContext
                 ) -> tuple[dict, list[ItemSummary], list[Step]]:
    """Run the child once per item, in order. Returns {"results", "errors"}, one summary per item, and the
    child steps of the first failed item. With on_error "stop" the first failure fails the step (Problems
    carries `items` and `steps`); with "skip" it is recorded in errors and the rest still run."""
    node, inputs = _wired(node, inputs)
    items = inputs["items"]
    if len(items) > node.max_items:
        raise Problems([Issue(code="too_many_items", node_id=node.id, path="inputs.items",
                              message=f"For each received {len(items)} items; its limit is {node.max_items}")])
    child = ctx.children[node.id]
    shared = {key: value for key, value in inputs.items() if key != "items"}
    results, errors, summaries, failed_steps = [], [], [], []
    ctx.progress(0, len(items))
    for index, item in enumerate(items):
        if ctx.stop.is_set():
            break
        clock = monotonic()
        try:
            # Each item's child steps are dropped once it passes, so they get their own budget instead of
            # filling the run's trace limit; the item's values still count through results and errors.
            item_ctx = replace(ctx, trace=[0])
            outputs, _steps = run_subgraph(child, {**shared, node.item_input: item}, item_ctx, owner=node.id)
        except Problems as exc:
            issue = exc.issues[0]
            summaries.append(ItemSummary(index=index, status="failed", duration_ms=(monotonic() - clock) * 1000,
                                         error=issue))
            if not failed_steps:
                failed_steps = exc.steps
            if node.on_error == "stop":
                summaries += [ItemSummary(index=later, status="skipped") for later in range(index + 1, len(items))]
                ctx.progress(index + 1, len(items))
                failure = Problems([issue.model_copy(update={"message": f"Item {index + 1}: {issue.message}"})],
                                   steps=exc.steps)
                failure.items = summaries
                raise failure from exc
            errors.append({"index": index, "code": issue.code, "message": issue.message})
        else:
            if ctx.stop.is_set():
                break
            if not outputs:
                # The item took a path that reaches no Output.
                issue = Issue(code="no_result", node_id=node.id,
                              message="The item took a path that reaches no Output")
                summaries.append(ItemSummary(index=index, status="failed",
                                             duration_ms=(monotonic() - clock) * 1000, error=issue))
                if node.on_error == "stop":
                    summaries += [ItemSummary(index=later, status="skipped") for later in range(index + 1, len(items))]
                    ctx.progress(index + 1, len(items))
                    failure = Problems([issue.model_copy(update={"message": f"Item {index + 1}: {issue.message}"})])
                    failure.items = summaries
                    raise failure
                errors.append({"index": index, "code": issue.code, "message": issue.message})
                ctx.progress(index + 1, len(items))
                continue
            results.append(next(iter(outputs.values())))
            summaries.append(ItemSummary(index=index, status="passed", duration_ms=(monotonic() - clock) * 1000))
        ctx.progress(index + 1, len(items))
    return {"results": results, "errors": errors}, summaries, failed_steps


def _child_issue(issue: Issue, owner: str) -> Issue:
    path = f"child:{issue.node_id}" + (f"/{issue.path}" if issue.path else "")
    return issue.model_copy(update={"node_id": owner, "path": path})


def run_subgraph(child: ChildSnapshot, inputs: dict, ctx: ExecutionContext, *, owner: str
                 ) -> tuple[dict, list[Step]]:
    """Run a child revision inline in this worker and model session.

    Returns the Output values keyed by Output node id and the child's finished steps. A failure raises
    Problems on `owner` (the Workflow node) with `path = child:<child node id>`; the child steps travel
    in `Problems.steps`. Approvals the child asks for are shown on `owner`."""
    graph = graph_for(child.blueprint)
    request = RunRequest(mode="local", inputs={key: inputs[key] for key in inputs
                                                if key in graph.nodes and graph.nodes[key].kind == "input"},
                         working_directory=ctx.request.working_directory)
    # Progress belongs to the top-level For each step that asked for it, never to a nested one.
    inner = replace(ctx, request=request, bindings=child.bindings, children=child.children,
                    approve=lambda _node_id, proposal, **options: ctx.approve(owner, proposal, **options),
                    progress=lambda done, total: None)
    steps: list[Step] = []
    outputs: dict[str, dict] = {}
    for node_id in graph.order:
        if ctx.stop.is_set():
            return {}, steps
        node = graph.nodes[node_id]
        node_inputs = step_inputs(graph, node_id, outputs)
        if node_inputs is None:
            steps.append(Step(node_id=node_id, status="skipped", finished_at=now()))
            outputs[node_id] = {}
            continue
        started, clock = now(), monotonic()
        step = Step(node_id=node_id, status="running", started_at=started,
                    inputs=node_inputs if node.kind != "input" else {"value": request.inputs.get(node_id)})
        try:
            inner.count(node_inputs, node_id, "inputs")
            validate_ports(node_inputs, {key: node.inputs[key] for key in node_inputs}, node_id, "inputs")
            if isinstance(node, WorkflowNode):
                try:
                    result, grandchildren = run_workflow(node, node_inputs, inner)
                    validate_outputs(node, result, node_id)
                    step = step.model_copy(update={"children": grandchildren})
                except Problems as exc:
                    result = failure_outputs(node, node_inputs, exc.issues[0])
                    if result is None:
                        raise
                    step = step.model_copy(update={"children": exc.steps or None, "diverted": exc.issues[0]})
            else:
                done = run_step(node, node_inputs, inner)
                result = done.outputs
                step = step.model_copy(update={"attempts": done.attempts if len(done.attempts) else None,
                                               "diverted": done.diverted})
            if ctx.stop.is_set():
                return {}, steps
            inner.count(result, node_id, "outputs")
            step = step.model_copy(update={"outputs": result})
        except (Problems, ValueError) as exc:
            issue = exc.issues[0] if isinstance(exc, Problems) else Issue(
                code="operation_failed", node_id=node_id, message=str(exc))
            if isinstance(exc, Problems) and exc.steps:
                step = step.model_copy(update={"children": exc.steps})
            if getattr(exc, "attempts", None):
                step = step.model_copy(update={"attempts": exc.attempts})
            if getattr(exc, "outputs", None):
                step = step.model_copy(update={"outputs": exc.outputs})
            steps.append(step.model_copy(update={"status": "failed", "finished_at": now(),
                                                  "duration_ms": (monotonic() - clock) * 1000, "error": issue}))
            raise Problems([_child_issue(issue, owner)], steps=steps) from exc
        steps.append(step.model_copy(update={"status": "passed", "finished_at": now(),
                                              "duration_ms": (monotonic() - clock) * 1000}))
        outputs[node_id] = result
    # Outputs on a path not taken are absent; the caller decides whether it needed them.
    return {node_id: outputs[node_id]["value"] for node_id in graph.order
            if graph.nodes[node_id].kind == "output" and "value" in outputs[node_id]}, steps

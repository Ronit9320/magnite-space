from __future__ import annotations

from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager, nullcontext
from dataclasses import dataclass, field
import logging
from pathlib import Path
import sqlite3
from threading import Event, Lock, RLock, Timer
from time import monotonic
from uuid import uuid4

from backend.blueprints.bindings import BindingResolver
from backend.blueprints.children import check_children_size, child_graphs, resolve_children
from backend.blueprints.execute import (  # noqa: F401  (compare and storage_message are part of this module's interface)
    ExecutionContext, _json, compare, failure_outputs, run_for_each, run_step, run_subgraph, run_workflow,
    step_inputs, storage_issue, storage_message,
    validate_outputs,
)
from backend.blueprints.graph import Graph, graph_for, node_test_graph, validate_ports, validate_request
from backend.blueprints.runtime import BlueprintSession, check_runtime
from backend.blueprints.schemas import (
    Blueprint, ChildSnapshot, FilesNode, FlowNode, Issue, NodeTestRequest, Problems, Revision, RunRequest, RunSnapshot,
    RunStatus, RunSummary, RunSurface, Step, StepStatus, ToolNode, TrainingNode, WorkflowNode,
)
from backend.blueprints.evaluate import EvaluationReport
from backend.blueprints.triggers import ProjectFolderMissing, Scheduler
from backend.blueprints.store import BlueprintStore, now
from backend.inference.engines.base import BaseEngine
from backend.paths import app_home
from backend.tooling import pi_bridge
from backend.tooling.actions import resolve_directory
from backend.tooling.approvals import ToolBroker

logger = logging.getLogger(__name__)
_MAX_ACTIVE = 8
# Triggered runs, most of them possibly waiting for a person, are counted apart from a person's own runs.
_MAX_TRIGGERED = 32
SAVE_RETRY_SECONDS = 2.0
# A trigger's run has no one watching, so an approval it needs waits up to 12 hours for a person.
UNATTENDED_APPROVAL_S = 12 * 3600


def _saves_rows(blueprint, store, seen: set) -> bool:
    """Whether a blueprint, or a child revision it runs, has a Save to dataset step."""
    for node in blueprint.nodes:
        if node.kind == "dataset" and node.operation == "append-rows":
            return True
        if isinstance(node, WorkflowNode) and (node.blueprint_id, node.revision) not in seen:
            seen.add((node.blueprint_id, node.revision))
            saved = store.revision(node.blueprint_id, node.revision)
            if saved is not None and _saves_rows(saved.blueprint, store, seen):
                return True
    return False


class RunnerUnavailable(RuntimeError):
    pass


@dataclass
class _Job:
    run: RunSummary
    snapshot: RunSnapshot
    graph: Graph
    steps: dict[str, Step]
    tool_engine: BaseEngine | None = None
    stop: Event = field(default_factory=Event)
    step_started: float | None = None
    has_turn: bool = False  # A triggered run's hold on the runner's turn.


def _finished_step(step: Step, status: StepStatus, at, duration: float | None,
                   issue: Issue | None = None) -> Step:
    return step.model_copy(update={"status": status, "finished_at": at,
                                   "duration_ms": duration, "error": issue})


def _terminal_steps(steps, status, at, issue=None, elapsed=None):
    changed = []
    for step in steps:
        if step.status == "pending":
            changed.append(_finished_step(step, "skipped", at, None))
        elif step.status == "running":
            duration = elapsed if elapsed is not None else max(0, (at - step.started_at).total_seconds() * 1000)
            step_issue = issue.model_copy(update={"node_id": step.node_id}) if issue else None
            changed.append(_finished_step(step, status, at, duration, step_issue))
    return changed


class BlueprintRunner:
    def __init__(self, store: BlueprintStore, resolver: BindingResolver):
        self.store = store
        self.resolver = resolver
        self.broker = ToolBroker(store.path)
        self._lock = RLock()
        self._jobs: dict[str, _Job] = {}
        self._closing = False
        self._working = 0
        self._recover()
        self._executor = ThreadPoolExecutor(max_workers=1, thread_name_prefix="blueprint")
        # Triggered runs get their own workers: one that waits hours for a person must not hold up the runs
        # a person starts, nor the other triggered runs. Whoever has the turn works; a run that waits for an
        # approval gives it up, so triggered runs still work one at a time.
        self._triggered = ThreadPoolExecutor(max_workers=_MAX_TRIGGERED, thread_name_prefix="blueprint-trigger")
        self._turn = Lock()
        self.scheduler = Scheduler(self)
        self._evaluations: dict[str, Event] = {}
        self.store.interrupt_evaluations()

    def evaluate(self, revision: Revision, cases) -> EvaluationReport:
        """Queue an evaluation of a revision over labeled cases on the run worker (so it shares the GPU queue
        with runs) and return its report, which fills in as cases finish."""
        from backend.blueprints.children import _asks_for_approval
        from backend.blueprints import evaluate as ev

        ev.check_cases(revision.blueprint, cases)
        if not cases:
            raise Problems([Issue(code="invalid_case", path="cases", message="Add at least one case")])
        if _asks_for_approval(revision.blueprint, self.store, set()):
            raise Problems([Issue(code="child_contract", message=(
                f"'{revision.blueprint.name}' reads or writes files or runs tools, which would ask for approval "
                "once per case. Evaluate the part without those steps."))])
        if _saves_rows(revision.blueprint, self.store, set()):
            raise Problems([Issue(code="child_contract", message=(
                f"'{revision.blueprint.name}' saves rows to a Training dataset, which an evaluation would do once "
                "per case. Evaluate the part without Save to dataset."))])
        graph = graph_for(revision.blueprint)
        bindings = self.resolver.resolve(graph)
        children = resolve_children(graph, self.store, self.resolver, path=(revision.id,))
        check_children_size(children)
        check_runtime(graph, bindings)
        for child_graph, child_bindings in child_graphs(children):
            check_runtime(child_graph, child_bindings)
        snapshot = ChildSnapshot(blueprint_id=revision.id, revision=revision.revision, blueprint=revision.blueprint,
                                 bindings=bindings, children=children)
        report = ev.EvaluationReport(id=uuid4().hex, blueprint_id=revision.id, revision=revision.revision,
                                     name=revision.blueprint.name, created_at=now(), total=len(cases))
        stop = Event()
        with self._lock:
            if self._closing:
                raise RunnerUnavailable("The Blueprint runner is shutting down")
            self._save_report(report, first=True)
            self._evaluations[report.id] = stop
            self._executor.submit(self._evaluate, report, snapshot, list(cases), stop)
        return report

    def cancel_evaluation(self, evaluation_id: str) -> bool:
        with self._lock:
            stop = self._evaluations.get(evaluation_id)
            if stop is not None:
                stop.set()
            return stop is not None

    def _save_report(self, report, *, first: bool = False) -> None:
        self.store.put_evaluation(report.id, report.blueprint_id, report.revision, report.created_at.isoformat(),
                                  report.model_dump_json(), only_existing=not first)

    def _evaluate(self, report, snapshot: ChildSnapshot, cases, stop: Event) -> None:
        from backend.blueprints import evaluate as ev

        session = BlueprintSession()
        default = Path(app_home()).absolute() / "tool-workspace"

        def refuse(_node_id, _proposal, **_options):
            raise ValueError("Evaluations never ask for approval")

        try:
            for case in cases:
                if stop.is_set() or self._closing:
                    report.status = "cancelled"
                    break
                ctx = ExecutionContext(request=RunRequest(mode="local", working_directory=str(default)),
                                       bindings=snapshot.bindings, children=snapshot.children, session=session,
                                       stop=stop, approve=refuse, datasets=None, clock=now())
                try:
                    outputs, _steps = run_subgraph(snapshot, case.inputs, ctx, owner="evaluation")
                    result = ev.score(case, outputs)
                except Problems as exc:
                    issue = exc.issues[0]
                    where = (issue.path or "").removeprefix("child:")
                    result = ev.CaseResult(id=case.id, passed=False,
                                           error=f"{where}: {issue.message}" if where else issue.message, fields=[
                        ev.FieldResult(path=".".join(parts), expected=value, passed=False)
                        for output_id, expected in case.expected.items()
                        for parts, value in ev.leaves(expected, (output_id,))])
                if stop.is_set():
                    report.status = "cancelled"
                    break
                ev.add(report, result)
                self._save_report(report)
            else:
                report.status = "finished"
        except Exception as exc:
            logger.exception("Blueprint evaluation failed (%s)", report.id)
            report.status, report.error = "failed", str(exc) or "The evaluation failed"
        finally:
            session.close()
            report.finished_at = now()
            self._save_report(report)
            with self._lock:
                self._evaluations.pop(report.id, None)

    def is_active(self, run_id: str) -> bool:
        with self._lock:
            return run_id in self._jobs

    def start_triggered(self, trigger, request: RunRequest) -> RunSummary:
        """A trigger's run of the blueprint's latest revision, carrying its standing approvals."""
        revision = self.store.revision(trigger.blueprint_id)
        if revision is None:
            raise ValueError("The blueprint no longer exists")
        graph = graph_for(revision.blueprint)
        validate_request(graph, request)
        return self._start(revision, request, graph, surface="blueprints", trigger=trigger)

    def _recover(self) -> None:
        for run, steps in self.store.interrupted():
            active = next((s.node_id for s in steps if s.status == "running"), None)
            issue = Issue(code="interrupted", node_id=active, message="Backend stopped before the run finished")
            at = now()
            terminal = run.model_copy(update={"status": "failed", "finished_at": at, "error": issue})
            self.store.transition(terminal, _terminal_steps(steps, "failed", at, issue), run_event=True)

    def validate(self, blueprint: Blueprint) -> None:
        self.resolver.resolve(graph_for(blueprint))

    def capabilities(self, blueprint: Blueprint) -> dict:
        graph = graph_for(blueprint)
        runtime = check_runtime(graph, self.resolver.resolve(graph))
        engine = self._tool_engine(graph)
        if engine is not None:
            runtime["pi"] = {"engine": engine.name, "model": engine.model_ref}
        return runtime

    @staticmethod
    def _check_tool_inputs(graph: Graph) -> None:
        for node in graph.nodes.values():
            if not isinstance(node, ToolNode) or node.operation not in ("approval", "agent"):
                continue
            kind = node.inputs["value"].type
            if node.operation == "approval" and kind != "object":
                raise Problems([Issue(code="invalid_tool_input", node_id=node.id,
                                      message="A local approval node requires an object input")])
            if node.operation == "agent" and kind not in ("string", "array"):
                raise Problems([Issue(code="invalid_tool_input", node_id=node.id,
                                      message="A Pi agent node requires text or chat messages")])

    @classmethod
    def _tool_engine(cls, graph: Graph) -> BaseEngine | None:
        cls._check_tool_inputs(graph)
        agent = next((n for n in graph.nodes.values() if isinstance(n, ToolNode) and n.operation == "agent"), None)
        if agent is None:
            return None
        try:
            return pi_bridge.loaded_engine()
        except (ValueError, OSError, RuntimeError) as exc:
            raise Problems([Issue(code="pi_unavailable", node_id=agent.id, message=str(exc))]) from exc

    def start(self, revision: Revision, request: RunRequest, *, surface: RunSurface = "blueprints",
              tool_chat: bool = False) -> RunSummary:
        graph = graph_for(revision.blueprint, allow_agent=tool_chat)
        validate_request(graph, request)
        return self._start(revision, request, graph, surface=surface, tool_chat=tool_chat)

    def test_node(self, blueprint_id: str, revision: int, test: NodeTestRequest) -> RunSummary:
        node = test.node
        graph = node_test_graph(node)
        inputs = test.inputs
        if node.kind == "input":
            validate_ports(inputs, node.outputs, node.id, "inputs")
            request = RunRequest(mode="local", inputs={node.id: inputs["value"]})
            inputs = {}
        else:
            validate_ports(inputs, node.inputs, node.id, "inputs")
            request = RunRequest(mode="local")
        snapshot = Revision(id=blueprint_id, revision=revision, updated_at=now(),
                            blueprint=Blueprint(version=1, name=test.name, nodes=[node]))
        return self._start(snapshot, request, graph, surface="blueprints", test_inputs=inputs)

    def _start(self, revision, request, graph, *, surface, test_inputs=None, tool_chat=False,
               trigger=None) -> RunSummary:
        bindings = self.resolver.resolve(graph)
        tool_engine, tool_model = None, None
        children = {}
        if request.mode == "local":
            children = resolve_children(graph, self.store, self.resolver, path=(revision.id,))
            check_children_size(children)
            check_runtime(graph, bindings)
            for child_graph, child_bindings in child_graphs(children):
                check_runtime(child_graph, child_bindings)
                self._check_tool_inputs(child_graph)
            tool_engine = self._tool_engine(graph)
            if any(isinstance(n, (ToolNode, FilesNode, TrainingNode)) for n in graph.nodes.values()) or children:
                try:
                    path = request.working_directory
                    if path is None:
                        path = str(self.project_folder(revision.id))
                    directory = resolve_directory(path)
                except (ValueError, OSError, RuntimeError) as exc:
                    raise Problems([Issue(code="invalid_working_directory", message=str(exc))]) from exc
                request = request.model_copy(update={"working_directory": str(directory)})
                if tool_engine is not None:
                    tool_model = {"engine": tool_engine.name, "model": tool_engine.model_ref}
        snapshot = RunSnapshot(blueprint=revision.blueprint, bindings=bindings, request=request,
                               tool_model=tool_model, test_inputs=test_inputs, children=children, clock=now(),
                               trigger_id=trigger.blueprint_id if trigger else None,
                               standing=trigger.standing if trigger else [])
        run = RunSummary(id=uuid4().hex, blueprint_id=revision.id, revision=revision.revision,
                         name=revision.blueprint.name, mode=request.mode, surface=surface, created_at=now(),
                         test_node=graph.order[0] if test_inputs is not None else None, tool_chat=tool_chat)
        job = _Job(run, snapshot, graph, {node: Step(node_id=node) for node in graph.order},
                   tool_engine=tool_engine)
        with self._lock:
            if self._closing:
                raise RunnerUnavailable("The Blueprint runner is shutting down")
            alike = sum((job.snapshot.trigger_id is None) == (trigger is None) for job in self._jobs.values())
            if alike >= (_MAX_ACTIVE if trigger is None else _MAX_TRIGGERED):
                raise RunnerUnavailable("The Blueprint run queue is full")
            self.store.create_run(run, snapshot, list(job.steps.values()))
            self._jobs[run.id] = job
            (self._triggered if trigger is not None else self._executor).submit(self._work, job)
        return run

    def project_folder(self, blueprint_id: str) -> Path:
        """Where a run without a chosen folder works: its project's folder. Runs in the built-in projects
        (My workflows, Examples) keep the tool workspace, created when missing, exactly as before projects
        existed: the seeded examples name paths such as examples/inbox from there. Any other project's folder
        must still exist, so a moved folder is never silently recreated."""
        workspace = Path(app_home()).absolute() / "tool-workspace"
        project_id = self.store.project_of(blueprint_id)
        project = self.store.project(project_id) if project_id else None
        if project is None or project["builtin"] is not None:
            workspace.mkdir(exist_ok=True)
            return workspace
        folder = Path(project["folder"])
        if not folder.is_dir():
            raise ProjectFolderMissing(f"The project folder {folder} is missing. Locate it in Blueprints.")
        return folder

    def unsaved(self, run_id: str) -> RunSummary | None:
        """A run that has finished but whose end could not be written yet."""
        with self._lock:
            job = self._jobs.get(run_id)
            return job.run if job is not None and job.run.finished_at is not None else None

    def has_active(self) -> bool:
        with self._lock:
            return bool(self._working) or bool(self._jobs) or bool(self._evaluations)

    def cancel(self, run_id: str) -> RunSummary | None:
        with self._lock:
            job = self._jobs.get(run_id)
            if job is None:
                return self.store.summary(run_id)
            if job.run.finished_at is not None:  # Finished, and still waiting to be saved.
                return job.run
            job.stop.set()
            self._finish(job, "cancelled")
            return job.run

    def request_stop(self) -> None:
        with self._lock:
            self._closing = True
            for job in self._jobs.values():
                job.stop.set()
            for stop in self._evaluations.values():
                stop.set()

    def shutdown(self) -> None:
        self.scheduler.stop()
        self.request_stop()
        self._executor.shutdown(wait=True)
        self._triggered.shutdown(wait=True)

    def _can_continue(self, job: _Job) -> bool:
        if job.run.finished_at is not None:
            return False
        if job.stop.is_set():
            self._finish(job, "cancelled")
            return False
        return True

    def _set_step(self, job: _Job, step: Step) -> None:
        self.store.transition(job.run, [step])
        job.steps[step.node_id] = step

    def _finish(self, job: _Job, status: RunStatus, issue: Issue | None = None,
                *, last_step: Step | None = None, results_json: str | None = None) -> None:
        at = now()
        changed = [last_step] if last_step is not None else []
        remaining = (step for step in job.steps.values() if last_step is None or step.node_id != last_step.node_id)
        elapsed = (monotonic() - job.step_started) * 1000 if job.step_started is not None else None
        changed.extend(_terminal_steps(remaining, status, at, issue, elapsed))
        job.run = job.run.model_copy(update={"status": status, "finished_at": at, "error": issue})
        self._save(job.run, changed, results_json)

    def _save(self, run: RunSummary, steps: list[Step], results_json: str | None, retrying: bool = False) -> None:
        """Record a finished run. If storage fails, keep the job and try again until it works."""
        try:
            self.store.transition(run, steps, run_event=True, results_json=results_json)
        except (sqlite3.Error, OSError) as exc:
            if not retrying:
                logger.warning("Could not save the end of run %s; retrying: %s", run.id, exc)
            if not self._closing:  # Otherwise the next start marks it interrupted.
                retry = Timer(SAVE_RETRY_SECONDS, self._retry_save, (run, steps, results_json))
                retry.daemon = True
                retry.start()
            return
        self._jobs.pop(run.id, None)

    def _retry_save(self, run: RunSummary, steps: list[Step], results_json: str | None) -> None:
        with self._lock:
            if run.id in self._jobs and not self._closing:
                self._save(run, steps, results_json, retrying=True)

    def _take_turn(self, job: _Job) -> None:
        """Wait until no other triggered run is working. A stopped run leaves without the turn."""
        while not job.stop.is_set():
            if self._turn.acquire(timeout=0.15):
                job.has_turn = True
                return

    def _give_turn(self, job: _Job) -> None:
        if job.has_turn:
            job.has_turn = False
            self._turn.release()

    @contextmanager
    def _waiting(self, job: _Job, session: BlueprintSession | None):
        """While a triggered run waits for a person: free its model, which loads again when needed, and let
        the other triggered runs work."""
        if session is not None:
            session.close()
        self._give_turn(job)
        try:
            yield
        finally:
            self._take_turn(job)

    def _work(self, job: _Job) -> None:
        session = BlueprintSession() if job.run.mode == "local" else None
        with self._lock:
            self._working += 1
        try:
            if job.snapshot.trigger_id is not None:
                self._take_turn(job)
            self._run_graph(job, session)
        except sqlite3.Error as exc:
            logger.warning("Run %s stopped because storage failed: %s", job.run.id, exc)
            with self._lock:
                if self._can_continue(job):
                    self._finish(job, "failed", storage_issue(exc))
        except Exception:
            logger.exception("Unexpected Blueprint run failure (%s)", job.run.id)
            with self._lock:
                if self._can_continue(job):
                    self._finish(job, "failed", Issue(code="internal_error", message="Blueprint executor failed"))
        finally:
            try:
                if session is not None:
                    session.close()
            finally:
                self._give_turn(job)
                with self._lock:
                    self._working -= 1

    def _progress(self, job: _Job, step: Step):
        """Publish a For each step's progress, at most every 250 ms and always for the last item."""
        last = [0.0]

        def publish(done: int, total: int) -> None:
            at = monotonic()
            if done < total and at - last[0] < 0.25:
                return
            last[0] = at
            with self._lock:
                if job.stop.is_set() or job.run.status != "running":
                    return
                current = job.steps[step.node_id]
                self._set_step(job, current.model_copy(update={"progress": {"done": done, "total": total}}))
        return publish

    def _run_graph(self, job: _Job, session: BlueprintSession | None) -> None:
        with self._lock:
            if not self._can_continue(job):
                return
            running = job.run.model_copy(update={"status": "running", "started_at": now()})
            self.store.transition(running, [], run_event=True)
            job.run = running
        results = {}
        directory = job.snapshot.request.working_directory
        ctx = ExecutionContext(
            request=job.snapshot.request, bindings=job.snapshot.bindings, children=job.snapshot.children,
            session=session, stop=job.stop, tool_engine=job.tool_engine,
            clock=job.snapshot.clock or now(),
            datasets=self.resolver.datasets,
            approve=lambda node_id, proposal, **options: self.broker.perform(
                job.run.id, node_id, proposal, Path(directory), job.stop, standing=job.snapshot.standing,
                ttl=UNATTENDED_APPROVAL_S if job.snapshot.trigger_id else None,
                waiting=(lambda: self._waiting(job, session)) if job.snapshot.trigger_id else nullcontext, **options),
            reject=lambda node_id, kind, action, reason: self.broker.reject(job.run.id, node_id, kind, action, reason))
        for index, node_id in enumerate(job.graph.order):
            node = job.graph.nodes[node_id]
            inputs = job.snapshot.test_inputs if job.run.test_node else step_inputs(
                job.graph, node_id, {step_id: step.outputs for step_id, step in job.steps.items()})
            if inputs is None:
                # Not on the path taken: skipped, with no outputs, so later steps on that path skip too.
                with self._lock:
                    if not self._can_continue(job):
                        return
                    skipped = job.steps[node_id].model_copy(update={"status": "skipped", "finished_at": now()})
                    if index + 1 == len(job.graph.order):
                        self._finish(job, "passed", last_step=skipped, results_json=_json(results))
                        return
                    self._set_step(job, skipped)
                continue
            with self._lock:
                if not self._can_continue(job):
                    return
                job.step_started = monotonic()
                step = job.steps[node_id].model_copy(update={"status": "running", "started_at": now()})
                self._set_step(job, step)
            issue = None
            try:
                ctx.count(inputs, node_id, "inputs")
                display_inputs = inputs if node.kind != "input" else {"value": job.snapshot.request.inputs[node.id]}
                step = step.model_copy(update={"inputs": display_inputs})
                validate_ports(inputs, {key: node.inputs[key] for key in inputs}
                               if isinstance(node, FlowNode) else node.inputs, node_id, "inputs")
                if isinstance(node, WorkflowNode):
                    try:
                        if node.operation == "for-each":
                            ctx.progress = self._progress(job, step)
                            try:
                                outputs, items, children = run_for_each(node, inputs, ctx)
                            finally:
                                ctx.progress = lambda done, total: None
                            step = job.steps[node_id].model_copy(update={
                                "inputs": display_inputs, "items": items, "children": children or None})
                        else:
                            outputs, children = run_workflow(node, inputs, ctx)
                            step = step.model_copy(update={"children": children})
                        validate_outputs(node, outputs, node_id)
                    except Problems as exc:
                        # A Workflow step with a failure path takes it, keeping the child trace.
                        outputs = failure_outputs(node, inputs, exc.issues[0])
                        if outputs is None:
                            raise
                        step = job.steps[node_id].model_copy(update={
                            "inputs": display_inputs, "children": exc.steps or None,
                            "items": getattr(exc, "items", None), "diverted": exc.issues[0]})
                else:
                    done = run_step(node, inputs, ctx)
                    outputs = done.outputs
                    step = step.model_copy(update={"attempts": done.attempts or None, "diverted": done.diverted})
                if job.stop.is_set():
                    with self._lock:
                        self._can_continue(job)
                    return
                ctx.count(outputs, node_id, "outputs")
                step = step.model_copy(update={"outputs": outputs})
                if job.run.test_node:
                    results[node_id] = outputs
                elif node.kind == "output":
                    results[node_id] = outputs["value"]
                last = index + 1 == len(job.graph.order)
                results_json = _json(results) if last else None
            except Problems as exc:
                issue = exc.issues[0]
                if getattr(exc, "attempts", None):
                    step = step.model_copy(update={"attempts": exc.attempts})
                if getattr(exc, "outputs", None):
                    step = step.model_copy(update={"outputs": exc.outputs})
                if isinstance(node, WorkflowNode):
                    # Keep the progress the step reached, its item summaries and the failed child steps.
                    step = job.steps[node_id].model_copy(update={
                        "inputs": step.inputs, "children": exc.steps or None,
                        "items": getattr(exc, "items", None)})
            except ValueError as exc:
                issue = Issue(code="operation_failed", node_id=node_id, message=str(exc))

            with self._lock:
                if not self._can_continue(job):
                    return
                elapsed = (monotonic() - job.step_started) * 1000
                step = _finished_step(step, "failed" if issue else "passed", now(), elapsed, issue)
                if issue:
                    self._finish(job, "failed", issue, last_step=step)
                    return
                if last:
                    self._finish(job, "passed", last_step=step, results_json=results_json)
                    return
                self._set_step(job, step)
                job.step_started = None

"""One-use approval records for the Blueprint and chat run worker."""

from __future__ import annotations

from collections import OrderedDict
from dataclasses import dataclass, replace
from datetime import datetime, timedelta, timezone
import hashlib
import json
from pathlib import Path
from threading import Condition, Event
from time import monotonic
from typing import Annotated, Callable, Literal
from uuid import uuid4

from pydantic import BaseModel, ConfigDict, StringConstraints

from backend.database import connection
from backend.tooling import actions


SCHEMA = """
CREATE TABLE IF NOT EXISTS tool_approvals (
    id TEXT PRIMARY KEY,
    run_id TEXT NOT NULL,
    audit TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS tool_approvals_by_run ON tool_approvals (run_id);
"""

_ACTIVE = ("pending", "approved", "executing")
MAX_REJECTED_RUNS = 50
MAX_OUTPUT_RUNS = 50
ApprovalStatus = Literal["pending", "approved", "executing", "completed", "failed",
                         "denied", "expired", "cancelled", "interrupted", "rejected"]
ApprovalDecision = Literal["approve_once", "deny"]
# "append_instead" approves a replacement as an addition to the end. It is recorded as approved once
# with ``appended`` set, which earlier versions can still read.
RequestedDecision = Literal["approve_once", "deny", "append_instead"]


class Decision(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True)
    decision: RequestedDecision
    fingerprint: Annotated[str, StringConstraints(pattern=r"^[a-f0-9]{64}$")]


class Approval(BaseModel):
    id: str
    run_id: str
    node_id: str
    kind: Literal["open", "read", "command", "write", "unknown"]
    fingerprint: str
    status: ApprovalStatus = "pending"
    created_at: datetime
    expires_at: datetime
    updated_at: datetime | None = None
    decision: ApprovalDecision | None = None
    decided_at: datetime | None = None
    appended: bool | None = None
    outcome: str | None = None
    action: dict | None = None
    output: str | None = None
    exit_code: int | None = None


class ApprovalConflict(ValueError):
    pass


@dataclass(frozen=True)
class _Pending:
    action: actions.PreparedAction
    deadline: float


def _now() -> datetime:
    return datetime.now(timezone.utc)


def _records(conn, run_id) -> list[Approval]:
    return [Approval.model_validate_json(row["audit"]) for row in conn.execute(
        "SELECT audit FROM tool_approvals WHERE run_id = ? ORDER BY rowid", (run_id,)
    )]


def _write(conn, audit) -> None:
    audit.updated_at = _now()
    payload = audit.model_dump_json(exclude={"action", "output", "exit_code"}, exclude_none=True)
    conn.execute("INSERT INTO tool_approvals VALUES (?, ?, ?) ON CONFLICT(id) DO UPDATE SET audit = excluded.audit",
                 (audit.id, audit.run_id, payload))
    conn.execute("INSERT INTO events (run_id, kind, payload) VALUES (?, 'approval', ?)", (audit.run_id, payload))


def close_approvals(conn, run_id: str, interrupted: bool, unsaved: bool = False) -> None:
    """Settle open approvals in the same transaction as the terminal run event.

    ``unsaved``: storage failed, so an action that was executing may well have run.
    """
    for item in _records(conn, run_id):
        if item.status not in _ACTIVE:
            continue
        if unsaved and item.status == "executing":
            status, outcome = "interrupted", "result_not_saved"
        elif interrupted:
            status, outcome = "interrupted", "backend_interrupted"
        else:
            status, outcome = "cancelled", "run_ended"
        _write(conn, item.model_copy(update={"status": status, "outcome": outcome}))


class ToolBroker:
    def __init__(self, db: str, *, ttl: float = 90):
        self.db = db
        self.ttl = ttl
        self._condition = Condition()
        self._pending: dict[str, _Pending] = {}
        # Refused attempts are shown to the user but never stored: no database row, no event.
        self._rejected: OrderedDict[str, list[Approval]] = OrderedDict()
        # What commands and reads produced, by run and approval. Kept for the user, never stored.
        self._outputs: OrderedDict[str, dict[str, tuple[str, int | None]]] = OrderedDict()

    def reject(self, run_id: str, node_id: str, kind: str, action: dict, reason: str) -> None:
        """Remember an attempt that was refused before it could be offered for approval."""
        created = _now()
        item = Approval(id=uuid4().hex, run_id=run_id, node_id=node_id, kind=kind, fingerprint="",
                        status="rejected", created_at=created, expires_at=created, outcome=reason,
                        action=action)
        with self._condition:
            self._rejected.setdefault(run_id, []).append(item)
            self._rejected.move_to_end(run_id)
            while len(self._rejected) > MAX_REJECTED_RUNS:
                self._rejected.popitem(last=False)

    def _keep_output(self, run_id: str, approval_id: str, output: str, exit_code: int | None) -> None:
        with self._condition:
            self._outputs.setdefault(run_id, {})[approval_id] = (output, exit_code)
            self._outputs.move_to_end(run_id)
            while len(self._outputs) > MAX_OUTPUT_RUNS:
                self._outputs.popitem(last=False)

    def list(self, run_id: str) -> list[Approval]:
        with self._condition, connection(self.db) as conn:
            result = _records(conn, run_id)
            for item in result:
                pending = self._pending.get(item.id)
                if item.status == "pending" and pending is not None:
                    item.action = pending.action.display()
                elif item.status not in _ACTIVE and item.id in self._outputs.get(run_id, {}):
                    item.output, item.exit_code = self._outputs[run_id][item.id]
            return sorted([*result, *self._rejected.get(run_id, [])], key=lambda item: item.created_at)

    @staticmethod
    def _read(conn, run_id, approval_id) -> Approval | None:
        row = conn.execute("SELECT audit FROM tool_approvals WHERE id = ? AND run_id = ?",
                           (approval_id, run_id)).fetchone()
        return Approval.model_validate_json(row["audit"]) if row is not None else None

    def decide(self, run_id: str, approval_id: str, decision: Decision) -> Approval | None:
        with self._condition, connection(self.db) as conn:
            conn.execute("BEGIN IMMEDIATE")
            item = self._read(conn, run_id, approval_id)
            if item is None:
                return None
            pending = self._pending.get(item.id)
            if item.status != "pending" or pending is None or pending.deadline <= monotonic():
                raise ApprovalConflict("This approval is no longer pending")
            if item.fingerprint != decision.fingerprint:
                raise ApprovalConflict("The approved action fingerprint does not match")
            if decision.decision == "append_instead":
                if not pending.action.can_append:
                    raise ApprovalConflict("This action cannot be turned into an addition")
                item.appended = True
            item.status = "denied" if decision.decision == "deny" else "approved"
            item.decision = "deny" if decision.decision == "deny" else "approve_once"
            item.decided_at = _now()
            _write(conn, item)
            self._condition.notify_all()
            return item

    def perform(self, run_id: str, node_id: str, proposal, directory: Path, stop: Event,
                *, alive: Callable[[], bool] | None = None) -> dict:
        """Only a worker that owns a resolved proposal may claim and execute it.

        ``alive`` reports whether whoever asked for the action can still use its result.
        """
        try:
            action = actions.prepare(proposal, directory)
        except actions.Rejected as exc:
            self.reject(run_id, node_id, *actions.describe(proposal), exc.reason)
            raise
        identifier = uuid4().hex
        data = json.dumps([run_id, node_id, identifier, action.display(),
                           [path.identity for path in action.paths]], ensure_ascii=True, sort_keys=True)
        created = _now()
        item = Approval(id=identifier, run_id=run_id, node_id=node_id, kind=action.action,
                        fingerprint=hashlib.sha256(data.encode()).hexdigest(), created_at=created,
                        expires_at=created + timedelta(seconds=self.ttl))
        pending = _Pending(action, monotonic() + self.ttl)
        with self._condition:
            with connection(self.db) as conn:
                conn.execute("BEGIN IMMEDIATE")
                run = conn.execute("SELECT status FROM runs WHERE id = ?", (run_id,)).fetchone()
                if stop.is_set() or run is None or run["status"] != "running":
                    return {"status": "cancelled"}
                _write(conn, item)
            self._pending[item.id] = pending
        try:
            item = self._await_claim(item, pending, stop, alive)
            result = None
            if item.status == "executing":
                try:
                    if item.appended:
                        result = actions.execute(actions.appended(action), stop)
                        if result.output is not None:
                            # The model asked to replace, so it is told what happened instead.
                            result = replace(result, output="The user chose to add the text to the end instead "
                                                            f"of replacing the file. {result.output}")
                    else:
                        result = actions.execute(action, stop)
                    outcome = result.outcome
                except (OSError, ValueError, RuntimeError):
                    outcome = "dispatch_failed"
                # Before the final status: clients refetch the list when that event arrives.
                if result is not None and result.output is not None and action.action in ("command", "read"):
                    self._keep_output(run_id, item.id, result.output, result.exit_code)
                with connection(self.db) as conn:
                    conn.execute("BEGIN IMMEDIATE")
                    current = self._read(conn, item.run_id, item.id)
                    if current.status == "executing":
                        if outcome in ("completed", "dispatched"):
                            current.status = "completed"
                        else:
                            current.status = "cancelled" if outcome == "cancelled" else "failed"
                        current.outcome = outcome
                        _write(conn, current)
                    item = current
            receipt = {"status": item.status, "outcome": item.outcome, "approval_id": item.id}
            if result is not None and result.exit_code is not None:
                receipt["exit_code"] = result.exit_code
            if result is not None and result.output is not None:
                # Returned to the requesting run only; the audit record keeps the outcome code.
                receipt["output"] = result.output
            return receipt
        finally:
            with self._condition:
                self._pending.pop(item.id, None)

    def _await_claim(self, item: Approval, pending: _Pending, stop: Event,
                     alive: Callable[[], bool] | None) -> Approval:
        with self._condition:
            while True:
                with connection(self.db) as conn:
                    conn.execute("BEGIN IMMEDIATE")
                    item = self._read(conn, item.run_id, item.id)
                    if item.status not in ("pending", "approved"):
                        return item
                    if stop.is_set():
                        item.status = "cancelled"
                    elif alive is not None and not alive():
                        # Nothing can use the result, so not even an approved action runs.
                        item.status, item.outcome = "cancelled", "bridge_stopped"
                    elif pending.deadline <= monotonic():
                        item.status = "expired"
                    elif item.status == "approved":
                        item.status = "executing"
                    if item.status != "pending":
                        _write(conn, item)
                        return item
                self._condition.wait(0.15)

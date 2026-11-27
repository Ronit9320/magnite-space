"""Measure a blueprint revision against labeled cases.

Each case runs the revision once through `run_subgraph`, the same code For each uses per item, so a
blueprint that asks for approvals is refused the same way. Every leaf of a case's `expected` value is
compared with the output at that path; the report keeps the pass rate overall and per field, and every
case's differences, with the revision it measured.
"""

from __future__ import annotations

from datetime import datetime
from typing import Annotated, Literal

from pydantic import BaseModel, Field, StringConstraints

from backend.blueprints.schemas import Contract, Issue, NodeId, Problems, Value

MAX_CASES = 200
CaseId = Annotated[str, StringConstraints(min_length=1, max_length=64, strip_whitespace=True)]


class EvalCase(Contract):
    id: CaseId
    inputs: dict[NodeId, Value] = Field(default_factory=dict, max_length=64)
    # Output node id -> the value expected there. Objects are compared field by field.
    expected: dict[NodeId, Value] = Field(min_length=1, max_length=64)


class EvalCases(Contract):
    cases: list[EvalCase] = Field(max_length=MAX_CASES)


class EvaluationStart(Contract):
    revision: Annotated[int, Field(ge=1)] | None = None


class FieldResult(BaseModel):
    path: str
    expected: Value
    actual: Value = None
    passed: bool


class CaseResult(BaseModel):
    id: str
    passed: bool
    error: str | None = None
    fields: list[FieldResult] = Field(default_factory=list)


class FieldScore(BaseModel):
    passed: int = 0
    total: int = 0


class EvaluationReport(BaseModel):
    id: str
    blueprint_id: str
    revision: int
    name: str
    created_at: datetime
    finished_at: datetime | None = None
    status: Literal["running", "finished", "failed", "cancelled"] = "running"
    error: str | None = None
    total: int
    done: int = 0
    passed: int = 0
    fields: dict[str, FieldScore] = Field(default_factory=dict)
    cases: list[CaseResult] = Field(default_factory=list)

    @property
    def pass_rate(self) -> float:
        return self.passed / self.done if self.done else 0.0


_MISSING = object()


def leaves(expected, parts: tuple):
    """(path parts, value) for every value to compare: object fields recursively, anything else as one value.
    Parts stay separate, so a key that contains a dot still finds its field."""
    if isinstance(expected, dict) and expected:
        for key, value in expected.items():
            yield from leaves(value, parts + (key,))
    else:
        yield parts, expected


def at(value, path: list[str]):
    for key in path:
        if not isinstance(value, dict) or key not in value:
            return _MISSING
        value = value[key]
    return value


def same(expected, actual) -> bool:
    """Text is trimmed and case-insensitive; numbers compare by value; booleans only equal booleans."""
    if isinstance(expected, str) and isinstance(actual, str):
        return expected.strip().casefold() == actual.strip().casefold()
    if isinstance(expected, bool) or isinstance(actual, bool):
        return type(expected) is type(actual) and expected == actual
    return expected == actual


def score(case: EvalCase, outputs: dict) -> CaseResult:
    fields = []
    for output_id, expected in case.expected.items():
        for parts, value in leaves(expected, (output_id,)):
            actual = at(outputs[output_id], list(parts[1:])) if output_id in outputs else _MISSING
            fields.append(FieldResult(path=".".join(parts), expected=value,
                                      actual=None if actual is _MISSING else actual,
                                      passed=actual is not _MISSING and same(value, actual)))
    return CaseResult(id=case.id, passed=all(f.passed for f in fields), fields=fields)


def check_cases(blueprint, cases: list[EvalCase]) -> None:
    """Each case must give every Input and expect only Outputs the blueprint has."""
    inputs = {node.id for node in blueprint.nodes if node.kind == "input"}
    outputs = {node.id for node in blueprint.nodes if node.kind == "output"}
    issues = []
    for index, case in enumerate(cases):
        if missing := sorted(inputs - case.inputs.keys()):
            issues.append(Issue(code="invalid_case", path=f"cases[{index}].inputs",
                                message=f"Case '{case.id}' needs a value for " + ", ".join(missing)))
        if extra := sorted(case.inputs.keys() - inputs):
            issues.append(Issue(code="invalid_case", path=f"cases[{index}].inputs",
                                message=f"Case '{case.id}' gives values for unknown Inputs: " + ", ".join(extra)))
        if unknown := sorted(case.expected.keys() - outputs):
            issues.append(Issue(code="invalid_case", path=f"cases[{index}].expected",
                                message=f"Case '{case.id}' expects unknown Outputs: " + ", ".join(unknown)))
    ids = [case.id for case in cases]
    if len(set(ids)) != len(ids):
        issues.append(Issue(code="invalid_case", path="cases", message="Give every case its own id"))
    if issues:
        raise Problems(issues)


def add(report: EvaluationReport, result: CaseResult) -> None:
    report.cases.append(result)
    report.done += 1
    report.passed += result.passed
    for field in result.fields:
        entry = report.fields.setdefault(field.path, FieldScore())
        entry.total += 1
        entry.passed += field.passed

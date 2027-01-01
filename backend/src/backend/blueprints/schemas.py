from __future__ import annotations

from datetime import datetime
from math import isfinite
from typing import Annotated, Literal

from pydantic import (
    AfterValidator, BaseModel, ConfigDict, Field, JsonValue, StringConstraints,
    model_validator,
)

from backend.textcheck import ensure_utf8


def checked_json(value):
    """Validate JSON values read from requests, dataset files, and Parse JSON."""
    stack = [(value, 0)]
    while stack:
        current, depth = stack.pop()
        if depth > 48:
            raise ValueError("JSON values may be nested at most 48 levels")
        if isinstance(current, str):
            ensure_utf8(current, "JSON string")
        elif isinstance(current, float) and not isfinite(current):
            raise ValueError("JSON numbers must be finite")
        elif isinstance(current, list):
            stack.extend((item, depth + 1) for item in current)
        elif isinstance(current, dict):
            for key in current:
                ensure_utf8(key, "JSON key")
            stack.extend((item, depth + 1) for item in current.values())
    return value


Value = Annotated[JsonValue, AfterValidator(checked_json)]
Text = Annotated[str, AfterValidator(checked_json)]
NodeId = Annotated[str, StringConstraints(pattern=r"^[A-Za-z0-9][A-Za-z0-9_-]{0,63}$")]
PortName = Annotated[str, StringConstraints(pattern=r"^[A-Za-z][A-Za-z0-9_-]{0,63}$")]
RegistryId = Annotated[str, StringConstraints(pattern=r"^[A-Za-z0-9][A-Za-z0-9_.:-]{0,255}$")]
Title = Annotated[Text, StringConstraints(strip_whitespace=True, min_length=1, max_length=200)]
SchemaType = Literal["string", "integer", "number", "boolean", "object", "array", "null"]
SQLITE_MAX_INTEGER = 2**63 - 1


class Contract(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, allow_inf_nan=False)


class ValueSchema(Contract):
    """A deliberately bounded subset of JSON Schema."""

    type: SchemaType
    minimum: int | float | None = None
    minLength: Annotated[int, Field(ge=0)] | None = None
    items: ValueSchema | None = None
    properties: dict[Text, ValueSchema] | None = None
    required: list[Text] | None = None
    additionalProperties: bool | None = None

    @model_validator(mode="after")
    def validate_keywords(self):
        keywords = {
            "string": {"minLength"},
            "integer": {"minimum"},
            "number": {"minimum"},
            "array": {"items"},
            "object": {"properties", "required", "additionalProperties"},
        }
        for keyword in self.model_fields_set - {"type"}:
            if keyword not in keywords.get(self.type, set()) or getattr(self, keyword) is None:
                raise ValueError(f"'{keyword}' is invalid for schema type '{self.type}'")
        if self.required is not None:
            if len(set(self.required)) != len(self.required):
                raise ValueError("'required' contains duplicate properties")
            if set(self.required) - (self.properties or {}).keys():
                raise ValueError("'required' must name declared properties")
        return self


Ports = Annotated[dict[PortName, ValueSchema], Field(max_length=16)]


class OnFailure(Contract):
    """What a step does when it fails: retry a model with the error (0–3 times), then stop the run or
    produce its `failed` port so a failure path runs instead."""
    retries: Annotated[int, Field(ge=0, le=3)] = 0
    then: Literal["stop", "fallback"] = "stop"


class Node(Contract):
    id: NodeId
    name: Title | None = None
    inputs: Ports = Field(default_factory=dict)
    outputs: Ports = Field(default_factory=dict)
    on_failure: OnFailure | None = None


class InputNode(Node):
    kind: Literal["input"]
    operation: Literal["input"]
    # file and folder: a path given as text; Test cases and triggers fill it from a picker or a watch.
    input_type: Literal["json", "file", "folder"] = "json"


class InlineRows(Contract):
    source: Literal["inline"]
    rows: list[Value]


class LocalRows(Contract):
    source: Literal["local"]
    dataset_id: RegistryId


class DatasetNode(Node):
    """dataset-rows provides rows; append-rows saves rows to a Training dataset (no approval: the app's own
    storage), choosing an existing dataset by id or one found or created by name."""
    kind: Literal["dataset"]
    operation: Literal["dataset-rows", "append-rows"]
    binding: InlineRows | LocalRows | None = Field(default=None, discriminator="source")
    dataset_id: RegistryId | None = None
    dataset_name: Annotated[Text, Field(min_length=1, max_length=200)] | None = None


class TransformNode(Node):
    kind: Literal["transform"]
    operation: Literal["pass", "parse-json", "field", "first", "count", "format",
                       "order-clause", "order-price", "constant", "build-object",
                       "template", "compare", "choose", "validate", "filter", "sort",
                       "pick", "summarize", "pluck", "split", "join", "extract", "calculate", "merge-objects",
                       "now"]
    parameters: dict[Text, Value] = Field(default_factory=dict)


class ModelBinding(Contract):
    model_id: RegistryId
    adapter_id: RegistryId | None = None


class TrainingNode(Node):
    """Queue a LoRA adapter on a base model from a Training dataset, after approval."""
    kind: Literal["training"]
    operation: Literal["train-lora"]
    binding: ModelBinding
    epochs: Annotated[int, Field(ge=1, le=100)] = 3
    rank: Annotated[int, Field(ge=1, le=512)] = 8
    learning_rate: Annotated[float, Field(gt=0, le=1)] = 2e-4
    adapter_name: Annotated[Text, Field(max_length=200)] = ""


class AdapterNode(Node):
    kind: Literal["adapter"]
    operation: Literal["lora"]
    adapter_id: RegistryId


class GenerationNode(Node):
    binding: ModelBinding
    system_prompt: Annotated[Text, Field(max_length=16000)] = "Return only the requested JSON value."
    response: Literal["json", "text"] = "json"
    max_tokens: Annotated[int, Field(ge=1, le=32768)] = 256
    # Keep JSON answers to the output ports' shape while generating; None means on for JSON replies.
    constrain: bool | None = None


class ModelNode(GenerationNode):
    kind: Literal["model"]
    operation: Literal["generate"]


class ReasoningNode(GenerationNode):
    kind: Literal["reasoning"]
    operation: Literal["reason"]
    max_tokens: Annotated[int, Field(ge=1, le=32768)] = 1024
    max_tokens: Annotated[int, Field(ge=1, le=32768)] = 1024


class OutputNode(Node):
    kind: Literal["output"]
    operation: Literal["output"]


class ToolNode(Node):
    """approval (legacy): a hand-built action object. run-command: a command template filled from inputs,
    run without a shell after approval. open: a file in the working folder or an http(s) address."""
    kind: Literal["tool"]
    operation: Literal["approval", "agent", "run-command", "open"]
    command: Annotated[Text, Field(max_length=4096)] | None = None
    timeout_s: Annotated[int, Field(ge=1, le=600)] = 60
    # Keep going when the command exits non-zero; the receipt carries the exit code.
    allow_failure: bool = False


class KnowledgeNode(Node):
    """Search the local Knowledge collection with the panel's retrieval settings."""
    kind: Literal["knowledge"]
    operation: Literal["search"]
    top_k: Annotated[int, Field(ge=1, le=50)] | None = None
    min_score: Annotated[float, Field(ge=0, le=1)] | None = None
    # Search only these Knowledge documents; None searches the whole library.
    documents: Annotated[list[RegistryId], Field(min_length=1, max_length=64)] | None = None


class FilesNode(Node):
    """Read a folder's files or write one file. Each read or write needs a person's approval."""
    kind: Literal["files"]
    operation: Literal["read-files", "write-file"]
    pattern: Annotated[Text, Field(min_length=1, max_length=256)] = "*"
    max_files: Annotated[int, Field(ge=1, le=1000)] = 200
    format: Literal["text", "json", "csv", "markdown"] = "text"
    overwrite: bool = False
    # When the file exists and overwrite is off, save beside it as "name (2).ext".
    keep_both: bool = False


class WorkflowNode(Node):
    """Run a saved blueprint revision inline, once (run-blueprint) or once per item (for-each)."""
    kind: Literal["workflow"]
    operation: Literal["run-blueprint", "for-each"]
    blueprint_id: Annotated[str, StringConstraints(pattern=r"^[A-Za-z0-9_-]{1,64}$")]
    revision: Annotated[int, Field(ge=1, le=SQLITE_MAX_INTEGER)]
    item_input: NodeId | None = None
    on_error: Literal["stop", "skip"] = "stop"
    max_items: Annotated[int, Field(ge=1, le=1000)] = 200


class FlowNode(Node):
    """Branch sends its value down one of two paths; Merge continues with whichever path ran."""
    kind: Literal["flow"]
    operation: Literal["branch", "merge"]


class AgentNode(Node):
    """Retired Pi Agent node. Graph validation rejects it with a repair message."""
    kind: Literal["agent"]
    operation: Literal["pi-reply"]
    instructions: Annotated[Text, Field(max_length=16000)] = ""


BlueprintNode = Annotated[
    InputNode | DatasetNode | TransformNode | ModelNode | ReasoningNode | OutputNode | ToolNode
    | AdapterNode | KnowledgeNode | AgentNode | FilesNode | WorkflowNode | FlowNode | TrainingNode,
    Field(discriminator="kind"),
]


class PortRef(Contract):
    node: NodeId
    port: PortName


class Edge(Contract):
    source: PortRef
    target: PortRef


class Blueprint(Contract):
    version: Literal[1]
    name: Title
    nodes: list[BlueprintNode] = Field(min_length=1, max_length=64)
    edges: list[Edge] = Field(default_factory=list, max_length=512)

    @model_validator(mode="before")
    @classmethod
    def strict_version(cls, data):
        if isinstance(data, dict) and "version" in data and type(data["version"]) is not int:
            raise ValueError("Blueprint version must be an integer")
        return data


class Revision(BaseModel):
    id: str
    revision: int
    updated_at: datetime
    blueprint: Blueprint


class BlueprintSummary(BaseModel):
    id: str
    revision: int
    updated_at: datetime
    name: str
    project_id: str | None = None


class Issue(BaseModel):
    code: str
    node_id: str | None = None
    path: str | None = None
    message: str


class Problems(ValueError):
    def __init__(self, issues: list[Issue], steps: list | None = None):
        super().__init__(issues[0].message)
        self.issues = issues
        # The finished steps of a child workflow that failed, for the parent step's trace.
        self.steps = steps or []


class ValidationResult(BaseModel):
    valid: bool
    issues: list[Issue]


class Fixture(Contract):
    outputs: dict[PortName, Value] = Field(max_length=16)
    delay_ms: int = Field(default=0, ge=0, le=5000)


RunMode = Literal["fixture", "local"]
RunSurface = Literal["blueprints", "chat"]


class RunRequest(Contract):
    revision: int | None = Field(default=None, ge=1, le=SQLITE_MAX_INTEGER)
    mode: RunMode = "fixture"
    working_directory: Annotated[Text, Field(min_length=1, max_length=4096)] | None = None
    inputs: dict[NodeId, Value] = Field(default_factory=dict, max_length=64)
    fixtures: dict[NodeId, Fixture] = Field(default_factory=dict, max_length=64)


class NodeTestRequest(Contract):
    name: Title
    node: BlueprintNode
    inputs: dict[PortName, Value] = Field(default_factory=dict, max_length=16)


class DatasetSnapshot(BaseModel):
    id: str
    name: str
    sha256: str
    rows: list[Value]


class ModelSnapshot(BaseModel):
    id: str
    ref: str
    # Transformers: the checkpoint folder. GGUF: the .gguf file, run through llama.cpp.
    path: str
    format: Literal["transformers", "gguf"] = "transformers"
    tokenizer: str | None = None
    tokenizer_sha256: str | None = None
    architecture: str | None = None


class AdapterSnapshot(BaseModel):
    id: str
    base_model: str
    path: str
    training_job_id: str
    tokenizer_sha256: str | None = None


class Bindings(BaseModel):
    datasets: dict[str, DatasetSnapshot] = Field(default_factory=dict)
    models: dict[NodeId, ModelSnapshot] = Field(default_factory=dict)
    adapters: dict[NodeId, AdapterSnapshot] = Field(default_factory=dict)
    # Train adapter steps: their base model. Kept apart from models, which the run's session loads.
    training: dict[NodeId, ModelSnapshot] = Field(default_factory=dict)


RunStatus = Literal["queued", "running", "passed", "failed", "cancelled"]
StepStatus = Literal["pending", "running", "passed", "failed", "cancelled", "skipped"]
ACTIVE_RUNS = ("queued", "running")


class RunSummary(BaseModel):
    id: str
    blueprint_id: str
    revision: int
    name: str
    mode: RunMode = "fixture"
    surface: RunSurface = "blueprints"
    status: RunStatus = "queued"
    created_at: datetime
    started_at: datetime | None = None
    finished_at: datetime | None = None
    error: Issue | None = None
    test_node: NodeId | None = None
    tool_chat: bool | None = None


class StepSummary(BaseModel):
    node_id: str
    status: StepStatus = "pending"
    started_at: datetime | None = None
    finished_at: datetime | None = None
    duration_ms: float | None = None
    error: Issue | None = None


class ItemSummary(BaseModel):
    """One item of a For each step."""
    index: int
    status: Literal["passed", "failed", "skipped"]
    duration_ms: float = 0
    error: Issue | None = None


class Step(StepSummary):
    inputs: dict[PortName, Value] = Field(default_factory=dict)
    outputs: dict[PortName, Value] = Field(default_factory=dict)
    # A Workflow step's child steps, in order (for For each, the first failed item's).
    children: list[Step] | None = None
    # On failure: every failed attempt, and the failure that sent the step down its failure path.
    attempts: list[Issue] | None = None
    diverted: Issue | None = None
    # For each: one summary per item, and {"done", "total"} while it runs.
    items: list[ItemSummary] | None = None
    progress: dict[str, int] | None = None


class ChildSnapshot(BaseModel):
    """A child revision a Workflow node runs, frozen with its bindings when the run is queued."""
    blueprint_id: str
    revision: int
    blueprint: Blueprint
    bindings: Bindings
    children: dict[NodeId, ChildSnapshot] = Field(default_factory=dict)


class StandingApproval(BaseModel):
    """An action a trigger's runs may take without a person: read exactly this folder, or write a file whose
    folder is exactly this one. Paths are resolved when the trigger is saved."""
    kind: Literal["read-files", "write"]
    folder: str


class RunSnapshot(BaseModel):
    blueprint: Blueprint
    bindings: Bindings
    request: RunRequest
    tool_model: dict[str, str] | None = None
    test_inputs: dict[PortName, Value] | None = None
    children: dict[NodeId, ChildSnapshot] = Field(default_factory=dict)
    # When the run was queued: Current date reads this, so every step and item sees one time.
    clock: datetime | None = None
    # Set only by a trigger: its id, and the actions approved in advance for its runs.
    trigger_id: str | None = None
    standing: list[StandingApproval] = Field(default_factory=list)


class Run(RunSummary):
    snapshot: RunSnapshot
    steps: list[Step]
    results: dict[NodeId, Value] = Field(default_factory=dict)


# ---- Projects: blueprints grouped with one folder on disk ----

def _not_blank(value: str) -> str:
    if not value:
        raise ValueError("Give the project a name")
    return value


ProjectName = Annotated[Text, StringConstraints(strip_whitespace=True, max_length=80), AfterValidator(_not_blank)]
ProjectDescription = Annotated[Text, StringConstraints(max_length=500)]
ProjectFolder = Annotated[Text, StringConstraints(min_length=1, max_length=4096)]
Tint = Literal["orange", "purple", "blue", "green", "amber", "slate"]


class ProjectSummary(BaseModel):
    id: str
    name: str
    description: str = ""
    tint: Tint
    folder: str
    folder_exists: bool
    builtin: Literal["workflows", "examples"] | None = None
    workflow_count: int
    last_run: RunSummary | None = None
    updated_at: datetime


class Project(ProjectSummary):
    workflows: list[BlueprintSummary]


class ProjectCreate(Contract):
    name: ProjectName
    description: ProjectDescription = ""
    tint: Tint = "orange"
    folder: ProjectFolder | None = None
    template: Literal["ask", "a", "b", "c"] | None = None
    # What the "ask" template searches and answers with.
    documents: Annotated[list[RegistryId], Field(min_length=1, max_length=64)] | None = None
    model_id: RegistryId | None = None

    @model_validator(mode="after")
    def template_choices(self):
        if self.template == "ask":
            if not self.documents:
                raise ValueError("Choose at least one document")
            if self.model_id is None:
                raise ValueError("Choose a model")
        elif self.documents is not None or self.model_id is not None:
            raise ValueError("Only the Ask my documents template takes documents and a model")
        return self


class ProjectPatch(Contract):
    name: ProjectName | None = None
    description: ProjectDescription | None = None
    tint: Tint | None = None
    folder: ProjectFolder | None = None

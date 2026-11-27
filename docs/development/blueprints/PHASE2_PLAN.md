# Blueprint Phase 2 Implementation Plan: control flow and reliability

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans. The owner prefers native execution: implement every task in one session; use a subagent only for the final whole-branch review. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Let a blueprint take one of two paths (Branch), join paths again (Merge), recover from a failed step (On failure: retry with the error, then stop or take a failure path), and keep small models' JSON valid (Constrained JSON), so the triage example can escalate from a small model to Reasoning.

**Architecture:** One new runtime idea, *absent values*: a step's output port may be absent. A step with an input wired from an absent port does not run; it is `skipped` and its outputs are absent too. Branch produces only one of its two outputs; a step whose On failure is "fallback" produces only its `failed` port when it fails; Merge is the one step that runs when some inputs are absent. Retries and the failure path live in one execution helper used by the runner and by child workflows alike. Constrained JSON turns the output port schemas into a grammar (llama.cpp GBNF) or a token filter (Torch).

**Tech Stack:** Python 3.12, FastAPI, Pydantic 2, llama-cpp-python 0.3.35 (`LlamaGrammar.from_json_schema`), Torch/Transformers (`LogitsProcessor`), Qt 6 Widgets (C++20).

**Spec:** `docs/development/blueprints/NODE_ARCHITECTURE.md`, §3 "Phase 2: control flow and reliability", and §2 examples B and C (the Reasoning fallback). Executors read both.

## Global Constraints

- Branch `feature/blueprint-workflow-nodes`. No `Co-Authored-By` lines. Build only with `cmake --build build --target magnite-app_autogen -j 4` then `cmake --build build --target magnite-app -j 4`.
- Backend tests: `PYTHONPATH=backend/src:backend/tests .venv/bin/python -m unittest <module>`; full suite `PYTHONPATH=backend/src .venv/bin/python -m unittest discover -s backend/tests`.
- Storage additive only: new node kind `flow`, optional fields; `DATA_SCHEMA` stays 2. `skipped` is already a `StepStatus`.
- A run passes when every step passed or was skipped. A skipped Output leaves no entry in `results`.
- Branch and Merge are pure: they run in fixture mode as well as local mode.
- `on_failure.retries` is 0–3 and applies only to Model and Reasoning steps; `then` is `stop` (default) or `fallback`. Input, Output, Branch and Merge steps take no On failure setting.
- The failure port is named `failed` and carries `{"error": {"code", "path", "message"}, "inputs": {...}}` (schema `object`). It is not declared in `outputs`; edges from it are allowed only when `on_failure.then == "fallback"`.
- Merge has 2–8 inputs named `a`…`h`, all wired, of one compatible type, and one output `value`.
- New family token `blueprintFamilyFlow()` (dark and light) in `theme.h`, added to both family lists in `Theme::selfCheck()`. Flow nodes use the existing `refresh-cw` icon.
- Every new operation gets a `node-docs.json` entry and joins the live catalog and `checkDetails`; new inspector fields pass the 360 px text-fit checks.

## Review Focus

1. **A Branch inside a For each child**: items that take the false path must still produce a result through Merge, and an item whose Output is skipped must fail that item with a clear message (`no_result`), not crash. Owner: Task 1.
2. **A retry that keeps failing the same way** (the model repeats the bad answer): after `retries` attempts the step stops or takes the failure path; the trace shows every attempt's error. Owner: Task 2.
3. **A failure path whose own step fails**: the run fails at that step; it does not loop back. Owner: Task 2.
4. **Cancelling during a retry**: no further attempt starts. Owner: Task 2.
5. **Constrained JSON with a schema the grammar cannot express** (e.g. `minimum`): generation is still constrained by type and shape; value rules are checked after, and a violation retries like any other. Owner: Task 3.

---

### Task 1: Absent values, Branch and Merge in the runtime

**Files:** Modify `backend/src/backend/blueprints/schemas.py`, `graph.py`, `execute.py`, `runner.py`. Test `backend/tests/test_blueprint_flow.py` (new).

**Interfaces:**
- Produces `FlowNode(Node)`: `kind: "flow"`, `operation: "branch" | "merge"`.
- Branch ports: `condition` (boolean), `value` (any) → `true`, `false` (each compatible with `value`). Merge ports: `a`…`h` (2–8, compatible) → `value`.
- Produces `step_inputs(graph, node_id, outputs: dict[str, dict]) -> dict | None` in `execute.py`: the node's inputs, or `None` when it must be skipped (a wired source port absent; for Merge only when every input is absent, absent ones left out).
- Merge's `_execute` returns the first present input in port order `a`…`h`.
- `validate_ports` for outputs: Branch may produce exactly one of `true`/`false`; every other node all declared outputs (unchanged).
- Runner and `run_subgraph` record a skipped step as `status: "skipped"` with no error, and go on.

- [ ] **Step 1: Failing tests** in `test_blueprint_flow.py` (fixture mode, transforms only):
  - `test_branch_runs_only_the_taken_path`: Input `n` → Compare `n > 10` → Branch(value=n) → true: Template "big {v}" → Output `big`; false: Template "small {v}" → Output `small`. Run with 20: results `{"big": "big 20"}`, the `small` template and Output steps `skipped`; run status `passed`.
  - `test_merge_takes_the_path_that_ran`: the same graph with both templates → Merge(a, b) → Output `label`. 3 → `{"label": "small 3"}`; 30 → `{"label": "big 30"}`.
  - `test_merge_contract`: one input → `invalid_ports`; inputs of incompatible types → `incompatible_ports`.
  - `test_skipped_output_in_a_child_fails_the_item`: a For each child whose only Output is on the false path; an item that takes it fails with code `no_result`.
- [ ] **Step 2: Run** `-m unittest test_blueprint_flow -v` → FAIL.
- [ ] **Step 3: Implement** schema, contracts, `step_inputs`, Merge, Branch output validation, skip recording in `_run_graph` and `run_subgraph`, and `no_result` in `run_subgraph` when an Output node the caller needs was skipped.
- [ ] **Step 4: Run** the module, then the full suite → PASS.
- [ ] **Step 5: Commit** `Add Branch and Merge, with skipped steps for the path not taken`.

### Task 2: On failure: retries with the error, and a failure path

**Files:** Modify `schemas.py` (`OnFailure`, `Node.on_failure`, `Step.attempts`, `Step.diverted`), `graph.py` (edges from `failed`), `runtime.py` (`model_messages(node, inputs, feedback)`, both sessions' `generate(..., feedback=None)`), `execute.py` (`run_step`), `runner.py`. Test `test_blueprint_flow.py`.

**Interfaces:**
- Produces `OnFailure(Contract)`: `retries: int = 0` (0–3), `then: "stop" | "fallback" = "stop"`; `Node.on_failure: OnFailure | None = None`.
- Produces `run_step(node, inputs, ctx) -> StepResult` in `execute.py`, where `StepResult` is a dataclass `outputs: dict`, `attempts: list[Issue]`, `diverted: Issue | None`, `children: list[Step] | None`. It executes, validates outputs, retries Model/Reasoning up to `retries` times passing `feedback` (one user message per earlier failure: `"Your previous answer was rejected: <path>: <message>. Return only the corrected answer."`), checks `ctx.stop` before each attempt, and on final failure either raises (stop) or returns `outputs={"failed": {...}}` with `diverted` set.
- Produces `Step.attempts: list[Issue] | None`, `Step.diverted: Issue | None`.
- Static rules: `retries > 0` on a non-generation node → `invalid_parameters`; `on_failure` on Input/Output/Branch/Merge → `invalid_parameters`; an edge from `failed` needs `then == "fallback"` (else `unknown_port`) and is checked as `object`.

- [ ] **Step 1: Failing tests** (local mode, with `backend.blueprints.runner.BlueprintSession` patched to a scripted session and `BindingResolver.model` and `check_runtime` patched so no checkpoint is needed):
  - `test_retry_feeds_the_error_back`: a local-mode Model with a patched session returning `{"n": "x"}` then `{"n": 3}` for output schema `{"n": integer}` and `retries: 2` → passes; `attempts` has one issue at `outputs.value.n`; the second call's messages end with the rejection text.
  - `test_failure_path_runs_instead_of_stopping`: patched session always wrong, `retries: 1`, `then: fallback`, `failed` → Template "{error}" → Output `rescued`; the normal Output is skipped; run passes; step `diverted` set; `attempts` has 2 issues.
  - `test_failure_path_step_failing_fails_the_run` (Review Focus 3).
  - `test_cancel_stops_retries` (Review Focus 4): cancel during the first attempt → no second call.
  - `test_on_failure_contract`: retries on a Template → `invalid_parameters`; edge from `failed` with `then: stop` → `unknown_port`.
- [ ] **Step 2: Run** → FAIL. **Step 3: Implement.** **Step 4: Run** module and full suite → PASS.
- [ ] **Step 5: Commit** `Add On failure: retry with the error, then stop or take a failure path`.

### Task 3: Constrained JSON

**Files:** Create `backend/src/backend/blueprints/constrain.py`. Modify `schemas.py` (`GenerationNode.constrain: bool | None = None`), `runtime.py`, `inference/engines/llamacpp.py`, `inference/engines/torch.py`. Test `backend/tests/test_blueprint_constrain.py` (new).

**Interfaces:**
- Produces `answer_schema(node) -> dict | None`: the JSON Schema the answer must match (one output → that port's schema; several → an object of the ports, all required), or `None` for `response: "text"` or `constrain is False`. `constrain` defaults to on for JSON replies.
- Produces `JsonPrefix(schema: dict)` with `accepts(text: str) -> bool` (text is a valid prefix of some JSON value matching the schema's types, required keys, items and `additionalProperties: false`; `minimum`/`minLength` are left to validation) and `complete(text) -> bool`.
- llama.cpp: `generate_blueprint(..., schema=None)` passes `grammar=LlamaGrammar.from_json_schema(json.dumps(schema))` to `create_completion`.
- Torch: `generate_blueprint(..., schema=None)` adds a `LogitsProcessor` that, at each step, keeps the highest-scoring of the top 64 tokens whose decoded text keeps `JsonPrefix.accepts` true (and EOS only when `complete`); if none qualifies it leaves scores unchanged. Reasoning constrains only after `</think>`.

- [ ] **Step 1: Failing tests:** `JsonPrefix` accepts `{"queue": "bil`, rejects `{"queue": 3` for a string field, rejects an unknown key when `additionalProperties` is false, `complete` only for a full value with required keys; `answer_schema` for one and for several ports; the llama path passes a grammar (patched `Llama` records `grammar`); the Torch processor masks a token that breaks the prefix (fake tokenizer with a 5-token vocabulary).
- [ ] **Step 2–4:** run → FAIL; implement; run module and full suite → PASS.
- [ ] **Step 5: Commit** `Constrain Model JSON replies to their output schema`.

### Task 4: Flow and On failure in the editor

**Files:** Modify `app/src/panels/blueprintpreview.cpp` (live catalog: `branch` "Branch" / "Send a value down one of two paths."; `merge` "Merge" / "Continue with whichever path ran."; `flow` node type), `app/src/widgets/blueprintstyle.cpp` (`flow` family "Flow" after `transform`, icon `refresh-cw`), `app/src/theme.h`/`theme.cpp` (`blueprintFamilyFlow()`), `blueprintnodefields.cpp` ("If this step fails": Stop / Take the failure path; "Retries": 0–3 for Model and Reasoning; Merge "Add input"), `blueprintbackend.cpp` (`on_failure`, the `failed` pin, `attempts`, `diverted`), `widgets/blueprintitems.cpp` (skipped nodes drawn dimmed), `blueprintpanel.cpp` (trace: "Skipped · not on the path taken", "Passed after N retries", "Took the failure path"), `app/resources/blueprints/node-docs.json`. Tests `blueprint_editor_tests.cpp`, `blueprint_tests.cpp`.

**Interfaces:**
- Editor node fields: `onFailure` ("stop" | "fallback"), `retries` ("0"–"3"). With "fallback", the node gets an output pin `failed` (type `object`, name "Failed") that `apiNode` leaves out of `outputs` and `editorNode` restores.
- Merge's inputs are editable keys limited to `a`…`h` (default `a`, `b`).

- [ ] **Step 1: Editor checks:** the Flow group lists Branch and Merge with the new token; a new Branch has `condition`, `value` → `true`, `false`; choosing "Take the failure path" adds the Failed pin and choosing Stop removes it (asking before dropping its wires, through `portsChanged`); Retries is offered only on Model and Reasoning; a skipped node is drawn with the muted outline; details entries exist for `branch` and `merge`.
- [ ] **Step 2: Live checks:** a Branch graph run from the session: the path not taken shows `skipped` in the trace and on the canvas. A Template → Validate (`minLength` 50, On failure: Take the failure path) → Output graph, with the Validate's `failed` pin wired to a second Output, takes the failure path and its trace reads "Took the failure path".
- [ ] **Step 3: Build (two capped commands); theme, design and live checks.** PASS.
- [ ] **Step 4: Commit** `Show Branch, Merge and On failure in the Blueprint editor`.

### Task 5: Docs and verification

- [ ] **Step 1:** Update `docs/BLUEPRINTS.md` (Branch, Merge, On failure, Constrained JSON, skipped steps), `docs/LOCAL_API.md` (node contracts, `on_failure`, `failed`, `attempts`, `diverted`, `constrain`), `NODE_CATALOG.md`, `NODE_ARCHITECTURE.md` (mark Phase 2 built).
- [ ] **Step 2:** Full suite → OK; build; `--theme-check` → `0 failure(s)`; design check PASS; live check with `MAGNITE_BLUEPRINTS_LIVE_MODEL=Qwen/Qwen3-0.6B` PASS; `--selftest` PASS.
- [ ] **Step 3: Commit** `Document Branch, Merge, On failure and constrained JSON`.

## Dependency order

1 → 2 → 3 → 4 → 5. Task 3 is independent of 1–2 in code but shares `runtime.py` with Task 2, so it runs after.

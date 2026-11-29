# Blueprint Priority 1 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans. The owner prefers native execution: implement every task in one session; use subagents only for other purposes. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make Blueprints able to process every row of a dataset (W4) and every file in a folder (W5) with local GGUF or Transformers models, and apply the five accepted node decisions.

**Architecture:** Two new node kinds. **Workflow** (a new **Workflows** family in the node library) has the operations `run-blueprint` (run a saved revision inline) and `for-each` (run it once per array item). **Files** (in the existing **Tools** family) has `read-files` (folder → text rows) and `write-file` (value → file). Child revisions and their bindings are frozen into the parent run snapshot at admission and executed inline by the same worker and model session, so no nested runs are created. File access goes through the existing approval broker as two new action kinds. Model and Reasoning nodes gain a `gguf` checkpoint format that runs through llama.cpp, behind a session router that keeps one engine loaded at a time.

**Tech Stack:** Python 3.12, FastAPI, Pydantic 2, SQLite (`blueprints.db`), llama-cpp-python 0.3.35, Torch/Transformers/PEFT, Qt 6 Widgets (C++20).

**Spec:** `docs/development/blueprints/NODE_INVENTORY.md` (§4 Priority 1 and §5 Decisions). This plan is Phase 1 of `NODE_ARCHITECTURE.md`, which defines the three anchor examples and every node's architecture. Executors read all three.

**Editor baseline:** the Blueprints editor redesign merged from `dev` (`0a4dbfd`), plus the editor polish and theme base merged in `c05506b`. Its spec, `docs/superpowers/specs/2026-11-25-blueprints-editor-redesign-design.md`, governs every UI step here. Nodes are added instantly from the **node library dock** or the **quick-add menu** with `BlueprintPreview::makeNode` defaults, with no setup dialog. They are finished in the in-place **inspector** (`BlueprintInspector` hosting `BlueprintNodeFields`, `BlueprintBindingFields` and `BlueprintDatasetFields`) and drawn by `NodeItem` on the graphics canvas (`BlueprintView` / `BlueprintScene`).

What that means for new nodes:
- **Editing:** fields emit `edited()`. The inspector emits `nodeChanged(node, portsChanged)`, and `BlueprintPanel::changeNode(node, reconcilePorts)` applies it, asking before a port change drops wires.
- **Old dialogs:** the Configure node, Change binding and Choose dataset dialogs survive only as right-click routes and host the same field widgets, so new fields appear there without extra work.
- **Problems:** a node that still needs something shows the warning mark (`BlueprintScene::warningLines`), and `BlueprintPreview::issues` feeds the top bar's issue count.
- **Running:** **Run** starts from the canvas (`BlueprintPanel::runFromCanvas`). Nodes show run states, a toast reports the result, and the **Test cases** and **Run history** views hold the full trace (`refreshRun`).
- **Details:** the details window explains each operation from `:/blueprints/node-docs.json`. Its footer offers **Add** for a library entry, and **Edit settings** and **Test this node** (`showTest`, a node test in Test cases) for a canvas node.
- **Help text:** the inspector slides in at `BlueprintInspector::panelWidth` (360 px) and calls `setHelpShown(false)`, so it shows no operation descriptions or port notes. A node's explanation lives only in its `node-docs.json` entry (details window) and its one-line catalog description (quick-add row and library dock).
- **Quick-add from a wire:** dropping a wire on empty canvas calls `openForWire`, which lists only entries whose `connectedInput` accepts the wire, each with the input it connects to.
- **Run trace:** each step in Test cases and Run history is a rounded `blueprintStepCard` with a tinted status pill (`statusLabel`, tones ok / err / warn / run / idle) and `blueprintCodeBlock` input/output blocks; Run history rows are `blueprintHistoryRow` cards.
- **Theme base:** the app runs on Fusion, `console.qss` starts with a borderless base layer, fields and buttons have no outline, lines between regions use `@divider` (`Theme::divider()`), and `WheelGuard` stops the wheel changing unfocused fields app-wide. `--ui-check` runs a frame audit (`testing/frameaudit.h`) over every window it shows.

## Global Constraints

- All work on branch `feature/blueprint-workflow-nodes`. Never commit to `dev` or `master`.
- Commit messages carry no `Co-Authored-By` or "Generated with" lines.
- Never run `cmake --build build -j` without a number. Build only as `cmake --build build --target magnite-app_autogen -j 4`, then `cmake --build build --target magnite-app -j 4`.
- Backend tests: `PYTHONPATH=backend/src:backend/tests .venv/bin/python -m unittest <module> -v`; the full suite is `PYTHONPATH=backend/src .venv/bin/python -m unittest discover -s backend/tests`.
- Storage changes are additive only: new node kinds and optional fields in the JSON stored in `blueprints.db`. Do not bump `DATA_SCHEMA` (currently 2) or the SQLite `user_version` (currently 1).
- Removed operations leave the library dock and quick-add only (`legacyOnly`). Graphs that contain them must still load and draw on the canvas; the backend reports a `retired_node` issue where the inventory says so.
- Operation ids are global keys (catalog, `node-docs.json`, saved node templates, `operationId`), so new ones are specific: `read-files`, `write-file`, `run-blueprint`, `for-each`.
- Every new non-legacy operation gets a `node-docs.json` entry (`about`, `example` with input/output labels and values, `tips`, per-port notes keyed `in.<port>` / `out.<port>`), and its id is added to the live-operation list in `checkDetails` (`blueprint_editor_tests.cpp`).
- A new node family needs a colour token with dark and light values in `theme.h`, added to both family lists in `Theme::selfCheck()` (`theme.cpp`), which check validity and contrast.
- New inspector fields pass the existing text-fit checks in the 360 px inspector at Default and Large interface sizes, in dark and light themes, at the compact 1024×680 window. New catalog descriptions fit one quick-add row.
- New widgets follow the theme base: shared `Button`/`ComboBox`/`SpinBox` components, no `setFrameShape` calls, no outlines, `@divider` (never `@surfaceBorder`) for separating lines. The `--ui-check` frame audit must report no platform-drawn frames.
- The new operations join the live catalog in `BlueprintPreview` (as Model, Knowledge and Template did), so they appear in live mode only. The fixture (offline) preview catalog does not change, and the fixture design check must still pass.
- New operations must work through all three entry points: the library dock (grouped by `BlueprintStyle::nodeFamily`), quick-add search, and inspector editing. `legacyOnly` operations are hidden from the dock and quick-add automatically.
- No hex colors in widget code or QSS; use `Theme` tokens. New icons are Lucide SVGs with `stroke="currentColor"`, listed in `app/resources.qrc` and `Theme::selfCheck()`.
- Every external effect (reading or writing a file) requires a per-action approval through `ToolBroker.perform`, exactly like commands, and the person must be able to give it from wherever the run was started: the canvas, Test cases, or Conversation.
- Limits: at most 64 nodes per graph (existing); workflow nesting depth at most 3; `for-each` at most 1,000 items (default 200); `read-files` at most 1,000 files (default 200); written content at most 16 MiB; existing run trace limit 32 MiB.

## Scope note

The inventory says Read files "can return parsed rows" for CSV/JSON. This plan
returns text rows only: JSON parses with the existing **Parse JSON** node, and CSV
parsing moves to the Priority 3 data helpers. Everything else in Priority 1 and
§5 is covered.

## Review Focus

1. **A run started from the canvas reaches an approval.** The canvas shows only node states today, so the approval would expire unseen after 90 seconds. Expected: an approval panel appears on the canvas with the same Approve once / Deny controls as Test cases, and the run continues after a decision. This affects existing Tool nodes too. Owner: Task 7.
2. **A child revision is deleted or edited after the parent was saved.** The parent pins `revision`, so edits do not change it. A deleted blueprint fails admission with a clear `child_unavailable` issue naming the node. Owner: Task 8.
3. **Workflows that call each other in a cycle (A → B → A), or nest deeper than 3 levels.** Admission rejects both with `workflow_cycle` / `workflow_depth` instead of recursing forever. Owner: Task 8.
4. **For each over a child that needs approvals** would ask a person once per item, e.g. 500 dialogs. Admission rejects a `for-each` whose child (at any depth) contains a Tool or Files node, with "Move file and tool steps outside For each". Owner: Task 10.
5. **A folder pattern that matches more files than the limit, or binary files.** Matching more than `max_files` fails before approval and states the count. A binary file (NUL in its first 4 KiB) becomes a row with an empty `text` and `"skipped": "binary"`, not a crash. Owner: Task 5.

GGUF misuse (an adapter on a GGUF node, or Reasoning without a thinking template) is rejected at admission by Task 3's own tests.

---

## File structure

| File | Responsibility | Tasks |
| --- | --- | --- |
| `backend/src/backend/blueprints/schemas.py` | New `WorkflowNode`, `FilesNode`, `ChildSnapshot`; `ModelSnapshot.format`; `RunSnapshot.children`; `Step.children`, `Step.items`, `Step.progress` | 2, 6, 8, 9, 10 |
| `backend/src/backend/blueprints/graph.py` | Port contracts for the new nodes; `allow_agent` flag; fixture-mode rejection | 1, 6, 8 |
| `backend/src/backend/blueprints/bindings.py` | GGUF model resolution | 2 |
| `backend/src/backend/blueprints/runtime.py` | GGUF checks; `LlamaBlueprintSession`; `BlueprintSession` router | 3 |
| `backend/src/backend/blueprints/children.py` (new) | Resolve child revisions into `ChildSnapshot`s (depth, cycles, contracts) | 8 |
| `backend/src/backend/blueprints/execute.py` (new) | `ExecutionContext`, `execute_node`, `run_subgraph`, `run_for_each` | 9, 10 |
| `backend/src/backend/blueprints/runner.py` | Use `execute.py`; admission resolves children; progress events | 1, 8, 9, 10 |
| `backend/src/backend/blueprints/files.py` (new) | `format_content` for the Write file formats | 6 |
| `backend/src/backend/tooling/actions.py` | `ReadFilesAction`, `WriteAction`; `ActionResult.data` | 5 |
| `backend/src/backend/tooling/approvals.py` | New kinds; `data` in the receipt | 5 |
| `backend/src/backend/models/resolution.py` | `gguf_file(path)` shared with the llama.cpp engine | 2 |
| `backend/src/backend/routes/blueprints.py` | Checkpoint list and detail for GGUF | 2 |
| `app/resources/blueprints/node-catalog.json`, `app/src/panels/blueprintpreview.cpp` | Catalog: removals, Workflow and Files operations | 1, 7, 11 |
| `app/src/widgets/blueprintstyle.cpp` | `nodeFamily`, `familyLabel`, `families()`, `familyColor`, `nodeIcon` for `files` and `workflow` | 7, 11 |
| `app/src/theme.h`, `app/src/theme.cpp` | `blueprintFamilyWorkflows()` token and its self-check | 11 |
| `app/resources/blueprints/node-docs.json` | Details-window entries for the four new operations | 7, 11 |
| `app/src/widgets/blueprintview.cpp`, `blueprintitems.cpp` | Item progress on a running For each node | 11 |
| `app/src/panels/blueprintbackend.cpp` | Map new node fields to and from the API; child traces | 7, 11 |
| `app/src/panels/blueprintnodefields.cpp` | Inspector fields: multi-setting operations, Files settings, Workflow blueprint picker and derived ports | 7, 11 |
| `app/src/panels/blueprintbindingfields.cpp` | Checkpoint picker labels and the GGUF adapter state | 4 |
| `app/src/widgets/blueprintitems.cpp` (`previewLine`) | Node face text (checkpoint · adapter, child name · Rev n) | 1, 11 |
| `app/src/panels/blueprintpreview.cpp` (`issues`, `settingError`, `makeNode`) | "Needs a blueprint" issue; new setting checks; multi-setting defaults | 7, 11 |
| `app/src/panels/blueprintpanel.cpp` | `approvalView` labels; the canvas approval panel (`showCanvasRun`); item progress and child steps in the run trace (`refreshRun`) | 7, 11 |
| `app/src/testing/blueprint_editor_tests.cpp` | Library dock, quick-add, inspector and details (`checkDetails`) checks | 1, 7, 11 |
| `app/src/testing/blueprint_tests.cpp` | Live backend checks for each task's UI | 4, 7, 11, 12 |
| `backend/tests/test_blueprint_workflows.py`, `test_blueprint_files.py`, `test_blueprint_gguf.py` (new) | Backend tests per area | 2–10 |

---

### Task 1: Apply the accepted removals

**Files:**
- Modify: `app/resources/blueprints/node-catalog.json` (`pass`, `format`)
- Modify: `app/src/panels/blueprintpreview.cpp` (live types and catalog, ~lines 186–305)
- Modify: `app/src/widgets/blueprintitems.cpp` (`previewLine`)
- Modify: `backend/src/backend/blueprints/graph.py` (`graph_for`), `runner.py` (`start`), `routes/tooling.py`
- Test: `backend/tests/test_blueprints.py`, `app/src/testing/blueprint_editor_tests.cpp`

**Interfaces:**
- Produces: `graph_for(blueprint: Blueprint, *, allow_agent: bool = False) -> Graph`. A ToolNode with `operation == "agent"` adds `Issue(code="retired_node", node_id=..., message="The Blueprint agent step was removed. Use Tool mode in Conversation for agent tasks.")` unless `allow_agent`. `BlueprintRunner.start(..., tool_chat=True)` passes `allow_agent=True`.

- [ ] **Step 1: Write the failing backend test** `test_agent_step_is_retired_outside_tool_chat` in `test_blueprints.py`. It validates a graph with an `agent` Tool node through `POST /blueprints/validate` and asserts `valid` is false, with an issue of code `retired_node` on that node. In the same test, it posts `/inference/tool-runs` with the existing patched `pi_bridge.run` and asserts 202.
- [ ] **Step 2: Run it.** `... -m unittest test_blueprints.BlueprintApiTests.test_agent_step_is_retired_outside_tool_chat -v` → FAIL (`valid` is true).
- [ ] **Step 3: Implement `allow_agent`** in `graph_for`, and thread `tool_chat` through `BlueprintRunner.start` → `graph_for(..., allow_agent=tool_chat)`.
- [ ] **Step 4: Run it, then `test_tool_approvals`.** Both PASS.
- [ ] **Step 5: Editor removals.** Add `"legacyOnly": true` to `pass` and `format` in `node-catalog.json`. In `blueprintpreview.cpp`, set `"legacyOnly", true` on the `lora` operation, and remove `adapterPort` from the `generate`/`reason` input ports (old nodes keep theirs). In `previewLine`, when a node has both `model` and `adapter`, return `"<checkpoint label> · <adapter name>"`.
- [ ] **Step 6: Update the editor checks.** In `blueprint_editor_tests.cpp`, assert that the library dock lists none of "Pass through", "Format as text", "Attach trained LoRA" or "Retired Pi Agent", and that quick-add searches for "pass", "format" and "lora" return no rows. Keep the existing check that an old graph with an Adapter node and a Pass through node opens and draws both. Remove `"lora"` from the live-operation list in `checkDetails`, since it is now legacy. The live linked-adapter acceptance test in `blueprint_tests.cpp` stays.
- [ ] **Step 7: Build and check.** Use the two capped build commands. `./build/magnite-app --theme-check` → `0 failure(s)`. `QT_QPA_PLATFORM=offscreen MAGNITE_BLUEPRINTS_DESIGN_CHECK=1 ./build/magnite-app --ui-check <dir>` → `PASS (0 failures)`.
- [ ] **Step 8: Commit** `Retire Pass through, Format as text, the Adapter node and the agent step`.

### Task 2: Resolve GGUF checkpoints

**Files:**
- Modify: `backend/src/backend/models/resolution.py`, `inference/engines/llamacpp.py` (`_resolve_gguf_path` uses the helper)
- Modify: `backend/src/backend/blueprints/schemas.py` (`ModelSnapshot`), `bindings.py` (`BindingResolver.model`)
- Modify: `backend/src/backend/routes/blueprints.py` (`blueprint_checkpoints`, `blueprint_checkpoint`)
- Test: `backend/tests/test_blueprint_gguf.py` (new)

**Interfaces:**
- Produces: `gguf_file(path: Path) -> Path | None` returns the path if it is a `.gguf` file; for a directory, the smallest `*.gguf` (recursive), skipping names containing `mmproj`; otherwise None.
- Produces: `ModelSnapshot.format: Literal["transformers", "gguf"] = "transformers"`. For GGUF, `path` is the `.gguf` file.
- Produces: `GET /blueprints/checkpoints` items gain `"format"`. `GET /blueprints/checkpoints/{id}` for GGUF returns `{"format": "gguf", "adapters": [], "reasoning": bool, "context_tokens": int}`.

- [ ] **Step 1: Write failing tests.**
  - `test_gguf_file_picks_smallest_and_skips_projectors`: a temp dir with `b.gguf` (10 bytes), `a-mmproj.gguf` (1 byte) and `c.gguf` (20 bytes) returns `b.gguf`.
  - `test_resolver_snapshots_gguf_models`: a registry record whose path holds only a `.gguf` resolves to `format == "gguf"`.
  - `test_resolver_prefers_transformers_weights`: a directory with both kinds of weights resolves to `"transformers"`.
- [ ] **Step 2: Run** `... -m unittest test_blueprint_gguf -v` → FAIL (import error).
- [ ] **Step 3: Implement** `gguf_file` and the `format` field. `BindingResolver.model` tries Transformers weights first, then `gguf_file`, and only then raises "requires a local Transformers or GGUF checkpoint".
- [ ] **Step 4: Implement the checkpoint routes for GGUF.** Read metadata with `llama_cpp.Llama(model_path, vocab_only=True, verbose=False).metadata`. The context length is `<general.architecture>.context_length` (default 2048). `reasoning` is true when `tokenizer.chat_template` contains `enable_thinking`. The list's `thinking` flag uses the same check.
- [ ] **Step 5: Run the tests, then `test_blueprints`.** All PASS.
- [ ] **Step 6: Commit** `Resolve GGUF checkpoints for Blueprint model nodes`.

### Task 3: Run Model and Reasoning nodes on GGUF

**Files:**
- Modify: `backend/src/backend/blueprints/runtime.py`; `runner.py` (`_work` constructs the router)
- Test: `backend/tests/test_blueprint_gguf.py`

**Interfaces:**
- Consumes: `ModelSnapshot.format`, `gguf_file` (Task 2); `LlamaCppEngine._render(messages, **options)` and `_complete(prompt, stop, templated=True, ...)` (existing).
- Produces: `check_runtime(graph, bindings) -> dict` accepts GGUF nodes. Each node entry gains `"engine": "torch" | "llamacpp"`.
- Produces: `class LlamaBlueprintSession` with `generate(node, inputs, bindings, stop) -> dict` and `close()`.
- Produces: `class BlueprintSession` (router) with the same two methods. It holds at most one of the Torch or llama sessions and closes the other before switching. `BlueprintRunner._work` uses `BlueprintSession()` instead of `TorchBlueprintSession()`.

- [ ] **Step 1: Write failing tests** (with `llama_cpp.Llama` patched by a fake that records the prompt and returns fixed text):
  - `test_gguf_node_rejects_adapters`: a GGUF model node with `binding.adapter_id` → `Problems` with code `unsupported_checkpoint`, path `binding.adapter_id`, message containing "LoRA adapters need a Transformers checkpoint".
  - `test_gguf_reasoning_requires_thinking_template`: a template without `enable_thinking` → `unsupported_checkpoint`, message containing "thinking".
  - `test_gguf_generation_is_greedy_and_typed`: the fake returns `'{"queue":"finance"}'` → `{"value": {"queue": "finance"}}`; the recorded call has `temperature == 0`.
  - `test_gguf_reasoning_strips_thinking`: the fake returns `"<think>x</think>{\"n\":3}"` → `{"value": {"n": 3}}`. A reply with no `</think>` raises `invalid_model_output` with "did not finish its thinking".
  - `test_router_unloads_previous_engine`: Torch, then GGUF, then Torch closes each previous session exactly once.
- [ ] **Step 2: Run** → FAIL.
- [ ] **Step 3: Implement the GGUF branch of `check_runtime`.** Require `LlamaCppEngine.is_available()`. Estimate memory as file size + 256 MiB. The context is `min(metadata context, 8192)`, and `max_tokens` must be below it.
- [ ] **Step 4: Implement `LlamaBlueprintSession`.** Load `LlamaCppEngine(path, n_ctx=<that context>)` under `get_supervisor().operation(wait_for=stop)`. Render `model_messages(node, inputs)` with `enable_thinking=isinstance(node, ReasoningNode)` and complete with `temperature=0`. For Reasoning, keep only the text after `</think>`. Decode with `decode_answer`. Implement `BlueprintSession`.
- [ ] **Step 5: Run the tests, then the full backend suite.** PASS.
- [ ] **Step 6: Optional real check.** If `~/.cache/huggingface/hub/models--aladar--tiny-random-LlamaForCausalLM-GGUF` exists, `test_tiny_gguf_text_node_runs` runs a `response: "text"` node end to end and asserts a string result; otherwise skip.
- [ ] **Step 7: Commit** `Run Blueprint Model and Reasoning nodes on GGUF checkpoints`.

### Task 4: GGUF in the editor

**Files:**
- Modify: `app/src/panels/blueprintnodefields.cpp` (`refreshBindings`), `blueprintbindingfields.cpp` (checkpoint and adapter pickers), `blueprintbackend.cpp` (`refreshOptions`)
- Test: `app/src/testing/blueprint_tests.cpp`

**Interfaces:**
- Consumes: checkpoint list `format`; checkpoint detail `format`, `adapters` (Task 2).

- [ ] **Step 1: Picker labels.** In both checkpoint pickers (node fields and binding fields), append ` · GGUF` to GGUF entries. Reasoning pickers keep disabling entries whose `thinking` is false.
- [ ] **Step 2: Adapter state.** In `BlueprintBindingFields`, when the checkpoint detail `format` is `gguf`, disable the adapter combo with the note "GGUF models run without LoRA adapters. Use a Transformers checkpoint to attach one." Replace the note "Download a Transformers checkpoint…" with "Download a Transformers or GGUF checkpoint in the model library, then select it here."
- [ ] **Step 3: Live check.** If a GGUF model is registered, assert that the inspector's checkpoint picker lists it with ` · GGUF`. Otherwise print a skip line.
- [ ] **Step 4: Build (two capped commands); theme check; design check.** PASS.
- [ ] **Step 5: Commit** `Show GGUF checkpoints in Blueprint model pickers`.

### Task 5: Approval actions for reading and writing files

**Files:**
- Modify: `backend/src/backend/tooling/actions.py`, `approvals.py`
- Test: `backend/tests/test_blueprint_files.py` (new)

**Interfaces:**
- Produces: `ReadFilesAction {action: "read-files", target: str, pattern: str = "*", limit: int = 200 (1..1000)}`.
- Produces: `WriteAction {action: "write", target: str, content: str (≤ 16 MiB), overwrite: bool = False}`.
- Produces: `ActionResult.data: list | dict | None = None`. The receipt from `ToolBroker.perform` adds `"data"` when it is present. Like `output`, `data` is never written to the audit record.
- Produces: `PreparedAction.display()` for `read-files` is `{action, target, pattern, files: int, sample: [first 5 names]}`; for `write` it is `{action, target, bytes: int, preview: first 400 chars, overwrite}`.
- Produces: `Approval.kind` gains `"read-files"` and `"write"`.

- [ ] **Step 1: Write failing tests** (temp working directory, broker approvals decided through the existing test helpers):
  - `test_read_files_returns_text_rows_after_one_approval`: `a.md`, `b.txt`, `skip.bin` (containing `\0`) with pattern `*` → one approval. `data` is three rows sorted by name, each `{path, name, text}`; the `.bin` row has `text == ""` and `skipped == "binary"`.
  - `test_read_files_over_limit_fails_before_approval`: 3 files with `limit=2` → `prepare` raises `ValueError` containing "3 files match".
  - `test_write_refuses_existing_file_without_overwrite`: → `ValueError` containing "already exists".
  - `test_write_fingerprint_covers_content`: two proposals that differ only in content produce different fingerprints.
  - `test_file_data_is_not_in_audit`: after a completed read, `GET .../approvals` JSON does not contain the file text.
- [ ] **Step 2: Run** `... -m unittest test_blueprint_files -v` → FAIL.
- [ ] **Step 3: Implement `prepare` for both kinds.** Paths resolve inside the run's working directory (absolute paths allowed, as today). The folder must exist, and the pattern is applied with `Path.glob`, sorted. Record a `PathIdentity` for the folder and each file. Write requires an existing parent folder.
- [ ] **Step 4: Implement `execute`.** For read: `backend.rag.chunking.detect_kind(name)` and `extract_text(path, kind)` for txt/md/html/pdf; other files are read as UTF-8 with replacement. NUL in the first 4 KiB → skipped as binary. Return `ActionResult("completed", data=rows)`. For write: write a temp file beside the target, then `os.replace`; return `ActionResult("completed", output=f"Wrote {n} bytes")`.
- [ ] **Step 5: Run** `test_blueprint_files` and `test_tool_approvals`. PASS.
- [ ] **Step 6: Commit** `Add approval-gated read-files and write actions`.

### Task 6: Files node

**Files:**
- Modify: `backend/src/backend/blueprints/schemas.py`, `graph.py`, `runner.py` (`_run_tool` dispatch)
- Create: `backend/src/backend/blueprints/files.py`
- Test: `backend/tests/test_blueprint_files.py`

**Interfaces:**
- Consumes: `ReadFilesAction`, `WriteAction`, `ActionResult.data` (Task 5).
- Produces: `FilesNode(Node)` with `kind: "files"`, `operation: "read-files" | "write-file"`, `pattern: str = "*"` (max 256), `max_files: int = 200` (1..1000), `format: "text" | "json" | "csv" | "markdown" = "text"`, `overwrite: bool = False`.
- Produces ports: `read-files` `{folder: string} → {files: array}`; `write-file` `{value: any, path: string} → {receipt: object}`.
- Produces: `format_content(value, format: str) -> str`.
  - text: strings as-is, other values as JSON.
  - json: `json.dumps(value, indent=2, ensure_ascii=False)`.
  - csv: requires an array of objects; the header is the union of keys in first-seen order; nested values are JSON.
  - markdown: strings as-is; an array of objects becomes a table; anything else becomes fenced JSON.
- Files nodes require `mode: "local"`; in fixture mode `validate_request` reports `local_only`.

- [ ] **Step 1: Write failing tests.**
  - `test_format_content_csv_union_header`: `[{"a":1},{"b":2,"a":3}]` → `"a,b\r\n1,\r\n3,2\r\n"`.
  - `test_format_content_markdown_table`: two rows → three table lines, with `|` escaped.
  - `test_read_then_write_pipeline`: Input (folder) → `read-files` → `write-file` (`format: "json"`, path from a Constant). Approve both → the written file holds the rows JSON; the run passes.
  - `test_files_node_contracts`: a `read-files` node whose output is not `files: array` → `invalid_ports`.
- [ ] **Step 2: Run** → FAIL.
- [ ] **Step 3: Implement the schema, contracts, `format_content` and execution.** `read-files` sends `ReadFilesAction(target=folder, pattern, limit=max_files)` and returns `{"files": receipt["data"]}`. `write-file` sends `WriteAction(target=path, content=format_content(...), overwrite)` and returns the receipt. Status handling matches `_run_tool`.
- [ ] **Step 4: Run** `test_blueprint_files`, then the full suite. PASS.
- [ ] **Step 5: Commit** `Add the Files node for reading folders and writing files`.

### Task 7: Files in the editor, and approvals on the canvas

**Files:**
- Modify: `app/src/panels/blueprintpreview.cpp` (type `files` "Files" / "Read folders and write results."; operations `read-files` "Read files", `write-file` "Write a file")
- Modify: `app/src/widgets/blueprintstyle.cpp` (`nodeFamily("files")` → `"tools"`; `nodeIcon("files")` → `folder-open`)
- Modify: `blueprintbackend.cpp` (`apiNode`/`editorNode` for `pattern`, `max_files`, `format`, `overwrite`; approval type labels)
- Modify: `blueprintnodefields.cpp` (multi-setting operations), `blueprintpanel.cpp` (`approvalView` fields; canvas approval panel in `showCanvasRun`)
- Modify: `app/resources/blueprints/node-docs.json` (`read-files`, `write-file`)
- Add: `app/resources/icons/folder-open.svg` (Lucide), registered in `resources.qrc` and `Theme::selfCheck`
- Test: `app/src/testing/blueprint_editor_tests.cpp`, `blueprint_tests.cpp`

**Interfaces:**
- Consumes: the `FilesNode` API fields (Task 6); approval display fields (Task 5).
- Produces: `BlueprintNodeFields` supports more than one setting per operation through `spec["settings"]`, an array of `{key, label, default, options?, placeholder?}`. `node[key]` holds each value, `makeNode` fills the defaults, and each edit emits `edited()` like the existing single `setting`.
- Produces: a canvas approval panel, a `FloatingPanel` named `blueprintCanvasApproval` added with `m_canvas->addOverlay(..., OverlayEdge::Bottom, ...)` above the run toast. `showCanvasRun` shows it holding `approvalView(m_preview, run, decision)` for each decision whose status is `waiting`, and hides it when there are none or the run ends.

- [ ] **Step 1: Catalog and docs.** `read-files`: settings `pattern` (default `*`, placeholder `*.md`) and `max_files` (default `200`). `write-file`: `format` options Text / JSON / CSV / Markdown, `overwrite` options No / Yes, and a `value` input port with `chooseType: true`, so a dropped wire sets its type. Add both `node-docs.json` entries and both ids to `checkDetails`.
- [ ] **Step 2: Multi-setting support** in `BlueprintNodeFields::loadOptions`, `makeNode` and `BlueprintPreview::settingError`: `max_files` must be 1–1000.
- [ ] **Step 3: Approval card.** Action kind `read-files` shows "Read files" with Folder, Pattern, and Files (count + sample). Action kind `write` shows "Write file" with Path, Size, Overwrite, and a collapsible Preview.
- [ ] **Step 4: Canvas approval panel.** Implement it in `showCanvasRun`. Existing Tool approval runs started from the canvas use it too. The panel is a card on the theme base (no outline; `@divider` between stacked approvals) and must pass the frame audit.
- [ ] **Step 5: Editor checks.**
  - The library dock's Tools group lists "Read files" and "Write a file", and quick-add "read" finds Read files.
  - A new Read files node shows the "Folder is not connected" warning, and the top bar counts it.
  - The details window opens for both operations with their `about` text and per-port notes (the inspector shows none).
  - Dropping a text wire on empty canvas opens quick-add with Write a file, showing it connects to "Value".
  - Capture the inspector for both operations in dark and light.
- [ ] **Step 6: Live checks.**
  - `canvas run shows approvals on the canvas`: run the existing fixed-approval graph with **Run** from the Build view; the `blueprintCanvasApproval` panel shows "Run command" with **Approve once**; approving completes the run and the toast reports it.
  - `files node reads a folder and writes a report after approvals`: in the clean profile, make `tool-workspace/inbox` with two `.md` files; run Read files → Write a file (`json`) from the canvas; approve both through the canvas panel; assert `report.json` contains both names.
  - **Test this node** from the details window on the Read files node opens Test cases, where its approval card appears in the step card; approving shows the file rows in the step's output block.
- [ ] **Step 7: Build (two capped commands); theme, design and live checks.** PASS.
- [ ] **Step 8: Commit** `Add Files nodes to the Blueprint editor and approve runs from the canvas`.

### Task 8: Workflow node schema and child resolution

**Files:**
- Modify: `backend/src/backend/blueprints/schemas.py`, `graph.py`, `runner.py` (`_start`)
- Create: `backend/src/backend/blueprints/children.py`
- Test: `backend/tests/test_blueprint_workflows.py` (new)

**Interfaces:**
- Produces: `WorkflowNode(Node)` with:
  - `kind: "workflow"`, `operation: "run-blueprint" | "for-each"`
  - `blueprint_id: str` (pattern `^[A-Za-z0-9_-]{1,64}$`), `revision: int` (≥ 1)
  - `item_input: NodeId | None = None` (for-each: the child Input that receives each item)
  - `on_error: "stop" | "skip" = "stop"`, `max_items: int = 200` (1..1000)
- Produces: `ChildSnapshot(BaseModel)` with `blueprint_id: str`, `revision: int`, `blueprint: Blueprint`, `bindings: Bindings`, `children: dict[NodeId, ChildSnapshot] = {}`. `RunSnapshot.children: dict[NodeId, ChildSnapshot] = {}`.
- Produces: `resolve_children(graph: Graph, store: BlueprintStore, resolver: BindingResolver, *, path: tuple[str, ...] = (), depth: int = 1) -> dict[NodeId, ChildSnapshot]`. It raises `Problems` with codes `child_unavailable`, `workflow_cycle`, `workflow_depth` (> 3), or `child_contract`.
- Produces: `child_ports(blueprint: Blueprint, operation: str, item_input: str | None) -> tuple[dict, dict]` returns the expected `(inputs, outputs)` port schemas.
  - `run-blueprint`: inputs are the child Input node ids (schema = that node's `outputs["value"]`); outputs are the child Output node ids.
  - for-each: inputs are `items` (array of the `item_input` schema) plus the other child Inputs; outputs are `results` (array of the single child Output's schema) and `errors` (array of objects).
- Workflow nodes require `mode: "local"` (`local_only` in fixture mode, as in Task 6).

- [ ] **Step 1: Write failing tests.**
  - `test_run_node_ports_must_match_child`: a parent `run-blueprint` node whose ports differ from the child's Input/Output ids → issue `child_contract`, with a message naming the missing port.
  - `test_child_revision_is_pinned`: save child r1, the parent pins r1, child edited to r2 → the run snapshot child revision is 1.
  - `test_deleted_child_fails_admission`: → `child_unavailable` on the workflow node.
  - `test_cycle_and_depth_are_rejected`: A runs B, B runs A → `workflow_cycle`. A chain of four levels → `workflow_depth`.
  - `test_for_each_requires_single_output_and_item_input`: a child with two Output nodes → `child_contract`.
- [ ] **Step 2: Run** `... -m unittest test_blueprint_workflows -v` → FAIL.
- [ ] **Step 3: Implement** the schema, `child_ports` and `resolve_children`. Load each revision with `store.revision(id, rev)` and resolve its bindings with the same resolver. In `BlueprintRunner._start`, call `resolve_children` and include the result in `RunSnapshot` (local mode only). `check_runtime` runs on each child graph too.
- [ ] **Step 4: Run the tests, then the full suite.** PASS.
- [ ] **Step 5: Commit** `Add Workflow nodes that pin and validate child revisions`.

### Task 9: Run a child workflow inline

**Files:**
- Create: `backend/src/backend/blueprints/execute.py`
- Modify: `backend/src/backend/blueprints/runner.py` (move per-node execution out of `_run_graph`), `schemas.py` (`Step.children`)
- Test: `backend/tests/test_blueprint_workflows.py`

**Interfaces:**
- Produces: `@dataclass ExecutionContext` with `request: RunRequest`, `bindings: Bindings`, `children: dict[NodeId, ChildSnapshot]`, `session: BlueprintSession | None`, `stop: Event`, `approve: Callable[[str, dict], dict]` (node id, proposal → receipt), `progress: Callable[[int, int], None]`, `tool_engine`.
- Produces: `execute_node(node, inputs: dict, ctx: ExecutionContext) -> dict` covers every node kind (moved from `_execute` and `_run_tool`; behaviour unchanged).
- Produces: `run_subgraph(child: ChildSnapshot, inputs: dict[str, Value], ctx: ExecutionContext) -> tuple[dict[str, Value], list[Step]]` returns the Output values keyed by Output node id, plus the child's finished steps. On failure it raises `Problems` whose first issue keeps the child's code and gets `path = "child:<child node id>"` (prefixed with an existing path, if any); the failed child steps travel in `Problems.steps`.
- Produces: `Step.children: list[Step] | None = None`.
- Produces: `Problems.__init__(self, issues: list[Issue], steps: list[Step] | None = None)`, stored as `self.steps` (default `[]`). Existing callers pass only `issues`.
- Child approvals use the parent Workflow node id, so the approval card appears on the parent step and in the canvas approval panel (Task 7).

- [ ] **Step 1: Write failing tests.**
  - `test_run_workflow_returns_child_outputs_and_trace`: child Input → Template → Output; parent Input → `run-blueprint` → Output. The result equals the template text, and the parent step's `children` lists three passed steps.
  - `test_child_failure_reports_child_node`: the child has a Validate that fails → run error code `invalid_value`, path starting with `child:<validate id>`; the parent step's `children` includes the failed step.
  - `test_cancel_during_child_stops_run`: a child with a fixture-delayed step is cancelled → run `cancelled`, with no later steps run.
  - Existing `test_blueprints` and `test_tool_approvals` pass unchanged (behaviour moved, not changed).
- [ ] **Step 2: Run** → FAIL.
- [ ] **Step 3: Implement `execute.py`.** `run_subgraph` builds the child `Graph` with `graph_for`, feeds Input nodes from `inputs`, runs nodes in order through `execute_node` with a context whose `bindings`/`children` are the child's, validates ports at each handoff like `_run_graph`, and counts toward the parent's 32 MiB trace limit.
- [ ] **Step 4: Wire the runner.** `_run_graph` calls `execute_node`. A `WorkflowNode` with `run-blueprint` calls `run_subgraph`, stores the child steps on the parent step, and returns the outputs.
- [ ] **Step 5: Run the tests, then the full suite.** PASS.
- [ ] **Step 6: Commit** `Run child workflows inline with a recorded child trace`.

### Task 10: For each

**Files:**
- Modify: `backend/src/backend/blueprints/execute.py`, `runner.py`, `schemas.py` (`Step.items`, `Step.progress`), `children.py`
- Test: `backend/tests/test_blueprint_workflows.py`

**Interfaces:**
- Consumes: `run_subgraph`, `ExecutionContext.progress` (Task 9); `resolve_children` (Task 8).
- Produces: `run_for_each(node: WorkflowNode, inputs: dict, ctx: ExecutionContext) -> tuple[dict, list[ItemSummary]]` returns `{"results": [...], "errors": [{"index", "code", "message"}]}`.
- Produces: `ItemSummary(BaseModel)` with `index: int`, `status: "passed" | "failed" | "skipped"`, `duration_ms: float`, `error: Issue | None`. `Step.items: list[ItemSummary] | None`, `Step.progress: dict | None` (`{"done": int, "total": int}`).
- Behaviour:
  - Items run in order, and each item's other inputs are the node's shared ports.
  - `stop`: the first failure fails the step; its child steps go in `Step.children`.
  - `skip`: failures are recorded in `errors`, results hold only successes, and the step passes.
  - More than `max_items` items fails before any item runs.
  - `stop` is checked between items.
  - Progress is published at most every 250 ms through `store.transition` (it emits a step event).
- Admission: `resolve_children` rejects a `for-each` whose child tree contains a Tool or Files node with `child_contract`: "Move file and tool steps outside For each".

- [ ] **Step 1: Write failing tests.**
  - `test_for_each_maps_items_in_order`: items `["a","b","c"]`, child Template `"<{item}>"` → `results == ["<a>","<b>","<c>"]`, `errors == []`, `items` all passed, `progress == {"done": 3, "total": 3}`.
  - `test_for_each_skip_collects_errors`: the child Validate rejects `"b"`; with `on_error: skip` → results for a and c, and `errors == [{"index": 1, "code": "invalid_value", ...}]`; the run passes.
  - `test_for_each_stop_fails_at_first_error`: same input with `stop` → run failed, `items[1].status == "failed"`, `items[2].status == "skipped"`.
  - `test_for_each_limit`: 201 items with the default limit → failed before running, message containing "201 items".
  - `test_for_each_rejects_approval_children`: the child has a Files node → admission `child_contract`, message containing "outside For each".
  - `test_for_each_reuses_one_model_load`: with a patched session, a Model child over 5 items loads its checkpoint once.
- [ ] **Step 2: Run** → FAIL.
- [ ] **Step 3: Implement** `run_for_each`, `ItemSummary`, progress publishing and the admission rule.
- [ ] **Step 4: Run the tests, then the full suite.** PASS.
- [ ] **Step 5: Commit** `Add For each over child workflows with per-item results`.

### Task 11: Workflow nodes in the editor

**Files:**
- Modify: `app/src/panels/blueprintpreview.cpp` (type `workflow` "Workflow" / "Reuse a saved blueprint."; operations `run-blueprint` "Run a blueprint", `for-each` "For each item"; `issues` adds "<name> needs a blueprint to run." when `blueprint_id` is empty)
- Modify: `app/src/theme.h` (`blueprintFamilyWorkflows()`, dark and light), `app/src/theme.cpp` (both family lists in the self-check)
- Modify: `app/src/widgets/blueprintstyle.cpp` (`nodeFamily("workflow")` → `"workflows"`; `familyLabel` "Workflows"; `families()` gains it after `knowledge`; `familyColor` returns the new token; `nodeIcon("workflow")` → `layers`)
- Modify: `blueprintnodefields.cpp` (blueprint picker → derived ports), `blueprintbackend.cpp` (`apiNode`/`editorNode`; `displayRun` maps `children`, `items`, `progress`)
- Modify: `app/src/widgets/blueprintitems.cpp` (`previewLine` → "<child name> · Rev n"; progress text while running), `blueprintview.cpp` (`setRunProgress`)
- Modify: `blueprintpanel.cpp` (`showCanvasRun` passes progress; `refreshRun` shows "Item 12 of 200", an expandable item list, and child steps nested under the parent step)
- Modify: `app/resources/blueprints/node-docs.json` (`run-blueprint`, `for-each`)
- Test: `app/src/testing/blueprint_editor_tests.cpp`, `blueprint_tests.cpp`

**Interfaces:**
- Consumes: the `WorkflowNode` fields and `child_ports` rules (Task 8); `Step.children`, `Step.items`, `Step.progress` (Tasks 9–10).
- Produces: `BlueprintPreview::childPorts(const QJsonObject &revision, const QString &operation, const QString &itemInput) -> QPair<QJsonArray, QJsonArray>`, mirroring the backend `child_ports` rules for the inspector. Derived ports never carry `chooseType`: their types come from the child, so a dropped wire is checked against them rather than changing them.
- Produces: catalog default ports. `run-blueprint` starts with none, so filtered quick-add from a dropped wire never offers it. `for-each` starts with `items` (array) → `results` (array) and `errors` (array).
- Produces: `BlueprintView::setRunProgress(const QHash<QString, QPair<int, int>> &doneAndTotalByNode)`. `NodeItem` shows "12 / 200" in place of its preview line while that node is running.

- [ ] **Step 1: Inspector fields.**
  - For `run-blueprint` and `for-each`, show a "Blueprint" combo of published revisions ("Name · Rev n"), excluding the blueprint being edited.
  - On selection, fetch the revision with `getBlueprint(id, true, cb, revision)` and set the ports from `childPorts` as read-only rows. Emit `edited()` only after the fetch returns, so `node()` already carries the new ports. `portsChanged()` is then true, and `changeNode` asks before dropping wires.
  - `for-each` adds "Item goes to" (a combo of the child's Input nodes), "If an item fails" (Stop / Skip and continue) and "Item limit".
  - Add both `node-docs.json` entries and both ids to `checkDetails`.
- [ ] **Step 2: Progress and trace.**
  - **Canvas:** during a canvas run, `showCanvasRun` reads each running step's `progress` and calls `setRunProgress`.
  - **Test cases and Run history:** a running For each's step card shows "Item <done> of <total>" beside its status pill. Opening the card lists the items as compact rows, each with a `statusLabel` pill and duration, and the failed item's child steps. A Run blueprint step card lists its child steps as indented step cards inside its details, using the same pills and code blocks.
  - **Details window:** the **Last run** tab shows the node's `results`/`errors` output as it does for any node. **Test this node** on a For each whose child needs approvals shows the backend's rejection as the step's error, not a stuck run.
- [ ] **Step 3: Live checks.**
  - Editor:
    - The library dock shows a Workflows chip and group with both operations, tinted with the new family token.
    - A new Run a blueprint node shows "needs a blueprint to run" as a warning and in the top bar count until one is picked.
    - Picking a child sets the node's pins from the child.
    - Picking a different child while wires are attached asks before dropping them.
    - Dropping an array wire on empty canvas opens quick-add with For each item, showing it connects to "Items"; Run a blueprint is not offered.
  - **W4:** a child "Label item" (Input → Template → Output) and a parent with a Dataset of 3 rows → For each → Output. **Run** from the canvas; assert three results in order, the node showed progress during the run, and the trace text "Item 3 of 3" in Run history.
  - **W5:** a child "Summarize file" (Input object → Get field `text` → Template → Output) and a parent Input folder → Read files → For each → Write a file (`markdown`). Run from the canvas and approve both actions in the canvas approval panel; assert the report file contains both file names.
  - Capture the inspector for both Workflow operations in dark and light.
- [ ] **Step 4: Build (two capped commands); theme, design and live checks.** PASS.
- [ ] **Step 5: Commit** `Add Workflow nodes and For each traces to the Blueprint editor`.

### Task 12: Documentation and final verification

**Files:**
- Modify: `docs/development/blueprints/NODE_INVENTORY.md` (mark Priority 1 built), `NODE_CATALOG.md`, `WORKFLOW_EXAMPLES.md` (W4 and W5 walk-throughs), `docs/LOCAL_API.md` (node fields, approval kinds, `children`/`items`/`progress`), `docs/BLUEPRINTS.md` (GGUF support and limits)

- [ ] **Step 1: Write the docs**, with the exact limits from Global Constraints.
- [ ] **Step 2: Full verification.** Full backend suite → `OK`; the two capped build commands; `--theme-check` → `0 failure(s)`; design check → `PASS (0 failures)`; live check with `MAGNITE_BLUEPRINTS_LIVE_MODEL=Qwen/Qwen3-0.6B` → `PASS (0 failures)`.
- [ ] **Step 3: Commit** `Document Workflow, Files and GGUF Blueprint nodes`.

---

## Dependency order

- Task 1 stands alone; do it first.
- GGUF track: 2 → 3 → 4.
- Files track: 5 → 6 → 7.
- Workflow track: 8 → 9 → 10 → 11.
- Cross-track needs: Task 10's admission rule uses Task 6's `FilesNode`; Task 11's W5 check uses Task 7. So run 5 → 6 → 7 before 10.
- Task 12 comes last.
- Builds use the two capped commands, so tasks with a C++ step (1, 4, 7, 11) never build in parallel.
- Editor checks run with `MAGNITE_BLUEPRINTS_DESIGN_CHECK=1 --ui-check <dir>`, which runs `runBlueprintChecks` and `runBlueprintEditorChecks`; both must print `PASS (0 failures)`.

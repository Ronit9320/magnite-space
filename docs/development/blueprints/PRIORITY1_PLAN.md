# Blueprint Priority 1 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make Blueprints able to process every row of a dataset (W4) and every file in a folder (W5) with local GGUF or Transformers models, and apply the five accepted node decisions.

**Architecture:** Two new node cards. **Workflow** has the operations `run` (run a saved revision inline) and `for-each` (run it once per array item). **Files** has `read` (folder → text rows) and `write` (value → file). Child revisions and their bindings are frozen into the parent run snapshot at admission and executed inline by the same worker and model session, so no nested runs are created. File access goes through the existing approval broker as two new action kinds. Model and Reasoning nodes gain a `gguf` checkpoint format that runs through llama.cpp, behind a session router that keeps one engine loaded at a time.

**Tech Stack:** Python 3.12, FastAPI, Pydantic 2, SQLite (`blueprints.db`), llama-cpp-python 0.3.35, Torch/Transformers/PEFT, Qt 6 Widgets (C++20).

**Spec:** `docs/development/blueprints/NODE_INVENTORY.md` (§4 Priority 1 and §5 Decisions). Executors read both.

**Editor baseline:** the Blueprints editor redesign merged from `dev` (`0a4dbfd`). Its spec, `docs/superpowers/specs/2026-11-25-blueprints-editor-redesign-design.md`, governs every UI step here. Nodes are added instantly from the **node library dock** or the **quick-add menu** with `BlueprintPreview::makeNode` defaults, with no setup dialog. They are finished in the in-place **inspector** (`BlueprintNodeFields`, `BlueprintBindingFields`) and drawn by `NodeItem` on the graphics canvas. A node that still needs configuration shows the warning mark through `BlueprintScene::warningLines`.

## Global Constraints

- All work on branch `feature/blueprint-workflow-nodes`. Never commit to `dev` or `master`.
- Commit messages carry no `Co-Authored-By` or "Generated with" lines.
- Never run `cmake --build build -j` without a number. Build only as `cmake --build build --target magnite-app_autogen -j 4`, then `cmake --build build --target magnite-app -j 4`.
- Backend tests: `PYTHONPATH=backend/src:backend/tests .venv/bin/python -m unittest <module> -v`; the full suite is `PYTHONPATH=backend/src .venv/bin/python -m unittest discover -s backend/tests`.
- Storage changes are additive only: new node kinds and optional fields in the JSON stored in `blueprints.db`. Do not bump `DATA_SCHEMA` (currently 2) or the SQLite `user_version` (currently 1).
- Removed operations leave **Add node** only. Graphs that contain them must still load; the backend reports a `retired_node` issue where the inventory says so.
- New operations must work through all three entry points: the library dock (grouped by `BlueprintStyle::nodeFamily`), quick-add search, and inspector editing. `legacyOnly` operations are hidden from the dock and quick-add automatically.
- No hex colors in widget code or QSS; use `Theme` tokens. New icons are Lucide SVGs with `stroke="currentColor"`, listed in `app/resources.qrc` and `Theme::selfCheck()`.
- Every external effect (reading or writing a file) requires a per-action approval through `ToolBroker.perform`, exactly like commands.
- Limits: at most 64 nodes per graph (existing); workflow nesting depth at most 3; `for-each` at most 1,000 items (default 200); `read` at most 1,000 files (default 200); written content at most 16 MiB; existing run trace limit 32 MiB.

## Scope note

The inventory says Read files "can return parsed rows" for CSV/JSON. This plan
returns text rows only: JSON parses with the existing **Parse JSON** node, and CSV
parsing moves to the Priority 3 data helpers. Everything else in Priority 1 and
§5 is covered.

## Review Focus

1. **A child revision is deleted or edited after the parent was saved.** The parent pins `revision`, so edits do not change it. A deleted blueprint fails admission with a clear `child_unavailable` issue naming the node. Owner: Task 8.
2. **Workflows that call each other in a cycle (A → B → A), or nest deeper than 3 levels.** Admission rejects both with `workflow_cycle` / `workflow_depth` instead of recursing forever. Owner: Task 8.
3. **For each over a child that needs approvals** would ask a person once per item, e.g. 500 dialogs. Admission rejects a `for-each` whose child (at any depth) contains a Tool or Files node, with "Move file and tool steps outside For each". Owner: Task 10.
4. **A folder pattern that matches more files than the limit, or binary files.** Matching more than `max_files` fails before approval and states the count. A binary file (NUL in its first 4 KiB) becomes a row with an empty `text` and `"skipped": "binary"`, not a crash. Owner: Task 5.
5. **A GGUF model chosen for a node that needs a LoRA adapter, or for Reasoning when its template has no thinking switch.** Admission rejects with `unsupported_checkpoint` and says why, instead of failing mid-run. Owner: Task 3.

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
| `app/src/widgets/blueprintstyle.cpp` | `nodeFamily`, `familyLabel`, family list, `nodeIcon` for `files` and `workflow` | 7, 11 |
| `app/src/panels/blueprintbackend.cpp` | Map new node fields to and from the API; child traces | 7, 11 |
| `app/src/panels/blueprintnodefields.cpp` | Inspector fields: multi-setting operations, Files settings, Workflow blueprint picker and derived ports | 7, 11 |
| `app/src/panels/blueprintbindingfields.cpp` | Checkpoint picker labels and the GGUF adapter state | 4 |
| `app/src/widgets/blueprintitems.cpp` (`previewLine`), `blueprintscene.cpp` (`warningLines`) | Node face text (checkpoint · adapter, child name · Rev n); needs-input warnings | 1, 11 |
| `app/src/panels/blueprintpanel.cpp` | `approvalView` labels; item progress and child steps in the run trace | 7, 11 |
| `app/src/testing/blueprint_editor_tests.cpp` | Library dock, quick-add and inspector checks | 1, 7, 11 |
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
- [ ] **Step 6: Update the editor checks.** In `blueprint_editor_tests.cpp`, assert that the library dock lists none of "Pass through", "Format as text", "Attach trained LoRA" or "Retired Pi Agent", and that quick-add searches for "pass", "format" and "lora" return no rows. Keep the existing check that an old graph with an Adapter node and a Pass through node opens and draws both. The live linked-adapter acceptance test in `blueprint_tests.cpp` stays.
- [ ] **Step 7: Build and check.** Use the two capped build commands. `./build/magnite-app --theme-check` → `0 failure(s)`. `QT_QPA_PLATFORM=offscreen MAGNITE_BLUEPRINTS_DESIGN_CHECK=1 ./build/magnite-app --ui-check <dir>` → `PASS (0 failures)`.
- [ ] **Step 8: Commit** `Retire Pass through, Format as text, the Adapter card and the agent step`.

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
- Produces: `FilesNode(Node)` with `kind: "files"`, `operation: "read" | "write"`, `pattern: str = "*"` (max 256), `max_files: int = 200` (1..1000), `format: "text" | "json" | "csv" | "markdown" = "text"`, `overwrite: bool = False`.
- Produces ports: read `{folder: string} → {files: array}`; write `{value: any, path: string} → {receipt: object}`.
- Produces: `format_content(value, format: str) -> str`.
  - text: strings as-is, other values as JSON.
  - json: `json.dumps(value, indent=2, ensure_ascii=False)`.
  - csv: requires an array of objects; the header is the union of keys in first-seen order; nested values are JSON.
  - markdown: strings as-is; an array of objects becomes a table; anything else becomes fenced JSON.
- Files nodes require `mode: "local"`; in fixture mode `validate_request` reports `local_only`.

- [ ] **Step 1: Write failing tests.**
  - `test_format_content_csv_union_header`: `[{"a":1},{"b":2,"a":3}]` → `"a,b\r\n1,\r\n3,2\r\n"`.
  - `test_format_content_markdown_table`: two rows → three table lines, with `|` escaped.
  - `test_read_then_write_pipeline`: Input (folder) → Files read → Files write (`format: "json"`, path from a Constant). Approve both → the written file holds the rows JSON; the run passes.
  - `test_files_node_contracts`: a read node whose output is not `files: array` → `invalid_ports`.
- [ ] **Step 2: Run** → FAIL.
- [ ] **Step 3: Implement the schema, contracts, `format_content` and execution.** Read sends `ReadFilesAction(target=folder, pattern, limit=max_files)` and returns `{"files": receipt["data"]}`. Write sends `WriteAction(target=path, content=format_content(...), overwrite)` and returns the receipt. Status handling matches `_run_tool`.
- [ ] **Step 4: Run** `test_blueprint_files`, then the full suite. PASS.
- [ ] **Step 5: Commit** `Add the Files node for reading folders and writing files`.

### Task 7: Files in the editor

**Files:**
- Modify: `app/src/panels/blueprintpreview.cpp` (type `files` "Files" / "Read folders and write results."; operations `read` "Read files", `write` "Write a file")
- Modify: `app/src/widgets/blueprintstyle.cpp` (`nodeFamily("files")` → `"tools"`; `nodeIcon("files")` → `folder-open`)
- Modify: `blueprintbackend.cpp` (`apiNode`/`editorNode` for `pattern`, `max_files`, `format`, `overwrite`; approval type labels)
- Modify: `blueprintnodefields.cpp` (multi-setting operations), `blueprintpanel.cpp` (`approvalView` fields)
- Add: `app/resources/icons/folder-open.svg` (Lucide), registered in `resources.qrc` and `Theme::selfCheck`
- Test: `app/src/testing/blueprint_editor_tests.cpp`, `blueprint_tests.cpp`

**Interfaces:**
- Consumes: the `FilesNode` API fields (Task 6); approval display fields (Task 5).
- Produces: `BlueprintNodeFields` supports more than one setting per operation through `spec["settings"]`, an array of `{key, label, default, options?, placeholder?}`. `node[key]` holds each value, `makeNode` fills the defaults, and each edit emits `edited()` like the existing single `setting`.

- [ ] **Step 1: Catalog.** Read: settings `pattern` (default `*`, placeholder `*.md`) and `max_files` (default `200`). Write: `format` options Text / JSON / CSV / Markdown, and `overwrite` options No / Yes.
- [ ] **Step 2: Multi-setting support** in `BlueprintNodeFields::loadOptions`, `makeNode` and `BlueprintPreview::settingError`: `max_files` must be 1–1000.
- [ ] **Step 3: Approval card.** `read-files` shows "Read files" with Folder, Pattern, and Files (count + sample). `write` shows "Write file" with Path, Size, Overwrite, and a collapsible Preview.
- [ ] **Step 4: Editor and live checks.** Editor: the library dock's Tools group lists "Read files" and "Write a file"; quick-add "read" finds Read files; a new Read files node shows its folder warning until connected. Live: `files node reads a folder and writes a report after approvals`. In the clean profile, make `tool-workspace/inbox` with two `.md` files and run Read → Write (`json`). Approve both through the visible cards and assert `report.json` contains both names. Capture the inspector for both Files operations.
- [ ] **Step 5: Build (two capped commands); theme, design and live checks.** PASS.
- [ ] **Step 6: Commit** `Add the Files card to the Blueprint editor`.

### Task 8: Workflow node schema and child resolution

**Files:**
- Modify: `backend/src/backend/blueprints/schemas.py`, `graph.py`, `runner.py` (`_start`)
- Create: `backend/src/backend/blueprints/children.py`
- Test: `backend/tests/test_blueprint_workflows.py` (new)

**Interfaces:**
- Produces: `WorkflowNode(Node)` with:
  - `kind: "workflow"`, `operation: "run" | "for-each"`
  - `blueprint_id: str` (pattern `^[A-Za-z0-9_-]{1,64}$`), `revision: int` (≥ 1)
  - `item_input: NodeId | None = None` (for-each: the child Input that receives each item)
  - `on_error: "stop" | "skip" = "stop"`, `max_items: int = 200` (1..1000)
- Produces: `ChildSnapshot(BaseModel)` with `blueprint_id: str`, `revision: int`, `blueprint: Blueprint`, `bindings: Bindings`, `children: dict[NodeId, ChildSnapshot] = {}`. `RunSnapshot.children: dict[NodeId, ChildSnapshot] = {}`.
- Produces: `resolve_children(graph: Graph, store: BlueprintStore, resolver: BindingResolver, *, path: tuple[str, ...] = (), depth: int = 1) -> dict[NodeId, ChildSnapshot]`. It raises `Problems` with codes `child_unavailable`, `workflow_cycle`, `workflow_depth` (> 3), or `child_contract`.
- Produces: `child_ports(blueprint: Blueprint, operation: str, item_input: str | None) -> tuple[dict, dict]` returns the expected `(inputs, outputs)` port schemas.
  - run: inputs are the child Input node ids (schema = that node's `outputs["value"]`); outputs are the child Output node ids.
  - for-each: inputs are `items` (array of the `item_input` schema) plus the other child Inputs; outputs are `results` (array of the single child Output's schema) and `errors` (array of objects).
- Workflow nodes require `mode: "local"` (`local_only` in fixture mode, as in Task 6).

- [ ] **Step 1: Write failing tests.**
  - `test_run_node_ports_must_match_child`: a parent `run` node whose ports differ from the child's Input/Output ids → issue `child_contract`, with a message naming the missing port.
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
- Child approvals use the parent Workflow node id, so the approval card appears on the parent step.

- [ ] **Step 1: Write failing tests.**
  - `test_run_workflow_returns_child_outputs_and_trace`: child Input → Template → Output; parent Input → Workflow `run` → Output. The result equals the template text, and the parent step's `children` lists three passed steps.
  - `test_child_failure_reports_child_node`: the child has a Validate that fails → run error code `invalid_value`, path starting with `child:<validate id>`; the parent step's `children` includes the failed step.
  - `test_cancel_during_child_stops_run`: a child with a fixture-delayed step is cancelled → run `cancelled`, with no later steps run.
  - Existing `test_blueprints` and `test_tool_approvals` pass unchanged (behaviour moved, not changed).
- [ ] **Step 2: Run** → FAIL.
- [ ] **Step 3: Implement `execute.py`.** `run_subgraph` builds the child `Graph` with `graph_for`, feeds Input nodes from `inputs`, runs nodes in order through `execute_node` with a context whose `bindings`/`children` are the child's, validates ports at each handoff like `_run_graph`, and counts toward the parent's 32 MiB trace limit.
- [ ] **Step 4: Wire the runner.** `_run_graph` calls `execute_node`. A `WorkflowNode` with `run` calls `run_subgraph`, stores the child steps on the parent step, and returns the outputs.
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
- Modify: `app/src/panels/blueprintpreview.cpp` (type `workflow` "Workflow" / "Reuse a saved blueprint."; operations `run` "Run a blueprint", `for-each` "For each item")
- Modify: `app/src/widgets/blueprintstyle.cpp` (new family `workflows`, labelled "Workflows", added to the family list after `knowledge`; `nodeIcon("workflow")` → `layers`)
- Modify: `blueprintnodefields.cpp` (blueprint picker → derived ports), `blueprintbackend.cpp` (`apiNode`/`editorNode`; `displayRun` maps `children`, `items`, `progress`)
- Modify: `blueprintitems.cpp` (`previewLine` → "<child name> · Rev n"), `blueprintscene.cpp` (`warningLines` adds "Choose a blueprint" when `blueprint_id` is empty)
- Modify: `blueprintpanel.cpp` (`refreshRun` shows "Item 12 of 200", an expandable item list, and child steps nested under the parent step)
- Test: `app/src/testing/blueprint_editor_tests.cpp`, `blueprint_tests.cpp`

**Interfaces:**
- Consumes: the `WorkflowNode` fields and `child_ports` rules (Task 8); `Step.children`, `Step.items`, `Step.progress` (Tasks 9–10).
- Produces: `BlueprintPreview::childPorts(const QJsonObject &revision, const QString &operation, const QString &itemInput) -> QPair<QJsonArray, QJsonArray>`, mirroring the backend `child_ports` rules for the dialog.

- [ ] **Step 1: Inspector fields.** For `run` and `for-each`, show a "Blueprint" combo of published revisions ("Name · Rev n"), excluding the blueprint being edited. On selection, fetch the revision with `getBlueprint(id, true, cb, revision)` and set the ports from `childPorts` as read-only rows, which redraws the node's pins and emits `edited()`. For-each adds "Item goes to" (a combo of the child's Input nodes), "If an item fails" (Stop / Skip and continue) and "Item limit".
- [ ] **Step 2: Trace.** A running For each shows "Item <done> of <total>". Expanding the step lists the items with status and duration, and the failed item's child steps. A Run blueprint step lists its child steps, indented.
- [ ] **Step 3: Live checks.**
  - Editor: the library dock shows a Workflows chip and group with both operations; a new Run a blueprint node shows "Choose a blueprint" until one is picked.
  - **W4:** a child "Label item" (Input → Template → Output) and a parent with a Dataset of 3 rows → For each → Output. Assert three results in order and the trace text "Item 3 of 3".
  - **W5:** a child "Summarize file" (Input object → Get field `text` → Template → Output) and a parent Input folder → Files read → For each → Files write (`markdown`). Approve both actions and assert the report file contains both file names.
  - Capture the inspector for both Workflow operations.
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

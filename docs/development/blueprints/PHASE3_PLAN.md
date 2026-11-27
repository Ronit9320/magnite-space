# Blueprint Phase 3 Implementation Plan: data helpers and wired settings

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans. The owner prefers native execution; use a subagent only for the final whole-branch review. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Give Blueprints the general data steps big workflows need (paths into records, picking, summarizing, plucking, splitting and joining text, patterns, arithmetic and logic, merging records, the date), let Filter rows take several conditions and Knowledge search a chosen set of documents, and let any listed setting come from a wire, so example B (literature table) and the triage answer, rules and report steps can be built.

**Architecture:** Every data helper is a `transform` operation with `parameters`, so it reuses the existing contract, runner dispatch and editor setting rows. One shared path parser serves every step that reads a field. A run clock frozen in the snapshot makes Current date repeatable. Wired settings are input ports named after a setting; when present, their value replaces the stored setting for that run and is checked at run time.

**Tech Stack:** Python 3.12, Pydantic 2, the `regex` package (timeouts), Python `ast` (Calculate), Qt 6 Widgets (C++20).

**Spec:** `docs/development/blueprints/NODE_ARCHITECTURE.md` §3 "Phase 3: data helpers and wired settings" (its table is the contract for each node) and §2 examples B and C.

## Global Constraints

- Branch `feature/blueprint-workflow-nodes`; capped builds only (`--target magnite-app_autogen -j 4`, then `--target magnite-app -j 4`); no attribution lines.
- Storage additive; `DATA_SCHEMA` stays 2. Old graphs keep working: `field` with `parameters.field` reads as a one-segment path; `filter` with `field/operator/value` reads as one condition; `first` and `count` stay runnable but become legacy-only in the editor (replaced by Pick item and Summarize rows).
- New operation ids: `pick`, `summarize`, `pluck`, `split`, `join`, `extract`, `calculate`, `merge-objects`, `now`. Each gets a `node-docs.json` entry, joins the live catalog and `checkDetails`, and passes the 360 px text-fit checks.
- Limits: Split text at most 10,000 pieces, `size` 100–100,000 characters, `overlap` ≤ size/2; Extract pattern ≤ 512 characters, input ≤ 1 MiB, 1 s timeout per call; Calculate expression ≤ 512 characters; Merge objects 2–8 inputs `a`…`h`.
- `regex` joins the base dependencies in `backend/pyproject.toml` (`regex>=2024.0`).
- Wireable settings (input port name = setting key): `field.path`, `field.default`, `pick.position`, `pick.index`, `pluck.path`, `split.size`, `split.separator`, `join.separator`, `extract.pattern`, `filter.match`, `sort.field`, `search.top_k`, `read-files.pattern`, `read-files.max_files`, `write-file.format`, `for-each.max_items`. A wired value is checked against the setting's rules at run time and fails at `inputs.<key>`.

## Review Focus

1. **A path into a missing or wrong-typed field** (`a.b[3]` on a 2-item list, `.x` on a string): the step fails at the exact path, or returns `default` when one is set. Owner: Task 1.
2. **Calculate given something that is not arithmetic** (`__import__('os')`, attribute access, a huge power like `9**9**9`): rejected when saved, never executed; huge results fail with "result is too large". Owner: Task 2.
3. **A catastrophic regular expression** (`(a+)+$` on a long run of `a`): Extract fails with a timeout after 1 s, the worker stays free. Owner: Task 3.
4. **A wired setting with a bad value** (Read files `max_files` wired to 5000, Pick `index` wired to text): the step fails with the setting's own message at `inputs.<key>`, not a crash. Owner: Task 5.
5. **Current date inside For each**: every item sees the same time as the rest of the run. Owner: Task 2.

---

### Task 1: Paths, Get field, Pick item, Pluck field, Merge objects

**Files:** Create `backend/src/backend/blueprints/paths.py`, `backend/src/backend/blueprints/data.py`. Modify `graph.py` (contracts), `execute.py` (dispatch), `schemas.py` (operation literals). Test `backend/tests/test_blueprint_data.py` (new).

**Interfaces:**
- `parse_path(text: str) -> list[str | int]` (`a.b[0].c` → `["a", "b", 0, "c"]`; rejects empty segments and unclosed brackets with `ValueError`).
- `get_path(value, path: list, node_id: str, where: str = "inputs.value") -> value` raising `Problems` at `where` + the path (for example `inputs.value.items[3]`).
- `field`: `parameters {"path": str, "default"?: any}` (or legacy `{"field": str}`); `value` (object or array) → `value`.
- `pick`: `parameters {"position": "first" | "last" | "index", "index"?: int, "default"?: any}`; `value` (array) → `value`.
- `pluck`: `parameters {"path": str, "skip_missing": bool = false}`; `rows` (array) → `values` (array).
- `merge-objects`: inputs `a`…`h` (2–8 objects) → `value` (object); later inputs win.

- [ ] **Step 1: Failing tests** (pure functions in `data.py`, plus one graph run per operation through the API in fixture mode): `test_paths_parse_and_read` (`items[1].name`, negative index rejected by the parser, a missing key fails at `inputs.value.items[1].nmae`), `test_field_default_and_legacy_field`, `test_pick_positions_and_out_of_range`, `test_pluck_skip_missing`, `test_merge_objects_later_wins`.
- [ ] **Step 2–4:** run → FAIL; implement; run module and full suite → PASS.
- [ ] **Step 5: Commit** `Add paths, Get field, Pick item, Pluck field and Merge objects`.

### Task 2: Summarize rows, Calculate, Current date

**Files:** `data.py`, `graph.py`, `execute.py`, `schemas.py` (`RunSnapshot.clock: datetime | None`), `runner.py` (set the clock when the run starts), `execute.py` (`ExecutionContext.clock`). Test `test_blueprint_data.py`.

**Interfaces:**
- `summarize`: `parameters {"group_by"?: str (path), "measures": [{"op": "count"|"sum"|"average"|"min"|"max", "field"?: str (path), "as": str}]}` (1–16 measures); `rows` → `value` (object without `group_by`; array of objects with it, one per group in first-seen order, each `{<group_by last segment>: key, ...measures}`).
- `calculate`: inputs named numbers or booleans; `parameters {"expression": str}`; output `value` of type number, integer or boolean. Allowed: number literals, input names, `+ - * / // % **` (exponent ≤ 64 and result magnitude ≤ 1e308), comparisons, `and or not`, `min max abs round floor ceil`. Parsed with `ast` and checked when the graph is validated (`invalid_parameters` naming the first disallowed part).
- `now`: no inputs; `parameters {"format": "iso" | "date" | "time" | <pattern using YYYY MM DD HH mm ss>, "zone": "local" | "utc"}` → `value` (string), from `ctx.clock`.

- [ ] **Step 1: Failing tests:** `test_summarize_totals_and_groups`, `test_summarize_rejects_text_in_sum` (fails at `inputs.rows[2].amount`), `test_calculate_arithmetic_and_logic`, `test_calculate_rejects_code` (Review Focus 2: `__import__("os")`, `a.real`, `x[0]`, lambda → `invalid_parameters` at save; `9**9**9` → "result is too large" at run), `test_now_uses_the_run_clock_everywhere` (Review Focus 5: a For each child with Current date returns one value for all items, equal to the parent's).
- [ ] **Step 2–4:** run → FAIL; implement; run module and full suite → PASS.
- [ ] **Step 5: Commit** `Add Summarize rows, Calculate and Current date`.

### Task 3: Split text, Join, Extract with pattern

**Files:** `data.py`, `graph.py`, `execute.py`, `schemas.py`, `backend/pyproject.toml`. Test `test_blueprint_data.py`.

**Interfaces:**
- `split`: `parameters {"mode": "lines"|"paragraphs"|"sentences"|"chunks"|"separator", "size"?: int, "overlap"?: int, "separator"?: str}`; `value` (string) → `pieces` (array of strings). Chunks break at the last whitespace inside the size when there is one. Empty pieces are dropped.
- `join`: `parameters {"separator": str = "\n", "item_template"?: str}`; `items` (array) → `value` (string). Without a template, strings join as they are and other values as JSON; with it, each item fills `{field}` like Fill a text template (objects by key, other items as `{item}`).
- `extract`: `parameters {"pattern": str, "mode": "first"|"all"|"groups", "ignore_case": bool = false, "default"?: str}`; `value` (string) → `value` (first: string; all: array of strings, the first group when the pattern has groups; groups: object of named groups). No match: `default`, or fail `no_match`.

- [ ] **Step 1: Failing tests:** `test_split_modes_and_limits` (chunks with overlap, 10,001 pieces fails), `test_join_with_and_without_template`, `test_extract_modes`, `test_extract_times_out` (Review Focus 3: `(a|aa)+$` on `"a" * 60 + "b"` fails with `pattern_timeout` within 3 s).
- [ ] **Step 2–4:** run → FAIL; implement; run module and full suite → PASS.
- [ ] **Step 5: Commit** `Add Split text, Join and Extract with pattern`.

### Task 4: Filter rows with several conditions, Knowledge search in chosen documents

**Files:** `knowledge.py`, `graph.py`, `execute.py`. Test `test_blueprint_data.py`.

**Interfaces:**
- `filter`: `parameters {"conditions": [{"path", "operator", "value"}] (1–16), "match": "all" | "any"}`, or the legacy single `{field, operator, value}`; rows without a path are left out of that condition.
- `knowledge.search`: `KnowledgeNode.documents: list[str] | None` (document ids); `search(query, top_k, min_score, documents)` passes them to `store.search(document_ids=...)`; an id the store does not have is an `invalid_binding` issue at validation.

- [ ] **Step 1: Failing tests:** `test_filter_all_and_any`, `test_filter_legacy_parameters_still_run`, `test_knowledge_scope_is_passed_to_the_store` (patched store records `document_ids`).
- [ ] **Step 2–4:** run → FAIL; implement; run → PASS.
- [ ] **Step 5: Commit** `Let Filter rows take several conditions and Knowledge search chosen documents`.

### Task 5: Settings from wires

**Files:** Create `backend/src/backend/blueprints/wired.py`. Modify `graph.py` (extra input ports allowed for wireable keys, with the setting's type), `execute.py` (`apply_wired(node, inputs) -> (node, inputs)` before execution), `children.py`/`execute.py` (For each `max_items`). Test `backend/tests/test_blueprint_wired.py` (new).

**Interfaces:**
- `WIRED: dict[str, dict[str, str]]`: operation → {setting key: JSON type}, exactly the Global Constraints list (`for-each.max_items`, `read-files.max_files`, `pick.index`, `split.size`, `search.top_k`: integer; the rest string).
- `apply_wired(node, inputs) -> tuple[node, dict]`: returns a copy of the node with wired values written into `parameters` (or the node field, for Files, Knowledge and Workflow nodes) and the inputs without those keys; re-validates the node model and its contract, raising `Problems` at `inputs.<key>` with the setting's message.

- [ ] **Step 1: Failing tests:** `test_wired_path_drives_get_field`, `test_wired_pattern_and_limit_drive_read_files` (a bad wired `max_files` 5000 fails at `inputs.max_files`: Review Focus 4), `test_wired_index_must_be_an_integer`, `test_unlisted_setting_port_is_still_an_error`.
- [ ] **Step 2–4:** run → FAIL; implement; run module and full suite → PASS.
- [ ] **Step 5: Commit** `Let listed settings come from wires`.

### Task 6: Editor, live checks and docs

**Files:** `app/src/panels/blueprintpreview.cpp` (live catalog for the nine operations with `settings`; `first`, `count` legacy-only; Get field and Filter rows settings), `blueprintbackend.cpp` (`apiNode`/`editorNode` parameters for each operation; Summarize measures text `count; sum amount as total; average priority as mean` ↔ list; Filter one condition per line plus Match), `blueprintnodefields.cpp` (a "Take from a wire" check on each wireable setting that adds or removes the matching input pin), `node-docs.json`, `blueprint_editor_tests.cpp`, `blueprint_tests.cpp`, `docs/BLUEPRINTS.md`, `docs/LOCAL_API.md`, `NODE_CATALOG.md`, `NODE_ARCHITECTURE.md`.

- [ ] **Step 1: Editor checks:** the Transform group lists the nine operations and not `first`/`count`; Summarize's measures text round-trips through `apiNode`/`editorNode`; ticking "Take from a wire" on Read files' Pattern adds a `pattern` pin and unticking removes it; details entries exist; text fit passes.
- [ ] **Step 2: Live check, example B without a model:** a child "Read one paper" (Input paper → Get field `text` → Split text chunks 2000 → Pick item first → Extract with pattern `^# (.+)$` (multiline via `(?m)`) → Merge objects with a Build object `{file}` → Output) and a parent Input folder → Read files `*.md` → For each → Sort rows by `title` → Write a file (csv); Pluck `title` → Join ", " → Output. Two Markdown papers in `tool-workspace/papers`; approve both actions; the CSV has both titles and the joined text lists them.
- [ ] **Step 3:** docs for every new operation, the wired settings and the limits.
- [ ] **Step 4:** build (two capped commands); theme, design, live (with `MAGNITE_BLUEPRINTS_LIVE_MODEL=Qwen/Qwen3-0.6B`) and `--selftest` → PASS.
- [ ] **Step 5: Commit** `Show the data helpers and wired settings in the Blueprint editor`, then `Document data helpers and wired settings`.

## Dependency order

1 → 2 → 3 → 4 → 5 → 6. Task 5 depends on the parameter shapes of 1–4.

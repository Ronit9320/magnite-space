# Blueprint nodes: three anchor examples and the architecture of every node

Status: design, November 27, 2026. Branch `feature/blueprint-workflow-nodes`.
Builds on `NODE_INVENTORY.md` (verdicts and priorities) and `PRIORITY1_PLAN.md` (Phase 1, ready to execute).

## Why three examples

Nodes are designed against three real tasks of very different sizes and domains. A node is only accepted if
it is **universal**: none of the three examples needs a node that only makes sense for it.

| Example | Size | Domain | What it proves |
| --- | --- | --- | --- |
| **A. Summarize one file** | 7 nodes | Any document | Small tasks stay small. |
| **B. Literature table** | 2 blueprints, about 20 nodes | Research PDFs | Batch extraction and synthesis in a domain unrelated to C. |
| **C. Support inbox triage** | 6 blueprints, about 60 nodes | Customer support | A real job end to end: read, classify, escalate, answer from documents, apply rules, report, act, learn, run every morning. |

The work is split into five phases. Each phase adds nodes and runtime foundations, and ends with more of
the three examples running for real (live checks in `blueprint_tests.cpp` drive them from the canvas).

| Phase | Adds | A | B | C |
| --- | --- | --- | --- | --- |
| 1. Batch and files | Read files, Write file, Run blueprint, For each, GGUF models | **Runs** | Runs (short papers) | Stage 1 + CSV |
| 2. Control flow and reliability | Branch, Merge, On failure, Constrained JSON | — | Reliable extraction | + escalation |
| 3. Data helpers and wired settings | 10 data nodes, Filter and Knowledge upgrades, any setting from a wire | Pattern from input | **Full** (long papers, synthesis) | + answers, rules, report |
| 4. Actions | Run command, Open | — | — | + notify script |
| 5. Around the nodes | Save to dataset, Train adapter, triggers, file inputs, Evaluate view | — | — | **Full** (daily, learns) |

---

## 1. Shared architecture (how every node works)

Every node, old and new, is built from the same six parts. A new node is "done" only when it has all six.

1. **Contract** (`backend/blueprints/schemas.py`). A Pydantic class with a fixed `kind` and an `operation`
   literal, joined into the `BlueprintNode` discriminated union. Ports are `dict[name, ValueSchema]`
   (typed JSON: string, integer, number, boolean, object, array, null, with nested items/properties).
   Settings are typed fields or `parameters`. `extra="forbid"`, so a typo is an error, not ignored.
   Storage is additive: new kinds and optional fields only; `DATA_SCHEMA` stays 2.
2. **Static check** (`graph.py::_node_contract`). Checks the port signature (names and types the operation
   requires) and the settings, and reports `Issue(code, node_id, path, message)` at the exact field.
   `graph_for` then checks wires (one source per input, compatible types, no cycles) and orders the nodes.
3. **Binding** (`bindings.py::BindingResolver`). Anything outside the graph (models, adapters, datasets,
   child blueprints) is resolved once when the run is queued and frozen in `RunSnapshot`, so a run never
   changes because a file or registry entry changed while it was queued.
4. **Execution** (`execute.py::execute_node`, from Phase 1). A pure function
   `(node, inputs, ctx) -> outputs`. Inputs are validated against the input ports before it runs and
   outputs against the output ports after. `ctx: ExecutionContext` carries the request, bindings,
   child snapshots, model session, stop event, the approval callback, a progress callback and (from
   Phase 3) the run clock.
5. **Effects** (`tooling/actions.py`, `ToolBroker.perform`). A node never touches the outside world
   itself. It builds an action proposal; the broker shows it for approval (90 s expiry) and performs it.
   One approval is one exact action (path, folder, command).
6. **Editor mirror** (`app/src/panels/…`). A catalog entry in `BlueprintPreview` (title, one-line
   description, default ports, settings spec), inspector fields in `BlueprintNodeFields`, the API mapping
   in `blueprintbackend.cpp`, a `node-docs.json` entry for the details window (with the everyday
   `keywords` the node search matches), a family and icon in
   `BlueprintStyle`, and editor/live checks.

### Rules that make a node universal

- **No domain words.** A node operates on typed values, fields and paths, never on "tickets" or "orders".
  (The retired `order-clause` and `order-price` broke this rule.)
- **Any setting can come from a wire** (Phase 3). The same Read files node reads a fixed folder or the
  folder an Input supplies.
- **Works the same everywhere.** Inside a For each item, inside a Run blueprint, in a node test, from the
  canvas or Conversation. No node checks where it is running.
- **One effect path.** Files, commands and URLs go through the broker; nothing else writes outside the app.
- **Fails at a path.** Every error names the node and the field (`inputs.rows[3].price`), so On failure,
  For each errors and the trace can point at it.
- **Deterministic given its snapshot.** The same inputs, bindings and clock give the same outputs
  (models decode greedily). This makes replays, comparisons and evaluation meaningful.

---

## 2. The three examples

Notation: `Node (setting) → Node`. `⟨child⟩` is a saved blueprint called by Run blueprint or For each.

### A. Summarize one file (Phase 1)

```
Input folder ─→ Read files (pattern "report.md", max 1) ─→ Get first item ─→ Get field "text"
            ─→ Fill template "Summarize in five bullet points:\n{text}" ─→ Model (text reply, GGUF)
            ─→ Write file (markdown, path from Constant "summary.md") ─→ Output receipt
```
Two approvals: read the folder, write `summary.md`. Phase 3 replaces the fixed pattern with a wired one and
`Get first item` + `Get field` with `Pick item` + `Get field` paths.

### B. Literature table

`⟨Read one paper⟩` (child):
```
Input paper {path, name, text}
 ├→ Get field "text" → Split text (chunks of 6000 chars) → Pick item (first)
 │     → Fill template (extraction prompt) → Model (JSON {title, year, method, data, results, limits},
 │       constrained, On failure: retry 2 then fallback) ──→ Merge ─→ Merge objects ─→ Output row
 │                                          └ failed ─→ Reasoning (same prompt) ─┘       ↑
 └→ Get field "name" ────────────────────────────────── Build object {file} ────────────┘
```
Parent:
```
Input folder → Read files ("*.pdf", max 300) → For each ⟨Read one paper⟩ (on error: skip)
  results → Sort rows (year, descending) → Write file (csv, "literature.csv")
  results → Join (item template "{title} ({year}): {results}") → Reasoning ("Write a synthesis of trends")
          → Write file (markdown, "synthesis.md")
  errors  → Join → Output "Papers that could not be read"
```
Phase 1 version: no Split text, Pick item, Merge or Join; the child prompts with the whole text, so long
papers fail and land in `errors`. Phase 2 adds constrained JSON and the Reasoning fallback. Phase 3 completes it.

### C. Support inbox triage

Five small blueprints, each useful on its own, composed into the morning job.

`⟨Triage one email⟩` — "extract fields from any text" (Phases 1–2):
```
Input email → Get field "text" → Fill template (triage prompt)
  → Model (small, JSON {queue, priority, customer, order_id, refund_amount, summary},
           constrained, On failure: retry 2 then fallback) ──────────────→ Merge → Validate data → Output triage
                       └ failed → Reasoning (same prompt, JSON) ──────────────┘
```

`⟨Answer one email⟩` — "answer a question from my documents" (Phase 3):
```
Input email text ─→ Knowledge search (scope: the "Support policies" documents, top 5)
                 ─→ Fill template ("Reply to:\n{email}\nUsing only:\n{context}\nCite as [n].")
                 ─→ Model (text) ─→ Extract with pattern (all "\[(\d+)\]") ─→ Calculate "count(cites) > 0"
                 ─→ Build object {draft, cites, grounded} ─→ Output answer
```

`⟨Apply rules⟩` — "flag values over a limit" (Phase 3):
```
Input triage ─→ Get field "refund_amount" ┐
             ─→ Get field "priority" ─────┼→ Calculate "refund > limit or priority >= 4" ─→ Branch
Constant limit (100) ─────────────────────┘                                                │
   true  → Fill template "Needs review: refund {refund} or priority {priority}" ─→ Merge ─→ Build object
   false → Constant "Auto-reply allowed" ─────────────────────────────────────────┘    {review, reason} → Output
```

`⟨Process one email⟩` — the per-item unit (Phase 3):
```
Input email → Run blueprint ⟨Triage one email⟩ → Run blueprint ⟨Apply rules⟩ ┐
            → Get field "text" → Run blueprint ⟨Answer one email⟩ ────────────┼→ Merge objects → Output row
            → Get field "name" → Build object {file} ─────────────────────────┘
```

`⟨Morning inbox⟩` — the whole job:
```
Input folder (Phase 5: filled by the folder trigger with only the new files)
  → Read files ("*.txt", max 500) → For each ⟨Process one email⟩ (on error: skip)
  results → Write file (csv, path from Fill template "triage-{date}.csv" + Current date)
  results → Summarize rows (group by queue: count, average priority) → Fill template (report)
  results → Filter rows (review = true) → Pluck "file" → Join ("\n- ")      ─→ Fill template → Write file (markdown)
  errors  → Join ─────────────────────────────────────────────────────────┘
  csv receipt → Run command ("scripts/notify.sh {path}")                       (Phase 4)
```

`⟨Learn from corrections⟩` (Phase 5):
```
Dataset (corrected triage rows) → Save to dataset ("Triage examples") → Train adapter (base: the small model)
Evaluate view: case file of labeled emails × ⟨Triage one email⟩ → pass rate per field, kept with the revision.
```
For each rejects children that need approvals, so every approval in C happens once in the parent
(read the inbox, write two files, run one command), never once per email.

---

## 3. Nodes by phase

Each entry lists: **Contract** (kind · operation, ports, settings), **Runs** (what execution does),
**Checks and limits**, **Effects**, **Editor**. "Wireable" lists the settings that can come from a wire
once Phase 3 lands.

### Phase 0: kept as they are (used by the examples)

| Node | Contract | Runs |
| --- | --- | --- |
| Input · Read run input | `input` · `input`; → `value` (any) | Returns `request.inputs[node.id]`. |
| Dataset · Provide JSON rows | `dataset` · `dataset-rows`; → `rows` (array, row schema required) | Inline rows, or a registered dataset frozen in `Bindings.datasets` (16 MiB total). |
| Output · Return value | `output` · `output`; `value` → `value` | Its value becomes `results[node.id]`. Several allowed. |
| Parse JSON | `transform` · `parse-json`; string → any | `checked_json(json.loads(text))`. |
| Provide a constant | `transform` · `constant`; → `value` | Returns `parameters.value`, validated at save time. |
| Build an object | `transform` · `build-object`; named inputs → object | Returns the inputs dict. |
| Fill a text template | `transform` · `template`; named inputs → string | `{name}` filled, non-text as JSON, `{{`/`}}` literal. Unknown fields fail the static check. |
| Compare two values | `transform` · `compare`; `left`, `right` → boolean | Seven operators; ordered ones need numbers. |
| Choose a value | `transform` · `choose`; `condition`, `if_true`, `if_false` → value | Both inputs are computed; Branch (Phase 2) is the one that skips work. |
| Validate data | `transform` · `validate`; value → value | `validate_value` against a saved `ValueSchema`; fails at the path. |
| Sort rows | `transform` · `sort`; rows → rows | Stable; rows without the field go last. |
| Model · Generate a response | `model` · `generate`; named inputs → named outputs | One input becomes the user message (non-text as JSON), system prompt, greedy decode, `decode_answer` maps JSON or text to ports. Torch/PEFT with adapter switching; GGUF from Phase 1. |
| Reasoning · Reason through a task | `reasoning` · `reason` | Same as Model with thinking on and a 1024-token default; only thinking checkpoints. |

### Phase 1: batch and files (`PRIORITY1_PLAN.md`, Tasks 1–12)

**Built** in November 2026, with W4 and W5 running in the live check.

Also removes the Adapter card, Pass through, Format as text and the hidden Pi tool step (legacy only).

**Read files**
- Contract: `files` · `read-files`; `folder` (string) → `files` (array of `{path, name, text}`).
  Settings `pattern` (glob, default `*`, max 256 chars), `max_files` (1–1000, default 200). Wireable: `pattern`, `max_files`.
- Runs: builds `ReadFilesAction(target=folder, pattern, limit)`; the broker resolves the folder inside the
  run's working directory, asks once for the whole folder (the card shows the count and sample names),
  then reads. txt/md/html/pdf go through the Knowledge extractors (`detect_kind`, `extract_text`); other
  files as UTF-8 with replacement; a NUL in the first 4 KiB marks a binary file, which is skipped and named
  in the receipt. Rows are sorted by path, so runs are repeatable.
- Checks and limits: at most 1000 files, rows count toward the 32 MiB trace. Not allowed inside For each.
- Editor: Tools family, `folder-open` icon, pattern and max-files fields.

**Write a file**
- Contract: `files` · `write-file`; `path` (string), `value` (any, type set by the wire) → `receipt`
  (object `{path, bytes}`). Settings `format` (text / json / csv / markdown), `overwrite` (default no). Wireable: both.
- Runs: `format_content(value, format)` (CSV takes an array of objects with a union header, Markdown
  renders an array of objects as a table and anything else as text). Then `WriteAction`; the approval card
  shows the path, size, overwrite and a preview. Writes a temp file beside the target and `os.replace`s it,
  so a reader never sees half a file.
- Checks and limits: at most 16 MiB; refuses an existing file unless `overwrite`. Not allowed inside For each.

**Run a blueprint**
- Contract: `workflow` · `run-blueprint`; `blueprint_id`, `revision` (pinned). Ports derived from the child
  by `child_ports`: one input per child Input node, one output per child Output node, with the child's types.
- Runs: `run_subgraph(child, inputs, ctx)` executes the child's graph inline in the same worker and model
  session (a nested run would deadlock the single worker). The child's steps are kept on the parent step
  (`Step.children`). A child failure fails the parent step with the child's issue and `path = child:<id>`.
- Checks and limits: the child revision is frozen in `RunSnapshot.children` at queue time; a deleted or
  edited child does not change a queued run. Nesting depth at most 3; a blueprint that calls itself, directly
  or indirectly, is a `cycle` issue.
- Editor: Workflows family (new colour token), a blueprint picker of published revisions; picking one
  rebuilds the ports and asks before dropping wires; "needs a blueprint to run" until one is picked.

**For each item**
- Contract: `workflow` · `for-each`; `blueprint_id`, `revision`, `item_input` (the child Input that gets
  each item), `on_error` (stop / skip), `max_items` (1–1000, default 200). Ports: `items` (array of the
  item type) plus the child's other Inputs (passed unchanged to every item) → `results` (array of the
  child's single Output) and `errors` (array of `{index, code, message}`). Wireable: `on_error`, `max_items`.
- Runs: `run_for_each` calls `run_subgraph` once per item, in order, checking the stop event between
  items, publishing `progress {done, total}` after each, and recording an `ItemSummary` (status, duration,
  error) per item. Results keep item order; skipped items leave no hole in `results` and appear in `errors`.
- Checks and limits: more items than `max_items` fails before any item runs. The child must have exactly
  one Output. A child that needs approvals (Files, Run command) is rejected, so one run never asks 500
  times. Only the failed item's child steps are kept in the trace, to stay within 32 MiB.
- Editor: "Item goes to", "If an item fails", "Item limit"; the canvas shows "12 / 200" while it runs; the
  trace lists items as rows with status pills.

**GGUF models in Model and Reasoning** (runtime, not a node)
- `BindingResolver.model` accepts a ready GGUF registry entry (`ModelSnapshot.format = "gguf"`).
- `BlueprintSession` routes each step to `TorchBlueprintSession` or `LlamaBlueprintSession` and keeps only
  one loaded. llama.cpp renders the chat template with `enable_thinking` for Reasoning and keeps the text
  after `</think>`. Adapters stay Torch-only (llama.cpp fixes adapters at load time).

### Phase 2: control flow and reliability

**Built** in November 2026 as `PHASE2_PLAN.md` describes.

New runtime foundation: **absent values and skipping.** A step's output port may be *absent* (not
produced). A node with any input wired from an absent port does not run; its step is `skipped` with the
reason "not on the path taken", and its own outputs are absent. Only Merge has optional inputs. Skipped
Output nodes leave no result; a run passes if every step either passed or was skipped. This is additive:
`skipped` is already a `StepStatus`. Inside For each and Run blueprint it works the same way.

**Branch**
- Contract: `flow` · `branch`; `condition` (boolean), `value` (any) → `true`, `false` (both the value's type).
- Runs: emits `value` on exactly one port; the other is absent, so everything downstream of it is skipped.
  Unlike Choose, the path not taken costs nothing (no model call).
- Editor: new Flow family; the canvas dims the skipped path after a run.

**Merge**
- Contract: `flow` · `merge`; 2–8 optional inputs `a`…`h` of one type → `value`.
- Runs: returns the first input, in port order, that was produced. If none was, Merge is skipped too.
  Static check: all inputs share a compatible type; at least two are wired.

**On failure** (setting on every node)
- Contract: optional `on_failure {retries: 0–3, then: "stop" | "fallback"}` on the base `Node`. `then: fallback`
  adds an output port `failed` (object `{code, path, message, inputs}`).
- Runs: when execution or output validation raises `Problems`, a Model or Reasoning node retries up to
  `retries` times with the error appended to the conversation ("Your answer failed at `outputs.priority`:
  Expected integer. Return only the corrected JSON."). Other nodes retry only for transient errors
  (runtime unavailable), never for bad data. If it still fails and `then` is `fallback`, the normal outputs
  are absent and `failed` is produced, so the failure path runs instead of the run stopping.
- Trace: `Step.attempts` (each attempt's issue) and `Step.diverted` (the issue that sent it to the fallback).
  The step card shows "Passed after 2 retries" or a warning "Took the failure path".

**Constrained JSON** (Model and Reasoning setting)
- Contract: `constrain: bool`, default true for JSON replies.
- Runs: the output port schemas become a grammar. llama.cpp: a GBNF grammar built from the `ValueSchema`
  (`LlamaGrammar`). Torch: a logits processor driven by a small JSON-prefix state machine over the same
  bounded schema subset (types, required properties, items; no enums or patterns), so the model can only
  emit valid JSON of the right shape. Reasoning constrains only the text after the thinking block.
- Why: removes most invalid replies from small models; On failure handles what is left (wrong values).

### Phase 3: data helpers and wired settings

**Built** in November 2026 as `PHASE3_PLAN.md` describes; example B runs without a model in the live check.

New runtime foundations:
- **Wired settings.** Each operation declares which settings may be wired (the "Wireable" lists). When an
  input port with a setting's name exists, its value replaces the stored setting for that run and is checked
  against the setting's rules at run time, failing at `inputs.<setting>`. The port's type is fixed by the
  setting. The inspector shows a "take from a wire" pin on each wireable setting.
- **Paths.** One shared parser (`blueprints/paths.py`) for `a.b[0].c`, used by Get field, Pluck, Filter rows,
  Sort rows and Summarize rows. Missing segments fail at the path unless the node has a `default`.
- **Run clock.** `RunSnapshot.clock` is set when the run starts; Current date reads it, so every node and
  every For each item in one run sees the same time, and a replay gives the same answer.

All data helpers are `transform` operations with `parameters`, so they reuse the existing contract,
validation and editor setting rows.

| Node | Ports | Settings (wireable in italics) | Runs, checks and limits |
| --- | --- | --- | --- |
| **Get field** (replaces Get object field) | object → value | *path*, *default* (optional) | Follows the path; wrong type or missing → error at the path, or the default. Old `field` graphs load as a one-segment path. |
| **Pick item** (replaces Get first item) | array → value | *position* first / last / index, *index* (negative counts from the end), *default* | Empty or out of range → error or default. |
| **Summarize rows** (replaces Count items) | rows → object, or array when grouped | *group_by* path (optional); measures `[{op: count/sum/average/min/max, field, as}]` | One pass; non-numbers in sum/average fail at the row path. Grouped output is one row per group, in first-seen order. |
| **Pluck field** | rows → array | *path* | One value per row, in order; missing → error, or skip with `skip_missing`. |
| **Split text** | string → array of strings | *mode* lines / paragraphs / sentences / chunks / separator; *size* (100–100,000 chars), *overlap* (≤ size/2), *separator* | Chunks break on whitespace when possible. At most 10,000 pieces. |
| **Join** | array → string | *separator*; *item_template* (optional, `{field}` per item, like Fill template) | Strings join as they are; objects need an item template; other values become JSON. |
| **Extract with pattern** | string → string, array or object | *pattern* (≤ 512 chars), *mode* first / all / groups, *ignore_case*, *default* | Uses the `regex` package with a 1 s timeout per call (added to base dependencies), so a bad pattern cannot hang the worker. Input at most 1 MiB. |
| **Calculate** | named number or boolean inputs → number, integer or boolean | *expression* | Parsed with Python `ast` against a whitelist (numbers, names of inputs, `+ - * / // % **`, comparisons, `and or not`, `min max abs round floor ceil count`); never `eval`. Divide by zero or a non-finite result fails. Replaces `order-price`. |
| **Merge objects** | 2–8 objects → object | — | Shallow, later inputs win. Output schema is the union of the input properties. |
| **Current date** | → string | *format* iso / date / time / pattern (`YYYY-MM-DD HH:mm`), *zone* local / UTC | Reads the run clock. |
| **Filter rows** (upgrade) | rows → rows | `conditions [{path, operator, value}]`, *match* all / any | Old single-condition graphs load as one condition. |
| **Knowledge search** (upgrade) | query → results, context | *scope* (document ids, optional), top k, min score | Restricts retrieval to the chosen documents; if the store cannot filter, it over-fetches (4× top k) and filters. Scope ids are checked at binding time. |

### Phase 4: actions

**Built** in November 2026 (`PHASE4_PLAN.md`), with W6 running in the live check. Run command does not
use a shell: the template is split into words when checked and each field fills only its own word, which
replaces the `shlex.quote` design below and keeps the same promise on every platform. The receipt has
combined `output` rather than separate `stdout` and `stderr`.

Split the generic Tool · Request approval (which needed a hand-built action object) into explicit nodes
whose fields take wires. Request approval becomes legacy-only; old graphs still run.

**Run command**
- Contract: `tool` · `run-command`; inputs named by the template's fields → `receipt {exit_code, stdout, stderr}`.
  Settings `command` (template, e.g. `scripts/notify.sh {path}`), `timeout_s` (1–600, default 60),
  `allow_failure` (default no).
- Runs: every `{field}` value is shell-quoted (`shlex.quote`) before it is placed, so a value can never add
  a command. The broker shows the exact final command for approval, runs it in the run's working directory
  and returns the receipt. A non-zero exit fails the step unless `allow_failure`.
- Checks: not allowed inside For each; never pre-approved (Phase 5 standing approvals exclude commands).

**Open**
- Contract: `tool` · `open`; `target` (string: path in the working directory or an http(s) URL) → `receipt`.
- Runs: the existing open action through the broker.

### Phase 5: around the nodes

**Built** in November 2026 (`PHASE5_PLAN.md`), with examples A, B and C bundled. Differences from the
design below: triggers fill the folder Input and an optional new-names Input that Read files takes as
`names`; standing approvals are saved with the trigger; the Evaluate view runs each case through
`run_subgraph` (the For each path) instead of generating a parent graph, and opens as a dialog from Test cases.

**Save to dataset**
- Contract: `dataset` · `append-rows`; `rows` (array of objects) → `receipt {dataset_id, rows_added, total}`.
  Settings: an existing Training dataset, or a new dataset name.
- Runs: appends JSONL under `DatasetStore`'s lock and updates the row count. It writes only to the app's own
  storage, so it needs no broker approval, but it never runs in fixture mode, and the run summary lists it
  under "Changes made". Allowed inside For each.

**Train adapter**
- Contract: `training` · `train-lora`; `dataset_id` (string, usually wired from Save to dataset) →
  `receipt {job_id}`. Binding: the base model. Settings: the Training panel's preset (epochs, rank, learning rate).
- Runs: queues a job through the existing training service and returns at once; it does not wait for hours
  of training. Asks for approval (a "Start training" card with the dataset size and estimated time),
  because it takes the GPU. Not allowed inside For each.

**Triggers** (blueprint start settings, not nodes)
- Schedule (daily at a time, or every N minutes) and folder watch (folder, pattern, settle time). The
  trigger fills a chosen Input with the folder path, or with the list of new files. Runs only while the app
  or its backend is running; missed schedules run once at start-up.
- Unattended runs cannot wait for a person, so a trigger carries **standing approvals**, granted when the
  trigger is saved and listed beside it: reading the watched folder, and writing inside one chosen output
  folder. They match the action kind and the resolved path exactly. Commands and training are never
  pre-approved; a triggered run that reaches one waits for a person and notifies.

**File and folder inputs**
- Input gains `input_type: json | file | folder` (default json). Test cases and Conversation show a picker
  and pass the path as text, so Read files can take it directly.

**Evaluate view**
- Not a new runtime. It builds an ordinary parent graph: Dataset (cases with `expected`) → For each (the
  chosen child, then Compare against `expected` per field) → Summarize rows. The view shows the pass rate
  overall and per field, the failing cases, and keeps the report with the child's revision, so a new
  revision or adapter can be compared with the last one.

---

## 4. What each phase must prove

- **Phase 1:** A runs from the canvas with two approvals; B's Phase 1 version writes `literature.csv` for a
  folder of short papers; C's inbox reader writes `triage.csv` for three emails.
- **Phase 2:** in B and C, a forced bad reply from the small model is retried, then routed to Reasoning;
  the trace shows the attempts and the skipped path. A Branch that is false never calls its model.
- **Phase 3:** B handles a paper longer than the model's context and writes `synthesis.md`; C writes the
  CSV and the Markdown report with counts per queue and the review list; A takes its pattern from the Input.
- **Phase 4:** C's notify script runs once after approval with the CSV path quoted.
- **Phase 5:** C runs from a folder trigger with only new files and no person present (reads and writes
  pre-approved), saves corrected rows, queues an adapter, and the Evaluate view compares the two revisions.

Each phase is written up as its own plan, like `PRIORITY1_PLAN.md`, before any code for it.

## After the phases: connecting blueprints

**Built** in November 2026: the Connections dialog in the Blueprints library (`blueprintconnections.cpp`) over
`GET /blueprints/connections` and `PUT /blueprints/{id}/nodes/{node_id}/child` (`blueprints/connections.py`).

Example C is six blueprints that call each other. Once the phases are built, add a view that shows and
edits those connections directly: every blueprint as a card, Run blueprint and For each calls as links
between them (with the pinned revision), and a way to open, re-pin or replace a child from there.
Requested by the owner on November 27, 2026; designed after Phase 1 is complete.

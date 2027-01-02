# Local backend API

The desktop starts FastAPI on a random `127.0.0.1` port. For manual experiments,
start a separate disposable backend as shown in [installation](INSTALL.md), copy
its printed port, and set `MAGNITE_API` below. Routes and Pydantic schemas are the
contract; the running backend exposes `/docs` and `/openapi.json`.

```bash
export MAGNITE_API=http://127.0.0.1:REPLACE_WITH_PRINTED_PORT
curl --fail-with-body "$MAGNITE_API/health"
curl --fail-with-body "$MAGNITE_API/models"
```

`GET /models` refreshes existing Hugging Face cache snapshots and Ollama models.
Use `?source=huggingface` for offline Hub-cache discovery without an Ollama probe.
See [cache discovery rules and paths](development/BACKEND_PROCESS.md#4-model-library-discovery-pulls-and-deletion).

The examples contain deliberate placeholders for values from your own backend.
Do not expose this service through port forwarding or a public proxy: it provides
local-path and mutation operations. A backend started by hand, as above, has no
credential check by default. A legacy launch with `MAGNITE_API_TOKEN` checks
the token except on `/health`. Legacy launches publish no discovery record.

## Local service lifecycle

Run `magnite-backend --serve --home /absolute/private/folder` in the foreground.
The desktop passes `--desktop` and a launch credential. Both modes require
`Authorization: Bearer <credential>` even on `GET /health`. Both check Host,
bind one loopback socket and hold the same exclusive data lock. A second
owner exits 75. Stop a running terminal service before opening the desktop.

The data folder comes from `--home`, then `MAGNITE_HOME`, then `~/.magnite`
on Linux/macOS or `%APPDATA%/Magnite` on Windows. After listening, the owner
atomically publishes `run/backend.json` with `url`, `token`, `pid`, `version`
and `mode` (desktop or serve). See [credential handling](../SECURITY.md).
If the endpoint cannot be published safely, `--serve` fails. The desktop
logs a warning and continues without discovery, using its authenticated
launcher connection. Both modes still require the data directory lock.
Clients ignore unknown record fields and strictly validate the required ones.
Clients must verify private ownership, permissions, a matching live process
and the exact origin `http://127.0.0.1:<port>` before sending credentials.
Disable proxies and redirects, probe authenticated `GET /inference/status`
with a timeout and recheck the record for rotation. Never replay writes,
scan ports, remove records or start a second service on discovery failure.

- `POST /_terminal/stop` requires serve mode and an idle backend. Missing or
  invalid credentials return 401, desktop mode returns 403 and active work
  returns 409. On 200 shutdown is committed and update resume cannot reopen it.
- `POST /_desktop/shutdown` is scoped to desktop mode. Closing the desktop
  interrupts its training jobs. Serve skips the backend parent watcher.
  Training and download workers still follow their backend.
- Engine contention returns HTTP 409 with `code` equal to `busy` and a
  readable `detail` before streaming. Runtime dependency errors retain
  their separate `X-Magnite-Runtime` header.

### Running over SSH

Closing a viewer leaves the service alone. A foreground process can still
receive SIGHUP or be terminated on logout. For long jobs, review the optional
[user unit](../packaging/terminal/magnite.service.example), replace both paths
with absolute paths and save it as `~/.config/systemd/user/magnite.service`.
Run `systemctl --user daemon-reload` and `systemctl --user start magnite`.
The unit rate-limits journal messages and never restarts a stopped backend.
Check journal retention limits with the host administrator. Direct systemd
stop sends a signal and can interrupt work. Prefer the authenticated idle stop.

Check `loginctl show-user "$USER" -p Linger` or equivalent host supervision.
Before relying on persistence, record the main PID and start time with
`systemctl --user show magnite -p MainPID -p ActiveEnterTimestamp`, close
all logins and compare after reconnecting. Verify the same job ID advances.
A backend restart can interrupt jobs. No automatic resubmission occurs.

## Inference

Load a registered model ID (from `/models`) or a supported model reference:

```bash
curl --fail-with-body "$MAGNITE_API/inference/load"   -H 'Content-Type: application/json'   -d '{"model":"REPLACE_WITH_REGISTERED_MODEL_ID"}'
curl --fail-with-body "$MAGNITE_API/inference/status"
curl --fail-with-body -N "$MAGNITE_API/inference/chat"   -H 'Content-Type: application/json'   -d '{"messages":[{"role":"user","content":"Hello"}],"max_tokens":64,"stream":true}'
```

An explicit load `engine` may be `llamacpp`, `torch`, `vllm`, or `ollama`.
Inference uses the already loaded model; a `model` field in a chat request does
not load or switch models.

Stream frames use SSE `data:` lines with JSON objects, separated by blank lines:

```text
data: {"delta": "Hello"}

data: {"done": true, "finish_reason": "stop"}

```

When RAG supplies passages, a `sources` event precedes the reply deltas.
It contains an array of passages with `document_name`, a zero-based chunk
`index`, and the `text` included in the model context. Chat `rag.document_ids`
limits retrieval to the listed sources. Omitting it searches all indexed documents.
Context is packed from whole passages in rank order; only when not even the top
passage fits is it trimmed (at a sentence end), and the `sources` text is exactly
what the model saw.

The terminal event can instead be `{"error":"message"}`. A stream that ends
without `done` or `error` is incomplete. Startup errors may return an ordinary
non-2xx HTTP response before streaming starts. Clients must handle both.

`stream:false` returns JSON with `choices[0].message.content` for chat.
`POST /inference/completion` accepts `prompt`, `max_tokens`, `temperature`, and
`stream`; non-streaming completion returns `choices[0].text`. The response shapes
are OpenAI-like, but routes and SSE frames are not a drop-in OpenAI API.

```bash
curl --fail-with-body "$MAGNITE_API/inference/chat"   -H 'Content-Type: application/json'   -d '{"messages":[{"role":"user","content":"Summarize my documents"}],"rag":{"enabled":true,"top_k":4},"max_tokens":64,"stream":false}'
curl --fail-with-body -X POST "$MAGNITE_API/inference/unload"
```

RAG requires indexed documents and enough remaining context. Loading/unloading
and adapter changes can be rejected while generation owns the model. Closing a
stream requests cleanup; native work may stop only after yielding or returning.

## Blueprints

Blueprint runs use deterministic transforms and dataset snapshots. Select
`mode: "local"` for Torch/PEFT generation, or `mode: "fixture"` to replay
provided responses. Existing requests default to fixture mode.

| Operation | Route |
| --- | --- |
| List saved blueprints | `GET /blueprints` with optional `limit` and `offset` |
| Save a new blueprint or add a revision | `POST /blueprints` or `PUT /blueprints/{id}` with the document as JSON |
| Delete a blueprint | `DELETE /blueprints/{id}?expected_revision=N`. Existing run snapshots and approval records remain available. |
| Read a saved blueprint | `GET /blueprints/{id}` with optional `revision`. The default is the latest revision. |
| Check graph and local bindings | `POST /blueprints/validate` with a document. The result has `valid` and `issues`. |
| Check local runtime support | `POST /blueprints/capabilities` with a document. Reports device, estimated memory, context and thinking support by model node. |
| List local checkpoint options | `GET /blueprints/checkpoints` lists eligible local Transformers and GGUF checkpoints, each with `format`. `GET /blueprints/checkpoints/{model_id}` checks `format`, context size, thinking support, and compatible adapters for one checkpoint (always none for GGUF). |
| Export or import the portable document | `GET /blueprints/{id}/export` with optional `revision`, or `POST /blueprints/import` with the exported JSON |
| Train an adapter for a node | `POST /blueprints/{id}/nodes/{node_id}/training` with typed `examples`, optional `revision`, and optional training `settings`. Returns an ordinary training job. |
| Bind an existing or trained adapter | `PUT /blueprints/{id}/nodes/{node_id}/adapter` with the current `revision` and either `adapter_id` or a completed `training_job_id` for that node. Returns a new revision. |
| Queue a run | `POST /blueprints/{id}/runs` with `inputs`, optional `revision`, and `mode`. Fixture mode takes `fixtures` for Model, Reasoning and Tool nodes. Use the query `surface=chat` for a saved workflow launched in chat. Returns HTTP 202 with a run ID. |
| Queue an isolated node test | `POST /blueprints/{id}/node-tests` with the blueprint `name`, the full `node` contract, and named `inputs`. It runs locally without other nodes and returns HTTP 202. An Input node takes its test value under `inputs.value`. |
| Read history or details | `GET /blueprints/runs` with optional `blueprint_id`, `project_id`, `surface`, `active`, `limit`, and `offset`. `GET /blueprints/runs/{run_id}` includes the snapshot, per-step trace, and results. |
| Follow or replay events | `GET /blueprints/runs/{run_id}/events` |
| Cancel a run | `POST /blueprints/runs/{run_id}/cancel` returns the persisted run status. Repeating the request is safe. |

The desktop keeps incomplete graphs as local drafts. To publish one by a
client-generated ID, use `PUT /blueprints/{id}?expected_revision=0` with a
32-character lowercase hexadecimal ID. For edits, pass the revision the draft
was based on. Repeating the same save after a response is lost returns the
already-saved revision; a competing edit returns HTTP 409.

A node test is available before publication. Its run includes `test_node`,
and uses revision 0 when the tested node does not match the current saved
revision. Its result maps the tested node ID to its named outputs. A test of a
Tool node requires the same authenticated launch and approval broker as a full
local run.

### Blueprint projects

A project groups blueprints and gives their runs one folder on disk. Each blueprint belongs to exactly
one project. Two projects are built in and cannot be deleted: **My workflows** (folder
`<data folder>/tool-workspace`), which holds every blueprint saved without a project, and
**Examples** (folder `tool-workspace/examples`), which holds the bundled examples. Their folders follow the data folder and
cannot be changed or used by another project. A project's
folder contains a `magnite-project.json` manifest (`magnite_project`, `id`, `name`) so a moved
folder can be linked again.

| Operation | Route |
| --- | --- |
| List projects | `GET /blueprints/projects`. Built-in projects come first, then the most recently changed. Each summary has `id`, `name`, `description`, `tint`, `folder`, `folder_exists`, `builtin` (`workflows`, `examples` or null), `workflow_count`, `last_run` (newest run, single-node tests left out) and `updated_at` (the project or its newest workflow). |
| Create a project | `POST /blueprints/projects` with `name` (1–80 characters, unique ignoring case), optional `description` (500 characters), `tint` (`orange`, `purple`, `blue`, `green`, `amber`, `slate`), `folder` (an absolute path; `~` is expanded) and `template` (`a`, `b` or `c`). Without `folder`, the folder is `~/Magnite/projects/<slug>`, with `-2`, `-3` … when that name is taken. Returns HTTP 201 with the project and its `workflows`. HTTP 409 for a name in use or a folder another project's manifest claims; HTTP 422 for a folder inside the data folder (other than `tool-workspace`), a file, a relative path or one Magnite cannot write. |
| List templates | `GET /blueprints/projects/templates` returns `id`, `name` and `workflows` for each bundled example that can start a project. A template copies its workflows into the project, child workflows pinned to the copies, and writes its sample files under the project folder's `examples/`. |
| Read a project | `GET /blueprints/projects/{project_id}` returns the summary and `workflows` (latest revisions, newest first). |
| Change a project | `PUT /blueprints/projects/{project_id}` with any of `name`, `description`, `tint` and `folder`. A new folder is used as it is: files are not copied or moved, and the old folder is left alone. HTTP 409 for a new folder on a built-in project. |
| Delete a project | `DELETE /blueprints/projects/{project_id}` returns HTTP 204. The folder and its files stay on disk and the project's blueprints move to My workflows. HTTP 409 for a built-in project or while a run of its blueprints is queued or running. |
| Link a folder | `POST /blueprints/projects/open` with `{"folder": "..."}`. A manifest naming a known project points that project at the folder; otherwise the project already using the folder is returned, or a new project named after the manifest or the folder is created. |
| Move a blueprint | `PUT /blueprints/{id}/project` with `{"project_id": "..."}` returns the blueprint summary with its new `project_id`. |
| Export a project | `GET /blueprints/projects/{project_id}/export` returns a zip: `magnite-project.json`, `workflows/<id>.json` (latest revisions) and `files/…` (the folder's regular files; symbolic links are skipped). HTTP 413 when the files exceed 500 MB; HTTP 422, naming the files, when a file name could not be restored on import (a backslash anywhere, or a colon on Windows). |
| Import a project | `POST /blueprints/projects/import` with `{"path": "<zip on this computer>"}` creates a new project (name suffixed ` (2)` when in use) in a new folder under `~/Magnite/projects`, with new blueprint IDs and child references remapped. Unsafe member names (absolute, `..`, backslashes) return HTTP 422 before anything is written. |

`POST /blueprints`, `POST /blueprints/import` and `PUT /blueprints/{id}?expected_revision=0`
accept a `project_id` query; it applies only when the save creates the blueprint. Blueprint
summaries carry `project_id`. A run, node test or trigger without `working_directory` uses its
project's folder; when that folder is missing it is refused with HTTP 409 and a message to locate it. Runs in the
built-in projects keep using `tool-workspace`, which is created when missing.

`GET /blueprints/runs?active=true` returns queued or running records, including
runs waiting for a tool approval. Running a saved blueprint from chat records
`surface: "chat"`. Ad hoc Tool mode runs additionally have `tool_chat: true`
and expose their final assistant text at `results.reply.text`.

A portable document has `version: 1`, a name, nodes, and edges. Each edge connects
`source: {"node": "...", "port": "..."}` to a corresponding `target`. Port
names are keys in the node's `inputs` and `outputs` maps. The optional LoRA link
uses the reserved target described below. Edges must form a DAG and each data
input port must have one source. Declared types must agree on connected
ports and shared nested fields, with integer outputs accepted by number inputs.
The runner validates constraints on both sides as values pass through the graph.
Schemas support `string`, `integer`, `number`, `boolean`, `object`, `array`,
and `null`, with `minLength`, `minimum`, `items`, `properties`, `required`,
and `additionalProperties` on the applicable types.

| Node kind / operation | Inputs → outputs |
| --- | --- |
| `input` / `input` | Run request `inputs[node_id]` → `value` |
| `dataset` / `dataset-rows` | Inline `binding: {"source":"inline","rows":[...]}` or registered `binding: {"source":"local","dataset_id":"..."}` → `rows` with an array schema and a declared `items` schema |
| `transform` / `pass`, `parse-json`, `field`, `first`, `count`, `format` | `value` → `value`. `field` takes `parameters: {"field":"..."}`. |
| `transform` / `constant` | `parameters: {"value": ...}` → `value`. The JSON literal must match the output contract. |
| `transform` / `build-object` | One to sixteen named data inputs → object on `value`. Input keys become fields in the object. |
| `transform` / `template` | Named data inputs plus `parameters: {"template": "..."}` → string on `value`. `{key}` must name an input; `{{`/`}}` are literal braces. |
| `transform` / `compare` | `left`, `right` plus `parameters: {"operator": ...}` → boolean on `value`. Operators: `equals`, `not-equals`, `greater`, `greater-or-equal`, `less`, `less-or-equal` (numbers), `contains` (text in text, or value in array). |
| `transform` / `choose` | `condition` (boolean), `if_true`, `if_false` → `value`. Both choices must be compatible with the output. |
| `transform` / `filter` | `rows` (array of objects) plus `parameters: {"field", "operator", "value"}` → matching `rows`. Operators as for `compare`. Rows without the field are left out. |
| `transform` / `sort` | `rows` plus `parameters: {"field", "descending"}` → sorted `rows`. Missing fields sort last; mixed value kinds fail. |
| `knowledge` / `search` | `query` (string) → `results` (array) and `context` (string). Optional `top_k` (1–50) and `min_score` (0–1) override the Knowledge settings. Fails with `knowledge_unavailable` when embeddings or documents are missing. |
| `transform` / `validate` | `value` plus `parameters: {"schema": {...}}` → the same `value`. Port types must match the schema type. A mismatch fails with `invalid_value` at the field path. |
| `transform` / `order-clause`, `order-price` | `message` and one-based `index` → selected clause. `clause` and extracted `fields` → validated order with prices. Both return through `value`. |
| `model` / `generate`, `reasoning` / `reason` | Declared input ports → declared output ports. Both bind `model_id` and optional `adapter_id`, and accept `system_prompt`, `response`, and `max_tokens`. |
| `adapter` / `lora` | Registered `adapter_id` → `adapter` (string resource reference). |
| `agent` / `pi-reply` | Retired. Graphs that contain it still parse, but validation reports `retired_node` until it is replaced with a Model node. |
| `tool` / `run-command` | Inputs named by the `{fields}` of `command` (any type) → `receipt` `{decision, outcome, exit_code, output}`. `command` is split into words with POSIX quoting when checked; the first word is the program and may not hold a field; each field fills only its own word (text as is, other values as JSON); at most 32 arguments. A program that runs its arguments as code (shells, interpreters, `env`, `xargs`, `ssh`, `git`, `find`, `awk`, `sed` and similar) is refused when any argument holds a field. On Windows a backslash in the command is refused; use forward slashes. `timeout_s` 1–600 (default 60); `allow_failure` (default false) returns a receipt for a non-zero exit instead of failing with `tool_nonzero_exit`. A value with a newline or control character fails at `inputs.<field>` before any approval. One `command` approval; no shell. Fixture mode takes a recorded receipt. |
| `dataset` / `append-rows` | `rows` (array of objects) → `receipt` `{dataset_id, name, rows_added, total}`. Exactly one of `dataset_id` (an existing Training dataset) or `dataset_name` (found by name, created on first use). Each row is normalized like an uploaded JSONL line; one that fits no sample shape fails at `inputs.rows[i]`. At most 5,000 rows per call; a dataset a training job is using is refused. Local mode only; no approval. |
| `training` / `train-lora` | `dataset_id` (string) → `receipt` `{decision, job_id, adapter_name}`. `binding.model_id` is the base checkpoint (Transformers only); `epochs` 1–100, `rank` 1–512, `learning_rate` (0, 1], `adapter_name`. One `train` approval, whose details show `dataset`, `rows`, `base_model` and the settings; it queues a Training job and returns. Local mode only; not allowed in For each children. |
| `input` / `input` with `input_type` | `json` (default), `file` or `folder`. File and folder Inputs need a string port. |
| `tool` / `open` | `target` (string: a path in the working directory or an http(s) URL) → `receipt` `{decision, target, outcome}`. One `open` approval. |
| `tool` / `approval` | Legacy; the editor no longer offers it. In local mode, an action object on `value` requests approval and produces `receipt` after dispatch. In fixture mode, `receipt` uses the supplied decision. |
| `tool` / `agent` | Only inside Tool mode's own runs (`tool_chat: true`); a saved blueprint containing it reports `retired_node`. Text or a chat message array on `value` starts Pi. `receipt` contains the final `text`. |
| `files` / `read-files` | `folder` (string), optional `names` (array of strings: read only these names; empty reads all) → `files` (array of `{path, name, text}`, plus `skipped: "binary"` for binary files). `pattern` (glob, default `*`) and `max_files` (1–1000, default 200). Local mode only; one `read-files` approval for the folder. Links that lead outside the folder are left out; at most 8 MiB of text; a document that cannot be read becomes a row with `skipped: "unreadable"` and `error`. |
| `files` / `write-file` | `value` (any) and `path` (string) → `receipt`. `format` is `text`, `json`, `csv` (an array of objects; the header is every key in first-seen order) or `markdown`; `overwrite` defaults to false. Local mode only; one `write` approval for the exact path, at most 16 MiB. |
| `workflow` / `run-blueprint` | `blueprint_id` and `revision` pin a saved child. Inputs are the child's Input node IDs and outputs its Output node IDs, with the child's types; a mismatch fails admission with `child_contract`. The step's trace has the child steps in `children`. |
| `workflow` / `for-each` | Like `run-blueprint`, plus `item_input` (the child Input that receives each item), `on_error` (`stop` or `skip`) and `max_items` (1–1000, default 200). Inputs are `items` (array of the item Input's type) and the child's other Inputs; outputs are `results` and `errors` (`[{index, code, message}]`). The step has `items` (`[{index, status, duration_ms, error}]`) and `progress` (`{done, total}`), and `children` for the first failed item. The child may not contain Tool or Files steps. |
| `transform` / `field` | `value` (object or list) → `value`. `parameters: {"path": "a.b[0]", "default"?: any}`; older `{"field": "name"}` still works. |
| `transform` / `pick` | `value` (array) → `value`. `parameters: {"position": "first" \| "last" \| "index", "index"?: int, "default"?: any}`. |
| `transform` / `pluck` | `rows` → `values`. `parameters: {"path", "skip_missing": false}`. |
| `transform` / `summarize` | `rows` → `value`. `parameters: {"measures": [{"op": "count" \| "sum" \| "average" \| "min" \| "max", "field"?, "as"}], "group_by"?: path}`; grouped results are one object per group in first-seen order. |
| `transform` / `split` | `value` (string) → `pieces`. `parameters: {"mode": "lines" \| "paragraphs" \| "sentences" \| "chunks" \| "separator", "size"?: 100–100000, "overlap"?: ≤ size/2, "separator"?}`; at most 10,000 pieces. |
| `transform` / `join` | `items` → `value` (string). `parameters: {"separator": "\n", "item_template"?}`. |
| `transform` / `extract` | `value` (string, ≤ 1 MiB) → `value`. `parameters: {"pattern" (≤ 512), "mode": "first" \| "all" \| "groups", "ignore_case": false, "default"?}`; `no_match` without a default, `pattern_timeout` after 1 s. |
| `transform` / `calculate` | Named number or boolean inputs → `value` (number, integer or boolean). `parameters: {"expression"}`, checked when saved; exponents above 64 and results beyond 1e308 fail. |
| `transform` / `merge-objects` | Inputs `a`…`h` (2–8 objects) → `value`. |
| `transform` / `now` | → `value` (string). `parameters: {"format": "iso" \| "date" \| "time" \| pattern with YYYY MM DD HH mm ss, "zone": "local" \| "utc"}`, from the run clock (`snapshot.clock`). |
| `flow` / `branch` | `condition` (boolean) and `value` → exactly one of `true` / `false` (the value's type). Steps wired only from the other port are `skipped`. Runs in fixture and local mode. |
| `flow` / `merge` | 2–8 inputs named `a`…`h` of one type → `value`, the first present input. Runs while any input is present; skipped when none is. |
| `output` / `output` | `value` → `value` and run `results[node_id]` |

`parse-json` takes a string, `field` takes an object, and `first` and `count`
take arrays. `count` returns an integer and `format` returns a string.

An Adapter node can connect its `adapter` output to the optional `adapter`
target of a Model or Reasoning node. Omit that target from the node's
`inputs` map. The runner resolves the link into the checkpoint's adapter
binding before execution. A checkpoint can have one Adapter link or a direct
`binding.adapter_id`. For an isolated test, supply the effective adapter
as `binding.adapter_id` on the test node.

`filter` also takes `parameters: {"conditions": [{"path", "operator", "value"}] (1–16), "match": "all" | "any"}`.
`knowledge` / `search` takes `documents` (Knowledge document ids) to search only those.

A node may take some settings from wires: an input port named after the setting replaces its stored
value for the run. The wireable settings are `field.path`, `field.default`, `pick.position`,
`pick.index`, `pluck.path`, `split.size`, `split.separator`, `join.separator`, `extract.pattern`,
`filter.match`, `sort.field`, `search.top_k`, `read-files.pattern`, `read-files.max_files`,
`write-file.format` and `for-each.max_items`; integer settings take `integer` ports and the rest
`string`. A wired value is checked against the setting's rules when the step runs and fails at
`inputs.<setting>`.

Any step except Input, Output, Branch and Merge can take `on_failure:
{"retries": 0-3, "then": "stop" | "fallback"}`. Retries apply to Model and
Reasoning steps and repeat the generation with the rejection reasons added.
With `then: "fallback"` a final failure produces only the step's `failed` port,
`{"error": {"code", "path", "message"}, "inputs": {...}}`, which edges may use
although it is not declared in `outputs`; the step's normal outputs are absent,
so their steps are skipped. Steps record `attempts` (the failed attempts' issues,
when the step retried) and `diverted` (the issue that sent it down the failure
path). A run passes when every step passed or was skipped. Model and Reasoning
nodes take `constrain` (default on for JSON replies): llama.cpp generates with a
grammar built from the output schema, Torch filters tokens to keep a valid
prefix; value rules are still validated afterwards.

Workflow steps run their pinned child revisions inline in the same run and
model session. Admission (`POST /blueprints/{id}/runs`) resolves every child
and reports `child_unavailable` (deleted revision), `workflow_cycle` (a
blueprint calling itself, directly or not), `workflow_depth` (more than three
levels) or `child_contract`. The run snapshot freezes the children in
`snapshot.children`. A child's failure fails the Workflow step with the child's
code and `path: "child:<child node id>"`. Files and Workflow nodes run only in
local mode (`local_only` otherwise), and runs or node tests containing Tool,
Files or Workflow nodes require the authenticated desktop launch.

Save requires a structurally valid graph. Validate, import, and run admission
also resolve registered datasets, local Transformers checkpoints, and compatible
PEFT adapters. Change registry IDs in the document before importing it into a
profile with different IDs. Import assigns a fresh blueprint ID and revision 1.
Graph or binding errors include a code and, where applicable, a node ID and path.

Local execution uses a registered, unquantized Transformers text checkpoint
with local Safetensors weights and tokenizer files, or a GGUF file run through
llama.cpp (greedy decoding, context from `context_size`, 8,192 tokens when automatic, no adapters). LoRA adapters must match
that checkpoint and support switching without shared biases. A local run holds
one Blueprint checkpoint at a time. Model loading, adapter selection, and
generation share the inference lock with chat. A loaded chat model contributes
to the machine's memory usage. Checkpoint estimates include runtime overhead and
the output token budget. The actual prompt and output must fit the checkpoint's
context window.

The system prompt and port values form the model prompt. One input is sent as
its value. Multiple inputs are sent as a JSON object keyed by port. With the
default `response: "json"`, one output uses the model's whole JSON value and
multiple outputs require a JSON object keyed by port. `response: "text"`
requires one string port. A Reasoning node can reference a separate checkpoint.
Its chat template needs an `enable_thinking` control and a `</think>` boundary.
Its token budget covers thinking and the final answer, and the runner validates
the final answer against its output ports.

To try the starter, save the returned `blueprint` with `POST /blueprints` and
submit a `samples[].request` to its run route. For real generation, bind adapters
for `select` and `extract` and submit the sample's `inputs` with `mode: "local"`.
To train those adapters, send the corresponding `training_examples` array to the
node's training route. Each example contains `inputs` and `outputs` maps keyed by
runtime ports. Training uses the node's prompt and learns the provided final answer.
After the job finishes, use its ID and the current revision on the adapter
route. An existing compatible adapter can be bound by ID.

A fixture has the shape `fixtures: {"node_id":{"outputs":{"port":"value"}}}`.
The `outputs` map uses the node's declared output ports. An optional `delay_ms`
from 0 to 5000 simulates a slow step. A run reports `mode: "fixture"`.
The executor supports up to 64 nodes
and 512 edges per document, 16 MiB of linked dataset files per run, and 32 MiB of
recorded step inputs and outputs per run.

The SSE stream emits named `run` and `node` events with an `id` and JSON `data`.
Pass the last received ID in `Last-Event-ID` or `?after=` to resume. The stream
closes after replaying the terminal event. Runs end as `passed`, `failed`, or
`cancelled`. Inspect the run detail for values and validation errors. Closing
the event stream leaves the run active. An interrupted run is marked failed on
startup with an `interrupted` error.

[`blueprints.db` storage and compatibility](development/BACKEND_PROCESS.md#9-storage-and-environment-reference)

## Tool chat and approvals

External actions require the authenticated desktop launch. To try the routes in
a standalone backend, start it with `MAGNITE_API_TOKEN` and supply the same
Bearer credential on requests. Pi uses the already loaded Torch, llama.cpp, or
local vLLM chat engine. Install the locked Pi dependencies with Node 22.19 or later.
[Pi integration and setup](development/blueprints/PI_INTEGRATION.md)

| Operation | Route |
| --- | --- |
| Check Pi and the loaded model | `GET /inference/tool-runs/capabilities` reports availability, engine, `label`, and `native_tools` |
| Start tool chat | `POST /inference/tool-runs` with `messages` and optional absolute `working_directory` |
| Inspect pending actions or review audit history | `GET /blueprints/runs/{run_id}/approvals` |
| Decide once | `POST /blueprints/runs/{run_id}/approvals/{approval_id}/decision` with the displayed `fingerprint` and `decision` of `approve_once`, `deny`, or `append_instead` |

Tool chat returns a normal run ID with `surface: "chat"`. Follow, reconnect,
or cancel using the Blueprint run routes above. Read the completed answer at
`results.reply.text`. The usual `/inference/chat` endpoint continues to
serve ordinary chat.

A local Blueprint can pass `{"action":"open","target":"..."}`,
`{"action":"read","target":"..."}`,
`{"action":"write","target":"...","content":"..."}`, or
`{"action":"command","executable":"...","arguments":["..."]}` to its
`approval` node. The run request may specify an absolute `working_directory`
for either surface. Its default is `tool-workspace/` under `MAGNITE_HOME`.
Write creates or replaces one regular file in an existing folder: UTF-8, at
most 16,000 bytes, no control characters except newline, carriage return and tab,
and no text direction overrides. Magnite's data folder is refused apart from
`tool-workspace/`. A pending write's `action` also has `replaces` and, when
replacing, `existing_bytes`. With `"append":true` the content is added to the
end of an existing file instead; the pending `action` then has `append`.
When the file reads as UTF-8 text and a replacement would lose every line of it,
or it is too large to compare, the `action` has `can_append`, and `append_instead` approves the same
content as an addition. The record then shows `decision: "approve_once"` with
`appended: true`. Any other action answers `append_instead` with `409`.
Open accepts a regular file, folder, or HTTP(S) URL. Read accepts a file or
folder and returns its text or listing in the receipt's `output`. Files steps
use two more kinds: `read-files` (`target` folder, `pattern`, `limit`; the
receipt's `data` holds the rows) and `write` (`target`, `content`,
`overwrite`). Their pending details show the file count and first names, or
the path, size and a preview; the fingerprint covers the whole content. Commands run
directly with the displayed executable, argument array, and working directory;
a command action may set `timeout` (1–600 seconds, default 30), shown as
`timeout_s` in its pending details.
Their receipt has `outcome`, `exit_code`, and combined `output` capped at
16,000 bytes. Open reports dispatch to the operating system. Output stays in
the run's step history and is never written to the approval audit.

When one model reply holds several tool calls, each is proposed in turn, in
order, with exact repeats dropped. The four-action limit counts each one.

The approval list also returns `output`, and `exit_code` for a command, on
finished `command` and `read` records. These come from backend memory, for the
50 most recent runs that produced output. They are never written to the audit or
sent as an event, and are absent after a restart.

SSE emits `approval` events containing the proposal ID, status, and
fingerprint. Fetch approval details to show the exact pending action. The
approval expires after 90 seconds. Display the normalized target or each
argument and the working directory before issuing a decision. A stale or
duplicate decision returns `409`. Another run's approval ID returns `404`.
Pending approvals close with the run on cancellation or interruption.
The event and audit history retain identifiers, kind, timing, and outcome.
Exact pending action details are available while the approval awaits a decision.

An attempt refused before approval is listed with status `rejected` and an
`outcome` reason: `not_found`, `folder_not_found`, `not_a_file`,
`shell_syntax`, `protected_location`, `invalid_request`, `action_limit`,
`unknown_tool`, or `incomplete_call`. Its `kind` is `open`, `read`, `command`,
`write`, or `unknown`, and its `action` names what was asked, never file content.
These records are held in memory only: they emit no event, cannot be decided,
and are gone after a restart.

## Other route groups

| Operation | Route / body |
| --- | --- |
| Hub search | `GET /models/search?q=...&limit=50&offset=0` (`limit` 1-100, `offset` 0-1000; each result has `downloaded`; 502 if the Hub is unreachable) |
| Hub download sizes | `GET /models/sizes?repo=owner/name&repo=...` (1-100 repos; exact bytes a download fetches, i.e. every file in the repo, or `null` if the Hub cannot say; never an error because the Hub is down) |
| Pull model / poll / cancel | `POST /models/pull` with `source`, `ref` (409 if another download of that source is running; asking for the running one returns its job); `GET /models/pull/{job_id}` (`status`: queued, running, done, error, cancelled; `bytes_done`, `bytes_total`, `progress`); `POST /models/pull/{job_id}/cancel` (202 while stopping, 200 if already finished) |
| Discover Hub models | `GET /models/discover?q=&limit=30&offset=0`; download-sorted results with optional task, architecture, language, format, parameter and context metadata |
| Hub model details | `GET /models/hub-detail?repo=ORG/NAME`; revision, bounded file inventory, exact repository bytes when all file sizes are known, configuration and publisher evaluation metadata |
| Delete model | `DELETE /models/{model_id}` |
| Ingest dataset | `POST /datasets/ingest` with absolute `path`, or `name`, `format`, `content` |
| List/read/delete datasets | `GET /datasets`, `GET /datasets/{id}`, `DELETE /datasets/{id}` |
| Start training | `POST /training/start` with `base_model`, `dataset_id`, training settings |
| Training resource estimate | `POST /training/estimate` with training settings; advisory local model/memory budget and measured-history duration calibration |
| Training capability probe | `GET /training/capabilities`; reports quantization availability and platform reason |
| Training history/status/cancel | `GET /training/jobs`, `GET /training/status/{id}`, `POST /training/cancel/{id}` |
| List adapters | `GET /adapters` |
| Hugging Face adapters for a model | `GET /adapters/hub?repo=org/model&limit=12&offset=0`; pass `next_offset` as `offset` for the next page |
| Download an adapter | `POST /adapters/pull` with `repo` and `base_model`, and `file` for one GGUF adapter file; follow or cancel the job through `/models/pull/{job_id}` |
| Models an adapter can be used with | `GET /adapters/{id}/models` lists the GGUF models it fits. For a standard adapter, `original` is `ready`, `no_pytorch` or `no_weights` for the model it was trained on, and `convertible` is false when `reason` rules out every GGUF model |
| Activate / clear adapter | `POST /inference/adapter` with `adapter_id`; empty string clears. `model` is a GGUF model's registry ID, or `original` for the model a standard adapter was trained on; without it the last choice is used |
| Export / download | `POST /adapters/export/{id}` (not for GGUF adapters), then GET the returned `download_path` |
| Import / delete | `POST /adapters/import` with local ZIP `path`; `DELETE /adapters/{id}` |
| RAG status/config | `GET /rag/status` (also reports the `embedder`, including `measured_chunks_per_s`, the speed of the last real ingest/reindex or `null`, kept in memory only, and the effective `chunking`, including `max_chunk_size`, the largest chunk in words that fits the model or `null` when unknown; clients should display these, not stored or hardcoded values, so the UI matches the parameters in use after any model change), `GET /rag/config`, `POST /rag/config` with partial settings (`model`, `truncate_dim`, `chunk_size`, `chunk_overlap`, `top_k`, `min_score`, `search_mode`). `status.search` reports the effective search `mode` (`hybrid` or `vector`), the configured `requested_mode`, whether the FTS5 `keyword_available`, and `rrf_k`. Changing the model or `truncate_dim` while documents exist returns 409; use reindex. |
| Progress | `GET /rag/activity` reports the running ingest or reindex: `active`, `kind`, `name`, `phase` (`extracting`, `chunking`, `embedding`, `saving`), `done`, `total` (chunks) and `waiting` (queued operations). Ingests and reindexes run one at a time; a request cancelled while queued leaves immediately, and cancelling a running one stops it within one batch with nothing stored. |
| Embedding models | `GET /rag/embedders`: supported models with token limit, dimensions, approximate memory and whether truncation is supported, plus `reference_chunks_per_s` (indexing speed by device kind, `cpu`/`gpu`, measured on `reference_hardware`, an Apple M1 with 8 GB), `recommended` (this machine's default) and `expected_device` (`cpu` or `gpu`). One model is loaded at a time and unloaded after 5 idle minutes. |
| Ingest/list documents | `POST /rag/documents` with `path` or `name`/`content`; `GET /rag/documents` |
| Retrieve | `POST /rag/query` with `query`, optional `top_k`, `min_score` (a cosine floor), `document_ids` and `search_mode` (`hybrid` default, or `vector`; overrides the configured mode for this query). Each result has `score` (cosine similarity), `match` (`vector`, `keyword` or `both`) and `fused_score` (the Reciprocal Rank Fusion value, `null` when only vector search ran). Hybrid search combines SQLite FTS5 keyword matching with vector search, so IDs and exact terms are found; if FTS5 is unavailable it falls back to vector only. |
| Delete/clear index | `DELETE /rag/documents/{id}`, `POST /rag/clear` (409 while a reindex runs) |
| Reindex | `POST /rag/reindex` with `model` and optional `truncate_dim` re-embeds the stored chunks (original files are not needed) and switches the library in one step. All or nothing: a failure, cancellation or low-memory stop leaves the index untouched. Errors: 400 empty model or unsupported truncation, 409 another reindex or an ingest conflict, 503 embeddings unavailable, memory guard stop or embedding failure. |
| Attach a file | `POST /attachments/extract` with `path` (a local file) and optional `max_tokens` (the reply reserve, default 256). Returns `name`, resolved `path`, `kind` (`text`, `md`, `html` or `pdf`), `bytes`, `chars`, `tokens` (the file as the model sees it, wrapped in `<attached_file name=… path=…>`), `exact` (false when no model is loaded and `tokens` is an estimate), `context_limit` and `text`. Refusals are 422 with `detail.code` (`not_found`, `not_a_file`, `unreadable`, `image`, `office`, `binary`, `unsupported`, `too_large_bytes`, `empty`, `too_long_for_model`, `pdf_unavailable`, `pdf_unreadable`) and a readable `detail.message`. Limits: 2 MB text, 25 MB PDF. |
| Context usage | `POST /inference/context-usage` with `messages`, `max_tokens`; returns `used`, `reserved`, `limit`, `fill`, `exact` (409 when no model is loaded; works during generation) |
| Compact a long chat | `POST /inference/compact` with `messages`, optional `previous_summary`, `max_tokens`, `target_fill`, `keep_recent`; returns `summary`, `covered`, `method` (409 while busy) |
| Runtime engine preference | `POST /inference/settings` with `engine_override`: 0 Auto, 1 vLLM, 2 llama.cpp; and optional `context_size`: the context for the next model loaded, in tokens (512–1,048,576), or 0 for automatic; and optional `use_gpu`: whether the next llama.cpp load may use the graphics card. Leave either out to keep its current value. Returns all three. |
| Prepare application update | `POST /updates/quiesce` with `{}`; 200 when idle, 409 while work is active |
| Desktop graceful shutdown | `POST /_desktop/shutdown`; requires a configured launch token; absent in tokenless developer mode |
| Cancel update maintenance | `POST /updates/resume` with `{}`; 200 restores request admission |

Update maintenance is implemented by ASGI middleware. Quiescing is refused while
HTTP responses/worker cleanup, training jobs or model pulls are active. Once
quiesced, new application requests return 503; `/health` and the maintenance
controls remain available. The desktop stops its backend before replacing the
application bundle. These endpoints coordinate lifecycle and do not implement
authentication themselves; the CLI access wrapper protects them when a token is
configured. Direct `uvicorn backend.server:app` bypasses that wrapper and the
data-directory lock. See [update architecture](development/RELEASE_PIPELINE.md).

Dataset ingestion accepts JSONL, CSV and plain text and stores normalized JSONL.
JSONL supports `messages`, `text`, `instruction`/`output` (with optional `input`),
`prompt`/`completion`, and `prompt`/`response` rows. A `prompt`/`response` pair
becomes user/assistant chat messages; both fields must be nonempty strings.
CSV files with `prompt,response` headers use the same chat normalization.

Training example body after dataset ingestion:

```json
{"base_model":"REGISTERED_MODEL_ID","dataset_id":"DATASET_ID","name":"demo","rank":2,"alpha":4,"target_modules":"all-linear","quantization":"none","max_steps":3,"max_length":64}
```

Training settings also accept `dropout` (default `0.05`, `0 <= x < 1`) and
`validation_split` (default `0`, range `0..0.5`). A nonzero validation split
requires at least two rows. Held-out rows are excluded from training and
`eval_loss` is logged at each epoch boundary. `TrainingJob.history` retains the
latest 1,000 metric entries with actual `step`, monotonic `elapsed_seconds`,
optional `epoch`, and the finite values present in each log: `loss`, `eval_loss`,
`learning_rate`, `grad_norm`. Missing metrics are omitted, not set to zero.
Existing jobs without these optional fields remain readable. See
[training visualisation](development/TRAINING_VISUALISATION.md) for UI behavior,
timing estimates and verification.

These APIs accept server-local paths, not multipart browser uploads. Use paths
accessible to the backend process. Check HTTP status and returned details rather
than treating a completed request as successful work.

### Import and lifecycle validation

- Deleting a dataset used by queued or running training returns 409.
- Dataset CSV fields allow up to 131,072 characters; malformed/oversized fields
  and invalid sample values return 400 with row details. UTF-8 BOMs are accepted.
- Adapter imports require valid LoRA configuration and safetensors weights.
  Pickle weights are unsupported. Missing/corrupt source files make export fail;
  successful exports each have their own immutable download URL.
- Optional inference `model` must match the loaded model (registered IDs resolve
  to their local snapshot); mismatches return 400 before generation begins.
  Disconnect monitoring applies to both streaming and non-streaming requests.
- Raw HTML/Markdown uses the same text extraction as file ingestion. PDFs require
  a file path; corrupt, encrypted, or textless PDFs return 400.
- Training cancellation remains available during saving. Cancellation accepted
  before adapter publication discards the saved output; after publication the
  job is terminal and cancellation is rejected.

### `GET /training/telemetry`

Lightweight device-wide compute readings, with no ML runtime imports. Returns
`device`, `accelerator`, `kind`, `used_bytes`, `total_bytes`,
`utilization_percent`, `temperature_c`, `power_w` and `detail`.
An available NVIDIA probe describes one GPU; memory is never summed across GPUs.
`accelerator` is `CUDA` for that, `VULKAN` for another vendor's card (name and memory
only), otherwise `SYSTEM`.
If GPU telemetry is unavailable, the response labels system/unified memory and
leaves unsupported scalars `null`. These are device-wide readings, not an
assertion that the selected training job uses that GPU. The desktop refreshes
this card while its training page is visible, with one request in flight.

### Settings and local diagnostics

Desktop and serve require the launch credential on all routes, including
`/health`. System routes are also covered by update quiescing.

- `GET /system/info`: backend version, OS/architecture, Python version, installed
  inference/training package versions and device telemetry. Missing packages and
  measurements are `null`; package inspection does not import ML runtimes.
  Installed packages do not guarantee hardware/model compatibility.
- `GET /system/capabilities`: hardware, engines and optional runtime bundles. Each bundle has
  `state` (`missing`, `installed`, `outdated`, `pending`), `downloadBytes`, `diskBytes` and
  `spaceBytes` (free space needed). `engines.torch.cudaReason` says why GPU training is not
  available, or is `null`.
- `GET /system/packages/install`: the running install; `phase` is `downloading`, `installing`,
  `checking` or `null`, and `done_bytes` / `total_bytes` are `null` when unknown.
- `GET /system/gpu`: `card` (`name`, `vendor`, `total_bytes`) or `null`; `llama`, what GGUF
  models run on when `use_gpu` is on: `vulkan`, `cuda`, `metal` or `cpu`; `use_gpu`, the switch;
  `restart_needed`, when the service started with the card switched off; and `training`, reserved (`null`).
  Add `?diagnostics=true` for an isolated, time-limited binding probe. It adds
  `build.offload` (boolean or null), `build.backend` (name or null) and
  `build.detail` (reason or null). These fields describe the selected binding.
  Actual model offload requires independent observation. See [Magnite Terminal](TERMINAL.md).
- `GET /system/storage`: resolved `data_directory` and Hugging Face `model_cache`,
  `workspace` and `models` objects (`bytes`, `complete`), `free_bytes` for the data
  volume, and `combined_locations`. Scans are bounded by time and entry count,
  exclude symbolic links and avoid counting nested locations twice. Incomplete
  scans are lower bounds. Cache storage is shared and may be outside app home.
- `GET /system/logs`: a bounded 64 KiB tail of the local vLLM log, with common
  credential patterns redacted, plus `truncated`. No arbitrary path is accepted.
  Logs can contain local file paths/model names and are never part of the default
  diagnostic report. A missing log is represented by explanatory text.

Chat export/deletion are native operations over the existing chat store, rather
than new backend routes. Export format `magnite-chat-export` version 1 contains
an `exported_at` timestamp and a `chats` array of complete existing chat records,
including branch trees. Export writes atomically and fails if a listed chat is
unreadable. It is a portable export, not an automatic backup/import feature.

The native Model Hub filters and sorts the loaded results. Its download action fetches the complete repository using the existing pull API. Metadata detail requests may cache a bounded `config.json` pinned to the returned revision. Missing metadata stays unknown.

`POST /models/import` registers a local GGUF file and returns its model record
with status 201. Send `{"path":"/absolute/path/model.gguf"}`. The registry
references the original file in place. Deleting its record leaves that file
on disk. Load the returned `local:` ID using Auto or llama.cpp.


## Blueprint triggers, evaluations and examples

- `GET/PUT/DELETE /blueprints/{id}/trigger`. `PUT` takes `{kind: "schedule" | "folder", enabled, schedule:
  {daily_at: "HH:MM"} | {every_minutes: 5–1440}, watch: {folder, pattern, settle_s 1–3600}, folder_input,
  names_input, inputs: {input_id: value}, working_directory, allow_read, allow_write_in}` and needs the
  desktop credential. Every Input must get a value. The response adds the resolved `folder`,
  `working_directory`, `standing` approvals (`read-files` of exactly the watched folder; `write` of a file
  directly in `allow_write_in`), `last_run_at`, `last_run_id` and `last_error`. The backend checks triggers
  every 15 s while it runs and always runs the latest revision. Approvals covered by a standing approval are
  recorded with `decision: "standing"`; other approvals in a triggered run wait up to 12 hours,
  while other triggered runs go on.
- `GET/PUT /blueprints/{id}/evaluation-cases` with `{cases: [{id, inputs, expected}]}` (at most 200; every
  Input needs a value and `expected` names Output node ids). `POST /blueprints/{id}/evaluations`
  `{revision?}` starts one (202) and returns the report; `GET /blueprints/{id}/evaluations` lists the last
  20; `GET /blueprints/evaluations/{id}` reads one; `POST /blueprints/evaluations/{id}/cancel` stops one.
  A report has `status`, `revision`, `total`, `done`, `passed`, `pass_rate`, `fields` (`{path: {passed,
  total}}`) and `cases` (each with `fields`: `path`, `expected`, `actual`, `passed`, or an `error`).
- `POST /blueprints/examples` saves the bundled examples not saved before in this data folder and returns
  `{saved: [keys]}`; the desktop calls it when it connects.
- `GET /blueprints/connections` lists `blueprints` (`id`, `name`, latest `revision`, `calls`, `called_by`,
  `trigger` kind) and `links` from every latest revision's Workflow steps (`parent_id`, `parent_revision`,
  `node_id`, `node_name`, `operation`, `child_id`, `pinned`, `latest`, `status`: `current`, `outdated` or
  `missing`).
- `PUT /blueprints/{id}/nodes/{node_id}/child?expected_revision=N` with `{blueprint_id, revision}` points
  one Workflow step at another child revision or blueprint and saves a new revision of `{id}`. The step's
  ports follow the child, edges to removed ports are dropped, and the result must validate (422 otherwise);
  a child that calls `{id}` is refused. A For each step keeps its item Input, or takes the child's only Input.

### Guarded Library operations

`GET /inference/status` advertises `resource_guards: true` for clients that
require guarded changes. On `POST /inference/load` or `POST /inference/unload`
the optional `expected_selection` object must include `loaded_model`, `engine`
(the engine name) and `active_adapter_id`, each nullable. Echo `loaded_revision`
from status in that object too. For load, pass the target record's opaque
`revision` from `GET /models` as `expected_revision` alongside `model`. This
identifies the Library path and GGUF variant, without hashing weight contents.
A mismatch under the operation lock returns 409 with code `model_changed`
before unloading. Guarded loads require a registered Library ID and resolve
weights offline. Legacy callers can omit these guards.

For a single GGUF variant, send `file` and `replace: false` on `POST /models/pull`
to protect cached alternatives. A detected replacement returns 409. A late
cache conflict fails the job without deleting competing weights. True or
omitted retains desktop replacement behavior. Only matching active requests
for the same repository and file share a model download ID.

### Guarded terminal training and adapter operations

Authenticated `GET /inference/status` advertises `training_guards` and
`adapter_guards` separately from the load/unload `resource_guards` flag.
Existing clients can omit these optional request fields.

- For `POST /training/estimate` and `POST /training/start`, send the same
  flat settings, registered `base_model` ID and `expected_revision` from
  the Library. The guarded path requires local training weights. The queue
  rechecks the revision before dispatch and reports an error if the base
  changed while waiting. The revision is transient. HTTP 202 start warnings
  are specific to the receipt.
- For `POST /inference/adapter`, send `expected_selection` as for a guarded
  unload, including `active_adapter_revision` from status. This identifies the
  loaded copy even if the Library now has a new one. On activation also send
  `model` and `expected_revision`. For a
  GGUF target use its Library ID and revision. For standard adapters on
  their training base send the literal `original`. The adapter models route
  supplies `original_path` and `original_revision` for verification. Include
  its `adapter_revision` as `expected_adapter_revision` to reject an adapter
  reimported under the same ID at a different installation path. An empty
  `adapter_id` clears the adapter and unloads the engine.
- Stale selections return HTTP 409 with code `model_changed`. Check status
  again before making a new choice. Busy and runtime-required responses
  remain distinct. `DELETE /adapters/{id}?require_inactive=true` refuses
  deletion of the active adapter with HTTP 409.

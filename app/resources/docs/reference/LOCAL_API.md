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
See cache discovery rules and paths (repository: `docs/development/BACKEND_PROCESS.md`).

The examples contain deliberate placeholders for values from your own backend.
Do not expose this service through port forwarding or a public proxy: it provides
local-path and mutation operations. A backend started by hand, as above, has no
credential check; one launched by the desktop app requires a per-launch secret
(`MAGNITE_API_TOKEN`) on every request except `/health`, so these examples do not
work against the app's own backend. Requests with a non-loopback `Host` are refused
in both cases. Linux integration checks cover authenticated API access and updater coordination;
macOS results for earlier builds are recorded separately.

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
| GGUF models a GGUF adapter fits | `GET /adapters/{id}/models` |
| Activate / clear adapter | `POST /inference/adapter` with `adapter_id`; empty string clears. A GGUF adapter also takes `model`, a GGUF model's registry ID; without it the last one is used |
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
data-directory lock. See update architecture (repository: `docs/development/RELEASE_PIPELINE.md`).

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
training visualisation (repository: `docs/development/TRAINING_VISUALISATION.md`) for UI behavior,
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

These read-only endpoints use the desktop launch credential like other routes
(except `/health`). They are also covered by update quiescing.

- `GET /system/info`: backend version, OS/architecture, Python version, installed
  inference/training package versions and device telemetry. Missing packages and
  measurements are `null`; package inspection does not import ML runtimes.
  Installed packages do not guarantee hardware/model compatibility.
- `GET /system/gpu`: `card` (`name`, `vendor`, `total_bytes`) or `null`; `llama`, what GGUF
  models run on when `use_gpu` is on: `vulkan`, `cuda`, `metal` or `cpu`; `use_gpu`, the switch;
  `restart_needed`, when the service started with the card switched off; and `training`, reserved (`null`).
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



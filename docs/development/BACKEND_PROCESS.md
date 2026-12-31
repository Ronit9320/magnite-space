# Backend process and call map

This document describes the code in `backend/src/backend` and its desktop callers.
For request bodies and examples, see [LOCAL_API.md](../LOCAL_API.md).

## 1. Desktop startup through readiness

```mermaid
sequenceDiagram
    participant UI as MainWindow
    participant BM as BackendManager / QProcess
    participant PY as backend.main
    participant API as Uvicorn / FastAPI
    participant S as Stores and supervisor
    UI->>BM: startBackend() → start()
    BM->>PY: .venv/bin/python -m backend.main --desktop --port 0
    PY->>PY: parse arguments, apply --home, parent supervision, consume token, lock data directory
    PY->>PY: bind loopback socket once
    PY->>API: uvicorn.Server(LocalAccessMiddleware(app), host=127.0.0.1)
    API->>S: server.startup()
    S-->>API: registry, training, adapters, RAG, supervisor ready
    PY-->>BM: publish endpoint and announce port on stderr
    BM->>API: authenticated GET /health over QTcpSocket (retry; verify version)
    API-->>BM: 200
    BM-->>UI: started signal
    UI->>UI: onBackendStarted(): configure BackendClient and panels
```

1. `app/src/mainwindow.cpp`: `startBackend()` calls `BackendManager::start()`.
2. `app/src/backend_manager.cpp`: packaged runtimes take priority (adjacent
   `runtime/`, or macOS `Contents/Resources/runtime`) with isolated `-I -B`
   Python and no host fallback. Source mode searches upward for `backend/src/backend`
   and prepends it to `PYTHONPATH`. POSIX uses `.venv/bin/python` then `python3`;
   Windows probes `.venv312` then `.venv`, then `python`/`py`.
3. The child receives a fresh `MAGNITE_API_TOKEN`. Saved `storage/dataDir`
   supplies `MAGNITE_HOME` only if absent; relative overrides are resolved before
   changing the child cwd. The engine and Context size preferences supply `MAGNITE_ENGINE_OVERRIDE` and
   `MAGNITE_CONTEXT_SIZE`.
4. `backend/main.py` applies `--home`, configures parent supervision, consumes
   the token from the environment, and acquires a data-directory lock (POSIX flock
   or Windows CRT byte lock). A second backend exits 75. Linux uses a best-effort
   parent-death signal; macOS polls its parent; the Windows desktop uses a Job Object.
5. Port 0 selects an available loopback port. Uvicorn receives that same
   socket. After listening, desktop and serve publish the private endpoint
   and announce the URL on stderr. See [service lifecycle](../LOCAL_API.md#local-service-lifecycle).
6. `server.startup()` performs the setup sequence below. Uvicorn serves requests
   after startup completes. `BackendManager` parses complete stderr lines and
   retries authenticated `/health` using a raw `QTcpSocket`; HTTP 200 with a matching version
   emits `started`. The client receives the per-launch Bearer credential.
7. `MainWindow::onBackendStarted()` assigns the URL to `BackendClient` and gives
   that client to Models, Training, Knowledge/RAG, Adapters, and Chat panels.
   The local model refresh discovers cached models at this point.

Standalone entry point: the `magnite-backend` script from `pyproject.toml` also
calls `backend.main:main`. `python -m backend.main` uses the same path. Running
Uvicorn directly on `backend.server:app` bypasses CLI arguments, parent supervision,
access middleware, and the data-directory lock, although FastAPI startup still executes.

## 2. Startup objects and ownership

| Startup call, in order | Objects created / responsibility |
| --- | --- |
| `routes.models._registry_setup()` | `ModelStore(models.db)` → `ModelRegistry`, Hub API client, pull-job dictionary |
| `routes.training._training_setup()` | An `AdapterStore`, `DatasetStore`, `TrainingJobManager`; loads durable jobs and starts one daemon training queue thread |
| `routes.adapters._adapter_setup()` | A second `AdapterStore` instance pointing to the same `adapters.db`, for adapter routes and inference |
| `routes.rag._rag_setup()` | `RagStore(rag/)`, assigned to the RAG module singleton |
| `get_supervisor().set_adapter_store(store)` | Lazily creates the single `InferenceSupervisor`, probes hardware/engine packages, assigns adapter store |

Stores are module-level singletons, not per-request instances. The supervisor is
also a module singleton and survives repeated app lifespans in the same Python
process. Normal desktop restarts create a fresh process.

Importing `server` does not load model weights. Engine availability probes during
startup can import installed ML packages; missing extras are handled by the
engine checks. Loading weights happens only on inference/adapter requests,
training jobs, or the first embedding request. A successful `/health` means the
HTTP service is ready, not that any model, GPU, or embedding model is loaded.

## 3. IPC and scheduling

`app/src/backend_client.cpp` uses Qt Network for GET/POST/DELETE requests and SSE.
Ordinary requests and streaming requests have a 600-second transfer timeout.
Closing a stream aborts the Qt reply. FastAPI/Pydantic validate request bodies;
synchronous route handlers run in the framework's worker pool. Async handlers
must explicitly move blocking operations off the event loop.

| Work | Execution / coordination |
| --- | --- |
| SQLite stores | Short synchronous calls, connection per operation; instance locks; SQLite transactions |
| Hub/Ollama model pulls | One job thread per pull (HF downloads in a killable child process); in-memory job state, polled by ID |
| Training | One serialized daemon queue thread; durable job history, cooperative cancel event |
| Load model / activate adapter / ingest document | `request_work()` → `asyncio.to_thread`, plus disconnect watcher |
| llama.cpp generation | Native generator in a background thread via `threaded_stream()` |
| torch generation | Threaded stream bridge plus `model.generate()` worker and `TextIteratorStreamer` |
| vLLM | Separate local Python server subprocess, async HTTP/SSE client |
| Ollama | External server owned by the user, async HTTP/NDJSON client |

`InferenceSupervisor.operation()` is a nonblocking lock shared by inference
load/unload, adapter changes, generation, and protected deletion routes. Busy
operations fail rather than queue. Training does **not** acquire that lock, so
training and inference can compete for GPU/RAM.

`request_work()` watches disconnects, sets a threading cancellation event, and
waits for the worker to finish before releasing ownership. Native calls cannot
be forcibly interrupted. Cancelled loads unload their result; cancelled document
ingestion checks before publishing its record.

## 4. Model library, discovery, pulls, and deletion

```text
GET /models[?source=huggingface&q=...]
  → routes.models.list_models()
  → ModelRegistry.list_synced()
      → _record_hf_models() → huggingface_hub.scan_cache_dir()
          → inspect cached model revisions and local weight files
          → ModelStore.get()/upsert()
      → _record_ollama_models() → GET Ollama /api/tags (unless source excludes it)
      → ModelStore.list(source, q)
  → JSON ModelRecord[] → ModelsPanel cards
```

Discovery is offline and runs on list refresh, not as a startup download.
`GET /models/{id}` also refreshes the list. Records use
`huggingface:owner--repository` or `ollama:name:tag` IDs. A direct inference load
by registry ID requires that the record already exists (normally the preceding
model-list request creates it).

The Hub library's `HF_HUB_CACHE` constant supplies the default location. Set
these variables **before starting the desktop/backend**, because the library
reads them at import time. Precedence is:

1. `HF_HUB_CACHE` — exact Hub cache directory.
2. `HUGGINGFACE_HUB_CACHE` — legacy exact cache directory.
3. `HF_HOME` plus `/hub`.
4. `XDG_CACHE_HOME` plus `/huggingface/hub`.
5. `~/.cache/huggingface/hub`.

`MAGNITE_HOME` controls application databases, not Hub weights. An explicit
`ModelRegistry(..., hf_cache=...)` is available to tests and embedded callers.
The previous implementation incorrectly passed `HF_HOME` directly to downloads.
If old downloads really live directly in that directory, `HF_HUB_CACHE` can point
there explicitly; no files are automatically moved by this fix.

Discovery rules:

- Scan only model repositories, excluding datasets and Spaces.
- Accept a nonempty `.gguf` file, or `config.json` plus a nonempty conventional
  `model.safetensors`/`pytorch_model.bin`, or every shard named by a supported
  weight index. Config/tokenizer-only and adapter-only snapshots are skipped.
- Keep an existing usable registered revision. Otherwise prefer usable `main`,
  then newest modification time, with commit hash as a stable tie breaker.
- Store one record per repository, preserving existing display name, license,
  metadata, and download timestamp. Record the selected hash in `meta.cache_revision`.
- Broken repositories produce warnings; healthy repositories still appear.
  An unavailable cache does not erase existing registry entries.
- This checks file presence, not weight integrity, tokenizer completeness,
  engine compatibility, or available memory. Embedding models can appear in the
  library even though chat uses causal language model loaders. Split GGUF and
  multi-quantization repositories need additional selection support.

`POST /models/pull` creates a `PullJob`, starts a job thread, and returns 202.
For HF: a `pull_worker` child process runs `snapshot_download()` and streams byte
progress → inspect → `HfApi.model_info()` → SQLite upsert → job done. Ollama uses
streaming `/api/pull`, then refreshes `/api/tags`. `GET /models/pull/{id}` polls
process-local progress (`bytes_done`, `bytes_total`). `POST /models/pull/{id}/cancel`
kills the worker and removes the partial files it created (see architecture.md).
Pull history is lost on restart.

`DELETE /models/{id}` refuses (409, with the reason) while the model is loaded for
inference, used by a queued/running training job, or still being downloaded.
HF deletion removes the repo's **every cached revision** with the Hub cache API
(scoped to that one repo, because `delete_revisions` matches by commit hash across
all repos it is given and forks share hashes), then its lock folder, then the row;
removing only one revision would let an older one reappear on the next refresh.
Ollama deletion calls its `/api/delete` (a 404 there counts as already gone; an
unreachable Ollama is a 502 and the row is kept). **This deletes the cached files,
including models discovered from other applications, and the Hugging Face cache is
shared with other tools. It is not merely an "unregister" operation.** The desktop's
confirmation says so, and says how many adapters were trained on the model. Tests
never perform this operation on the user's real cache.

## 5. Inference and streaming

```text
POST /inference/load
  → request_work() → supervisor.load_model() [operation lock]
  → _resolve_engine(requested engine, model reference)
  → unload previous engine → make_engine() → engine.load()
  → publish active engine and resolved model path

POST /inference/chat or /inference/completion
  → supervisor._stream() [operation lock held for entire stream]
  → prepare prompt / check context / optionally retrieve RAG passages
  → engine.chat_stream() or complete_stream()
  → routes.inference._response()
      → obtain first token before sending successful HTTP headers
      → SSE deltas + done/error, or collect ordinary JSON response
```

Registered HF IDs resolve to the cached directory when present; otherwise they
fall back to a repository reference. Registered Ollama IDs force Ollama. For a
local directory with Auto and no global override, GGUF selects llama.cpp;
otherwise vLLM is chosen when detected with GPU support, or torch. Explicit
engine arguments take precedence for HF models. Bare repo references follow the
supervisor preference logic, so they are not equivalent to cached directory
references. Engine override 0/1/2 means Auto/vLLM/llama.cpp.

| Engine module | Load / generate / unload behavior |
| --- | --- |
| `engines/llamacpp.py` | Finds local GGUF or fetches one from Hub; local directories choose the smallest GGUF; constructs `llama_cpp.Llama`; native streamed chat/completion; clears model reference on unload |
| `engines/torch.py` | `AutoTokenizer` + `AutoModelForCausalLM`; optional `PeftModel`; CUDA/MPS/CPU device choice; chat-template fallback; generation stopping criteria; clears model/tokenizer and CUDA cache |
| `engines/vllm.py` | Launches vLLM's `serve` command (`api_server` before 0.14) through `vllm_guard.py`, which stops vLLM and its workers when the backend's pipe closes, however the backend ends; logs to `vllm.log`; reads the served context and counts tokens over HTTP; reports a crashed server as not loaded |
| `engines/ollama.py` | `/api/show` validates the model and gives its context; `/api/chat` or `/api/generate` streams tokens and thinking with an explicit `num_ctx`; unload requests `keep_alive:0` |
| `engines/base.py` | Shared contract: context size, token estimate for engines that cannot count, `finish_reason`; 2048 is only the fallback for a model that states no context |
| `engines/streaming.py` | Worker-to-async queue bridge; propagates exceptions and joins worker on close/cancellation |

Custom SSE payloads are `{"delta":"..."}`, `{"done":true}`, or
`{"error":"..."}`. They are not OpenAI's SSE schema. First-token failures can
return an ordinary HTTP error; failures after headers use an error frame.
`InferenceStreamResponse` also closes workers when ASGI sending fails.

Chat/completion `model` fields do not switch the loaded model. Chat context is
checked against requested output size. RAG prepends a retrieved system message,
truncated to fit. llama.cpp and torch have tokenizer-backed counts; remote
engines inherit the approximate byte-based counts and default context size.

## 6. Datasets and training

```text
POST /datasets/ingest
  → DatasetStore.ingest_path() or ingest_content()
  → normalize JSONL / CSV / paragraphs
  → datasets/<id>.jsonl + datasets.db record

POST /training/start
  → TrainingJobManager.start() → validate dataset/config
  → persist queued TrainingJob → enqueue (job, config, dataset path, cancel event)
  → training-queue thread → run_training()
      → _require_ml() → _resolve_base()
      → load tokenizer and causal LM; optional 4/8-bit settings
      → choose LoRA targets → get_peft_model()
      → tokenize dataset → TrainingArguments / Trainer / progress callback
      → train → save adapter + tokenizer → AdapterStore.upsert()
  → persist terminal job state
```

JSONL supports text, messages, instruction/input/output, and prompt/completion
forms; malformed JSONL rows are rejected. CSV and plain-text normalization have
more permissive fallbacks. Source files remain untouched; normalized copies
belong to Magnite. Training records original config plus metrics and history.
Warmup ratio becomes `warmup_steps`; unsupported target module names may fall
back to architecture mappings or `all-linear`.

Adapter files now go to `adapters/adapter-<job-id>/`. The supplied name remains
display metadata, so repeated names cannot overwrite another job's output and
path-like names cannot escape the adapter directory.

`POST /training/cancel/{id}` sets a cooperative event. Queued jobs can be marked
cancelled immediately; running work checks at preparation and training-step
boundaries. Native loading/training may take time to return. Startup converts
persisted queued/running jobs into interrupted errors, not resumable jobs.
Terminal job records survive restart; intermediate progress is primarily in
memory. `_resolve_base()` delegates to `models.resolution.resolve_base()`, which
preserves existing local paths and selected registered snapshot paths. History
snapshots and SQLite commits are serialized together so a late shutdown write
cannot replace a newer terminal record.

## 7. Adapters

`GET /adapters` reads `adapters.db`. Training and imported archives register the
same `AdapterRecord` schema.

- Export: `POST /adapters/export/{id}` writes a ZIP containing `record.json` and
  `weights/*` under `adapters/exports/`; returned GET path streams that ZIP.
- Import: `POST /adapters/import` accepts a server-local ZIP path, serializes
  duplicate checks, validates metadata/config/weight presence and archive paths,
  enforces size/count limits, extracts to a fresh `adapters/imports/adapter-*`
  directory, and registers the rewritten local path. Failure cleans extraction.
- Activate: `POST /inference/adapter` → `request_work()` → supervisor operation
  lock → lookup/validate adapter → unload old engine → load torch + PEFT on the
  resolved base. Empty ID unloads the adapter engine; it does not reload the
  previously selected plain model.
- Delete: acquire inference lock, unload if active, ensure the path is under the
  managed adapter directory, remove weights, then remove the record. Separately
  exported ZIPs remain.

Activation is a restart/load operation, not a native in-place multi-LoRA switch.

## 8. RAG

```text
POST /rag/documents
  → request_work() → _ingest_document()
  → extract local file text or use supplied content
  → chunk_text() [overlapping whitespace-delimited words]
  → embeddings.embed_texts() → cached SentenceTransformer.encode()
  → RagStore.add_document() [document + float32 vector blobs in one transaction]

POST /rag/query
  → embed query → RagStore.search()
  → load matching vectors → NumPy dot product → sort/filter/top-k

chat with rag.enabled
  → _with_rag_context() → injectable_context()
  → same embed/search path → format source-labelled passages
  → fit retrieved system text into inference engine context
```

Text, Markdown, HTML, and text-extractable PDF files are supported. PDF parsing
uses optional `pypdf`; there is no OCR. Inline HTML/Markdown content shares the
file extraction/markup stripping logic; PDF input requires a file path. Embeddings are normalized float32 vectors.
There is one cached embedder per backend process and a lock around model changes.

Config updates merge partial values. Changing the embedding model while indexed
documents exist is rejected; ingestion also checks that config/model dimension
has not changed before committing. Retrieval scans the stored vectors in memory;
there is no ANN/vector-server dependency. Deleting a document/clearing the index
removes indexed content and vectors, never the original source file.

## 9. Storage and environment reference

| Relative to `MAGNITE_HOME` | Contents |
| --- | --- |
| `models.db` | Local model records, paths and metadata |
| `datasets.db`, `datasets/<id>.jsonl` | Dataset records and normalized training examples |
| `training_jobs.db` | Serialized jobs/config/status/history |
| `adapters.db`, `adapters/adapter-<job-id>/` | Adapter records and newly trained weights |
| `adapters/imports/`, `adapters/exports/` | Imported weights and generated ZIP archives |
| `blueprints.db` | Saved Blueprint revisions, run snapshots, per-step traces, replayable events, and redacted tool approvals |
| `tool-workspace/` | Default working directory for commands approved during tool runs |
| `rag/rag.db` | RAG configuration, documents, chunks and vector blobs |
| `vllm.log` | vLLM subprocess stderr, appended when used |

Default application home is `~/.magnite`; Windows has an APPDATA branch in
`paths.app_home()`. `DATA_SCHEMA` gates updater compatibility; no automatic migration framework exists. Model weights and
embedding caches are separate Hub storage. Qt settings and the desktop's saved chats
(`<home>/chats`, written by the client; see architecture.md, Chat history) are outside backend ownership.

Blueprint storage starts at SQLite `user_version = 1`. The database is additive,
so existing databases and the updater's `DATA_SCHEMA` stay at their current
versions. The portable JSON document has its own `version`. Export contains the
graph, inline data, and local binding IDs. A stored run also contains its exact
revision, request and fixture data, copies and hashes of linked dataset rows, and
the resolved model and adapter identities and paths. Model and adapter files
remain in their local stores. Run detail can include user-supplied data even after
the original dataset is removed.

The desktop stores incomplete drafts and canvas layout in profile-scoped Qt
settings. Publishing writes the portable graph as a backend revision. Both
desktop surfaces follow the same run event stream and reload authoritative
step and approval records. Node tests add optional fields to existing run
records; older records still read without a migration. Removing a blueprint
removes its saved revisions and leaves previous run snapshots intact.

Local runs record the tokenizer class and fingerprint alongside the checkpoint.
Blueprint-origin training jobs persist their source revision and node, the
registered model identity, and the checkpoint path and tokenizer fingerprint.
The training worker preserves answer-only labels and publishes the resulting
adapter through the existing adapter store.

The runner commits step transitions and their events together. Startup marks
leftover queued or running runs as failed with an interruption error, finishes
any in-progress step, and skips untouched steps. See the
[Blueprint API](../LOCAL_API.md#blueprints) for replay and cancellation.

Chat tool runs share the Blueprint run store. The approval audit keeps the
run and node IDs, action kind, fingerprint, timestamps, decision and outcome.
The broker holds the exact pending action in memory while the client reviews it.
Graph step values and chat snapshots follow the ordinary run retention rules.
Restart settles any pending or claimed approval as interrupted without replay.

Other environment inputs: `MAGNITE_ENGINE_OVERRIDE`, `MAGNITE_CONTEXT_SIZE`, `MAGNITE_OLLAMA_URL`
(default `http://127.0.0.1:11434`), Hub authentication/offline/cache variables,
and ML library device/runtime variables. `MAGNITE_OLLAMA_URL` and Hub constants
are read at import; restart after changing them. The service has local-path
operations and binds loopback in the CLI path. The CLI access wrapper checks
loopback Host values and requires the desktop or service token on every route,
including `/health`. Tokenless developer launches omit credential checks.

## 10. Shutdown and troubleshooting entry points

Desktop teardown aborts pending replies and asks `BackendManager::stop()` to
request graceful shutdown: POSIX SIGTERM or authenticated Windows
`POST /_desktop/shutdown`. It waits 15 seconds, then kills it and waits another 3.
Uvicorn's FastAPI shutdown runs `TrainingJobManager.shutdown()` in a worker
thread (sets events, persists status, joins its worker for up to 2 seconds),
then runs `InferenceSupervisor.unload()` in a worker thread. vLLM teardown is
part of engine unload. A process-exit handler also attempts vLLM cleanup.

Pull threads are daemon threads with no explicit shutdown join. A busy inference
operation can reject unload; an unresponsive native call can outlast the desktop
shutdown deadline. Forced termination does not guarantee complete cleanup of a
vLLM descendant. These are remaining lifecycle limits, not tested guarantees.

When tracing a problem, start with the desktop stderr, then the route function,
then the service/store/engine named above. `/docs` and `/openapi.json` show the
running API contract. `GET /inference/status` shows the selected active engine;
`/training/status/{id}` and `/models/pull/{id}` distinguish worker errors from
transport failures. Use a disposable `MAGNITE_HOME` for diagnostics that mutate
state; it does not isolate or protect the shared Hugging Face cache from deletion.

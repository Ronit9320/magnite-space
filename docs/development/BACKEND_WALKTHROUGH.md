# Backend walkthrough: architecture, security, and every Qt call site

Written 2026-11-28 against `dev` at `a8ae695` (Blueprints and Tool mode on: `BLUEPRINTS_AND_TOOLS = True`).
Paths are relative to the repository root. Where this document and the code disagree, the code wins.

Contents:

1. [The big picture](#1-the-big-picture)
2. [Process lifecycle](#2-process-lifecycle-qt--python)
3. [Request pipeline](#3-request-pipeline-asgi-middleware-stack)
4. [Backend module tour](#4-backend-module-tour)
5. [HTTP API reference](#5-http-api-reference)
6. [Security measures](#6-security-measures)
7. [Qt client: every call into the backend](#7-qt-client-every-call-into-the-backend)
8. [Known gaps and observations](#8-known-gaps-and-observations)

---

## 1. The big picture

```
┌──────────────────────────── magnite-app (C++20 / Qt6) ────────────────────────────┐
│  MainWindow ── panels/* ── BlueprintPreview                                        │
│        │            │              │                                                │
│        └────────────┴──────► BackendClient (QNetworkAccessManager, JSON + SSE)      │
│                                       │  Authorization: Bearer <per-launch token>   │
│  BackendManager (QProcess) ───────────┼── spawns, watches stderr, probes /health    │
│  UpdateManager ── HTTPS to GitHub ────┼── (never through the backend)               │
└───────────────────────────────────────┼─────────────────────────────────────────────┘
                                        │ http://127.0.0.1:<random port>
┌───────────────────────────────────────▼──── backend (Python / FastAPI / Uvicorn) ───┐
│ LocalAccessMiddleware → BodyLimitMiddleware → UpdateGate → FastAPI routers          │
│   /health /system /models /inference /training /datasets /adapters /rag             │
│   /blueprints  /inference/tool-runs  (feature-flagged)                              │
│                                                                                     │
│ Child processes: HF pull worker · LoRA train worker · vLLM server · pip/uv install  │
│                  · Node.js Pi bridge (Tool mode) · approved tool commands            │
│ Data: $MAGNITE_HOME  (~/.magnite, %APPDATA%/Magnite)                                 │
└─────────────────────────────────────────────────────────────────────────────────────┘
```

The C++ shell never does ML. It owns windows, settings (`QSettings`), chat history on disk (`ChatStore`), and the
backend's process lifetime. Everything ML-related, plus every database, is in the Python backend.

### Data directory (`backend/src/backend/paths.py`)

`app_home()` resolves `MAGNITE_HOME`, else `~/.magnite` (POSIX) or `%APPDATA%/Magnite` (Windows). Contents:

| Path | Owner | Contents |
|---|---|---|
| `.backend.lock` | `local_access.acquire_data_dir_lock` | Exclusive OS lock, held for the process's life |
| `models.db` | `models/store.py` | Model registry (HF snapshots, Ollama, imported GGUF) |
| `datasets.db`, `datasets/` | `training/datasets.py` | Normalized training datasets |
| `adapters.db`, `adapters/<job>`, `adapters/imports`, `adapters/exports` | `adapters/store.py`, `routes/adapters.py` | LoRA adapters, import staging, export zips (aged out after 24 h) |
| `rag/` | `rag/store.py` | Knowledge documents, chunks, vectors, keyword index |
| `blueprints.db` | `blueprints/store.py` | Blueprint revisions, runs, events, triggers, evaluations, tool approvals |
| `tool-workspace/` | `blueprints/runner.py` | Default working folder for Tool/Files steps and Tool chat |
| `packages/` | `runtime_packages.py` | Optional engines installed from Settings (appended to `sys.path`) |
| `vllm.log` | `inference/engines/vllm.py` | vLLM server stderr |

The Hugging Face model cache stays wherever `huggingface_hub` puts it (`HF_HUB_CACHE`); `/system/storage` reports
both locations.

---

## 2. Process lifecycle (Qt ⇄ Python)

### Launch — `app/src/backend_manager.cpp` `BackendManager::launchBackend()`

1. **Pick an interpreter.**
   - *Packaged* (a `runtime/` folder sits beside the executable, or `Contents/Resources/runtime` on macOS): run the
     bundled `runtime/python` with `-B -I` (no bytecode writes, isolated mode: ignores `PYTHON*` env vars and the
     user site-packages). `PYTHONPATH` and `PYTHONHOME` are removed and `MAGNITE_PACKAGED=1` is set. Linux also
     prepends `../lib` to `LD_LIBRARY_PATH`.
   - *Source build*: walk up at most 8 directories from the binary looking for `backend/src/backend`, prepend
     `<repo>/backend/src` to `PYTHONPATH`, and use `<repo>/.venv/bin/python` (Windows: `.venv312` or `.venv`,
     probed for Python ≥ 3.10), falling back to `python3`/`py`.
2. **Environment.** `MAGNITE_HOME` from `QSettings storage/dataDir` (made absolute before the cwd changes, so a
   packaged app never writes databases inside its install folder) and `MAGNITE_ENGINE_OVERRIDE` from
   `engine/override` (clamped 0–2).
3. **Per-launch secret.** 32 bytes from `QRandomGenerator::system()` (OS CSPRNG), hex-encoded, put in
   `MAGNITE_API_TOKEN`. It goes through the environment, never `argv` (other users can read `argv` with `ps`).
4. **Start** `python -m backend.main --port 0` with the app directory as cwd. On Windows, the child is put in a Job
   Object with `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`, so the whole tree dies with the GUI; if that fails the backend
   is killed rather than left unsupervised.

### Backend start — `backend/src/backend/main.py`

1. `--home` (if given) becomes `MAGNITE_HOME`.
2. `_enable_parent_death_signal()`: on Linux `prctl(PR_SET_PDEATHSIG, SIGTERM)`; on macOS a daemon thread polls
   `getppid()` and sends itself SIGTERM when reparented, then `_exit(1)` after a 15 s grace period.
3. `local_access.take_token()` **pops** `MAGNITE_API_TOKEN` from `os.environ`, so no worker, vLLM server, Node
   bridge, or tool command inherits it. With no token it warns and runs in open developer mode.
4. `acquire_data_dir_lock(app_home())`: `flock(LOCK_EX|LOCK_NB)` on POSIX, `msvcrt.locking` on Windows, retried for
   5 s. Failure exits with code **75** (`EX_TEMPFAIL`).
5. Binds a free port on `127.0.0.1` and prints `Magnite Space backend starting on http://127.0.0.1:<port>` to stderr.
6. Wraps the FastAPI app in `LocalAccessMiddleware` and runs a `MagniteServer` (Uvicorn subclass) whose
   `handle_exit` aborts all inference streams and stops Blueprint runs before Uvicorn drains connections.

FastAPI `startup` (`server.py`): `runtime_packages.activate()` → model registry → training manager and dataset
store → adapter store → RAG store → Blueprint store, runner and trigger scheduler (only when the flag is on) → hand
the adapter store to the inference supervisor. `shutdown` runs the reverse: Blueprints, training manager, registry
(pull workers), then unload the model.

### Readiness and supervision (Qt)

- `onProcessReadyRead` copies backend stderr to the app's stderr, keeps the last 64 KiB for Settings → Logs, and
  parses the "starting on" line for the port.
- `checkHealth()` probes `GET /health` over a **raw `QTcpSocket`** (with `Host: 127.0.0.1`) every 500 ms until it
  answers. Then `BackendClient::setBaseUrl()` and `setAuthToken()` are set and panels start talking.
- `MainWindow` also calls `GET /health` to read `version` and `notices` (database files quarantined at start-up).
- Exit code 75 → `dataDirInUse()` ("already running" message, no restart). Any other unexpected exit → relaunch
  with backoff from `restart_policy.h` until its attempt budget is spent, then `errorOccurred(Crashed)`.
- **Stop.** POSIX: `QProcess::terminate()` (SIGTERM, Uvicorn's graceful path). Windows: console Python ignores
  `WM_CLOSE`, so the app sends an authenticated `POST /_desktop/shutdown` over a raw socket. The middleware
  handles that path itself and calls `MagniteServer.request_exit()`. After a grace period the process is killed.
- `recentLogs()` redacts the token, `Bearer …`, and `api_key|token|password|secret = …` before showing logs.

### Updates (`update_manager.cpp`, `maintenance.py`)

The updater talks to GitHub directly, never through the backend. Before it restarts to install, `MainWindow` calls
`POST /updates/quiesce`. `UpdateGate` answers **409** while any HTTP request is in flight, a training job is queued
or running, a model pull is active, or a Blueprint run is busy; otherwise it closes the gate, and every later
request except `/health` gets **503**. `POST /updates/resume` reopens it. This is lifecycle coordination, not an
authentication boundary. See §6.8 for how update packages are verified.

---

## 3. Request pipeline (ASGI middleware stack)

From the outside in:

```
socket ─► LocalAccessMiddleware   (main.py wraps the app; pure ASGI)
            • Host must be 127.0.0.1 / localhost / [::1]      → else 400
            • Authorization == "Bearer <token>" (hmac.compare_digest), except /health → else 401
            • sets scope["magnite_authenticated"] = True
            • POST /_desktop/shutdown handled here (404 in token-less mode)
       ─► BodyLimitMiddleware     (32 MiB; Content-Length checked first, chunked bodies counted) → 413
       ─► UpdateGate              (/updates/quiesce|resume; 503 once quiesced; counts active requests)
       ─► FastAPI routing
            • RequestValidationError handler: 422 made JSON-safe (NaN/Inf → text, lone surrogates → "?")
            • _BlueprintRoute (blueprints + tooling): 422 bodies keep only loc/msg/type, never echo input
            • StoreBusy → 503
```

`add_middleware` puts the last-added middleware outermost, so `BodyLimitMiddleware` runs before `UpdateGate`.

### Long operations and cancellation (`request_work.py`)

`/inference/load`, `/inference/adapter` and `/rag/documents` run their blocking work in a thread through
`request_work()`. A watcher polls `request.is_disconnected()` every 100 ms; if the client goes away it sets a
`threading.Event` that the worker checks, and the route answers **499**. Native calls cannot be interrupted, so
the coroutine keeps ownership (shielded) until the worker returns, so a half-finished load can never be published.

Streaming chat (`/inference/chat`) advances the generator once **before** sending headers, so startup errors get a
proper 400/500 instead of a broken 200 stream, and races the first token against disconnect.
`InferenceStreamResponse` closes the engine stream even if an ASGI `send` fails mid-stream.

---

## 4. Backend module tour

`backend/src/backend/`:

| Module | Role |
|---|---|
| `main.py` | CLI entry, parent-death handling, token, data lock, Uvicorn server |
| `server.py` | FastAPI app, middlewares, exception handlers, startup/shutdown, router registration |
| `local_access.py` | Host check, Bearer check, `/_desktop/shutdown`, data-dir lock |
| `request_limits.py` | 32 MiB body cap |
| `maintenance.py` | `UpdateGate` |
| `request_work.py` | Disconnect-aware worker threads |
| `database.py` | Short-lived SQLite connections (closed every time, needed on Windows); corrupt DB quarantine to `<db>.corrupt-<UTC>` plus a `/health` notice |
| `textcheck.py` | `MAX_CONTENT_CHARS` (16 M chars), `MAX_FILE_BYTES` (64 MiB), `ensure_utf8` (rejects lone surrogates) |
| `runtime_packages.py` | Fixed catalogue (llama.cpp, vLLM, torch, PEFT); pip or uv install into `<home>/packages` |
| `_version.py`, `_features.py` | Release identity and build profile (CMake reads both with regexes) |
| `models/` | `registry.py` (HF search/discover/details/sizes, pull jobs in a child process, Ollama, GGUF import, partial-download cleanup), `store.py`, `resolution.py`, `hubmetadata.py`, `hubsize.py`, `pull_worker.py` |
| `inference/` | `supervisor.py` (one loaded engine, an operation lock, adapter activation, engine choice), `engines/{llamacpp,torch,vllm,ollama}.py`, `streaming.py` (abort all streams), `context.py` (context meter, compaction) |
| `training/` | `jobs.py` (job manager), `runner.py` (spawns and supervises `train_worker.py`), `trainer.py` (transformers + PEFT LoRA, QLoRA when bitsandbytes allows), `datasets.py`, `estimates.py`, `telemetry.py` |
| `adapters/` | Adapter records, store, and `validate_weights` |
| `rag/` | `store.py` (documents, vectors, keyword index), `chunking.py` (txt/md/html/pdf extraction), `embeddings.py` (MiniLM / BGE-M3 / Qwen3 presets), `context.py` (retrieve + pack into the prompt), `memguard.py` (stop before swapping), `activity.py`, `batching.py`, `keyword.py` |
| `blueprints/` | Graph schemas and validation (`schemas.py`, `graph.py`), store, runner (≤ 8 active runs), step execution, children/workflows, bindings to models/adapters/datasets, triggers and scheduler, evaluations, bundled examples, constrained generation |
| `tooling/` | `actions.py` (exact action validation and dispatch), `approvals.py` (`ToolBroker`, one-use approvals with an audit trail), `pi_bridge.py` (Node.js Pi agent loop on stdio, tool-call parsing) |
| `routes/` | HTTP surface, one module per router (§5) |

### Key flows

- **Chat.** `POST /inference/chat` → `supervisor.chat_stream(prepare=…)`. Inside the operation lock `prepare`
  checks the requested model is the loaded one, rejects a conversation that does not fit
  (`context_size − max_tokens`), and if RAG is on retrieves `top_k` chunks for the last user message and packs as
  many as fit into a system message. SSE frames: `{"sources": […]}`, `{"delta": "…"}`, `{"done": true}` or
  `{"error": "…"}`.
- **Model pull.** `POST /models/pull` starts a job; `pull_worker.py` runs in a child process (so cancel is a real
  kill) and streams byte progress; the client polls `GET /models/pull/{id}`. Cancelling removes partial files.
- **Training.** `POST /training/start` validates `TrainingConfig`, writes a spec file, and `runner.py` spawns
  `train_worker.py`. Progress comes back on stdout; on success the adapter is registered; on failure or cancel its
  folder is removed. The response warns when a chat model is loaded (shared memory).
- **Adapter activation.** `POST /inference/adapter` restarts the engine on the adapter's base model with PEFT
  weights (torch engine). llama.cpp only takes GGUF adapters at load time; vLLM needs `--enable-lora` at launch.
- **Knowledge (RAG).** `POST /rag/documents` (path or content) → extract → chunk → embed in batches into one
  preallocated float32 matrix → commit only if everything succeeded. It refuses text the embedder mostly cannot
  tokenize, and re-chunks smaller when the model's own tokenizer shows chunks over its limit (up to 3 refits).
- **Blueprints.** Revisions are immutable with optimistic concurrency (`expected_revision`). A run snapshots the
  graph, its bindings, child workflows and the working directory, then executes on the runner's pool. Events are
  stored in `blueprints.db` and served as resumable SSE (`Last-Event-ID`, 15 s keep-alives).
- **Tool chat.** `POST /inference/tool-runs` wraps the messages in a fixed three-node graph
  (input → `tool/agent` → output) and runs it like a Blueprint. The agent node runs the Pi agent core in Node.js;
  every model tool call becomes a broker proposal that waits for a person's approval (§6.5).

---

## 5. HTTP API reference

**Auth column:** *T* = Bearer token required whenever the backend was launched with one (every route except
`/health`). *T!* = additionally refused with **403** when the backend has no token at all (`require_tool_auth`),
because these routes can act on the computer.

### Health, system, updates

| Method | Path | Auth | Purpose |
|---|---|---|---|
| GET | `/health` | open | `{status, version, notices}`; file names only, never paths |
| POST | `/_desktop/shutdown` | T (404 without a token) | Graceful exit (Windows) |
| POST | `/updates/quiesce` · `/updates/resume` | T | Close/reopen the gate before an update |
| GET | `/system/info` | T | Version, OS, arch, Python, engine versions, device telemetry |
| GET | `/system/packages` | T | Optional runtime catalogue and status |
| POST | `/system/packages/{id}/install` | T | Install a catalogue package (id must be in `CATALOGUE`) |
| GET | `/system/packages/install` | T | Install progress |
| POST | `/system/packages/install/cancel` | T | Cancel the install |
| GET | `/system/stats` | T | Workspace counts for the Settings profile |
| GET | `/system/storage` | T | Data dir and HF cache sizes (bounded scan), free disk space |
| GET | `/system/logs` | T | Tail (64 KiB) of `vllm.log`, redacted |

### Models

| Method | Path | Purpose |
|---|---|---|
| GET | `/models?source=&q=` | List (re-syncs HF snapshots and Ollama first) |
| POST | `/models/import` | Register a local `.gguf` in place (`{path}`) |
| GET | `/models/search?q=&limit=&offset=` | Hub search |
| GET | `/models/discover?q=&limit=&offset=` | Hub discovery feed |
| GET | `/models/hub-detail?repo=` | Repo metadata (`validate_repo_id` first) |
| GET | `/models/sizes?repo=…` | Exact download sizes (≤ 100 repos; null when unknown) |
| GET / DELETE | `/models/partials[?repo=]` | Unfinished downloads in the cache |
| GET | `/models/{id}` | One record |
| POST | `/models/pull` | `{source: huggingface\|ollama, ref}` → 202 job |
| GET | `/models/pull/{job}` | Job status |
| POST | `/models/pull/{job}/cancel` | Stop and clean up |
| DELETE | `/models/{id}` | 409 while loaded or used by a queued/running training job |

### Inference

| Method | Path | Purpose |
|---|---|---|
| GET | `/inference/status` | Loaded model, engine, adapter |
| POST | `/inference/load` | `{model, engine?}`; disconnect-cancellable |
| POST | `/inference/unload` | Unload |
| POST | `/inference/settings` | `{engine_override: 0..2}` |
| POST | `/inference/adapter` | `{adapter_id}`; empty clears |
| POST | `/inference/context-usage` | Context meter (read-only, never takes the operation lock) |
| POST | `/inference/compact` | Summarize older messages, or fall back to dropping them |
| POST | `/inference/chat` | Chat, SSE when `stream: true`, OpenAI-shaped JSON otherwise |
| POST | `/inference/completion` | Raw completion |

### Training, datasets, adapters

| Method | Path | Purpose |
|---|---|---|
| POST | `/training/start` | Queue a LoRA job → 202 |
| POST | `/training/estimate` | Time and memory estimate |
| GET | `/training/telemetry` · `/training/capabilities` | Device telemetry; quantization support |
| GET | `/training/status/{job}` · `/training/jobs` | Job status |
| POST | `/training/cancel/{job}` | Cancel |
| POST | `/datasets/ingest` | `{path}` or `{name, content, format}` |
| GET / DELETE | `/datasets[/{id}]` | List, get, delete (409 when in use) |
| GET | `/adapters?q=&base_model=` · `/adapters/{id}` | List, get |
| POST | `/adapters/export/{id}` | Build a zip → `{download_path}` |
| GET | `/adapters/export/{filename}` | Download the zip (`basename` only) |
| POST | `/adapters/import` | `{path}` to an export zip |
| DELETE | `/adapters/{id}` | Unloads first if active; deletes only inside `<home>/adapters` |

### Knowledge (RAG)

| Method | Path | Purpose |
|---|---|---|
| GET | `/rag/status` · `/rag/activity` · `/rag/embedders` | Store state, progress, embedder presets and measured speed |
| GET / POST | `/rag/config` | Embedder, chunking and retrieval settings |
| GET / POST | `/rag/documents` | List; ingest `{path}` or `{name, content}` |
| DELETE | `/rag/documents/{id}` | Remove |
| POST | `/rag/clear` · `/rag/reindex` · `/rag/query` | Clear all; re-embed (e.g. new embedder); search |

### Blueprints and Tool mode (only when `BLUEPRINTS_AND_TOOLS`)

| Method | Path | Auth | Purpose |
|---|---|---|---|
| GET / POST | `/blueprints?limit=&offset=` | T | List; create |
| POST | `/blueprints/validate` · `/blueprints/capabilities` · `/blueprints/import` | T | Check a graph; what it needs; import |
| GET | `/blueprints/checkpoints[/{model}]` | T | Runnable models, reasoning/context, compatible adapters |
| GET / PUT / DELETE | `/blueprints/{id}[?expected_revision=]` | T | Read, save (409 on a stale revision), delete |
| GET | `/blueprints/{id}/export` | T | Portable graph |
| GET / PUT / DELETE | `/blueprints/{id}/trigger` | GET T, PUT/DELETE **T!** | Schedule / folder-watch trigger with standing approvals |
| POST | `/blueprints/{id}/runs[?surface=chat]` | T; **T!** when local and any step acts outside the app | Start a run |
| POST | `/blueprints/{id}/node-tests` | T; **T!** for outside-acting nodes | Test one node |
| POST | `/blueprints/{id}/nodes/{node}/training` | T | Train an adapter for a Model/Reasoning node |
| PUT | `/blueprints/{id}/nodes/{node}/adapter` | T | Bind a trained adapter (checks contract, compatibility) |
| GET / PUT | `/blueprints/{id}/evaluation-cases` | T | Labeled cases |
| GET / POST | `/blueprints/{id}/evaluations` | T | Reports; start one |
| GET | `/blueprints/evaluations/{eval}` · POST `…/cancel` | T | Report; cancel |
| POST | `/blueprints/examples` | T | Seed bundled examples once per data folder |
| GET | `/blueprints/runs` · `/blueprints/runs/{run}` | T | Run list, detail |
| POST | `/blueprints/runs/{run}/cancel` | T | Cancel |
| GET | `/blueprints/runs/{run}/events` | T | SSE event stream (resumable) |
| GET | `/blueprints/runs/{run}/approvals` | **T!** | Pending and settled approvals |
| POST | `/blueprints/runs/{run}/approvals/{a}/decision` | **T!** | `{decision: approve_once\|deny, fingerprint}` |
| GET | `/inference/tool-runs/capabilities` | **T!** | Is Tool mode usable (Node 22.19+, Pi packages, engine) |
| POST | `/inference/tool-runs` | **T!** | Start a tool chat run |

"Acts outside the app" (`_EXTERNAL_KINDS` in `routes/blueprints.py`): `tool`, `files`, `workflow` (children may
hold either), `training`, and `dataset/append-rows` (Save to dataset).

---

## 6. Security measures

### Threat model

A single-user desktop app. The backend binds loopback, but loopback is shared by **every account on the machine**
and is reachable from **web pages in the user's browser** (DNS rebinding, or blind cross-origin requests). The
defences below keep the API to the one desktop process that launched it, keep untrusted input (Hub metadata,
archives, model output, documents) from escaping its lane, and keep the model from acting on the computer without
a person's per-action approval. Recorded as ADR 0009 / ISSUE-011 (`docs/release/macos/adr/0009`).

### 6.1 Network exposure and authentication

| Measure | Where | What it stops |
|---|---|---|
| Bind `127.0.0.1` only, random port | `main.py` | Other machines on the network |
| Host allow-list (`127.0.0.1`, `localhost`, `[::1]`) | `LocalAccessMiddleware` | DNS-rebinding pages, whose Host is their own domain |
| Per-launch 256-bit Bearer token, constant-time compare | `backend_manager.cpp`, `local_access.py` | Other local users and processes; browser cross-origin requests (they cannot set `Authorization` without a CORS preflight the server never approves) |
| Token passed via env, then popped from `os.environ` | `take_token()` | Leaking through `ps`, or into workers, vLLM, Node or tool commands |
| `/health` is the only open path and says only `ok`, version and DB file names | `health.py`, `database.py` | Information leaks before auth |
| No CORS middleware at all | `server.py` | Browsers reading responses |
| `/_desktop/shutdown` only after auth, 404 without a token | `local_access.py` | Unauthenticated denial of service |
| Tool and trigger routes demand an *authenticated launch* (`require_tool_auth` → 403) | `routes/blueprints.py`, `routes/tooling.py` | A token-less developer backend letting any local process run commands, write files, or set unattended triggers |

**Token-less developer mode.** `magnite-backend --port 0` without `MAGNITE_API_TOKEN` skips the Bearer check but
keeps the Host check, and every T! route stays disabled. Running Uvicorn directly (`uvicorn backend.server:app`)
skips `LocalAccessMiddleware` and the data lock completely; don't do that outside tests.

### 6.2 Process isolation and lifetime

- Workers run as child processes: HF pull (`models/pull_worker.py`), training (`training/train_worker.py`), vLLM,
  pip/uv installs, Node.js. Cancel is a real kill; for installs and commands it kills the process group (POSIX) or
  the psutil tree (Windows).
- Orphan protection: Linux `PR_SET_PDEATHSIG`, a macOS parent watcher, the Windows Job Object
  (`KILL_ON_JOB_CLOSE`).
- Data-directory lock: two backends can never write the same SQLite files. The OS releases it on any exit,
  including SIGKILL.
- Packaged builds run Python with `-I -B` and strip `PYTHONPATH`/`PYTHONHOME`, so environment variables cannot
  inject modules into the signed bundle. Optional packages are *appended* to `sys.path`, so a bundled module always
  beats an installed one.
- The Node bridge gets a minimal environment (`PATH`, `SystemRoot`, `WINDIR`, `TEMP`, `TMP`, `LANG`), runs with
  `cwd` = the bridge folder, and talks only over stdio frames capped at 1 MiB. Pi packages are installed with
  `npm ci --ignore-scripts` (no install hooks).

### 6.3 Input validation and resource limits

- Body ≤ 32 MiB (`BodyLimitMiddleware`), also enforced for chunked uploads.
- Pasted text ≤ 16 M characters (`MAX_CONTENT_CHARS`); document files ≤ 64 MiB (`MAX_FILE_BYTES`). These are checked
  in the routes, not as pydantic `max_length`, because a constrained `str` plus a lone surrogate used to turn a 422
  into a 500.
- `ensure_utf8` rejects lone surrogates before anything is written to disk or SQLite.
- 422 handlers never crash on NaN/Infinity/surrogates and, for Blueprint and tool routes, never echo the input.
- Bounded pagination (`limit ≤ 100`, offsets ≤ 1000 for the Hub, ≤ SQLite max for Blueprints); `Last-Event-ID`
  checked against `^[0-9]{1,19}$`.
- Blueprint and tool schemas are `extra="forbid", strict=True`, with explicit length limits (≤ 64 messages,
  ≤ 128,000 characters for Tool mode, ≤ 4096-character paths, ≤ 32 command arguments).
- Storage scans are bounded (1 s, 30,000 entries), never follow symlinks, and report `complete: false` rather than
  a wrong exact number.
- `rag/memguard.py` stops embedding before the machine starts swapping.
- Agent loop caps: `MAX_TURNS = 6`, `MAX_PROPOSALS = 4` per turn, 768 tokens per turn.

### 6.4 Filesystem safety

| Surface | Measure |
|---|---|
| Adapter import zip | Validates each raw `orig_filename` (absolute paths, `..`, `\`, NUL, `:`, symlink members), duplicates, ≤ 8 GiB and ≤ 10,000 members; `record.json` and `adapter_config.json` ≤ 1 MiB; requires `peft_type` and non-empty weights; extracts with `open("xb")` into a fresh temp folder after checking `resolve().is_relative_to(dest)`; drops `meta.resolved_base_model` (only this machine's trainer may pin a snapshot); id must match `[A-Za-z0-9][A-Za-z0-9_:\-]{0,127}`; imports serialized by a lock; cleans up on any failure |
| Adapter export | Unique uuid file name, written to a temp file then `os.replace`; download path uses `basename`; exports age out after 24 h |
| Adapter delete | Only removes folders strictly inside `<home>/adapters`, never `imports`/`exports` themselves |
| Model delete | Refused while loaded or in use by training; imported GGUF files are never deleted (record only) |
| GGUF import | Absolute path, `.gguf` suffix, regular file, `GGUF` magic bytes |
| HF repo ids | `validate_repo_id`; partial-download paths reject `\` and `..` |
| `/system/logs` | Fixed file, no caller-supplied path, `O_NOFOLLOW`, regular-file check, 64 KiB tail, redaction |
| SQLite | Parameterized queries; connections closed every time; unreadable DBs quarantined, never silently overwritten |

### 6.5 Tool execution: approvals (`tooling/actions.py`, `tooling/approvals.py`)

This is the most security-critical part of the backend: it is where model output can reach the operating system.

1. **Exact actions only.** A model tool call is converted (`pi_bridge.proposal`) into one of six strict, frozen,
   `extra="forbid"` models: `open`, `read`, `read-files`, `write`, `command`, `train`. Arguments must be single-line
   UTF-8 with no control characters, ≤ 4096 characters each.
2. **Prepare = resolve and pin.** `actions.prepare()` resolves every path against the run's absolute, existing
   working directory and records a `PathIdentity` (device, inode, mode, and size/mtime for files).
   - `command`: a bare name is resolved with `which`; the file must be executable (on Windows, a native `.exe`).
     It runs with `shell=False`, stdin closed, its own session/process group, a 1–600 s timeout (30 s default), and
     output kept to the first and last 8 KB.
   - `open`: only absolute files/folders or `http(s)` URLs with a host and no credentials, whitespace or
     backslashes; launched with `xdg-open`/`open`/`startfile`.
   - `read-files`: the pattern must stay inside the folder; symlinks that leave it are dropped; ≤ 1000 files and
     ≤ 8 MiB of text in total.
   - `write`: ≤ 16 MiB; the parent folder must exist; never overwrites unless `overwrite` is set; only replaces
     regular files; writes temp → fsync → `os.link` (fails if the file appeared) or exclusive create; keeps the
     replaced file's permissions; new files get `0o666 & ~umask`.
   - `train`: resolves the registered model to a non-GGUF checkpoint and records the dataset's row count.
3. **Fingerprint.** SHA-256 over `[run, node, approval id, displayed action, every path identity, sha256(content)]`.
   The UI shows `display()` (for writes, a 400-character preview plus size and what it replaces) and must send the
   same fingerprint back with its decision; a mismatch is a 409.
4. **One use, time-limited.** Each approval is pending for 90 s (12 h for unattended trigger runs), decided once,
   and moves `pending → approved → executing → completed|failed|denied|expired|cancelled|interrupted` under
   `BEGIN IMMEDIATE` transactions. Only the worker that created it can claim it.
5. **Re-verify at dispatch (TOCTOU).** `execute()` calls `PathIdentity.verify()` on every pinned path; a path that
   was swapped, replaced or re-linked after approval fails with "An approved path changed before dispatch". A
   `train` action fails if the dataset's row count changed.
6. **Audit without secrets.** Every state change is written to `tool_approvals` and as an `approval` run event.
   Command output, file contents and read data go **only** to the requesting run, never into the audit record.
   When a run ends, open approvals are settled in the same transaction (`cancelled`, or `interrupted` after a
   backend crash).
7. **Standing approvals (triggers).** A trigger can pre-approve exactly two things: `read-files` of *exactly* the
   watched folder, and `write` of a **new** file *directly* inside one chosen folder. Overwrites, commands, opens,
   training, and anything outside those folders still wait for a person. Setting or deleting a trigger is T!.

### 6.6 Model and code loading

- torch/transformers loads in the trainer, the torch engine and Blueprint runtime use `trust_remote_code=False`;
  offline loads also use `local_files_only=True` and `use_safetensors=True`.
- Embedding presets all have `trust_remote_code=False` (the spec field exists but no preset turns it on).
- Optional runtime installs take only a catalogue id (`CATALOGUE`); a caller can never name an arbitrary package.
- Hub metadata is read through `huggingface_hub`; repo ids are validated before any request.

### 6.7 Secrets and logging

- The token never appears in `argv`, child environments, or the Logs view (`recentLogs()` redacts it, and both the
  C++ and Python sides redact `Bearer …` and `key|token|password|secret = …`).
- `/health` notices name database files only, never full paths.
- The hosted endpoint / API key settings in `settingspanel.cpp` are `QSettings` values the app can remove; hosted
  inference is outside the release scope.

### 6.8 Update integrity (client side, for completeness)

`UpdateManager` downloads `update-<platform>-<arch>.json` and its `.sig` from GitHub over HTTPS with size caps
(16 KiB manifest, 64-byte signature, 2 MiB release list), verifies the manifest with **Ed25519**
(`EVP_DigestVerify`, compiled-in public key), checks the manifest's fields (including a 64-hex `sha256`), then
streams the package and compares the SHA-256 and the byte count before installing. Schema-incompatible updates
(`DATA_SCHEMA`) are rejected. Release signing is described in `docs/development/RELEASE_PIPELINE.md`.

### 6.9 Tests that pin these behaviours

`backend/tests/test_local_access.py` (Host and token checks, shutdown, data lock, UpdateGate interaction),
`test_system_settings.py` (UpdateGate, logs, storage), plus the adapter, tooling and approval suites. Run:

```bash
PYTHONPATH=backend/src .venv/bin/python -m unittest discover -s backend/tests -v
```

---

## 7. Qt client: every call into the backend

### 7.1 Transport — `app/src/backend_client.{h,cpp}`

| Method | Used for | Details |
|---|---|---|
| `get / post / put / remove` | JSON requests | Adds `Authorization: Bearer`, `Content-Type: application/json`, 600 s transfer timeout. The callback gets `(status, QJsonDocument)`; a non-JSON body becomes `{"error": …}`; a network error becomes `{"detail": … "Refresh status before retrying"}`. `post` returns the `QNetworkReply*` so one call can be aborted |
| `streamPost` | `/inference/chat` | Parses `data:` SSE frames into `QJsonObject`s; a non-200 response becomes a final `{"error": detail}` event. One stream at a time (`m_streamReply`), cancelled by `abortStream()` |
| `streamGet` | `/blueprints/runs/{id}/events` | Sends `Last-Event-ID`; 40 s transfer timeout (server keep-alive every 15 s); reports only event ids (the caller then re-reads the run); aborts if the buffer passes 1 MiB |
| `download` | Adapter export zip | Streams into a `QSaveFile`, committed only on HTTP 200, so a failure never replaces an existing file |
| `abortAll` | Shutdown and restart | Aborts every in-flight reply |

`BackendManager` speaks raw HTTP itself, before the client is configured, for two calls only: `GET /health`
(readiness) and `POST /_desktop/shutdown` (Windows stop).

### 7.2 Call sites by component

Selftest-only calls (`mainwindow.cpp`, under `--selftest`) are marked *(selftest)*.

**`mainwindow.cpp`**

| Call | When |
|---|---|
| `GET /health` | After readiness: version and start-up notices |
| `POST /inference/settings` | Engine override changed in Settings |
| `POST /updates/quiesce`, `/updates/resume` | Before installing an update / when it is cancelled |
| `GET /models`, `/inference/status` | *(selftest)* basic checks |
| `POST /models/pull`, `GET /models/pull/{id}` | *(selftest)* pull e2e |
| `POST /inference/load`, `streamPost /inference/chat`, `POST /inference/unload` | *(selftest)* inference e2e |
| `POST /datasets/ingest`, `/training/start`, `GET /training/status/{id}`, `/training/capabilities`, `/adapters` | *(selftest)* training and adapter e2e |
| `POST /inference/adapter` | *(selftest)* adapter hot-switch |
| `POST /rag/documents`, `/rag/query`, `GET /rag/documents`, `DELETE /rag/documents/{id}` | *(selftest)* RAG e2e |

**`panels/chatpanel.cpp`** — chat

| Call | When |
|---|---|
| `GET /models` | Fill the model picker |
| `GET /inference/status` | Refresh the loaded state |
| `POST /inference/load` · `/inference/unload` | Load/unload from the composer |
| `streamPost /inference/chat` | Send a message (with `rag` options when Knowledge is on); handles `sources`, `delta`, `done`, `error` |
| `POST /inference/context-usage` | Context meter as the draft and history change |
| `POST /inference/compact` | Auto/manual compaction at the configured fill |
| `GET /training/telemetry` | Device/memory readout |

Tool and Blueprint conversation modes in the chat go through `BlueprintPreview` (below).

**`panels/modelspanel.cpp`** — Models

`GET /models`, `/inference/status`, `/adapters`, `/rag/documents`, `/training/jobs` (what each model is used by);
`GET /models/search?` and `/models/sizes?`; `POST /models/pull`, `GET /models/pull/{id}`,
`POST /models/pull/{id}/cancel`; `POST /models/import` (GGUF picked in a file dialog); `DELETE /models/{id}`.

**`panels/modelhubpanel.cpp`** — Model Hub

`GET /models/discover?`, `/models/hub-detail?repo=`, `/models/sizes?`, `/models?source=huggingface` (what is already
downloaded), `/adapters`, `/training/telemetry` (fit-on-this-device hints); `POST /models/pull`,
`GET /models/pull/{id}`, `POST /models/pull/{id}/cancel`; `DELETE /models/{id}`.

**`panels/trainingpanel.cpp`, `panels/trainingrunpanel.cpp`** — Training

`GET /datasets`, `/models`, `/training/capabilities`, `/training/telemetry`, `/training/jobs`;
`POST /datasets/ingest` (file path or pasted content), `/training/estimate`, `/training/start`,
`/training/cancel/{id}`; `GET /training/status/{id}` (polling, also in the run detail panel).

**`panels/adapterspanel.cpp`** — Adapters

`GET /adapters`, `/inference/status`; `POST /inference/adapter` (activate/clear); `POST /adapters/import` (zip
path); `POST /adapters/export/{id}` then `download(/adapters/export/<file>)` into the chosen save path;
`DELETE /adapters/{id}`.

**`panels/ragpanel.cpp`** — Knowledge

`GET /rag/status`, `/rag/activity` (ingest progress polling), `/rag/embedders`, `/rag/documents`;
`POST /rag/config`, `/rag/documents`, `/rag/query`, `/rag/reindex`, `/rag/clear`; `DELETE /rag/documents/{id}`.

**`panels/settingspanel.cpp`** — Settings

`GET /system/info`, `/system/stats`, `/system/storage`, `/system/logs`, `/system/packages`,
`/system/packages/install` (progress); `POST /system/packages/{id}/install`, `/system/packages/install/cancel`;
`GET /models/partials`, `DELETE /models/partials?repo=`. The Logs view also shows
`BackendManager::recentLogs()` (local and redacted, not an HTTP call).

**`panels/librarypanel.cpp`** — Library: `GET /system/storage`.

**`panels/blueprintbackend.cpp` (`BlueprintPreview`)** — the Blueprints workspace and the Tool/Blueprint chat
modes. Every call goes through `BlueprintPreview::request(method, path, body, cb)`, and ids are percent-encoded
with `segment()`.

| Call | Purpose |
|---|---|
| `GET /blueprints?limit=100&offset=N` | Page through saved blueprints |
| `GET /blueprints/{id}[?revision=N]` | Open the latest or a specific revision |
| `PUT /blueprints/{id}?expected_revision=R` | Publish the editor graph as a new revision; `expected_revision=0` with a fresh 32-hex id creates it (409/404 → reload the list) |
| `DELETE /blueprints/{id}?expected_revision=R` | Delete |
| `POST /blueprints/capabilities` | What a graph needs to run |
| `POST /blueprints/{id}/runs[?surface=chat]` | Run (Blueprint chat mode uses `surface=chat`) |
| `POST /blueprints/{id}/node-tests` | Test one node |
| `POST /inference/tool-runs` | Tool mode chat turn |
| `GET /inference/tool-runs/capabilities` | Is Tool mode available |
| `GET /blueprints/runs[?…]` · `/blueprints/runs/{run}` | Run history, run detail |
| `streamGet /blueprints/runs/{run}/events` | Live run events (re-read the run on each id) |
| `GET /blueprints/runs/{run}/approvals` | Pending approval cards |
| `POST /blueprints/runs/{run}/approvals/{a}/decision` | Approve once / deny, sending the fingerprint |
| `POST /blueprints/runs/{run}/cancel` | Stop |
| `GET /blueprints/checkpoints` · `/blueprints/checkpoints/{model}` | Model choices, compatible adapters |
| `GET /datasets` · `/adapters` · `/training/jobs` | Binding choices; training jobs for a node |
| `POST /blueprints/{id}/nodes/{node}/training` | Train an adapter for a node |
| `PUT /blueprints/{id}/nodes/{node}/adapter` | Bind the trained adapter |

**`panels/blueprintpreview.cpp`**: `POST /blueprints/examples` (seed bundled examples on connect).

**`panels/blueprintautomation.cpp`** — Run automatically and Evaluate (through `m_preview.api(...)`):
`GET / PUT / DELETE /blueprints/{id}/trigger`; `GET / PUT /blueprints/{id}/evaluation-cases`;
`GET / POST /blueprints/{id}/evaluations`; `GET /blueprints/evaluations/{eval}`.

**Not calling the backend:** `update_manager.cpp` (GitHub over HTTPS), `chatstore.cpp` / `chathistorycontroller.cpp`
(chat history on local disk), all `widgets/*`.

### 7.3 Endpoints with no production caller

Defined in the backend but not called by any non-test Qt code at this revision: `/inference/completion`,
`/models/{id}` (GET), `/datasets/{id}` (GET/DELETE), `/adapters/{id}` (GET), `POST /blueprints`,
`/blueprints/validate`, `/blueprints/import`, `/blueprints/{id}/export`, `/blueprints/evaluations/{id}/cancel`,
and `GET /rag/config` (the panel reads settings from `/rag/status`). They are used by tests, the selftests, or
external callers;
see `docs/development/CLI_AND_AGENT_ACCESS.md` for the external-access work in progress.

---

## 8. Known gaps and observations

Things found while writing this document. None is a confirmed vulnerability in the desktop threat model, but each
is worth a decision.

1. **vLLM's own server has no credential.** `inference/engines/vllm.py` starts
   `vllm.entrypoints.openai.api_server` on `127.0.0.1:<random>` without `--api-key`. Any local account can find
   the port and use the loaded model directly, bypassing the Host and token checks. Fix: generate a key per load,
   pass it in the environment (`VLLM_API_KEY`) rather than `--api-key` on the command line, and send it from the
   engine.
2. **Path-taking endpoints read any file the user can read.** `/models/import`, `/datasets/ingest {path}`,
   `/rag/documents {path}` and `/adapters/import` accept absolute paths. That is by design (the desktop's file
   dialogs pick them) and is behind the token, but if the token ever leaks, these become arbitrary-file reads into
   the workspace. Keep them T-only; don't relax them for a future CLI without thinking about this.
3. **Developer mode is wide open.** Without a token, everything except T! routes is reachable from any local
   process. That is intended, but the warning only goes to stderr. Consider refusing a token-less start in packaged
   builds (`MAGNITE_PACKAGED=1`).
4. **Ollama URL override.** `MAGNITE_OLLAMA_URL` can point the registry at a non-loopback host. It's
   environment-only (not reachable over HTTP), so it's low risk, but it is the one outbound target outside the HF
   Hub and GitHub.
5. **Child environments.** Pull, training, install and vLLM children inherit the full `os.environ` (minus the token,
   which was popped). Only the Node bridge gets a minimal environment. That is fine today; remember it if more
   secrets ever travel through the environment.
6. **`UpdateGate` is not authentication.** It sits inside `LocalAccessMiddleware`, so it is protected, but anything
   that bypasses the outer wrapper (direct Uvicorn) exposes `/updates/quiesce` too.

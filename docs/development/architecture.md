# Magnite LLM architecture

This document describes the implementation in this checkout, originally reviewed on 2026-10-02 and refreshed for integrated packaging, authentication, and lifecycle changes on 2026-11-02, and for Blueprints, Tool mode, attachments, downloads and the Docs workspace on 2026-12-04. For a module-by-module tour with every HTTP route and its security behaviour see [BACKEND_WALKTHROUGH.md](BACKEND_WALKTHROUGH.md); for the generated route → desktop caller index see [CODEMAP.md](CODEMAP.md). It is a code-oriented guide to responsibilities, process boundaries, data flows, persistence, and extension points. Planned features and historical design phases are not treated as implemented functionality.

Magnite is a native C++20/Qt 6 desktop application backed by a Python FastAPI service. The desktop owns presentation and interaction; Python owns model management, inference, adapter training, document retrieval, and Blueprint/Tool-mode execution. The supported product scope is local inference, LoRA/QLoRA training, adapters, RAG, and (on `dev`, behind `BLUEPRINTS_AND_TOOLS`) local workflow automation. Hosted inference and cloud training are outside that scope.

## Contents

- [System boundaries](#system-boundaries)
- [Repository map](#repository-map)
- [Startup and shutdown](#startup-and-shutdown)
- [Desktop architecture](#desktop-architecture)
- [Backend composition and API](#backend-composition-and-api)
- [Model management](#model-management)
- [Inference and streaming](#inference-and-streaming)
- [Datasets and training](#datasets-and-training)
- [Adapter lifecycle](#adapter-lifecycle)
- [Retrieval and document processing](#retrieval-and-document-processing)
- [Blueprints and Tool mode](#blueprints-and-tool-mode)
- [Persistence and configuration](#persistence-and-configuration)
- [Concurrency and failure behavior](#concurrency-and-failure-behavior)
- [Trust and network boundaries](#trust-and-network-boundaries)
- [Build and verification](#build-and-verification)
- [Extension points and constraints](#extension-points-and-constraints)

## System boundaries

```text
Desktop process: magnite-app
  QApplication -> MainWindow -> six workspace panels
                     |                    |
               BackendManager       BackendClient
                  QProcess          JSON HTTP / SSE
                     |                    |
                     v                    v
Python process: python -m backend.main
  Uvicorn / FastAPI on 127.0.0.1:<random port>
    routes -> model registry / training manager / inference supervisor / RAG store
                  |                 |                    |
            SQLite + files    training thread      active engine
                                                        |
                      +-----------------+---------------+---------------+
                      |                 |               |               |
                 llama.cpp         torch + PEFT      vLLM child     Ollama service
                 in process        in process       HTTP / SSE     HTTP / NDJSON
```

The desktop does not load ML libraries or execute model computation. Its only backend integration is the local HTTP API and the supervised Python process. Most ML execution happens inside Python; vLLM runs as an additional managed subprocess, while Ollama is an independently installed and running service.

There is one application-wide inference supervisor and at most one active inference engine per backend process. Training has its own serialized worker queue. This separation does **not** establish a shared GPU resource scheduler: training and inference can compete for the same device.

The implementation assumes a single desktop-oriented backend process. Module-level service instances, in-memory jobs, and process-local locks are not designed as a distributed or multi-worker service.

## Repository map

| Location | Responsibility |
| --- | --- |
| [`app/CMakeLists.txt`](../../app/CMakeLists.txt) | C++20 executable, explicit source list, Qt dependencies, automatic Qt resource/meta-object processing |
| [`app/src/main.cpp`](../../app/src/main.cpp) | QApplication identity, theme setup, command-line verification modes, window creation |
| [`app/src/mainwindow.cpp`](../../app/src/mainwindow.cpp) | Navigation, service wiring, panel settings, backend status and screenshots; the `--selftest` flows are in [`mainwindow_selftest.cpp`](../../app/src/mainwindow_selftest.cpp) |
| [`app/src/backend_manager.cpp`](../../app/src/backend_manager.cpp) | Python process launch, port discovery, readiness, termination |
| [`app/src/backend_client.cpp`](../../app/src/backend_client.cpp) | Asynchronous JSON requests, SSE parsing, request aborts, atomic downloads |
| [`app/src/panels/`](../../app/src/panels/) | Workspaces (Library, Model Hub, Training, Chat with its Knowledge drawer, Docs, Blueprints, Downloads, Settings) and their parts; see [`panels/AGENTS.md`](../../app/src/panels/AGENTS.md) |
| [`app/src/download_manager.cpp`](../../app/src/download_manager.cpp) | Model download queue shared by Model Hub and Downloads |
| [`app/src/widgets/`](../../app/src/widgets/) | Shared presentation primitives, layouts, motion, branding, confirmations |
| [`app/src/theme.h`](../../app/src/theme.h), [`app/src/theme.cpp`](../../app/src/theme.cpp) | Theme tokens, resource loading, icon tinting, theme audit |
| [`app/resources.qrc`](../../app/resources.qrc), [`app/resources/`](../../app/resources/) | Embedded stylesheet, fonts, icons and other assets |
| [`backend/src/backend/main.py`](../../backend/src/backend/main.py), [`server.py`](../../backend/src/backend/server.py) | CLI, Uvicorn startup, FastAPI composition and lifecycle hooks |
| [`backend/src/backend/routes/`](../../backend/src/backend/routes/) | HTTP contract and translation between transport and application services |
| [`backend/src/backend/models/`](../../backend/src/backend/models/) | Hub/Ollama integration, download jobs, model registry and schemas |
| [`backend/src/backend/inference/`](../../backend/src/backend/inference/) | Engine selection, single-engine ownership, inference request schemas and engine implementations |
| [`backend/src/backend/training/`](../../backend/src/backend/training/) | Dataset normalization, training queue, Trainer integration and job schemas |
| [`backend/src/backend/adapters/`](../../backend/src/backend/adapters/) | Adapter records and SQLite persistence; archive operations live in the adapter router |
| [`backend/src/backend/rag/`](../../backend/src/backend/rag/) | Text extraction, sentence-aware chunking, the `Embedder` and memory guard, batched ingest/reindex, the cached vector index and prompt context |
| [`backend/src/backend/blueprints/`](../../backend/src/backend/blueprints/) | Blueprint graphs, revisions, single-worker runner, triggers, evaluations |
| [`backend/src/backend/tooling/`](../../backend/src/backend/tooling/) | Tool mode: Pi agent bridge (Node), one-use approvals, local actions |
| [`backend/src/backend/attachments.py`](../../backend/src/backend/attachments.py) | Text extraction and fit checks for files attached to a message |
| [`backend/src/backend/request_work.py`](../../backend/src/backend/request_work.py) | Disconnect-aware ownership of long-running worker-thread operations |
| [`backend/tests/`](../../backend/tests/) | Offline regressions and live workflow verification |
| [`app/src/testing/`](../../app/src/testing/) | UI interaction and layout checks, compiled into the app and run by CLI flags |
| [`tools/codemap.py`](../../tools/codemap.py) | Generates [CODEMAP.md](CODEMAP.md) and checks desktop paths against backend routes |
| [`docs/`](../), [`CONTRIBUTING.md`](../../CONTRIBUTING.md) | Public usage/release documentation and current theme rules |

The HTTP contract is expressed in Python routes/Pydantic models and manually consumed by C++ JSON code. There is no generated typed C++ client. Changes to payload names therefore require coordinated edits on both sides. Paths are checked: `backend/tests/test_codemap.py` fails when a path the desktop builds matches no backend route.

## Startup and shutdown

### Desktop startup

Packaged Linux/Windows runs use the adjacent isolated Python runtime; macOS
uses `Contents/Resources/runtime`. These take priority over source discovery and
do not fall back to a host interpreter if the packaged runtime is incomplete.
Signed preview delivery and restart installation are described in
[the release/update architecture](RELEASE_PIPELINE.md).


1. `main.cpp` creates `QApplication`, setting the QSettings organization to `Magnite` and application name to `Magnite LLM`.
2. Theme resources and fonts are initialized. Special verification modes can run before a normal window is created.
3. `MainWindow` constructs the workspace, shared `BackendClient`, and `BackendManager`, restores panel preferences, and starts the backend.
4. For source builds, `BackendManager` searches upward from the executable for `backend/src/backend`, including multi-config Windows layouts. The usual POSIX layout remains `<repo>/build/magnite-app` and `<repo>/.venv`.
5. It prefers `.venv/bin/python` on POSIX, falling back to `python3`. Windows probes `.venv312/Scripts/python.exe` then `.venv/Scripts/python.exe`, then `python`/`py`. Source mode prepends `backend/src` to `PYTHONPATH`; packaged mode uses isolated `-I -B` Python.
6. It passes `MAGNITE_ENGINE_OVERRIDE` and a fresh `MAGNITE_API_TOKEN`. A saved data-directory preference supplies `MAGNITE_HOME` only if absent; relative data overrides are made absolute before the child changes working directory. Python consumes/removes the token from its environment and locks the data directory before serving.
7. Python selects a free loopback port and prints `Magnite backend starting on http://127.0.0.1:<port>` to stderr. The desktop buffers complete stderr lines, forwards logs, and extracts the port from this announcement.
8. The desktop retries `GET /health` using a raw `QTcpSocket`, requiring HTTP 200 and a matching application version. The `started` signal wires the client base URL and Bearer token to the panels.

The announcement is a discovery protocol, not a readiness guarantee. `/health` confirms the service can answer requests; it does not prove that weights are loaded or that a particular ML dependency/device works. Port selection probes and releases a socket before Uvicorn binds it, rather than passing an already-bound socket to the server.

### Backend composition

[`server.py`](../../backend/src/backend/server.py) creates one FastAPI app and registers all routers. Its startup hook initializes:

- `ModelStore` and `ModelRegistry` for model metadata and pulls.
- `DatasetStore`, an `AdapterStore`, and `TrainingJobManager` for training.
- A second `AdapterStore` instance over the same `adapters.db` for adapter routes and inference.
- `RagStore` and its module-level accessor.
- The singleton `InferenceSupervisor`, wired to the adapter store.

The two adapter-store objects share durable records through SQLite, not a shared Python object. Their Python locks are per instance.

### Shutdown and unexpected exit

The FastAPI shutdown hook asks the training manager to cancel/shut down, stops model downloads (up to ten seconds), then unloads inference using worker threads. Training shutdown sets cancellation events and waits up to two seconds for its daemon worker.

The desktop requests graceful shutdown (SIGTERM on POSIX; authenticated `POST /_desktop/shutdown` on Windows), waits up to 15 seconds, then kills the child if necessary and waits another three seconds. Linux uses a best-effort `prctl` parent-death signal; macOS polls parent identity; Windows attaches the backend to a kill-on-close Job Object. vLLM has terminate/kill and `atexit` cleanup. These mechanisms do not establish safe interruption of every active ML operation.

An unexpected backend exit causes the desktop to abort outstanding requests, clear the client base URL, and display an unavailable/error state. There is no automatic crash-restart loop. Forced termination does not guarantee that all native ML work or file writes complete cleanly.

## Desktop architecture

`MainWindow` is the composition root. Workspaces live in a `QStackedWidget` whose indices are stable (`PanelChat`, `PanelHub`, `PanelBlueprints`, …; retired workspaces keep placeholder pages); the sidebar and Ctrl+number shortcuts switch between them. Settings and Downloads open as large windows above the workspace. Panels derive from `BasePanel`, which supplies the common header, content layout, status styling, and optional JSON settings serialization.

| Workspace | Main responsibilities | Main API families |
| --- | --- | --- |
| `LibraryPanel` (hosts `ModelsPanel`, `AdaptersPanel`) | Installed models and adapters, storage, import/export, activation, sending a model to Chat | `/models`, `/adapters`, `/inference/adapter`, `/system/storage` |
| `ModelHubPanel` | Hugging Face discovery, model detail, sizes, starting downloads | `/models/discover`, `/models/hub-detail`, `/models/sizes`, `/models/pull` |
| `DownloadsPanel` (window) | Download queue, progress, cancel, partial downloads (`DownloadManager`) | `/models/pull`, `/models/partials` |
| `TrainingPanel`, `TrainingRunPanel` | Base model and dataset, configuration and estimates, one job's live progress and telemetry | `/models`, `/datasets`, `/training` |
| `ChatPanel` | Model loading, conversation tree and history, streaming, context meter and compaction, attachments; Tool and Blueprint conversation modes when enabled | `/inference`, `/attachments`, `/inference/tool-runs`, `/blueprints/{id}/runs` |
| `RagPanel` | Knowledge drawer inside Chat: document ingestion/deletion, embedding-model picker and reindex, retrieval configuration, query experiments | `/rag` |
| `DocsPanel` | Offline article library bundled as Qt resources | none |
| `BlueprintPanel` | Blueprint editor, runs and approvals, triggers, evaluations (only when `BLUEPRINTS_AND_TOOLS`) | `/blueprints`, `/training/jobs`, `/adapters` |
| `SettingsPanel` (window) | Engine and data-directory preferences, runtime packages, storage, logs, motion | `/system`, QSettings |

`docs/development/CODEMAP.md` lists every route each file calls.

Panels use asynchronous callbacks rather than blocking on HTTP. Model pulls and training jobs are polled with Qt timers; inference tokens arrive over SSE. MainWindow also wires domain changes through Qt signals: model changes refresh Chat/Training choices, training completion refreshes Adapters, and adapter activation refreshes Chat's engine status.

Chat keeps message history in `ChatPanel::m_history` and sends that history with each request. The backend has no persistent conversation/session service. The panel tracks request identities so callbacks from aborted or replaced requests do not mutate a newer conversation. Stop aborts the streaming network reply; backend cleanup then cooperatively stops generation.

### Presentation and theme

Colors and other design tokens are centralized in `theme.h`. `Theme::qss()` substitutes `@token` placeholders in `app/resources/theme/console.qss`, embedded through the `:/theme/theme.qss` resource alias. `Theme::coloredIcon()` tints SVGs using `currentColor`. Fonts and icons are bundled through Qt resources.

Shared widgets implement surfaces, cards, flow layout, click feedback, branding and ambient animation. Light/dark selection and reduced-motion preferences are persisted. The finalized theme and brand assets are implemented in `app/src/theme.h`, `app/resources/theme/console.qss`, and `app/resources/brand/`; see the [contribution rules](../../CONTRIBUTING.md). Historical phase names in comments do not supersede these rules.

## Backend composition and API

Routers handle HTTP validation, status codes, service lookup, and response construction. Pydantic models define request/response shapes; service and store classes contain most workflow and persistence logic. Some routers also contain substantial orchestration, notably adapter archive handling and inference stream/context preparation.

FastAPI synchronous handlers run through its thread-pool mechanism. Async inference and document-ingestion handlers explicitly move blocking work into workers where needed. Most heavy ML imports occur inside the engines/trainer/embedder, allowing the base service to start without the optional ML extras.

### Endpoint inventory

This table groups the routes by family; [CODEMAP.md](CODEMAP.md) is the complete generated list. Paths below are relative to the dynamically discovered loopback base URL. `{id}` placeholders stand for the corresponding model, job, dataset, adapter, or document identifier.

| Area | Endpoints | Behavior |
| --- | --- | --- |
| Health | `GET /health` | Service status/version |
| System | `GET /system/info`, `/system/storage`, `/system/stats`, `/system/logs`, `/system/packages` and package install | Read-only settings information; optional runtime packages |
| Updates | `POST /updates/quiesce`, `POST /updates/resume` | Drain HTTP work before an update (middleware, not a router) |
| Models | `GET /models`, `GET /models/search`, `GET /models/{id}`, `DELETE /models/{id}` | List/filter, Hub search, details, managed deletion |
| Pulls | `POST /models/pull`, `GET /models/pull/{id}` | Start with HTTP 202 and poll an in-memory job |
| Inference lifecycle | `GET /inference/status`, `POST /inference/load`, `POST /inference/unload` | Inspect or replace the active engine/model |
| Inference preferences | `POST /inference/settings` | Set runtime engine override for subsequent selection |
| Adapter selection | `POST /inference/adapter` | Activate an adapter; empty `adapter_id` clears/unloads it |
| Generation | `POST /inference/chat`, `POST /inference/completion` | SSE by default; collected JSON when `stream=false` |
| Context window | `POST /inference/context-usage`, `POST /inference/compact` | Token usage against the loaded model's limit; summarize older messages (see Context meter and compaction) |
| Datasets | `POST /datasets/ingest`, `GET /datasets`, `GET /datasets/{id}`, `DELETE /datasets/{id}` | Normalize/import, list, inspect, remove |
| Training | `POST /training/start`, `GET /training/jobs`, `GET /training/status/{id}`, `POST /training/cancel/{id}` | Submit with HTTP 202, inspect, cooperatively cancel |
| Adapter registry | `GET /adapters`, `GET /adapters/{id}`, `DELETE /adapters/{id}` | List/filter, inspect, remove weights/metadata |
| Adapter archives | `POST /adapters/export/{id}`, `GET /adapters/export/{filename}`, `POST /adapters/import` | Create ZIP, download ZIP, import a local ZIP path |
| RAG configuration | `GET /rag/status`, `GET /rag/config`, `POST /rag/config`, `GET /rag/embedders` | Capability/counts, effective embedder, chunking and search mode, persisted configuration (including `search_mode`), supported embedding models |
| RAG documents | `GET /rag/documents`, `POST /rag/documents`, `DELETE /rag/documents/{id}`, `POST /rag/clear` | Manage the indexed collection |
| RAG reindex and progress | `POST /rag/reindex`, `GET /rag/activity` | Switch the whole library to another embedding model; poll the running ingest/reindex |
| Attachments | `POST /attachments/extract` | Text of a file attached to a message and whether it fits the model |
| Blueprints | `/blueprints/...` (CRUD, revisions, runs, events, approvals, triggers, evaluations, connections, checkpoints) | Only with `BLUEPRINTS_AND_TOOLS`; see [BACKEND_WALKTHROUGH.md](BACKEND_WALKTHROUGH.md) |
| Tool mode | `POST /inference/tool-runs`, `GET /inference/tool-runs/capabilities` | Pi agent chat with approvals; only with `BLUEPRINTS_AND_TOOLS` |
| Retrieval | `POST /rag/query` | Return ranked chunks with their cosine similarity, which search found them (`match`) and the fused rank value (`fused_score`) |

Dataset and document ingestion accept local filesystem paths or inline content. Adapter import accepts a local archive path. These are local-service operations, not multipart upload endpoints. FastAPI also provides its standard generated OpenAPI/docs endpoints.

See [LOCAL_API.md](../LOCAL_API.md) for request examples. Source routes remain authoritative for individual validation rules and error codes: error mapping is not uniform across all endpoints.

### Desktop transport

`BackendClient` wraps one `QNetworkAccessManager` and exposes `get`, `post`, `put`, `remove`, `streamGet` (Blueprint run events), `streamPost`, `download`, `abortStream`, and `abortAll`. Ordinary JSON and streaming requests use a 600-second transfer timeout; exports use a 60-second transfer timeout. Empty 204 responses yield an empty JSON document. Transport failures and non-JSON bodies are translated into error/detail objects for panel callbacks.

Downloads stream into `QSaveFile` and commit only after success, preserving an existing destination file on failure. The client tracks one current streaming reply, matching the single Chat workspace.

## Model management

[`ModelRegistry`](../../backend/src/backend/models/registry.py) combines persistent metadata with integrations for Hugging Face and Ollama. [`ModelStore`](../../backend/src/backend/models/store.py) stores model records in SQLite. A record includes source, original reference, local path/service handle, architecture, size, license, status, and extra metadata.

Registry IDs use `source:reference`, with `/` replaced by `--`; for example, `huggingface:owner--model`. These IDs are different from inference engine names and filesystem paths.

For a Hugging Face pull:

1. `POST /models/pull` creates a short UUID job ID and starts a job thread. Only one download per source runs at a time.
2. The job thread starts `backend.models.pull_worker` as a child process. The worker calls `snapshot_download()` and reports byte progress as JSON lines on stdout; the job copies `bytes_done`/`bytes_total`/`progress` from them.
3. The registry inspects the snapshot and Hub metadata, then upserts a ready model record.
4. The desktop polls the job until `done`, `error` or `cancelled`, then refreshes its model list.

`POST /models/pull/{id}/cancel` kills the worker process, which stops even a native Xet transfer at once (callbacks cannot interrupt one). A `CacheTransaction` records the repo and its lock folder before download, then removes newly created files there. Shared cache-root blobs remain because concurrent external Hub clients may own them; pre-existing repo files remain too, and overwritten refs are restored if they would otherwise point to a removed snapshot. Final registration is serialized with cancellation. Download workers inherit packaged Python isolation and disable bytecode writes, and exit when their parent backend dies (a process-handle wait on Windows, parent-identity polling on POSIX). A download that fails keeps its partial files so a retry resumes. Ollama pulls cancel by ceasing to read the stream; Ollama keeps its own partial layers.

Pull jobs are in memory and disappear on backend restart; there is no durable download queue. Pulls request repository snapshots, not a UI-selected individual weight file, so a repository's total size can be much larger than the weights alone.

For Ollama, the registry queries `/api/tags`, streams `/api/pull`, and uses `/api/delete`. Listing models can refresh Ollama records, so a registry read may contact the configured service. Ollama owns its weight storage; Magnite stores model handles. Refresh upserts discovered records rather than implementing a complete authoritative reconciliation of externally removed models.

Model deletion checks the active inference reference and queued/running training references. It refuses a matching in-use model. Hugging Face deletion identifies a managed cache revision and uses cache-aware deletion; shared blobs can remain. Ollama deletion requests actual deletion from its service before removing the registry record.

## Inference and streaming

[`InferenceSupervisor`](../../backend/src/backend/inference/supervisor.py) owns engine discovery, reference resolution, lifecycle changes, active-adapter state, and generation exclusivity. [`BaseEngine`](../../backend/src/backend/inference/engines/base.py) defines `load`, `unload`, `chat_stream`, `complete_stream`, token counting and context capacity.

| Engine | Execution model | Inputs and behavior |
| --- | --- | --- |
| `llamacpp` | `llama-cpp-python` in the backend process | Resolves GGUF weights; streams native generation through a worker bridge; context from Settings or 8,192, never above the trained one; puts as many layers on the GPU as fit |
| `torch` | Transformers and optional PEFT weights in the backend process | Loads a tokenizer and causal LM; chooses CUDA, MPS, or CPU; uses a text streamer and generation thread |
| `vllm` | Managed Python child process | Starts vLLM's OpenAI-compatible server on another loopback port; proxies streamed results over HTTP; logs stderr to `vllm.log` |
| `ollama` | Existing external service | Checks the model with `/api/show`, translates chat/completion calls to Ollama, parses NDJSON deltas, requests unload with `keep_alive=0` |

vLLM startup has a 240-second readiness budget. Its OpenAI-compatible upstream protocol does not make Magnite's public API OpenAI-compatible. Ollama capability is advertised as available without proving the service is currently reachable.

### Selection and loading

The supervisor detects Apple Silicon or probes NVIDIA hardware with `nvidia-smi`, and checks engine dependency availability. Selection follows these main rules:

- A registered Ollama model resolves to the Ollama engine; an incompatible explicit engine is rejected.
- A registered Hugging Face ID resolves to its existing local path, or falls back to the repository reference.
- Without an explicit engine or global override, a local directory containing GGUF files selects llama.cpp. Other model directories select vLLM when available with a GPU, otherwise torch.
- Explicit request engines are honored after validation. Global overrides are `0=Auto`, `1=vLLM`, `2=llama.cpp`.
- The general automatic preference favors vLLM on supported non-macOS GPU setups, then llama.cpp. This is a heuristic, not a universal model-format compatibility guarantee.

Loading first unloads the existing engine and clears its adapter, then constructs and loads the replacement. The new engine is published only after successful loading and a cancellation check. A failed replacement does not restore the previous model.

Generation uses the currently loaded model. The optional `model` field on chat/completion schemas does not itself switch models; callers must use `/inference/load` first.

### Generation flow and SSE contract

```text
ChatPanel history + user message + sampling options
  -> POST /inference/chat
  -> reserve supervisor operation lock
  -> validate context budget; optionally retrieve document context
  -> engine async iterator
  -> fetch first delta before committing response headers
  -> SSE frames -> BackendClient parser -> ChatBubble updates
  -> iterator cleanup -> release operation lock
```

Magnite's SSE frames contain JSON on `data:` lines and are separated by a blank line:

```text
data: {"delta": "Hello"}

data: {"delta": " there"}

data: {"done": true}

```

Failures after streaming begins use `data: {"error": "..."}`. Fetching the first item before sending headers lets initial validation/loading/generation failures produce HTTP errors instead. The client accumulates network bytes until complete events are available, so transport chunk boundaries need not match token/event boundaries.

With `stream=false`, the route consumes the same generator and returns a JSON completion object with `choices`, timestamps, model and an ID. Chat choices contain an assistant message; completion choices contain text.

Context validation reserves the requested output budget. Torch uses its tokenizer and formatted chat prompt; llama.cpp supplies token counts but inherits message-overhead estimation. vLLM counts through its `/tokenize` route. Ollama has no such route, so its count is an estimate that runs a little high. These checks are not exact upstream token accounting for every engine.

### Context meter and compaction

The chat shows how full the loaded model's context is and, when asked, shrinks it. The backend stays stateless; the client owns the history.

- **Fill** is `(tokens(messages) + max_tokens) / context_size`, the same quantity `/inference/chat` rejects on, so 100% means the next request fails. `POST /inference/context-usage` returns `used`, `reserved`, `limit`, `fill` and `exact` (true only for torch; llama.cpp counts message overhead by estimate and Ollama/vLLM use the 2048 fallback). It only reads token counts and never takes the supervisor operation lock, so it works while a reply is streaming.
- **Compaction** is `POST /inference/compact` (`messages`, `previous_summary`, `max_tokens`, `target_fill`, `keep_recent`). It keeps the last `keep_recent` messages (the split moves earlier so the kept part starts at a user message), asks the loaded model for a summary of the rest, and answers `{summary, covered, method}`. `covered` is relative to the posted messages. If the summary fails, is empty, or does not bring the chat below `target_fill`, it falls back to `method: "dropped"` (oldest messages) and returns the previous summary unchanged. It returns `covered: 0` without summarizing when nothing is older than the kept messages, when the kept messages alone already exceed `target_fill`, or when `max_tokens` is at or above the window. It takes the operation lock, so it answers 409 while a reply is generating, and a client disconnect cancels it (499).
- **Client:** the conversation is never trimmed (see Conversation tree, editing and retry). A compaction snapshot `{summary, covered}` decides what is sent: a leading `system` "Summary of the earlier conversation: …" message plus the active path from `covered` on. On Send, if auto-compact is on and the measured fill reaches the chosen percentage, the panel compacts first (posting the uncompacted tail plus the new message), adds a divider to the transcript and continues. Stop cancels it and leaves the typed text. Chat history stores the snapshot together with the tree (see Chat history).
- **Settings** (`QSettings`, applied immediately): `chat/meterStyle` (`ring`, `bar`, `ringBanner`, `off`; default `ring`) and `chat/autoCompactPercent` (`0` = off, otherwise 70–90 in steps of 5; default 85). The meter is green below 70%, amber to 90%, red above.

### Conversation tree, editing and retry

Sent messages can be edited and the latest reply retried, with the earlier versions kept behind a `‹ n / total ›` switcher. This is client-only: every backend route still receives a plain message list.

- **Tree.** [`ChatTree`](../../app/src/panels/chattree.h) holds one node per message. Siblings are versions (an edited user message, a retried reply); each node remembers its own active child, and following the active children from the root gives the *active path*, which is what is on screen, sent to the model and measured by the meter. It is plain data (strings and ids, no widgets), which is why chat history can save it as it is (`toJson()` / `fromJson()`).
- **Snapshots and notes live on nodes.** A compaction snapshot `{summary, covered}` is stored on the message whose send produced it; the one in effect is the last snapshot on the active path. Switching to a version that left that message behind therefore drops the summary automatically, and switching back restores it. Transcript dividers ("Context compacted…") are stored as notes on the node they appear before, so they are drawn again whenever that node is on the path.
- **Rows.** The transcript is a drawing of the active path: one [`MessageRow`](../../app/src/panels/messagerow.h) per message (bubble, hover pencil or retry button, inline editor, `VersionSwitcher`). `ChatPanel::renderTranscript()` rebuilds it after an edit, retry or version switch.
- **One send flow.** New message, edit and retry all go through `ChatPanel::beginSend(PendingSend)` → measure → maybe compact → `startSend`. An edit or retry treats the conversation as ending just before the message it replaces (`prefixCount`), and nothing in the tree or on screen changes until `startSend`, so Stop or a failed compaction leaves the conversation as it was (an edit's text comes back in its editor). A retry leaves its old reply in the tree until the new one has text; `m_pathLimit` keeps the meter and requests from counting the old reply meanwhile, and a compaction made for the retry waits in `m_retryCompaction` and is stored on the new reply only once it exists. A message that never got a reply is re-run by saving its editor unchanged (a retry anchored on the user message).
- **Guards.** Pencils, retry and the arrows are disabled while a reply streams, a send is prepared or a model loads; arrows and retry also while an editor is open, and the main composer's Send is off while one is, because a redraw would otherwise destroy the unsaved edit.

### Chat history

Chats are saved automatically and listed under Playground in the left menu. This is client-only: the backend never sees a saved chat and no route changed.

- **Files.** [`ChatStore`](../../app/src/panels/chatstore.h) keeps one JSON file per chat in `<data folder>/chats/<uuid>.json` (data folder: `MAGNITE_HOME`, else the Settings data directory, else `~/.magnite` on Linux/macOS or `%APPDATA%/Magnite` on Windows). A file is `{version: 1, id, title, customTitle, created, updated, tree}` where `tree` is `ChatTree::toJson()`: every version, note and compaction snapshot, ids preserved. Writes are atomic (`QSaveFile`). Ids are checked against a strict uuid pattern before any file name is built.
- **Bad files.** `ChatTree::fromJson()` refuses anything inconsistent (ids, parent/child links, cycles, orphans, active children, roles, snapshots). The store skips unreadable, empty, newer-version, mismatched or inconsistent files when listing and loading, and never deletes or rewrites them. The list reads every file once at launch; an index file would be the next step if hundreds of chats ever made that slow.
- **Titles.** The first version of the first message, whitespace collapsed, cut to 40 characters plus an ellipsis, `New chat` when blank. Renaming sets `customTitle`, which later saves keep. Renaming does not reorder the list; saving does (newest activity first).
- **When it saves.** [`ChatPanel`](../../app/src/panels/chatpanel.h) is handed a store (none = nothing saved, which is how most checks run). `markDirty()` follows every tree change: the first change of a new chat is written at once, later ones after about 150 ms, and `flushSave()` runs when switching chats, starting a new one and closing the window. A reply that is still streaming is not in the tree, so it is never half-saved; Stop keeps the partial text and saves it.
- **Opening, new, rename, delete.** `openChat(id)`, `renameChat`, `deleteChat` and `onClearChat()` ("new chat", the old one stays saved). Opening, deleting the open chat and renaming the open chat are refused while a reply streams, a send is prepared, a model loads or an editor is open (`isBusy()`, announced by `busyChanged`).
- **Archive.** `archiveChat(id)` sets `archived: true` in the chat's file (absent otherwise; an older app ignores it and shows the chat) and unpins it. `ChatStore::list()` leaves archived chats out, so Recents, Home and search do too; `archived()` feeds [`ArchivedChatsDialog`](../../app/src/panels/archivedchats.h) (Settings → Chat), which restores or deletes them. Exporting and deleting all chats include them.
- **While a reply streams.** `ChatBubble` keeps all the text received and shows it through `ReplyPace`, which turns bursts into an even pace about a quarter of a second behind. [`LiveReply`](../../app/src/widgets/livereply.h) draws it: finished paragraphs are laid out once and left alone, only the last one is redone each frame, and `MarkdownText::whileWriting()` closes or holds back half-written Markdown. When the reply ends, `ReplyView` takes over at the same height. With Reduce motion on, text shows as it arrives.
- **How a reply is drawn.** [`ReplyView`](../../app/src/widgets/replyview.h) lays a reply's Markdown out as one selectable document and draws the code cards, inline code, list markers and quote bars behind it. `MarkdownText::prepare()` first makes the text safe: nothing a reply names is opened by showing it.
- **The list.** [`ChatHistoryList`](../../app/src/widgets/chathistorylist.h) (a "New chat" row and a list of about five rows that scrolls; it shrinks to two rows in a short window) only asks through signals; [`ChatHistoryController`](../../app/src/panels/chathistorycontroller.h) connects it to the store and panel and owns the rename and delete questions. The list is shown only while Playground is the open workspace. Verification runs (`--selftest`, `--screenshot`, `--ui-check`) save into a throwaway folder unless `MAGNITE_HOME` is set.
- **Greeting.** A blank chat greets by name and time of day ([`Greeting`](../../app/src/panels/greeting.h): 05–11 morning, 12–16 afternoon, 17–21 evening, 22–04 late night, three wordings each, never the same one twice in a row). The name is `profile/name` in `QSettings`, asked once at first launch by `NameDialog` (`profile/nameAsked`) and editable in Settings → Chat → You. It is never sent anywhere.
- **Update compatibility.** The `chats/` folder is new and additive (an older app simply ignores it, and no existing format changed), so `DATA_SCHEMA` was not bumped. A future change to the chat file format must raise the file `version`; a layout the updater should refuse is a `DATA_SCHEMA` decision.

### Collapsible sidebar

The left menu folds into a slim icon strip and opens again. It is client-only and changes no route or data format.

- **Pieces.** [`SidebarState`](../../app/src/widgets/sidebarstate.h) holds every decision with no widgets (collapsed or not, width 176 expanded / 52 collapsed, what is visible for the open workspace, the toggle tooltip, the stored choice `appearance/sidebarCollapsed`; a missing or garbage value means expanded). [`Sidebar`](../../app/src/widgets/sidebar.h) is the widget `MainWindow` creates: brand block, collapse button, the nav buttons, the saved-chats list under Playground, a small + under Playground and Settings. It only asks through signals (`panelRequested`, `newChatRequested`, `collapsedChanged`).
- **Collapsed.** The same nav buttons lose their text (the label stays as tooltip and accessible name), the logo shrinks, the wordmark, tags and chat list are hidden (the list stays hidden even on Playground), and the + shows while Playground is open. The QSS keys on `QWidget#sidebar[collapsed="true"]`.
- **Toggling.** The button and Ctrl+B (window-wide, even in the chat box) call `Sidebar::toggle()`, which slides the width over about 180 ms and stores the choice. The slide snaps with reduced motion and in `--ui-check`, `--selftest` and `--screenshot` runs. Collapsing moves focus off the chat list to the Playground button. Ctrl+1 to Ctrl+6 work in both states.
- **Busy.** `MainWindow` connects `ChatPanel::busyChanged` to `Sidebar::setBusy`, which turns the list's New chat row and the + off together.
- **Looking at it.** `MAGNITE_SCREENSHOT_SIDEBAR=collapsed` and `MAGNITE_SCREENSHOT_THEME=dark` change what `--screenshot` captures without storing anything.

## Datasets and training

[`DatasetStore`](../../backend/src/backend/training/datasets.py) accepts UTF-8 JSONL, CSV and plain text, normalizes usable samples into text or chat-message objects, writes `datasets/<id>.jsonl`, and stores metadata in `datasets.db`. Instruction/input/output examples are converted into user/assistant messages. Invalid structures and empty datasets are rejected. Original source files remain separate from normalized copies.

[`TrainingJobManager`](../../backend/src/backend/training/jobs.py) validates dataset existence and configuration, creates a job plus cancellation event, persists it, and queues it for a single daemon worker. Only one training job executes at a time. The queue is in-process; there is no external job broker or dedicated training process.

Job states are `queued`, `running`, `done`, `error`, and `cancelled`. The API exposes progress, steps, loss, bounded loss history, messages, timestamps, configuration, and a resulting adapter ID.

[`run_training`](../../backend/src/backend/training/trainer.py) performs the workflow:

1. Import the ML dependencies and resolve the base-model reference.
2. Load tokenizer and causal LM. Configure bitsandbytes for requested 4-bit/8-bit training.
3. Prepare quantized models for k-bit training and create the PEFT LoRA configuration.
4. Resolve target module names against the actual model; fall back to `all-linear` when explicit names do not match.
5. Convert normalized samples to text using the tokenizer chat template where possible; tokenize with configured truncation/padding.
6. Construct Transformers `TrainingArguments`, a causal-language-model data collator, and a `TrainerCallback` progress bridge. The public `warmup_ratio` is converted into `warmup_steps`.
7. Run Trainer, checking cancellation at setup boundaries and training step boundaries.
8. Save adapter weights and, best-effort, tokenizer files under the adapter directory; register an `AdapterRecord`; mark the job done.

The training method produces adapters, not merged full-model exports. Quantized training still requires a compatible runtime/device. Ollama references are rejected as ordinary local PEFT training inputs. GPU/quantization behavior is dependency- and hardware-dependent.

Jobs are persisted at submission, terminal completion, cancellation and shutdown; live metrics primarily mutate the in-memory job object. On startup, persisted `queued` or `running` records become `error` with an interruption message. Jobs are not automatically resumed, and intermediate metric updates are not continuously checkpointed. Trainer checkpoint saving is disabled in this workflow.

Cancellation of a queued job is immediate in its status. Running cancellation is cooperative and may wait for a model load or training step. Dataset deletion is coordinated with job submission and returns 409 while queued/running jobs reference it. Cancellation during saving is honored before synchronized adapter publication; cancelled output is removed.

## Adapter lifecycle

Adapter metadata in [`AdapterStore`](../../backend/src/backend/adapters/store.py) includes base-model reference, architecture, rank, alpha, requested target modules, LoRA/QLoRA method, quantization, weight path, training job ID, timestamps and status.

Activation through `/inference/adapter` checks the record/files and PEFT dependencies, resolves the base model, unloads the current engine, and creates a new `TorchPeftEngine(base, adapter_path)`. This is a model/engine reload, not an in-place multi-adapter hot swap. Clearing the adapter unloads that engine; it does not retain a plain base model in memory. Deleting the active adapter also unloads it first.

The adapter router packages exports as ZIP archives containing `record.json` and `weights/`. It returns a download path, which the desktop saves using the atomic download helper. Import reads a local ZIP and validates metadata, IDs, duplicate entries, traversal/absolute paths, symlinks, PEFT configuration, and nonempty weight files. Limits include 1 MiB metadata/configuration files, 10,000 archive entries, and 8 GiB aggregate uncompressed member size. Imports are serialized and duplicate adapter IDs are rejected.

Imported files go into a fresh directory under `adapters/imports/`; the stored path is replaced with that local destination. Adapter deletion requires a path inside the managed adapter root and refuses shared root/import/export directories. Export archives are separate artifacts and remain independently managed.

Training output directories use unique `adapters/adapter-<job-id>` paths; display names cannot choose or overwrite weight directories. Exports validate source configuration/safetensors and publish independent immutable download URLs; pickle adapter imports are rejected. Native multi-LoRA serving and conversion of PEFT adapters to GGUF are not implemented.

## Retrieval and document processing

RAG is a local pipeline: extraction and chunking helpers, an [`Embedder`](../../backend/src/backend/rag/embeddings.py) (sentence-transformers, loaded lazily), a [memory guard](../../backend/src/backend/rag/memguard.py), a shared [batching loop](../../backend/src/backend/rag/batching.py) and [`RagStore`](../../backend/src/backend/rag/store.py). `torch` and `sentence_transformers` are imported only when a model loads, so the base backend starts without the `[ml]` extras.

### Embedding models

| Preset | Model | Token limit | Dimensions | Approx. RAM | Notes |
| --- | --- | --- | --- | --- | --- |
| Light | `sentence-transformers/all-MiniLM-L6-v2` | 256 | 384 | ~450 MB | No prompts; chunks are clamped to about 150 words |
| Quality | `BAAI/bge-m3` | 8192 | 1024 | ~3 GB | No prompts; multilingual |
| Alternative | `Qwen/Qwen3-Embedding-0.6B` | 32768 | 1024 | ~3 GB | Query instruction prefix; supports Matryoshka truncation (`truncate_dim`) |

- **Default.** With nothing saved and no documents, the default is chosen from the hardware: 16 GB of RAM or more (15,000 MB or more reported), or a CUDA GPU, gives BGE-M3; otherwise MiniLM. A library that already has documents keeps the model it was built with, so a changed default never hides existing documents. Other Hugging Face ids work as generic embedders without prompts.
- **Evidence.** On a 47-question set (17 questions on this repository's docs, 30 on a synthetic 24k-word PDF) BGE-M3 reached recall@1 0.68 and MRR 0.78, against 0.51 / 0.67 for MiniLM and 0.53 / 0.68 for Qwen3. The set is small and partly synthetic; [`backend/evals/`](../../backend/evals/) reruns it on other documents.
- **One model at a time.** Switching unloads the old embedder and releases accelerator memory before the preflight check and the new load. A loaded embedder is unloaded after 300 idle seconds (`MAGNITE_RAG_IDLE_UNLOAD_S`, `0` disables) and reloads on next use.
- **Device and precision.** CUDA when present; the Apple GPU only for the heavy presets on machines with 16 GB or more (initializing it costs about 1 GB and was not faster for small models); CPU otherwise. Precision is float32 on CPU, float16 on the Apple GPU and bfloat16/float16 on CUDA. `MAGNITE_RAG_DEVICE` and `MAGNITE_RAG_DTYPE` override.
- **Prompts and truncation.** Queries and documents are embedded with the model's own prompts. `truncate_dim` cuts and renormalizes vectors for models that support it and is refused for the rest.

### Memory guard

An unguarded embedding run once exhausted an 8 GB Mac and caused a kernel panic, so every embedding loop is guarded. Before loading, a preflight check requires free memory of 1.5 times the preset's approximate RAM. During work, the guard checks the process's physical footprint (which includes GPU and compressed memory; `ru_maxrss` does not), system-available memory and swap growth, and cached accelerator memory is released between batches. A trip stops the work with an error (HTTP 503 with the reason) and leaves the index untouched. Limits: `MAGNITE_RAG_MAX_MB` (default 35% of RAM, at most 8 GB), `MAGNITE_RAG_MIN_FREE_MB` (400) and `MAGNITE_RAG_MAX_SWAP_MB` (1024).

### Ingestion

1. Accept a local document path or named inline content. Ingests and reindexes run one at a time; queued requests wait, and `GET /rag/activity` reports the phase (`extracting`, `chunking`, `embedding`, `saving`), progress and queue length.
2. For paths, extract text from TXT, Markdown, HTML or PDF. Markdown processing retains code content; HTML stripping removes scripts/styles/tags; PDFs use `pypdf` text extraction without OCR. Inline HTML/Markdown goes through the same extraction logic; inline PDFs are rejected and require a file path.
3. Split on sentence boundaries into chunks sized in words (whitespace-separated; CJK characters and very long tokens count as several words). Defaults are 320 words with 40-word overlap. A chunk starts and ends on a sentence boundary, the next chunk begins with trailing whole sentences within the overlap, and only a sentence longer than the chunk size is cut into fixed windows. The size is clamped to the embedding model's limit using an estimate of 1.7 tokens per word, and then checked against the model's real tokenizer after the first batch: if any chunk is over the limit (numbers, code and non-English text tokenize heavily) the document is re-chunked smaller, up to three times. A warning is logged if chunks still exceed the limit.
4. Embed in batches (16 chunks, `MAGNITE_RAG_BATCH`) into one preallocated float32 matrix, checking cancellation and memory before each batch and reporting progress. Memory is the matrix plus one batch; at the 16M-character content limit with the smallest chunks this is on the order of 100 to 200 MB.
5. Check cancellation and store document metadata, chunk text and vectors in one SQLite transaction. Cancelling stops within one batch and stores nothing.

The document index lives in `rag/rag.db`, with `rag_documents`, `rag_chunks`, and `rag_config` tables, plus the derived keyword index (`rag_chunks_fts`, `rag_fts_state`; see Hybrid search). Vectors are float32 BLOBs, the source of truth. Original documents are not copied into a separate managed document repository; extracted chunks are persisted and source paths are recorded.

### Retrieval and chat augmentation

A query is embedded with the configured model's query prompt. `RagStore.search()` keeps a derived in-memory index per model: float16 vectors by default (`MAGNITE_RAG_INDEX_DTYPE` selects `int8` or `float32`), built lazily and dropped on every add, delete, clear or reindex, so there is no durable index to synchronize. It scores in blocks, takes the best `max(2 * top_k, top_k + 16)` candidates, rescores them exactly from the stored float32 vectors, applies the threshold and loads chunk text only for the hits. L2 normalization makes the dot product equivalent to cosine similarity. Defaults are `top_k=4` and threshold `0`, with zero disabling score filtering. At 50,000 chunks of 1,024 dimensions a search took 17 ms with a 98 MB index (float16), against 240 ms before.

#### Hybrid search (keyword + vector)

By default (`search_mode = "hybrid"`, `vector` turns it off; a query can override it with its own `search_mode`) retrieval runs two legs and merges them with Reciprocal Rank Fusion, `1/(60 + rank)` per leg with rank starting at 1. The vector leg is the one above. The keyword leg is an SQLite FTS5 query over the chunk text (`rag_chunks_fts`, an external-content table over `rag_chunks.text`, tokenizer `unicode61 remove_diacritics 2`), restricted to the same model and documents and returning the best `max(2 * top_k, top_k + 16)` chunks by bm25. This finds IDs, error codes, names and other rare terms that embeddings blur. Chunks are ordered by fused score, ties going to the higher cosine and then the lower chunk id, so a keyword-only hit that is rank 1 in its leg ties a vector-only rank 1 and comes second.

`score` stays the exact cosine similarity of every returned chunk, including chunks found only by keyword, so `min_score` is still a cosine floor (an exact-term hit with low cosine is dropped when a threshold is set). Each chunk also carries `match` (`vector`, `keyword` or `both`) and `fused_score` (`null` when the keyword leg did not run).

Query text is never passed to FTS5 as syntax: it is split on whitespace, every piece becomes a quoted string (so `AND`, `NEAR`, `:`, `-`, `*` and parentheses are literal), pieces without a letter or digit and repeats are dropped, and at most 32 are kept. Nothing searchable means no keyword leg. Any SQLite error in the keyword leg is logged and the search continues as vector only.

The FTS table is derived data and there are no triggers. Ingest writes its rows in the same transaction as the chunks, delete issues the FTS5 `delete` command with the stored text first, clear uses `delete-all`, and reindex (embeddings only) leaves it alone. A state row `(chunks, max_id)` in `rag_fts_state` records the chunks table the index matches; every search and every write compares it with the actual table first and runs `rebuild` on a mismatch. That is how a library from before this change, or one written by an older build or by a runtime without FTS5, is brought up to date on first use (about 1 s per 50,000 chunks). `DATA_SCHEMA` is therefore not bumped: older builds never read the new tables, and an FTS5-less runtime still ingests, deletes and searches (vector only, `GET /rag/status` `search.mode` says `vector` and `keyword_available` is false). If a rebuild fails, keyword search is off for the rest of the process.

Measured on the development Apple M1 (8 GB, Python 3.13, SQLite with FTS5) with 50,000 synthetic chunks of 150 words from a Zipf-like vocabulary (`backend/tests/test_rag_hybrid_scale.py`, `MAGNITE_SLOW_TESTS=1`): rebuild from scratch 0.9 s; keyword leg 0.3 ms for an ID query and 73 ms for `the system data`, which matches nearly every chunk; Python heap peak 24 MB over five hybrid searches; `rag.db` 229 MB with the FTS tables against 206 MB without (+22 MB). The bounds enforced by the test are rebuild under 10 s, keyword leg under 250 ms and heap peak under 50 MB. The bundled macOS runtime (python-build-standalone, SQLite 3.50.4) has FTS5; `backend/tests/live_workflow.py`, which runs in the packaged smoke checks, asserts `search.keyword_available`.

On MiniLM (`rag_eval.py --search both`, 287 chunks, float32) hybrid raised recall@1 from 0.60 to 0.72 and MRR from 0.71 to 0.81 on 47 ordinary questions, and recall@1 from 0.17 to 0.67 on 12 exact-term questions (env var names, status codes, ports, handbook amounts). Results come from a small synthetic corpus and a small question set; see `backend/evals/README.md` to repeat it on your own documents.

The index is capped by `MAGNITE_RAG_INDEX_MB` (default 512). A model whose vectors exceed it is searched by streaming them from SQLite in batches instead, with the same results. There is still no FAISS dependency, vector server or approximate-nearest-neighbor index; the scan is exact, and memory, not time, is the limit.

For RAG-enabled chat, the latest user message becomes the retrieval query. Retrieved passages are packed whole, in rank order, into a numbered system message labelled with document names, and packing stops at the first passage that does not fit the engine's remaining input budget. Only when not even the top passage fits is it trimmed, at a sentence end where possible. The chat stream's `sources` event lists exactly the passages (and trimmed text) the model saw.

Missing dependencies, an empty index, no matching passages, or insufficient context space produce errors instead of silently generating without retrieval. Explicit `/rag/query` results provide source/chunk metadata.

### UI contract: the panel must show the parameters in use

Whichever embedding model is configured, or whenever it is changed (config, reindex, a new default), the Knowledge panel must show the parameters the backend is actually using, not hardcoded or stored-only values. The backend side of this is guaranteed by `GET /rag/status` and tested in `backend/tests/test_rag_ui_contract.py`:

- `embedder`: the configured model's `label`, `max_seq_tokens`, `dim`, `loaded`, `device` and `dtype`.
- `chunking`: the **effective** `chunk_size` and `chunk_overlap` (what ingest will really use after clamping to the model's token limit) and `clamped`. The stored values in `config` are not changed by clamping, so `config.chunk_size` can differ from `chunking.chunk_size`.
- `search`: `mode` (effective: `hybrid`, or `vector` when FTS5 is unavailable or vector was chosen), `requested_mode`, `keyword_available` and `rrf_k`. The panel shows one line from it (`ragSearchInfo`): "Search: keyword + vector (hybrid)", "Search: vector only" or "Search: vector only (keyword index unavailable)"; nothing is shown when a backend reports no `search` block. There is no control for it; `search_mode` is changed through `POST /rag/config`.
- `config` always equals `GET /rag/config`; `GET /rag/embedders` lists every preset with the same limits and dimensions that `status` reports.

The panel follows these rules (`app/src/panels/ragpanel.cpp`, with the parsing and the indexing-time estimate in `ragparams.cpp`; covered by `--ui-check` and `--selftest`). Time estimates use `embedder.measured_chunks_per_s` for the configured model, otherwise the preset's `reference_chunks_per_s` for the loaded or `expected_device`, applied to the library's chunk count or a 1,000-page (3,000-chunk) document; above about 10 minutes it shows a warning and suggests the Light model, without blocking. Presets heavier than the `recommended` one get a memory warning.

Panel rules: read `status` (not constants) on open and after every config change, reindex or document change; show the effective chunk size and a "clamped for this model" hint when `chunking.clamped` is true; derive spin-box limits, defaults and the displayed dimension from `status`/`embedders`; do not assume 512/64 or 384 dimensions; and when the model is switched, refresh everything from `status` instead of keeping old values.

### Reindex

`POST /rag/reindex` re-embeds the stored chunk text with another model (and optional `truncate_dim`), so original files are not needed. New vectors are staged in a temporary memory-mapped file, then one SQLite transaction rewrites every vector, every document's model and the saved configuration. Search keeps using the old vectors until that commit; a failure, cancellation or memory-guard stop leaves everything untouched, and adding, deleting and clearing are refused while it runs. Changing the model or `truncate_dim` through `POST /rag/config` is still blocked while documents exist.

Configuration is merged and validated on update. Ingestion checks for model changes and embedding-dimension mismatches before commit. Deleting indexed documents removes chunks and metadata but preserves original files.

## Blueprints and Tool mode

Both exist only when `backend/src/backend/_features.py` sets `BLUEPRINTS_AND_TOOLS = True` (on `dev`; release branches switch it off, which removes the routers, the desktop workspace and conversation modes, and the bundled Node.js/Pi). The code still builds and its tests still run.

A Blueprint is a typed node graph saved as revisions in `blueprints.db` (`blueprints/store.py`). `graph.py` validates wiring and orders nodes; `runner.py` queues runs for one worker thread, which runs each step through `execute.py` (model steps through `runtime.py`, with constrained JSON in `constrain.py`). Steps that ask for an action on the machine (for example Run command) wait for a one-use approval from `tooling/approvals.py`; the desktop follows a run over `GET /blueprints/runs/{id}/events` (SSE) and decides approvals over HTTP. `triggers.py` starts runs on schedules or watched folders; `evaluate.py` scores a revision against labeled cases.

Tool mode is a chat mode that runs Pi's agent core in a Node child process (`tooling/pi_bridge.py`, sources in `tooling/pi/`) with Magnite's local model as its provider; its local actions go through the same approval broker. Module map: [`blueprints/AGENTS.md`](../../backend/src/backend/blueprints/AGENTS.md); node design: [`blueprints/NODE_ARCHITECTURE.md`](blueprints/NODE_ARCHITECTURE.md).

## Persistence and configuration

The application data root comes from `MAGNITE_HOME`. Otherwise it is `~/.magnite`; Windows has an `%APPDATA%/Magnite` branch. The standalone CLI `--home` sets `MAGNITE_HOME` before service startup.

```text
<application home>/
  models.db                 model registry
  datasets.db               dataset metadata
  training_jobs.db          serialized job records in a jobs table
  adapters.db               adapter metadata
  datasets/
    <dataset-id>.jsonl      normalized training samples
  adapters/
    <adapter-name>/         trained PEFT weights and optional tokenizer files
    _work/                 Trainer output location
    imports/               extracted imported adapters
    exports/               generated ZIP archives
  rag/
    rag.db                 document metadata, chunks, embeddings, configuration
  vllm.log                  vLLM stderr log when that engine is used
```

SQLite stores use ordinary connections and schema creation with `CREATE TABLE IF NOT EXISTS`; there is no versioned migration framework. Metadata links across the separate databases are application-level references, not cross-database foreign keys or transactions. Filesystem writes and metadata writes are also not one atomic transaction across every workflow.

| State | Persistence and ownership |
| --- | --- |
| Models/datasets/adapters/RAG | SQLite records plus referenced files |
| Training history | SQLite serialized job snapshots; live worker/queue in memory |
| Pull jobs | Backend memory only |
| Loaded inference engine and active adapter | Backend memory; not automatically restored |
| Conversation history and partial responses | Desktop memory only |
| Panel options | JSON values under QSettings `panels/<panel title>` |
| Engine/data-directory/appearance preferences | QSettings keys such as `engine/override`, `storage/dataDir`, and `appearance/studio3*` |
| Model and embedding weights | Library-managed caches or Ollama-owned storage, generally outside application home |

`HF_HOME` is passed directly as the registry's `snapshot_download(cache_dir=...)` value. Other Hugging Face/Transformers/sentence-transformers consumers use their library/environment defaults. Setting `MAGNITE_HOME` does not move all model caches.

Saving a data-directory preference applies at the next desktop backend launch and does not migrate existing files. Environment `MAGNITE_HOME` takes precedence. Engine preference changes are also posted to `/inference/settings`, affecting subsequent engine selection without automatically reloading the active model.

Records can contain absolute paths. Backup and relocation must account for application data, Qt settings, external weights, and original input files. See [storage and privacy](../STORAGE_AND_PRIVACY.md) for the supported manual backup procedure.

## Concurrency and failure behavior

| Mechanism | Guarantee and boundary |
| --- | --- |
| Supervisor nonblocking `threading.Lock` | One inference lifecycle/generation operation at a time; competing operations fail as busy rather than queue |
| Training queue + one daemon worker | Serial training jobs within one backend; independent of inference resource use |
| Per-pull daemon threads | Downloads run off request threads; in-memory jobs support cancellation but have no durable queue |
| Store locks + SQLite transactions | Protect individual store operations; locks do not span every store instance or the entire application |
| `request_work()` | Runs long operations in a thread, monitors HTTP disconnects, signals cancellation, retains ownership until native work exits |
| `threaded_stream()` / `run_blocking()` | Bridge blocking ML calls to async iteration and keep engine ownership during cleanup |
| Qt network callbacks/timers | UI remains asynchronous during backend operations; startup/shutdown process waits can still block |

The inference lock covers preparation, generation and cleanup. Closing a stream sets a stop event and waits for its worker to exit before unloading is allowed. Torch adds stopping criteria and joins its generation thread. The response wrapper also closes generators if ASGI sending fails.

Disconnect-aware model loads discard/unload a completed result when the request has been cancelled. Document ingestion checks cancellation before registration. A disconnected operation can return internal HTTP status 499 where a response is still possible. Native calls cannot generally be interrupted immediately, so cancellation is not equivalent to instantaneous resource release.

HTTP validation errors, missing records, busy conflicts and execution errors are returned through route-specific mappings. Once streaming headers are committed, errors are communicated inside SSE. A network timeout alone does not prove server-side work stopped; the desktop's transport error advises refreshing state before retrying.

## Trust and network boundaries

The CLI binds to `127.0.0.1`. `LocalAccessMiddleware` requires a loopback Host and, when launched by the desktop, a per-launch Bearer credential on every route except `/health`. A standalone backend without `MAGNITE_API_TOKEN` logs a warning and omits credential checks. Direct `uvicorn backend.server:app` bypasses the CLI access wrapper and data-directory lock. The backend runs with the user's filesystem permissions and can ingest local paths; authentication does not sandbox same-user processes or make public/LAN deployment supported.

Network activity includes Hugging Face search/download/metadata access, initial embedding-weight downloads, GitHub preview update checks/downloads, and communication with Ollama. `MAGNITE_OLLAMA_URL` defaults to `http://127.0.0.1:11434` but can point elsewhere, changing where Ollama inference and prompts go. vLLM is started locally. No application telemetry or encryption-at-rest feature is implemented.

Archive validation and managed deletion checks protect specific file operations; they do not sandbox ML dependencies, training, or the backend generally. Exports and logs can include local paths, model references and error details. Offline operation requires appropriate cached weights and dependencies, not merely a local GUI/backend connection.

## Build and verification

The native build requires CMake 3.20+, C++20, Qt 6 Widgets, Network and Svg, and OpenSSL Crypto. CMake enables AUTOMOC/AUTORCC/AUTOUIC and `-Wall -Wextra` for GCC/Clang. New C++ sources must be added to `MAGNITE_SOURCES` in `app/CMakeLists.txt`.

The Python package requires Python 3.10+. Base dependencies include FastAPI, Uvicorn, HTTPX, Pydantic, huggingface_hub, llama-cpp-python, tqdm, AnyIO, NumPy and safetensors. The `[ml]` extra adds torch, Transformers, PEFT, bitsandbytes, sentence-transformers, datasets, accelerate and pypdf. vLLM and Ollama require separate installation. Editable dependencies have lower bounds; packaged Linux/macOS/Windows runtimes use platform-specific full constraints tested by the native jobs.

```bash
python3 -m venv .venv
.venv/bin/python -m pip install -e 'backend[ml]'
cmake -S app -B build
cmake --build build -j2
./build/magnite-app
```

Use `-e backend` for the base GGUF inference installation without training/RAG extras. Keep the executable in the expected `build/` location for backend discovery. Standalone service startup is available through `magnite-backend --port 0 --home <directory>`.

Verification layers are complementary:

| Layer | Entry point | Scope |
| --- | --- | --- |
| Offline backend regressions | `PYTHONPATH=backend/src .venv/bin/python -m unittest discover -s backend/tests -v` | API validation, archives, stores, job history/cancellation, streaming cleanup, mocked engine behavior |
| Theme audit | `./build/magnite-app --theme-check` | Tokens, stylesheet/resource/font/icon checks |
| UI checks | `./build/magnite-app --ui-check` | Interaction and layout checks |
| Bare desktop selftest | `./build/magnite-app --selftest` | Desktop/IPC integration and UI/error behaviors |
| Opt-in model workflows | `MAGNITE_SELFTEST_PULL=1`, `MAGNITE_SELFTEST_INFERENCE=1`, `MAGNITE_SELFTEST_TRAINING=1`, `MAGNITE_SELFTEST_ADAPTER=1`, or `MAGNITE_SELFTEST_RAG=1`, with `--selftest` | Download/load/chat/train/activate/retrieve workflows; may download toy weights |
| Visual captures | `./build/magnite-app --screenshot <dir>` | Panel screenshots for manual review |
| Additional live checks | [`backend/tests/live_workflow.py`](../../backend/tests/live_workflow.py) | Real-service workflow verification |

The [CI workflow](../../.github/workflows/verify.yml) configures Linux, macOS and Windows with Python 3.12, the pinned Qt 6.8.3 in offscreen mode, temporary application/settings storage, a base backend installation, backend regressions, native build, theme audit, ctest, UI checks and bare selftest (the selftest is skipped on `dev`). Its configuration is not evidence that a particular hosted run passed. Live vLLM/Ollama, platform packaging and hardware combinations require separate verification; see [native package evidence](NATIVE_PACKAGES.md) and the [release checklist](../../RELEASE_CHECKLIST.md).

## Extension points and constraints

For a new inference engine, implement `BaseEngine`, register availability/construction/selection in the supervisor, extend load-request validation and the UI engine choices, and verify context accounting plus cancellation before unload. Keep heavy imports lazy and retain the single-operation ownership contract.

For an API change, update the relevant route and Pydantic schemas, service behavior, C++ request/response handling, offline regressions and [LOCAL_API.md](../LOCAL_API.md). There is no shared generated contract to catch all cross-language mismatches automatically.

For a new workspace, derive from `BasePanel`, add navigation and backend wiring in `MainWindow`, add explicit CMake sources, and use the token/QSS/icon system. Persist preferences through the existing settings pathway; durable user content should have an explicitly designed store rather than being placed implicitly in panel settings.

For retrieval changes, preserve embedding-model/dimension consistency and atomic document/chunk insertion, and route every embedding loop through the memory guard and the shared batching loop. Replacing the exact scan with an approximate index would also require a durable synchronization/rebuild strategy (the current derived index avoids one by being rebuilt lazily); it is not warranted below roughly 300,000 chunks.

Current architectural limits include single-engine inference, cooperative cancellation, no global GPU scheduling, no durable chat, no automatic training resume, no automatic schema/path migration, in-memory exact-scan retrieval (no approximate index, no hybrid keyword search, no reranker), and remaining public-release/signing/updater work for Mac/Windows despite verified native testing packages. Tiny-model tests establish workflow behavior rather than useful model quality, training effectiveness, or large-model reliability. These limits are documented further in [LIMITATIONS.md](../LIMITATIONS.md).

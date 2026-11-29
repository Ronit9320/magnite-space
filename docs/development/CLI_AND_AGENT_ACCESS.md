# Magnite Space CLI and agent access — design proposal

Status: proposal (2026-11-28). Nothing here is implemented yet.

Goal: a `magnite` command-line tool for people and scripts, and a way for AI agents (Claude Code,
Codex, Pi, Claude Desktop, IDE assistants) to drive Magnite Space: list/pull/load models, chat, RAG,
datasets, LoRA training, adapters, and Blueprints/evaluations.

---

## 1. Short answer: CLI or MCP server?

**Both, built as layers over one client library. The CLI comes first; the MCP server is a thin
`magnite mcp` subcommand on top of it.**

| Agent type | Can it use a CLI? | Needs MCP? |
|---|---|---|
| Coding agents with a shell (Claude Code, Codex, Pi, Cursor agent, Aider) | Yes — if the CLI is non-interactive, prints `--json`, has stable exit codes and `--wait` for jobs | No, but MCP gives them typed schemas and discoverability |
| Chat-only hosts (Claude Desktop, ChatGPT desktop, IDE chat panels without a terminal) | No — they have no shell | **Yes** — MCP is the only way in |
| Scripts / CI / cron | Yes | No |
| Other programs | Use the HTTP API or the Python client directly | No |

Why not only a CLI: chat-only hosts can't run commands, and even shell agents do better with a typed
tool list (they don't have to read `--help`, parse text, or guess flags), progress notifications for
long jobs, and per-tool consent prompts in the host.

Why not only MCP: people and scripts want a CLI, MCP needs a host, and shell agents already work well
with a good CLI plus a short skill/AGENTS.md snippet. A CLI is also the easiest thing to test.

Because both sit on the same client library, the MCP server is mostly declarations — each tool is a
few lines that call a client method the CLI already uses.

---

## 2. What exists today (relevant facts from the codebase)

- **The backend is the whole API.** FastAPI in `backend/src/backend/server.py`, routes in
  `backend/src/backend/routes/` (`/health`, `/system`, `/models`, `/inference`, `/training`,
  `/datasets`, `/adapters`, `/rag`, `/blueprints`, tool runs + approvals in `routes/tooling.py`).
  OpenAPI is served at `/openapi.json`. The C++ app never does ML — so a CLI needs **no C++ work** to
  reach every feature.
- **Launch & security (ADR 0009, `local_access.py`, `backend_manager.cpp`):**
  - The app starts `python -m backend.main --port 0`, reads the port from stderr
    (`starting on http://127.0.0.1:<port>`), and passes a per-launch 256-bit token in
    `MAGNITE_API_TOKEN` (env only; the backend pops it).
  - Every request except `/health` needs `Authorization: Bearer <token>`; non-loopback `Host` → 400.
  - `require_tool_auth` (`routes/blueprints.py:122`) gates Tool runs, triggers and blueprints that
    act outside the app (`tool`, `files`, `workflow`, `training`, `append-rows`) on
    `scope["magnite_authenticated"]` — i.e. only an authenticated launch may run them.
  - **One backend per data folder**: `MAGNITE_HOME/.backend.lock` (flock / msvcrt). A second
    backend exits with code 75.
  - ADR 0009 explicitly **rejected a token file on disk** ("only helps external tools") and deferred
    a Unix-domain socket only because `QNetworkAccessManager` can't speak HTTP over one.
- **Long-running work is already async:** pulls (`/models/pull` → job, poll `/models/pull/{id}`),
  training (`/training/start` → job, `/training/status/{id}`), blueprint runs (`/blueprints/{id}/runs`
  → run, SSE `/blueprints/runs/{id}/events` with `Last-Event-ID` resume), evaluations (202 + poll).
  Chat streams SSE `data: {"delta"|"sources"|"done"|"error"}` (`docs/LOCAL_API.md`).
- **Human approval already exists** for agent actions: `tooling/approvals.py` `ToolBroker`, with
  `GET /blueprints/runs/{run}/approvals` and `POST …/approvals/{id}/decision`.
- **Feature profile:** `_features.BLUEPRINTS_AND_TOOLS` removes Blueprints/Tool routes on release
  branches. `/system/info` does not currently report it.
- **Dependencies already present:** `httpx` (base dep), `click` (via uvicorn), `pydantic`. The
  official MCP Python SDK (`mcp`) is the only new dependency needed.

---

## 3. The core problem: how does the CLI reach a backend?

The app's backend is deliberately private to the app. And because of the data-folder lock, a CLI
**cannot simply start its own backend while the app is running** (it would exit 75). So the CLI
needs two modes:

### Mode A — attach to the running app's backend (the common case)

The backend opens a **second, owner-only listener** for local clients. Recommended:

- **POSIX (Linux/macOS): Unix-domain socket** at `MAGNITE_HOME/run/backend.sock`, directory `0700`,
  socket `0600`. This is ADR 0009's option C, which was only deferred because of the Qt client — the
  Python CLI has no such limitation (`httpx.HTTPTransport(uds=...)`). The app keeps using TCP+token
  unchanged. Uvicorn can serve both from one server: `server.serve(sockets=[tcp_sock, uds_sock])`.
  The OS file permissions are the credential; no secret is written to disk.
- **Windows:** asyncio's Proactor loop has no reliable AF_UNIX server support, so use a
  **session file** `%APPDATA%\Magnite\run\backend.json` (`{port, token, pid, version}`) with a
  separate *client* token (not the app's token), user-only ACL (default for `%APPDATA%`), deleted on
  exit, rotated every launch. That is short-lived, unlike the long-lived token ADR 0009 rejected.
  (Named pipes are an alternative later.)
- **Opt-in:** a Settings toggle "Allow command-line and agent access" (`QSettings
  agent/localAccess`), passed to the backend as `MAGNITE_LOCAL_CLIENTS=1`. Off → no socket/file, the
  CLI says "enable agent access in Settings, or run `magnite daemon start` with the app closed".
- **Middleware:** requests arriving on the local-client listener get
  `scope["magnite_authenticated"] = True` and `scope["magnite_client"] = "cli"`, so Tool runs work
  and runs/approvals can record which client started them.
- This needs a **new ADR (0010)** that amends 0009: same threat model (other users, web pages, DNS
  rebinding blocked; same-user malware out of scope), new surface = owner-only socket / session file.

Discovery order in the CLI: `--socket`/`--url`+`MAGNITE_API_TOKEN` flags → `MAGNITE_HOME/run/backend.sock`
→ `run/backend.json` → probe `/health` → otherwise Mode B or exit code 3 ("Magnite is not running").

### Mode B — headless backend (no app running)

`magnite daemon start|stop|status` runs `backend.main` in the background with the local-client
listener on, takes the data-folder lock, and writes `run/daemon.pid`. Useful for servers, CI and
agents on a machine where the GUI isn't open. Readiness is ~13 s, so one-shot commands must **not**
spawn a backend per call; they either attach or tell you to start the daemon (`--start` flag opts in
to auto-start-and-wait).

Follow-up (separate work): teach the desktop app to attach to a running daemon instead of reporting
"already running".

### Optional Mode C — dev/standalone

`magnite --url http://127.0.0.1:PORT` against a tokenless `magnite-backend --port 0`, as
`docs/LOCAL_API.md` already describes. Tool runs stay unavailable there (unauthenticated launch).

---

## 4. Architecture

```
                 ┌──────────────────────────── backend (FastAPI, unchanged routes) ─────────────────────────┐
                 │  TCP 127.0.0.1:<random>  + Bearer token   ← Qt app (unchanged)                          │
                 │  UDS MAGNITE_HOME/run/backend.sock 0600   ← local clients (new, opt-in)                 │
                 └──────────────────────────────────────────────────────────────────────────────────────────┘
                                   ▲  HTTP/SSE over UDS (POSIX) or TCP + session token (Windows)
                                   │
                 ┌─────────────────┴──────────────────┐
                 │  magnite client library (Python)   │  connect/discover, typed methods, SSE parsing,
                 │  backend/src/magnite_cli/client/   │  job waiting, error → exit-code mapping
                 └───────┬─────────────────────┬──────┘
                         │                     │
              ┌──────────┴────────┐   ┌────────┴──────────────┐
              │  magnite (CLI)    │   │  magnite mcp (stdio)  │  ← Claude Desktop / Claude Code /
              │  click commands   │   │  MCP SDK, curated     │    Codex / IDE hosts
              └───────────────────┘   │  tools + resources    │
                  ▲                   └───────────────────────┘
       people, scripts, shell agents
```

### Package layout

New top-level package so the CLI never imports the server, torch or llama.cpp (fast startup):

```
backend/src/magnite_cli/
  __main__.py          # python -m magnite_cli
  client/
    connect.py         # discovery: flags → socket → session file → /health; Mode B spawn
    api.py             # MagniteClient: models(), pull(), load(), chat_stream(), train(), run_blueprint()...
    sse.py             # SSE reader (chat frames, blueprint events with Last-Event-ID resume)
    jobs.py            # wait_for(job) with polling/backoff, Ctrl-C → cancel
    errors.py          # HTTP status → typed exceptions → exit codes
  cli/
    main.py            # click group, global flags, output (table vs --json/NDJSON)
    models.py chat.py rag.py datasets.py train.py adapters.py blueprints.py system.py daemon.py api.py
  mcp/
    server.py          # FastMCP stdio server; tools/resources call MagniteClient
  skill/AGENT_USAGE.md # copy-paste instructions for shell agents
```

- `pyproject.toml`: `[project.scripts] magnite = "magnite_cli.cli.main:main"`; `mcp>=1.x` as an
  optional extra `[agent]` (and bundled into packaged runtimes).
- Request/response models: reuse the backend's Pydantic schema modules only if they are import-light
  (check `backend.inference.schemas`, `backend.blueprints.schemas`); otherwise treat JSON as dicts and
  validate against `/openapi.json` in tests. Don't import route modules.
- `click` is already installed via uvicorn; no new CLI dependency.

### Shipping the CLI in packaged builds

Packaged apps carry an isolated Python in `runtime/python`. Ship a launcher next to the executable
that runs `runtime/python/bin/python3 -I -B -m magnite_cli "$@"`:

- Linux AppImage: `magnite-app cli …` (C++ `main.cpp` detects the `cli` argument and `exec`s the
  bundled Python before creating `QApplication`) — AppImages expose one entry point. Offer "Install
  command-line tool" in Settings to drop a `~/.local/bin/magnite` wrapper.
- macOS: `Magnite.app/Contents/MacOS/magnite` script + the same Settings action (symlink into
  `/usr/local/bin` or `~/.local/bin`).
- Windows: `magnite.cmd` beside `magnite-app.exe`, optionally added to the user PATH by the installer.
- Source builds: `pip install -e backend` gives `magnite` in `.venv/bin`.

---

## 5. CLI design

### Global conventions (these are what make it agent-friendly)

- `--json` on every command: one JSON document on stdout; streams become **NDJSON** (one event per
  line). Human output (tables, progress bars) only when stdout is a TTY and `--json` is absent.
- Never prompts unless stdin is a TTY; `--yes` for destructive commands, which otherwise refuse in
  non-interactive mode.
- Async jobs return immediately with a job/run id; `--wait` blocks with progress on stderr; Ctrl-C
  while waiting cancels the job (`--detach` to leave it running).
- Global flags: `--home`, `--socket`, `--url`, `--timeout`, `--json`, `--quiet`.
- Exit codes:

| Code | Meaning |
|---|---|
| 0 | success |
| 1 | operation failed (backend 4xx/5xx not covered below, job failed) |
| 2 | usage error |
| 3 | backend not reachable / not running / agent access disabled |
| 4 | not found (404) |
| 5 | busy / conflict (409, 503 — e.g. model in use, store busy) |
| 6 | not authorised (401/403, e.g. Tool run on a tokenless backend) |
| 7 | feature not in this build (Blueprints off) |
| 130 | cancelled by Ctrl-C |

### Command tree (maps onto existing routes)

```
magnite status                         # /health + /inference/status + /system/info, one screen
magnite system info|stats|storage|logs|packages [install <id>]

magnite models ls                      # GET /models
magnite models search <query>          # /models/search, /models/discover
magnite models show <id>               # /models/{id}, /models/hub-detail
magnite models pull <repo> [--file F] [--wait]   # POST /models/pull → poll /models/pull/{job}
magnite models cancel <job>
magnite models import <path>           # /models/import
magnite models rm <id> [--yes]

magnite load <model> [--engine llamacpp|torch|vllm|ollama] [--ctx N]   # /inference/load
magnite unload
magnite chat [-m TEXT | --stdin] [--system TEXT] [--rag [--top-k N] [--doc ID…]]
             [--max-tokens N] [--temperature T] [--json]   # /inference/chat (SSE); REPL on a TTY
magnite complete <prompt>              # /inference/completion
magnite context [--compact]            # /inference/context-usage, /inference/compact

magnite rag status|ls|config [--set k=v]
magnite rag add <file…>                # POST /rag/documents
magnite rag query <text> [--top-k N]   # /rag/query
magnite rag rm <doc> | clear --yes | reindex

magnite datasets ingest <file> [--format …] | ls | show <id> | rm <id>
magnite train start --model M --dataset D [--epochs …] [--lora-r …] [--wait]
magnite train estimate … | status <job> | jobs | cancel <job> | capabilities

magnite adapters ls|show <id>|import <path>|export <id> [-o file]|rm <id>
magnite adapters use <id> | adapters off      # /inference/adapter

# only when the build has BLUEPRINTS_AND_TOOLS
magnite blueprints ls|show <id>|export <id>|import <file>|validate <file>|rm <id>
magnite blueprints run <id> [--input key=value | --inputs file.json] [--mode local|fixture]
                    [--follow]          # POST /{id}/runs, then SSE /runs/{run}/events
magnite runs ls|show <run>|events <run> [--follow]|cancel <run>
magnite eval cases <id> [--set file.json] | eval run <id> [--wait] | eval show <eval>
magnite trigger show|set|rm <id>
magnite tools chat [-m TEXT] [--cwd DIR]     # /inference/tool-runs (Tool mode)
magnite approvals ls <run>                   # list pending approvals
magnite approvals approve|deny <run> <id>    # TTY-only, see §7

magnite api <METHOD> <path> [-d JSON]  # raw escape hatch, like `gh api`; handy for agents
magnite daemon start|stop|status       # Mode B
magnite mcp                            # stdio MCP server (§6)
```

For agents that can use a shell, ship `skill/AGENT_USAGE.md` (also usable as a Claude Code skill /
AGENTS.md section): "check `magnite status --json`; long jobs use `--wait --json`; parse NDJSON for
streams; exit code 3 means ask the user to open Magnite or enable agent access".

---

## 6. MCP server design (`magnite mcp`)

- **Transport:** stdio (what Claude Desktop, Claude Code, Codex and IDE hosts launch). Host config
  is just `{"command": "magnite", "args": ["mcp"]}`. No network listener of its own — it connects to
  the backend exactly like the CLI. Streamable HTTP transport is not needed and would re-open the
  exposure ADR 0009 closed.
- **Curated tools, not one per route** (agents choose better from ~20 well-described tools than 70):

| Tool | Backed by | Hints |
|---|---|---|
| `magnite_status` | health + inference status + system info | read-only |
| `list_models`, `search_models` | `/models`, `/models/search` | read-only |
| `pull_model` | `/models/pull` (returns job; optional `wait` with progress notifications) | |
| `load_model`, `unload_model` | `/inference/load`, `/unload` | |
| `chat` | `/inference/chat` non-streaming (progress notifications while generating), optional RAG | |
| `rag_query`, `rag_add_document`, `rag_list_documents` | `/rag/*` | |
| `ingest_dataset`, `list_datasets` | `/datasets/*` | |
| `start_training`, `training_status`, `cancel_job` | `/training/*` | |
| `list_adapters`, `use_adapter` | `/adapters`, `/inference/adapter` | |
| `list_blueprints`, `get_blueprint`, `validate_blueprint`, `save_blueprint` | `/blueprints/*` | build-gated |
| `run_blueprint`, `run_status`, `run_events` | runs + events (cursor-based, returns new events since `after`) | build-gated |
| `run_evaluation`, `evaluation_report` | evaluations | build-gated |
| `list_approvals` | approvals | read-only |

- **Resources:** `magnite://models`, `magnite://blueprints/{id}`, `magnite://runs/{id}/events`,
  `magnite://logs` — for hosts that attach context.
- **Long jobs:** tools return the job/run id immediately and also accept `wait_seconds` (bounded,
  e.g. ≤ 60 s) with MCP progress notifications; agents poll `*_status` for longer jobs. Never block a
  tool call for a 30-minute training run.
- **Destructive tools** (`delete_model`, `delete_dataset`, `rag_clear`, `delete_blueprint`) are
  **not registered** unless started with `magnite mcp --allow-destructive`; when present they carry
  `destructiveHint: true` so hosts ask the user.
- **Feature gating:** on connect the server reads `/system/info` (add a `features` field — see §8) and
  registers Blueprint/Tool tools only when enabled.

---

## 7. Safety rules (important)

1. **Agents must not approve their own actions.** Tool mode and Tool/Files/Workflow blueprint steps
   already pause on `ToolBroker` approvals. The MCP server exposes `list_approvals` but **no decision
   tool**. The CLI's `approvals approve|deny` works only on an interactive TTY with an explicit
   confirmation, and the backend records `decided_by: "cli"`. The desktop app remains the main place
   to approve. Otherwise an agent could start a run that executes shell commands and approve it
   itself, bypassing the whole approval design.
2. **Opt-in local access** (§3), off by default in release builds; visible indicator in the app while
   a local client is connected, and the client name recorded on runs.
3. **No new network surface:** UDS/session file only; MCP over stdio only; Host check stays.
4. **Paths are the user's paths.** `rag add`, `datasets ingest`, `models import`, blueprint file/folder
   inputs pass local paths the backend reads with the user's permissions — same as the app. Document
   that an agent with MCP access can make Magnite read any file the user can read.
5. Standing approvals (`approvals.covered`) are never created by CLI/MCP clients.

---

## 8. Backend changes needed (small)

1. `main.py`: optional UDS listener (POSIX) / session file (Windows) when `MAGNITE_LOCAL_CLIENTS=1`;
   create `run/` with owner-only permissions, remove on exit; `serve(sockets=[tcp, uds])`.
   *Spike first:* confirm uvicorn's scope for UDS connections (client/server fields) and that the
   Host check sees `localhost` from httpx over UDS.
2. `local_access.py`: mark local-listener requests `magnite_authenticated` + `magnite_client="cli"`;
   accept the Windows client token alongside the app token.
3. `/system/info`: add `"features": {"blueprints_and_tools": BLUEPRINTS_AND_TOOLS}` and
   `"api_version"` so clients can check compatibility (CLI warns on version skew).
4. Approvals: store `decided_by`; refuse decisions from MCP-marked clients (`magnite_client="mcp"` —
   the MCP server sends an `X-Magnite-Client: mcp` header the middleware trusts only on the local
   listener).
5. Optional: record `client` on runs/jobs for audit.

C++ changes: Settings toggle + pass `MAGNITE_LOCAL_CLIENTS`; `cli` argv dispatch in `main.cpp` for
packaged builds; "Install command-line tool" action. Follow theme rules for any UI (tokens only).

---

## 9. Optional, separate: agents using Magnite's *model*

Different question from "agents driving Magnite": tools like Aider, Continue or opencode want an
**OpenAI-compatible endpoint** to use the locally loaded model as their LLM. Today `/inference/chat`
is OpenAI-*like* but not drop-in (`docs/LOCAL_API.md`). A thin `/v1/chat/completions` +
`/v1/models` shim (OpenAI SSE framing, tool-call passthrough where the engine supports it) would
cover that. It needs a bearer token that external tools can be configured with, so it fits the
Windows-style client token from §3. Treat it as its own feature after the CLI.

---

## 10. Implementation plan (phases)

**Phase 0 — ADR + spike (1–2 days)**
- ADR 0010 "Local clients" amending 0009 (UDS on POSIX, session token on Windows, opt-in).
- Spike: uvicorn serving TCP + UDS in one process; middleware scope on UDS; httpx UDS client hitting
  `/health` and a streaming route.

**Phase 1 — backend listener + client library**
- Backend changes §8.1–8.3, unit tests in `backend/tests/` (permissions `0600`, file removed on exit,
  unauthenticated TCP still 401, UDS requests authenticated, Tool runs allowed on UDS).
- `magnite_cli/client` with `httpx.ASGITransport(app)` for offline tests (no ML extras needed).

**Phase 2 — CLI v1 (read + core workflows)**
- `status`, `system`, `models`, `load/unload`, `chat` (SSE + REPL), `rag`, `datasets`, `train`,
  `adapters`, `api`, `--json`/NDJSON, exit codes, `--wait`.
- Tests: CLI via `click.testing.CliRunner` against the in-process app; golden JSON shapes.

**Phase 3 — Blueprints/runs/evals + approvals (build-gated)**
- `blueprints`, `runs events --follow` with `Last-Event-ID` resume, `eval`, `trigger`, `tools chat`,
  TTY-only approvals, §8.4.

**Phase 4 — MCP server**
- `magnite mcp` with the tool set in §6, progress notifications, destructive flag, feature gating.
- Tests: MCP SDK in-memory client session against a fake `MagniteClient`; one end-to-end test against
  the in-process app.
- Docs: `docs/CLI.md`, `docs/AGENTS_MCP.md` (host config snippets for Claude Desktop / Claude Code /
  Codex), `skill/AGENT_USAGE.md`.

**Phase 5 — packaging + app integration**
- Settings toggle, `cli` dispatch in `main.cpp`, launchers per platform, "Install command-line tool".
- `magnite daemon` (Mode B).
- Selftest `MAGNITE_SELFTEST_CLI=1 ./build/magnite-app --selftest`: start app → run
  `magnite status --json`, `magnite models ls --json`, load tiny model, `magnite chat -m hi --json`,
  `magnite mcp` list-tools → PASS. Add to `verify.yml` and the package smoke tests in
  `native-packages.yml`.

**Later:** OpenAI-compatible shim (§9); app attaches to a running daemon; Windows named pipes.

---

## 11. Open questions for the maintainer

1. Should local agent access be **opt-in** (recommended) or on by default in dev builds?
2. Are CLI/MCP clients allowed to start **Tool mode / outside-acting blueprints** at all, or only
   read + inference + training in v1? (Recommendation: allowed, approvals stay human-only.)
3. Should the CLI ship in **v0.3 release builds** or stay dev-only behind a feature flag in
   `_features.py` (e.g. `LOCAL_CLIENTS = True/False`, read by CMake like the existing flag)?
4. Windows: accept the session-token file for v1, or wait for a named-pipe transport?
5. Name: `magnite` (short, recommended) vs `magnite-space`.

# backend/ — FastAPI service

Python ≥3.10 package `backend` (`src/backend/`), started by the desktop app or by
`magnite-backend`. Root `AGENTS.md` has run, data-directory and auth rules.

## Where things live (`src/backend/`)

| Area | Files |
| --- | --- |
| App, routers, startup/shutdown | `server.py`; CLI wrapper (loopback Host, data lock) `main.py` |
| HTTP surface, one module per prefix | `routes/` — route → handler → desktop caller in `docs/development/CODEMAP.md` |
| Auth for desktop launches | `local_access.py` |
| Update drain (`/updates/quiesce`, `/updates/resume`) | `maintenance.py` (middleware, not a router) |
| Request limits and cooperative cancellation | `request_limits.py`, `request_work.py` |
| SQLite helper and `/health` notices | `database.py` |
| Data paths (`MAGNITE_HOME`) | `paths.py` |
| Release identity, feature profile | `_version.py`, `_features.py` (also read by CMake: keep plain literals) |
| Model registry, Hub search/sizes, downloads | `models/` (downloads run in `pull_worker.py` child processes) |
| Inference: one active engine | `inference/supervisor.py`; engines in `inference/engines/` (llama.cpp, torch/PEFT, vLLM, Ollama) |
| Context meter and auto-compact maths | `inference/context.py` |
| LoRA/QLoRA training | `training/` (jobs → `runner.py` → `train_worker.py` child process) |
| Adapters (store, import/export validation) | `adapters/` |
| Knowledge (RAG): chunking, embeddings, hybrid search | `rag/` |
| Chat attachments | `attachments.py` |
| Optional runtime packages | `runtime_packages.py` |
| Blueprints (workflow graphs, runner, triggers, evaluations) | `blueprints/` — see its `AGENTS.md` |
| Tool mode: Pi agent bridge, approvals, local actions | `tooling/` (Node bridge in `tooling/pi/`) |

## Rules

- Import `torch`, `transformers`, `peft` and `bitsandbytes` lazily, inside engines and workers.
  The server must start without the `[ml]` extras. `routes/system.py`, `training/estimates.py`
  and `training/telemetry.py` must never import an ML runtime.
- `BLUEPRINTS_AND_TOOLS = False` removes the `blueprints` and `tooling` routers. Their code and
  tests still run.
- Changing a persistent format means bumping `DATA_SCHEMA` in `_version.py`. It is not a migration
  framework.
- Adding, renaming or removing a route: regenerate the map with
  `PYTHONPATH=backend/src .venv/bin/python tools/codemap.py`. `tests/test_codemap.py` fails when a
  desktop path no longer matches a route.

## Tests

`PYTHONPATH=backend/src .venv/bin/python -m unittest discover -s backend/tests -v` (offline). Lint: `ruff check --config backend/pyproject.toml backend tools packaging` (CI runs it; syntax must work on Python 3.10).
To find the tests for a module, use the "Backend modules and the tests that import them" table in
`CODEMAP.md`. Test files are named by subsystem (`test_rag_*.py`, `test_model_*.py`,
`test_training_*.py`, `test_blueprint_*.py`, `test_inference_requests.py`,
`test_startup_and_shutdown.py`, …); add new tests to the matching file, not to a per-campaign file.
`test_regressions.py` holds the shared API fixtures (`ApiTests`, `FakeEngine`) that other files reuse.
`live_*.py` scripts need real models and are not part of discovery.

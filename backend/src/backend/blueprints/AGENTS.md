# backend/src/backend/blueprints/ — workflow engine

A Blueprint is a typed node graph that is saved as revisions, validated, and run step by step by
a single worker. HTTP lives in `../routes/blueprints.py`. Tool-mode chat runs share the worker and
approvals with `../tooling/`.

| Concern | Module |
| --- | --- |
| Node, port and graph models (pydantic) | `schemas.py` |
| Graph validation, wiring compatibility, templates | `graph.py`; settings fed by wires in `wired.py` |
| Saved blueprints, revisions, runs, projects (SQLite) | `store.py` |
| Project folders, manifests, export/import | `projects.py` |
| Queue, worker thread, run lifecycle, events | `runner.py` |
| Executing one step (or a child workflow inline) | `execute.py` |
| Torch/PEFT model calls for model steps | `runtime.py`; constrained JSON output in `constrain.py` |
| Model/adapter bindings for nodes | `bindings.py` |
| Child workflows: revision pinning, connections | `children.py`, `connections.py` |
| Data helper (transform) operations | `data.py`; order-workflow operations `order.py` |
| Knowledge rows and search nodes | `knowledge.py` |
| Run command and Write a file steps | `commands.py`, `files.py` |
| Train adapter node → LoRA queue | `training.py` |
| Schedules and watched folders | `triggers.py` |
| Labeled cases and evaluation reports | `evaluate.py` |
| Plans: plain steps and the compiler that turns them into a blueprint | `plan.py` |
| A person's words → a plan: one model call, one per step, or keyword rules (trial only, no route) | `draft.py`; scored by `backend/tests/live_text_to_blueprint.py` |
| Bundled examples A, B and C, project templates | `examples.py` (sample files are written to the data folder's `tool-workspace/examples/`) |

- Design docs: `docs/development/blueprints/` (`NODE_ARCHITECTURE.md`). User docs: `docs/BLUEPRINTS.md`, `docs/WORKFLOWS.md`.
- Desktop side: `app/src/panels/AGENTS.md`.
- Tests: `backend/tests/test_blueprint*.py`. The `test_blueprint_*.py` names follow the modules
  above.
- A new node is done only when it has all six parts listed in `NODE_ARCHITECTURE.md`. Also update
  the desktop inspector fields and `app/resources/blueprints/node-catalog.json`.

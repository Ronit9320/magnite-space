# Blueprint Phase 5 Implementation Plan: around the nodes, and the bundled examples

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans. The owner prefers native execution; use a subagent only for the final whole-branch review. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Let a blueprint learn and run on its own: save rows to a training dataset, queue an adapter, start from a schedule or a watched folder with standing approvals, take file and folder inputs from a picker, and measure a blueprint against labeled cases. Ship examples A, B and C (eight blueprints and their sample files) so they are in the Blueprints workspace the first time the app opens.

**Spec:** `NODE_ARCHITECTURE.md` §3 "Phase 5: around the nodes", §2 (examples A, B, C) and §4 (what Phase 5 must prove).

## Global Constraints

- Branch `feature/blueprint-workflow-nodes`; capped builds only (`--target magnite-app_autogen -j 4`, then `--target magnite-app -j 4`); no attribution lines; never run a test that can exhaust memory before its guard exists.
- Storage additive; `DATA_SCHEMA` stays 2. New tables in `blueprints.db` (`triggers`, `evaluations`, `evaluation_cases`, `seeded_examples`) are created with `IF NOT EXISTS`; graphs gain only optional fields.

## Decisions

1. **Save to dataset** (`dataset · append-rows`): `rows` (array of objects) → `receipt {dataset_id, name, rows_added, total}`. Settings `dataset_id` (an existing Training dataset) or `dataset_name` (created on first use, then found by name). Rows are normalized with the Training panel's own rules (`messages`, `instruction/output`, `prompt/response`, `prompt/completion`, `text`); a row that fits none fails at `inputs.rows[i]`. Writes only the app's own storage, so no approval, but local mode only. Allowed inside For each.
2. **Train adapter** (`training · train-lora`): `dataset_id` (string) → `receipt {job_id, adapter_name}`. Binding: the base model (`ModelBinding`). Settings `epochs`, `rank`, `learning_rate`, `adapter_name`. Approval through a new broker action `train`, whose card shows the dataset, its row count, the base model and the settings; on approval it queues the job through the Training queue and returns at once. Not allowed inside For each; never pre-approved.
3. **File and folder inputs:** Input gains `input_type: json | file | folder` (default json); file and folder need a string port. The Test cases view shows a Choose button for them that fills the path. Read files gains an optional `names` input (array of strings): when wired and not empty it reads only those names in the folder, which is how a folder trigger passes only new files.
4. **Triggers** are stored beside a blueprint, not in its graph, so revisions do not change: `PUT/GET/DELETE /blueprints/{id}/trigger`. Kinds: `schedule` (`daily_at` "HH:MM" local time, or `every_minutes` 5–1440) and `folder` (`folder`, `pattern`, `settle_s`). The trigger names the Input that receives the folder (and optionally the Input that receives the new names) and always runs the latest revision. A scheduler thread in the runner checks every 15 s while the backend runs; a schedule missed while the app was closed runs once at start-up. Folder watch polls listings (no new dependency), and a file counts as new once its size and time have not changed for `settle_s`.
5. **Standing approvals** are saved with the trigger and listed beside it: read the watched folder (Read files with exactly that folder) and write inside one chosen output folder (a Write a file target whose parent is exactly that folder). The broker approves those automatically for that trigger's runs and records the decision as `standing`. Commands, opening and training are never pre-approved; an unattended run that reaches one waits for a person (up to 12 hours instead of 90 s) and shows as Waiting in Run history.
6. **Evaluate:** cases (`[{id, inputs, expected}]`) are saved per blueprint. An evaluation runs the chosen revision once per case through the same `run_subgraph` that For each uses (so children that ask for approvals are refused the same way), compares every leaf of `expected` with the output at that path (text trimmed and case-insensitive, numbers and booleans exact), and stores a report with the revision: pass rate overall and per field, and the failing cases. The Evaluate view in the Blueprint panel edits the cases, starts an evaluation, and shows the report next to the previous report for a different revision.
7. **Bundled examples** are seeded by the backend once per data folder (`seeded_examples` marks each one, so an example the person deletes is not brought back): A "Summarize one file"; B "Read one paper" and "Literature table"; C "Triage one email", "Answer one email", "Apply rules", "Process one email", "Morning inbox" and "Learn from corrections". Workflow steps pin the seeded child revisions. Model steps bind the smallest local checkpoint when one is installed, else `huggingface:Qwen--Qwen3-0.6B`, so they open with the usual "choose a checkpoint" warning until a model exists. Sample files go to `tool-workspace/examples/` (an inbox of emails, short papers, a report and `scripts/notify.sh`) only when absent.

## Tasks

- [ ] **Task 1** Save to dataset, Train adapter (schemas, graph, execute, broker `train`, children rule) + tests.
- [ ] **Task 2** Input types, Read files `names` + tests.
- [ ] **Task 3** Triggers, scheduler, standing approvals, unattended approval time + tests (time and folder polling driven directly, no sleeps over a second).
- [ ] **Task 4** Evaluations (cases, runner, report, routes) + tests.
- [ ] **Task 5** Examples (`blueprints/examples.py`, sample files) + tests that every example validates and that A, B, C run in fixture or local mode with a fake model.
- [ ] **Task 6** Editor: catalog, fields, docs for the two nodes and the Input type; Choose file/folder in Test cases; Trigger dialog with standing approvals; Evaluate view; examples visible on first open; editor and live checks.
- [ ] **Task 7** Docs, whole-branch review, full gate, merge into local `dev`.

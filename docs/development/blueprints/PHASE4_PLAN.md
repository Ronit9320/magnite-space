# Blueprint Phase 4 Implementation Plan: actions

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans. The owner prefers native execution; use a subagent only for the final whole-branch review. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Replace the generic Tool · Request approval step, which needed a hand-built action object, with two explicit steps whose values come from wires: **Run command** (a command template filled from inputs, approved as the exact final command) and **Open** (a file in the working directory or an http(s) address). Example C's notify step (`scripts/notify.sh {path}`) is built with Run command.

**Architecture:** Both are `tool` operations (`run-command`, `open`) that build the broker's existing `command` and `open` proposals, so approval cards, fingerprints, audit records and the canvas approval panel are reused unchanged. Request approval (`approval`) stays runnable for older graphs and becomes legacy-only in the editor.

**Spec:** `NODE_ARCHITECTURE.md` §3 "Phase 4: actions" and §4 (C's notify script runs once after approval with the CSV path quoted).

## A safer design than the spec's quoting

The spec says each `{field}` value is `shlex.quote`d into a shell command line. This plan never starts a shell at all:

- The template is split into words once, when the blueprint is checked (`shlex.split`, POSIX rules on every platform). Quotes in the saved template group words as a person expects: `notify.sh "{name} done"` is two words.
- The first word is the program. It may not contain a `{field}`, so a value can never choose what runs.
- Each `{field}` is filled inside its own word, after splitting. A value with spaces, quotes, `;`, `|`, `$(...)` or a leading `-` stays part of that one argument; nothing reinterprets it.
- The program and its arguments go to the broker's existing `command` action (`subprocess` with `shell=False`), which already resolves the executable, checks it is executable, runs it in the run's working directory and kills the whole process group on stop or timeout.

This keeps the spec's promise ("a value can never add a command") without depending on the quoting rules of any shell, and works the same on Windows (native `.exe` programs only, as today).

## Global Constraints

- Branch `feature/blueprint-workflow-nodes`; capped builds only (`--target magnite-app_autogen -j 4`, then `--target magnite-app -j 4`); no attribution lines.
- Storage additive; `DATA_SCHEMA` stays 2. `ToolNode` gains `command` (≤ 4096 characters), `timeout_s` (1–600, default 60) and `allow_failure` (default false). Older Tool nodes keep their defaults.
- Limits from the broker: at most 32 arguments after the program, each ≤ 4096 characters and single-line (a value with a newline or control character fails the step at `inputs.<field>`).
- Run command and Open are local-only like every Tool step, are never allowed inside For each children (already enforced for `tool`), and in fixture mode take a recorded receipt with `decision` approved or denied.
- `CommandAction` gains `timeout` (1–600 s, default 30, so Tool mode's commands keep their 30 s limit). The approval card shows the time limit.

## Review Focus

1. **A wired value that tries to add a command** (`x; rm -rf ~`, `$(id)`, `` `id` ``, `--help`, a value with a newline): the program runs with exactly one argument per template word; the newline case fails before any approval is asked. Owner: Task 1.
2. **A `{field}` in the program word, an unbalanced quote, an unknown field, an unused input port, more than 32 arguments**: rejected when saved, at `command`. Owner: Task 1.
3. **A non-zero exit or a timeout**: a non-zero exit fails the step with the exit code and output unless `allow_failure`, in which case the receipt carries `exit_code`; a timeout always fails. Both can take the failure path. Owner: Task 1.
4. **Open given `javascript:`, `file://`, a URL with credentials, or a path that leaves the working directory**: refused by the existing open checks, as a failed step, not a crash. Owner: Task 2.
5. **Older graphs**: Request approval still validates and runs, but the add-node menu no longer offers it. Owner: Task 3.

---

### Task 1: Run command (backend)

**Files:** Modify `tooling/actions.py` (`CommandAction.timeout`, `PreparedAction.timeout`, display), `blueprints/schemas.py`, `blueprints/graph.py` (contract), `blueprints/execute.py` (`_run_tool`, receipts), `blueprints/runner.py` (`_check_tool_inputs` only for approval/agent). Create `blueprints/commands.py`. Test `backend/tests/test_blueprint_actions.py` (new).

**Interfaces:**
- `command_words(template) -> list[str]` raising `ValueError` with a person-readable reason (empty, unbalanced quote, field in the program, more than 33 words).
- `fill_command(words, values) -> (program, arguments)`: `render_template` per word; text as it is, other values as JSON.
- Contract: inputs are exactly the template's fields (any type), output `receipt` (object). `command` required; other Tool operations must not set it.
- Receipt: `{decision: "approved", exit_code, output, outcome}` (`output` is the combined stdout and stderr the broker already collects, first and last 8,000 characters).

- [ ] Tests first: safe filling (each hostile value is one argument; checked with a real script that prints `$#` and each argument), static checks, exit codes with and without `allow_failure`, timeout, fixture receipts, failure path.
- [ ] Implement; run the new tests and the existing tool and approval tests.

### Task 2: Open (backend)

**Files:** `schemas.py`, `graph.py`, `execute.py`; tests in `test_blueprint_actions.py`.

- Contract: `target` (string) → `receipt {decision, outcome}`. No settings.
- Runs: `{"action": "open", "target": target}` through the broker. `dispatched` is success; `handler_unavailable` and `nonzero_exit` fail the step with that reason.
- [ ] Tests (the opener is patched; no desktop is touched): file inside the folder, URL, rejected targets, fixture receipt.

### Task 3: Editor

**Files:** `blueprintpreview.cpp` (catalog entries, `settingError` for the command template), `blueprintbackend.cpp` (`apiNode`/`editorNode` for `command`, `timeout_s`, `allow_failure`; approval card time limit), `blueprintpanel.cpp` (card shows Time limit), `resources/blueprints/node-docs.json`, `testing/blueprint_editor_tests.cpp`, `testing/blueprint_tests.cpp`.

- Run command: Tools family (the Tool kind's icon; icons are per kind), settings Command (template), Time limit (s), If it fails (Stop / Continue with the exit code). Input ports are added like Fill a text template's; the editor checks each `{field}` has a port, the first word has none, and quotes are balanced.
- Open: Tools family, input Target.
- Request approval: `legacyOnly`.
- [ ] Editor tests: catalog, round-trip of settings, setting errors, docs present, 360 px text fit.
- [ ] Live check: a parent blueprint writes a CSV, then Run command runs a small script with the CSV path; the canvas approval shows the exact command; the receipt has exit code 0.

### Task 4: Docs, review, gate

- [ ] `docs/BLUEPRINTS.md`, `docs/LOCAL_API.md`, `NODE_CATALOG.md`, `NODE_ARCHITECTURE.md` (Phase 4 Built, the no-shell design).
- [ ] Whole-branch review by a fresh reviewer; fix findings.
- [ ] Gate: build, backend tests, `--theme-check`, `--ui-check`, `--selftest`; merge into local `dev`.

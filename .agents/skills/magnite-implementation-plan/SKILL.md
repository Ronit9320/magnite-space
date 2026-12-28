---
name: magnite-implementation-plan
description: Use when a teammate asks to create, revise, or review a Magnite Space implementation plan, engineering design document, first-run-style plan, phased technical roadmap, or its short companion brief for a feature, fix, refactor, migration, packaging change, or release workflow.
---

# Magnite implementation plans

Write for two readers. A teammate should be able to decide whether the scope is right from the brief. An engineer with a fresh checkout should be able to implement and verify the change from the full plan without reading the chat.

This is a self-contained planning workflow. It follows the Magnite first-run and terminal documents and works without those files or a plugin. For a planning request, deliver documents only. Keep implementation, commits, publication and deployment separate unless requested. For a review, report discrepancies and fixes without rewriting unless asked.

## 1. Establish the deliverables

- Honor explicit filenames, destination, language and requested scope. For a new standard plan, choose a stable uppercase snake-case topic and write **TOPIC_DESIGN.md** and **TOPIC_SHORT.md** together. Use relative Markdown links in both directions.
- Default to `docs/development/` in the Magnite checkout. For a requested local utilities plan, resolve the sibling `../magnite_utilities/` from the repo root or use the supplied path. Verify the directory and write permissions. A sibling file may be invisible to teammates. Say where it lives.
- For a revision, locate the existing pair first. Keep filenames, useful links, task IDs, verified progress and unresolved decisions. Check the actual diff against the recorded baseline. Flag superseded assumptions and update both documents consistently. Do not silently replace unrelated files. For a single requested file, include a concise decision summary in it or link the existing counterpart.
- If available, consult `FIRST_RUN_SETUP_DESIGN.md` and `FIRST_RUN_SETUP_SHORT.md` for section depth, or `TUI_CLI_DESIGN.md` and `TUI_CLI_SHORT.md` for task detail. Reuse the format only. Never inherit their platforms, feature priorities, dependencies, branch assumptions or task count.
- Extract the user, desired outcome, constraints, accepted decisions, explicit exclusions and release boundary. Ask only if a missing answer changes scope materially and cannot be inferred. Mark reversible choices as proposals. If a blocking choice remains, give its alternatives, recommendation and dependent tasks.

## 2. Investigate before prescribing

1. Record the checkout and revision with `git rev-parse --show-toplevel`, `git status -sb` and `git rev-parse --short HEAD`. Note relevant uncommitted changes. Read root AGENTS.md and the guides for affected areas. Follow current branch rules for tracked edits. Inspect other revisions with git show or git diff without disrupting active work.
2. Trace one real path from user action or trigger through the caller, request/schema, handler, worker or state owner to the visible result. Trace at least one failure. For packaging, follow build input → artifact → installed behavior. For documentation, follow source → generation → reader.
3. Verify definitions, call sites, tests and configuration directly. Use `docs/development/CODEMAP.md` as an index. Check verbs, route prefixes, request fields, defaults, units, limits, response shapes, flags and failure statuses where relevant. A route declaration alone cannot establish client behavior. Use repo-relative paths and symbol names as evidence.
4. Compare a dependent branch, PR or release profile with the intended base if relevant. Name the revision reviewed. Record what happens if it never lands. If access is missing, mark the dependency unverified. Separate **Existing**, **Proposed**, **Decision needed** and **Deferred** consistently.
5. Identify what can be reused unchanged, what must change and what is genuinely new. If the requested behavior already exists, explain the remaining gap and plan only that delta. If nothing remains, provide the evidence and verification path instead of inventing implementation tasks.

## 3. Write the detailed plan

Start with `# Magnite Space <topic> Implementation Plan`. In a compact opening block give **Status**, **Baseline**, **Goal**, **Architecture**, **Tech stack** and **Spec / brief**. Include the companion link, scope source and prerequisites. Use **Proposed** until there is evidence of approval or implementation.

Follow with **Global constraints** for cross-cutting invariants and **Review focus** for the most consequential failure modes, each mapped to a task or verification case. When using Superpowers writing-plans, retain its execution handoff and review requirements alongside this format. Keep the document usable by people without those tools.

Keep these numbered sections in order. Use the same numbers for small changes, with brief statements for unaffected areas. Adapt the subject of a heading to the use case. Avoid empty boilerplate and filler tasks.

| Section | What the reader must learn |
|---|---|
| **0. Baseline and ownership** | Which branch, runtime, process, component or team owns the behavior today? Show relevant platform, profile or build differences and integration assumptions. |
| **1. Goal and release scope** | A concrete end-to-end success scenario. List required, optional and deferred work. Identify non-goals and regressions that would invalidate success. |
| **2. What already exists** | Table of verified file/symbol, current contract, limits and reuse decision. Include existing tests and partial implementations. |
| **3. What is missing** | Number each gap G1, G2, etc. State the observable consequence and link to the task that closes it. Separate missing backend support from missing UI exposure. |
| **4. Dependencies and compatibility** | Existing versus added dependencies, supported versions, installation source, optionality, platform constraints and fallback. For no new dependencies, explain what existing facility suffices. |
| **5. Proposed architecture and touchpoints** | Show the recommended approach and credible alternatives with tradeoffs. Map components to responsibilities and exact interfaces. Give representative payloads or state transitions when useful. Label proposed fields. Explain data ownership, concurrency and compatibility. |
| **6. End-to-end sequence** | Number the normal path. Follow first use, repeat use, cancellation, failure and recovery where applicable. State what persists, what the user sees and when consent is required. For a migration, include rollout order and rollback. |
| **7. Security, privacy and safety** | Identify trust boundaries, paths, secrets, logs, network, resource costs and destructive actions affected. Specify mitigations and negative tests. If unchanged, name the protection retained. |
| **8. Risks and edge cases** | Table of condition, expected behavior, recovery and verification ID. Consider interruption, concurrent use, stale data, unsupported environments and partial completion where relevant. |
| **9. Testing and verification** | Give fixtures, prerequisites, exact commands from the correct directory, expected results and acceptance IDs V1, V2, etc. Distinguish offline tests, integration, real hardware, packaged smoke and manual checks. State what remains unverified. |
| **10. Phased implementation** | Start with a create/modify/test file map. Order testable tasks by dependency, give each phase a demonstrable exit criterion and link each task to gaps and verification IDs. Use the task contract below. |
| **11. Open decisions** | Decision, proposed default, tradeoff, affected tasks and latest time to decide. Record settled choices separately. Say when there are no blockers. |
| **12. Quick file and contract map** | Concise lookup of action → caller → method/path or other contract → owner → test. Mark existing, changed and new. For non-API work map files, settings, artifacts or commands. End with measurable release conditions and fallback. |

Use plain English and exact project terms. Write commands and identifiers in code spans. Prefer a matrix for comparisons and a numbered list for sequences. Keep long examples in the design. State each rule once and cross-reference it. Never pad to match an earlier document's page count.

### Task contract for section 10

Use stable headings such as `#### T2. Reject a stale model selection`. Each task should be independently reviewable and leave a working result. Include:

- **Outcome and dependencies** — observable change, gap IDs, prerequisite tasks and acceptance IDs.
- **Files** — exact repository-relative create, modify and test paths, including registration, generated outputs and documentation where needed.
- **Interfaces** — what the task consumes and provides. Name signatures, typed fields, return/error states or artifact boundaries. Keep names identical across tasks.
- **Steps** — write one unchecked Markdown checkbox per action. Specify a failing test name, concrete inputs and assertions, the command and expected failure, minimal implementation decisions, rerun and pass criteria, regression checks and a suggested commit boundary. For a non-code change substitute a reproducible before/after check. Leave future work unchecked.
- **Exit** — evidence the next task can rely on. For stateful or risky changes include a safe reversal or explicit irreversibility warning.

Use exact assertions or short code where ambiguity matters. Describe fixtures sufficiently to build them. Do not present undefined illustrative variables as a runnable test. Put shared command recipes in section 9 and reference them by ID from tasks.

### Worked example of the expected precision

For a request to preview three imported rows in Library, first verify the checkout. On dev at `6f97414`, Library already has Preview and explicitly requests two rows. The existing endpoint accepts 1–10 and defaults to three. A new route or second button would duplicate functionality.

**T1. Show three samples in Library** · G1 · V1 desktop · V2 backend · no dependencies

- Modify `app/src/panels/librarypanel.cpp` and test in `app/src/testing/behaviour_tests.cpp`. Reuse `backend/src/backend/routes/training.py::dataset_preview` and `backend/tests/test_dataset_preview.py`.
- [ ] In the desktop fixture, capture the requested limit and return that many rows from four distinct samples. Open Library → Datasets → Preview. Assert limit 3, the third marker present and the fourth absent.
- [ ] Rebuild and run V1 using the bounded build and UI commands below. Expect the current limit of 2 to fail the new assertion.
- [ ] Change the query in `LibraryPanel::previewDataset` to `GET /datasets/{dataset_id}/preview?limit=3`. Keep the separate New Run behavior unchanged.
- [ ] Repeat V1 with four rows, one row and a missing dataset. Expect three, one and a readable error respectively. Run V2 with `PYTHONPATH=backend/src .venv/bin/python -m unittest discover -s backend/tests -p test_dataset_preview.py -v` and expect OK.
- [ ] Review the desktop diff and fixture together as one commit. Exit when both checks pass with the existing API.

## 4. Choose relevant Magnite checks

Read the live guides for the target revision. Apply only the rows that affect this plan. Catalog these commands as **future verification** unless actually run.

| Area | Plan for |
|---|---|
| Desktop | C++20/Qt6, explicit MAGNITE_SOURCES registration in app/CMakeLists.txt, existing theme tokens, icon tinting and keyboard behavior. Use app/AGENTS.md and app/src/testing/AGENTS.md. Include panel guidance for Blueprints. |
| Backend and IPC | Python version from backend/pyproject.toml, lazy ML imports, no ML in C++, schema validation, auth, Host checks, per-home lock, shutdown and cancellation. Check backend/AGENTS.md and feature-specific guides. |
| Route or desktop call added, renamed or removed | Include `PYTHONPATH=backend/src .venv/bin/python tools/codemap.py`, review the generated map and run test_codemap.py. Check map freshness after changing test imports too. |
| Runtime, ML and storage | Distinguish model formats, engines, optional packages and actual hardware evidence. Isolate MAGNITE_HOME for tests. Check persistent-format changes against DATA_SCHEMA and updater compatibility. Never imply automatic migration. |
| Packaging, CI and releases | Verify current workflow triggers, version source, feature profile, lockfiles, supported platform matrix and artifact tests. Separate source and packaged behavior. Keep signing material out of examples. Planning does not authorize publishing. |
| Documentation and tooling | Check linked references, generated copies, reproducibility from a clean checkout and which outputs are tracked. Avoid ML downloads or desktop builds solely to check prose. |

Typical commands from repo root, after prerequisites. Select only relevant ones and give their expected results.

```bash
PYTHONPATH=backend/src .venv/bin/python -m unittest discover -s backend/tests -v
.venv/bin/ruff check backend tools packaging
cmake -S app -B build
cmake --build build --target magnite-app_autogen -j 4
cmake --build build --target magnite-app -j 4
QT_QPA_PLATFORM=offscreen ./build/magnite-app --theme-check
QT_QPA_PLATFORM=offscreen ./build/magnite-app --ui-check
ctest --test-dir build --output-on-failure
```

Keep the bounded build order. Never use unbounded parallel builds. Expect unittest OK, lint/build exit 0, Qt checks with zero failures and no CTest failures. For real-model tests name the exact opt-in flag, model, expected downloads, hardware and success marker from the current guide. Never infer hardware support from mock results.

## 5. Derive the short brief

Use `# Magnite Space <topic> (short version)`, the same status and baseline, and a relative link to the full plan. Aim for one readable page. Keep this order:

1. **Goal** — who benefits and what they can do.
2. **Scope** — a small table of the main behaviors and release boundary.
3. **What exists** — key reusable parts and current limits.
4. **What changes** — recommended approach and user-visible sequence.
5. **Delivery order** — one outcome per phase in the same order as the design.
6. **Release conditions and open decisions** — decisive acceptance evidence, significant risks, unresolved choices and deferred features.

Use the same names, units, priorities and qualifiers. A proposal in the full plan stays a proposal in the brief. Introduce no independent requirements here.

## 6. Verify the documents and hand off

- [ ] Trace each required outcome through a gap, task and acceptance check. Confirm deferred features have no accidental launch dependency. Verify phase ordering, task references and consistent interface names.
- [ ] Check existing paths and symbols on the stated revision. Label future paths, routes and flags explicitly. Compare example fields and numerical bounds to the schema. Where practical parse snippets or validate examples offline without starting workloads.
- [ ] Read both files back. Resolve relative links from their own directories. Check section order, fenced blocks, tables, revision labels, task counts, missing decisions and leftover template text. Confirm the brief agrees with the detailed plan.
- [ ] For tracked documents inspect git status, the relevant diff and whitespace. Check new untracked files directly. For sibling documents verify the final destination and contents separately.
- [ ] Return links to the requested files, summarize the release boundary and assumptions, and distinguish document checks actually performed from proposed implementation tests. Disclose unresolved blockers or missing evidence. Stop at the requested planning scope.

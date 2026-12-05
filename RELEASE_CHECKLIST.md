# Local open-source release checklist

Prepared 2026-09-29 from AGENTS.md, the local BUILD_PLAN.md, README, the dated audit and its follow-up, and targeted source review. This is a release plan, not a new full code audit or a fresh test certification.

Roadmap updated 2026-10-22: v0.1 targets open-source previews for Windows,
macOS, and Linux. Subsequent milestones build toward a stable v1.0 local AI
workbench. The roadmap below records planned work, not completed features or
new platform verification.

## v0.2-preview (magnite-spacev0.2) — release gate

Branch `release/magnite-spacev0.2`. Publish with **Publish preview release**
(`release.yml`); see [the release pipeline](docs/development/RELEASE_PIPELINE.md).
Items marked done were checked on 2026-11-20 on the Arch Linux development host only.

Prepared on the branch:

- [x] `RELEASE_VERSION = v0.2-preview`, `RELEASE_NAME = magnite-spacev0.2`,
      `UPDATE_SEQUENCE = 2`, `DATA_SCHEMA = 2` (unchanged from current `dev`).
- [x] Blueprints, Tool mode and bundled Node/Pi switched off; backend suite
      (762 tests), `--ui-check`, `--selftest` and `--theme-check` pass with the
      switch off; no `blueprints.db` is created.
- [x] macOS and Windows in-app updates; updater manifest tests and macOS install
      script tests pass on Linux.
- [x] Release notes, README, INSTALL, LIMITATIONS, first-launch guides for macOS
      and Windows, packaged `TESTING.md` files and CHANGELOG updated.

Before publishing:

- [ ] Merge the release machinery (switch, updater, `release.yml`) into `dev` and
      `master` so the **Run workflow** button exists, without the release-only
      commit.
- [ ] Push the branch; `verify.yml` and `native-packages.yml` pass on all three
      platforms, including the Windows in-app update script step and the macOS
      update archive check.
- [ ] `MAGNITE_UPDATE_SIGNING_KEY` is set; optionally add reviewers to the
      `release` environment.
- [ ] Final app content is merged into `dev` and cherry-picked here; release
      notes match what ships.
- [ ] Run `release.yml` with `draft_only` first; check assets, `SHA256SUMS`, tag
      commit and notes, then publish.

After publishing (physical machines):

- [ ] Linux: fresh AppImage launch; v0.1-preview reports that the update needs a
      manual install.
- [ ] macOS: DMG install and Gatekeeper approval; record the dialogs.
- [ ] Windows: SmartScreen flow on Windows 10 and 11; record the dialogs.
- [ ] The next preview (`v0.2-preview.1`, sequence 3) updates in place on all
      three platforms, including the App Management prompt on macOS and a failed
      start (rollback on Linux/macOS, report on Windows).

## Current integration status — 2026-11-02

The public Linux `v0.1-preview` remains the published release. Linux AppImage,
Mac ARM DMG, and Windows x86-64 installer candidates passed the 2026-10-30
native workflow from clean source `3ee0a4c`; see
[native evidence](docs/development/NATIVE_PACKAGES.md). The packages use full
platform dependency constraints. Desktop-launched backends now require a
per-launch Bearer token, enforce loopback Host values, and lock their data directory
on POSIX and Windows. These completed changes supersede earlier no-package,
unlocked-packaging, and unauthenticated-desktop descriptions.

Historical evidence below remains dated. Unchecked broad acceptance gates do
not imply that the underlying implementation or bounded hosted checks are absent.
Mac notarization, Windows signing, platform updaters, consumer-machine/physical-GPU
coverage, and the complete three-platform public rollout remain open.

## Documentation/repository pass — 2026-09-29

Completed without application-source, build-configuration, or dependency changes:
MIT license (owner selected), public guides, synthetic examples, contributor and
security-policy draft, issue/PR templates, CI workflow configuration, dark/light
preview screenshots, dependency/asset inventory, limited local-history scan,
and current baseline verification. See [verification](docs/release/VERIFICATION.md)
and [publication review](docs/release/PUBLICATION_REVIEW.md).

**Owner-deferred:** replace `[PRIVATE_SECURITY_CONTACT_PENDING]` in SECURITY.md
before publication. The user will supply the contact later. Hosted source and Linux CPU preview CI
passed on 2026-10-23; icon provenance, native clean-machine installation, final support policy,
recorded demo, and remaining source changes are not claimed complete.

## Release scope

Ship the existing native desktop workflow: acquire/manage models, train LoRA/QLoRA adapters locally, manage and activate adapters, serve local inference, and ingest/retrieve documents for RAG chat. Use the Studio 03-based Studio Motion interface; see the [UI polish verification](docs/release/UI_POLISH.md).

Hosted inference, cloud training, provider billing, cloud credentials, and cloud job infrastructure are outside this release. Build-plan phases 7 and 8 are excluded; only the local portions of phases 9 and 10 apply.

“Serving” here means the existing loopback FastAPI service and desktop inference. The custom SSE protocol is not a drop-in OpenAI API. Network serving and `/v1` compatibility would be separate product work, not prerequisites for releasing the app as it is.

Release shape: v0.1 is an open-source preview series for Windows, macOS, and
Linux, including the client, backend, and base workflows. Each platform ships
when its own verification and packaging gates pass, with explicit hardware and
engine limits. A Linux source preview may ship first; the full v0.1 platform
rollout remains open until all three previews are available. Platform targets
are not claims of current support.

Preview pipeline update — 2026-10-23: v0.1-preview is the first canonical application release. The owner has deferred the broader checklist while testing delivery and updates. See [release pipeline and implementation log](docs/development/RELEASE_PIPELINE.md); unchecked items below remain open.

Historical testing-package update — 2026-10-09: the Linux v0.1 AppImage has been built and locally verified. Windows `.exe` and macOS `.dmg` packages had not yet been built at that date;
all three native candidates now have hosted verification as linked above. These are testing artifacts for the unfinished app; public release gates remain open.

## v0.1 preview series — open-source desktop previews

Purpose: publish a usable foundation for learning and building with local AI,
make the engineering inspectable for job opportunities, build visibility on
social platforms, and provide a concrete product for conversations with users,
collaborators, and potential investors. Commercial exploration can follow user
feedback; v0.1's base features remain open source under the project license.
Model weights, datasets, and third-party dependencies retain their own terms.

Initial audiences: learners and independent builders, with researchers able to
inspect and experiment with the app. Research-grade reproducibility and advanced
experiment tooling are later milestones, not v0.1 promises.

### Base feature acceptance — required for each platform preview

- [ ] Hardware detection: show CPU, RAM, GPU/accelerator and available memory
  where supported; distinguish detected hardware from a verified usable runtime.
  Explain unavailable capabilities and the supported CPU/GPU fallback.
- [ ] Model acquisition and management: download or select compatible base
  weights, explain engine/model compatibility, and show actionable failures.
- [ ] Local training: validate/import a small dataset, run LoRA training, show
  progress, cancel, retain job results, and register the resulting adapter.
  Gate QLoRA on a separately verified hardware/dependency configuration.
- [ ] Local inference and adapters: load a supported model, stream chat, stop
  generation, unload, activate a matching trained adapter, and export/import it.
  Document that current activation restarts torch and clearing unloads inference.
- [ ] RAG: ingest supported documents, inspect retrieval results, use retrieved
  context in chat, and delete documents. Document embedding downloads and limits.
- [ ] Complete and record the combined train → activate adapter → chat → RAG
  workflow on each platform using disposable data and declared hardware.
- [ ] Publish the application source, build instructions, examples, license,
  third-party notices, known limitations, and verification for the preview.

### Platform rollout

| Preview | Planned artifact | Release condition |
| --- | --- | --- |
| Windows | x64 installer `.exe` | Base features, clean-machine installation, process cleanup, and Windows package gates pass |
| macOS | `.app` in `.dmg`; initial architecture explicitly selected | Base features, clean-machine installation, accelerator limits, and macOS package gates pass |
| Linux | Source build and x86-64 AppImage | Base features, clean-machine installation, declared distro/glibc baseline, and Linux package gates pass |

- [ ] Release the Windows v0.1 preview with its tested OS/hardware matrix.
- [ ] Release the macOS v0.1 preview with its tested OS/architecture matrix.
- [ ] Release the Linux v0.1 preview with its tested distro/hardware matrix.
- [ ] Use explicit preview/prerelease versions and record the source commit for
  each package; keep platform status and differences visible in release notes.

All three previews include hardware detection, training, inference with adapters,
and RAG on at least one documented configuration. Accelerator and quantization
support may differ. Complete the detailed P0 and platform gates below before
publishing each applicable artifact.

### Presentation and outreach readiness

- [ ] Record a short populated demo of hardware detection, training, adapter
  activation, inference, and RAG; show actual results and supported hardware.
- [ ] Publish a portfolio case study explaining architecture, engineering
  decisions, verification, limitations, and the maintainer's contribution.
- [ ] Prepare social launch material with the repository, verified downloads,
  demo, quickstart, and a clear request for tester/contributor feedback.
- [ ] Prepare concise email material for hiring contacts, collaborators, and
  potential investors, separating shipped capabilities from the future roadmap.
  Sending outreach is a separate action, not part of this checklist update.
- [ ] Provide a feedback channel and track setup success, completion of the
  core workflow, repeat use, and requested improvements. Collect feedback
  voluntarily; these goals do not introduce automatic telemetry.

## Staged roadmap — v0.1 to v1.0

Milestone numbers are proposed planning labels, not deadlines. Release useful
increments after their acceptance checks pass; feedback can refine the scope.
The following roadmap is available in this public checklist so a fresh clone
does not depend on local-only planning files.

| Milestone | Planned outcome | Acceptance focus |
| --- | --- | --- |
| v0.1 previews | Open-source base features on Windows, macOS, and Linux | Each platform completes the core workflow and its publication gates |
| v0.2 — guided setup | Hardware-aware onboarding, dependency checks, supported recipes, dataset preview, progress/retry, diagnostics, and durable chat | A new user can reach a useful result on a declared configuration without maintainer help |
| v0.3 — seamless training and adapters | One-click training after preflight, automatic matching-base/engine selection, reusable configurations, and base-versus-adapter evaluation | Train → compare → try adapter works without manually finding files or reconstructing settings |
| v0.4 — RAG engine update | Measured retrieval/embedding improvements, inspectable sources, safe reindexing, ingestion jobs, and documented corpus limits | A representative corpus passes relevance, context, cancellation, and lifecycle checks |
| v0.5 — local agents preview | Local-model agent execution, explicit tool permissions, RAG tools, run traces, stop controls, and saved agent configurations | A bounded task works with a base model or compatible adapter; denied and cancelled actions remain controlled |
| v0.6–v0.x — integration and beta | Reproducible experiments, evaluation/reporting, advanced controls, cross-platform hardening, and additional validated features | Learner, builder, and researcher workflows are tested together; beta scope is frozen before v1.0 |
| v1.0 — stable workbench | Integrated hardware-aware setup, training, evaluation, adapters, inference, RAG, and agents | All committed roadmap capabilities meet the stable release gates below |

- [ ] Validate onboarding and training recipes with learners and independent builders.
- [ ] Define held-out evaluation tasks and record meaningful base/adapter results.
- [ ] Benchmark the current RAG engine before choosing an upgrade or replacement;
  select storage/indexing changes from measured relevance and scale requirements.
- [ ] Add agent tooling incrementally, with model capability checks, explicit
  permissions for file/command actions, visible traces, and recovery tests.
- [ ] Add research workflows: dataset/model/configuration provenance, seeds,
  experiment comparison, evaluation exports, and inspectable artifacts.
- [ ] Maintain an additional-feature backlog with user need, dependencies,
  acceptance criteria, and a target milestone. More features are expected;
  undefined ideas are not silently included in the v1.0 completion promise.
- [ ] Review feedback after each milestone and freeze the final v1.0 scope
  before beta. Move unfinished or unvalidated ideas to a later release explicitly.

### v1.0 stable release gates

- [ ] Integrate all agreed milestone capabilities into complete workflows.
- [ ] Verify supported Windows, macOS, and Linux configurations with native
  desktop checks, reproducible dependencies, CI, and clean-machine packages.
- [ ] Demonstrate useful training/evaluation, RAG, and agent outcomes beyond toy
  models; publish hardware needs, performance, and known capability limits.
- [ ] Verify security boundaries, tool permissions, resource contention, failure
  recovery, backups/migrations, upgrades, and process cleanup.
- [ ] Finalize user/developer guides, accessibility checks, support policy,
  security reporting, release evidence, and contributor onboarding.
- [ ] Review sustainability and any commercial offering using actual feedback;
  preserve the open-source v0.1 foundation. Pricing or a paid edition is not
  assumed by this roadmap.

## Existing baseline — preserve, do not rebuild

- Model registry, Hugging Face downloads, Ollama integration, and local inference engines exist.
- LoRA/QLoRA training has a serialized queue, cancellation, durable history, and adapter registration.
- Adapter import/export and activation exist. Activation uses a PEFT/torch restart; clearing an adapter unloads inference.
- RAG uses sentence-transformers with SQLite/NumPy retrieval, not ChromaDB/FAISS. Extraction, configuration, retrieval, and chat-context budgeting exist.
- The [audit follow-up](docs/development/archive/AUDIT_2026-09-27.md#follow-up-audit--2026-09-28--dev) records repairs for F1–F16, 24 passing offline tests, desktop feature checks, and a combined real-model workflow. These are historical results to rerun for the release candidate.
- Live vLLM/Ollama, larger-model/OOM behavior, macOS/Windows, and forced-process-death coverage remain unverified in that record.

Unchecked items below are work or evidence still required, not assertions that every corresponding feature is broken.

## P0 — required before the public source release

### 1. Freeze the local product surface

- [x] Remove the disabled Hosted API choice, endpoint/key controls, and hosted-only members from Settings. Preserve cleanup of legacy stored keys. Verified saved indices remain Auto=0, vLLM=1, llama.cpp=2; see UI_POLISH.md.
- [x] Remove cloud/hosted promises from the public roadmap and release copy. Label historical audit/design material as historical where necessary; retain its evidence.
- [x] Publish a feature/compatibility table: GGUF → llama.cpp; transformer weights → torch or separately installed vLLM; Ollama records → Ollama; trained PEFT adapters → torch. State that GGUF inference weights are not the ordinary PEFT training input.
- [x] Document the existing serving endpoints, request examples, streaming terminal/error events, non-streaming responses, loopback binding, and lifecycle. Avoid advertising OpenAI compatibility beyond what the API actually implements.

Completion: every visible release feature is local, implemented, and described accurately.

### 2. Make the repository ready to publish

- [x] Add the owner-selected MIT project LICENSE; third-party material retains separate terms.
- [ ] Inventory third-party code, fonts, icons, and dependencies; add applicable notices and asset provenance. Font OFL files already exist. Record redistribution requirements before bundling binaries.
- [ ] Review tracked files and git history for credentials, private datasets/documents, model weights, personal paths, and internal-only material. The current review did not scan history for secrets.
- [x] Remove superseded design exports, duplicate fonts, unused stylesheets, and stale preview copies. The finalized theme and brand assets live in `app/src/theme.h` and `app/resources/`; contribution rules live in `CONTRIBUTING.md`.
- [x] Add CONTRIBUTING.md with setup, architecture, theme rules, verification commands, and PR expectations.
- [x] Add a draft SECURITY.md and bug/feature/PR templates requesting versions and sanitized logs.
- [ ] Replace the security-contact placeholder (owner will supply it later), confirm a monitored private channel, and finalize supported versions before publication.

Completion: licensing, provenance, contribution, and reporting information are available from a fresh clone, and publication review is recorded.

### 3. Make installation reproducible

- [x] Verify an exported clean source tree and fresh base-only Python 3.12.12 environment on the development host: install, build, 24 regressions, theme, and desktop/IPC tests passed; package versions recorded in docs/release/base-environment.txt.
- [ ] Verify a clean clone and fresh Python environment on the first supported OS; document tested distro, compiler, Qt, Python, and hardware versions plus system packages.
- [x] Provide full dependency constraints for the packaged Linux CPU, Mac ARM and Windows CPU runtimes, installed/tested by the native jobs. Source pyproject bounds remain broad; GPU recipes need separate verification. See `packaging/constraints-cpu.txt`, `packaging/macos/constraints-macos-arm64.txt`, and `packaging/windows/constraints-windows-x86_64.txt`.
- [ ] Verify/document CPU llama.cpp installation, including native build prerequisites, and the supported GPU setup. Document vLLM and Ollama installation separately because they are not supplied by the current ML extra.
- [ ] Verify whether the single `[ml]` extra is suitable for each supported platform. Separate training/RAG/quantization extras if necessary, or publish explicit limits; do not promise QLoRA everywhere.
- [x] Document the required `<repo>/build/magnite-app` and `<repo>/.venv` layout for source installs, with actionable diagnostics for missing Python, packages, or backend startup failure.
- [x] Document model/embedding downloads, cache locations, disk needs, HF authentication/gated models, and what works after weights are cached. Explain that MAGNITE_HOME does not relocate the HF cache.

Completion: a new contributor can build and complete a small local workflow using only committed instructions.

### 4. Verify local boundaries and failure recovery

- [x] Implement per-launch Bearer credentials for desktop backends (except `/health`), loopback Host checks, and POSIX/Windows data-directory locks. Regressions cover credential rejection, Host checks, maintenance controls, shutdown and lock release; native jobs run the backend suite. See `backend/tests/test_local_access.py` and `docs/development/NATIVE_PACKAGES.md`.
- [ ] Complete broader IPC security review and cross-account/browser/native-machine acceptance. Tokenless standalone developer mode omits credential checks; these protections do not sandbox same-user code.
- [ ] Verify backend crash, app exit, forced termination, restart, and subprocess cleanup while downloading, loading, generating, training, and ingesting. Check that incomplete work is not presented as successful or left registered as usable.
- [ ] Exercise missing dependencies, invalid/incompatible models and adapters, missing/corrupt inputs, disk-full/permission errors, offline downloads, and OOM. Errors must be visible and leave controls usable.
- [ ] Verify inference and training sharing a GPU. Training jobs are serialized with each other, but this alone does not establish safe resource sharing with inference; document or enforce the supported behavior.
- [ ] Verify deletion and import/export on disposable stores, including active resources and shared HF blobs. Preserve the existing archive-validation and cache-aware deletion regressions.

Completion: no known data-loss, unauthorized local-file operation, orphan-process, or silent-failure blocker remains in the supported workflows; limitations are explicit.

### 5. Establish release verification

- [x] Configure CI for offline backend regressions, CMake build, theme audit, and the bare desktop selftest with loopback access.
- [x] Run hosted verification: [source CI](https://github.com/Ronit9320/magnite_llm/actions/runs/39993267083) and [Linux preview package/publication](https://github.com/Ronit9320/magnite_llm/actions/runs/39993267559) passed on 2026-10-23.
- [x] Verify the historical 2026-09-29 baseline: 24 regressions, build, theme, bare desktop test, all five feature tests, and combined workflow; see docs/release/VERIFICATION.md. Current native candidate evidence is in docs/development/NATIVE_PACKAGES.md; these are separate snapshots.
- [x] Run all five feature selftests on the UI candidate with disposable MAGNITE_HOME and XDG_CONFIG_HOME: pull, inference, training, adapters, and RAG. Passed 2026-09-30; see docs/release/UI_POLISH.md. Rerun after subsequent functional changes.
- [x] Run `backend/tests/live_workflow.py` for the combined train → adapter → RAG chat → export/import workflow. Passed locally and in the hosted v0.1-preview package job with disposable data.
- [ ] Test representative usable models and a mixed document corpus in addition to tiny random models. Record memory, latency, cancellation, retrieval relevance, and context-limit behavior; token delivery alone does not establish answer quality.
- [ ] Verify live vLLM/Ollama if they are advertised as supported; otherwise label those integrations experimental and keep the supported path clear.
- [x] Smoke-test light/dark modes, keyboard navigation, reduced motion, display scaling, and long/error content across all six panels. Offscreen checks passed at 1×/2×; native desktop and assistive-technology review remain separate.
- [ ] Store a release verification report with commit, environment, commands, results, and known limitations. Temporary `/tmp` logs from previous work are not release evidence available to users.

Completion: reproducible checks pass for the exact candidate commit and its advertised support matrix.

### 6. Finish release content

- [x] Rewrite the README around the local product, accurate verification-status matrix, real clone URL, source-build quickstart, data locations, and limitations. Clean-install verification remains open separately. Include RAG in the architecture diagram.
- [x] Use committed user/developer documentation for contribution instructions; local planning files are not required. Current theme rules are in `CONTRIBUTING.md`.
- [x] Add concise walkthroughs for model download/load/chat, dataset preparation/training, adapter activation/export/import, and document ingestion/query/RAG chat. Include small redistributable sample inputs with provenance.
- [x] Add troubleshooting for backend startup, engine/model mismatch, CUDA/quantization installation, memory limits, embedding downloads, empty retrieval, and cooperative cancellation.
- [x] Document storage/deletion/backup behavior, settings restart requirements, retained histories, and current chat persistence limits. Describe actual outbound connections without implying downloads are offline.
- [x] Capture current empty-state screenshots in both themes with disposable data/settings.
- [ ] Refresh screenshots after source cleanup and record a populated end-to-end demo using docs/release/DEMO.md; avoid credentials, private paths, datasets, and unsupported claims.
- [x] Use the canonical v0.1-preview identity across CMake, Python, and FastAPI (Python package metadata spelling is derived); prepare CHANGELOG and draft release notes with features, installation, limitations, and verification links.
- [x] Publish the first explicitly unfinished [v0.1-preview](https://github.com/Ronit9320/magnite_llm/releases/tag/v0.1-preview) on 2026-10-23 at `e629bfb`, with final preview notes. The owner deferred the broader checklist; unchecked gates remain open.

Completion: a user can understand, install, use, and troubleshoot the released product without local planning files or maintainer assistance.

## P1 — usability improvements after blockers, before a broad stable launch

- [ ] Add independently managed download/ingestion jobs with visible stages, progress, cancel, and retry. Current cooperative cleanup waits for native calls to return; do not describe cancel as immediate.
- [ ] Expose RAG similarity threshold and embedding-model state coherently; add a deliberate reindex flow for model changes. Current configuration guards should remain until safe reindexing exists.
- [ ] Show retrieved passages and document sources alongside RAG answers so users can inspect grounding.
- [x] Correct the 8-bit training UI label to “8-bit (bitsandbytes)”.
- [ ] Correct RAG schema descriptions that call word-based chunk sizes “tokens”; review related counters/labels for the same mismatch.
- [ ] Measure corpus limits and publish them; improve batching/retrieval scale only where measurements justify it.
- [ ] Add dataset preview/validation feedback and a training summary users can inspect before starting expensive runs.
- [ ] Improve backend recovery and user-accessible diagnostic logs with sensitive-content handling.
- [ ] Add chat save/restore/export, window/layout persistence, and last-used selections as appropriate; avoid silently auto-loading large models on launch.
- [ ] Expand regression coverage around supported model templates, long conversations, repeated load/unload, restart recovery, and resource contention based on observed failures.

These are prioritized improvements, not a reason to restart implemented systems or indefinitely delay an explicitly limited preview.

## Binary distribution — required only for each advertised package

### Linux AppImage — test build completed

- [x] Make backend/Python/resource discovery work outside the repository layout and add CMake installation/AppImage packaging rules. The Linux package uses an adjacent isolated Python runtime; see [packaging instructions](packaging/README.md).
- [x] Build the historical pre-preview AppImage with Qt, Python and CPU inference/LoRA/RAG dependencies (superseded; not the v0.1-preview artifact). Built 2026-10-08 on `release/v0.1-testing`, commit `6c83de5`; approximately 418 MiB. Model weights download separately.
- [x] Verify relocated startup, theme/UI checks, GGUF inference and the combined CPU LoRA/adapter/RAG workflow. Record checksums, resolved dependencies and build provenance locally. See [Linux test-build verification](docs/release/V0_1_LINUX_TESTING.md).
- [ ] Test on a clean second Linux desktop, including native integration, Qt plugins, backend process cleanup and removal behavior. Current CI packages target x86-64/Ubuntu 22.04 with a glibc 2.35 ceiling and passed hosted package checks. The glibc 2.43 requirement belongs to the historical Arch-built artifact only.

### Windows .exe — native testing installer verified; public release pending

- [x] Build the Windows x64 Qt client with deployed Qt/OpenSSL/MSVC components and isolated Python/backend/locked CPU ML runtime in the native Windows Server job. See `packaging/windows/README.md` and native evidence.
- [x] Produce an unsigned per-user Inno Setup testing installer with shortcuts/uninstall, checksums, and exact clean-source/dependency provenance. The 2026-10-30 native workflow passed installer startup, same-candidate reinstall, force-kill cleanup, and uninstall checks; consumer Windows and cross-version upgrade acceptance remain separate.
- [ ] Verify installation and launch on a clean Windows machine without a developer checkout or system Python. Test inference, CPU LoRA, adapters, RAG, backend process cleanup, upgrade and uninstall while preserving user data.
- [ ] Complete signing and installer verification for public distribution; identify unsigned testing builds explicitly.

### macOS .dmg — testing build produced; not release-ready

- [x] Select and document the initial architecture (Apple Silicon and/or Intel) and minimum macOS version; prepare a native macOS build environment. *(Apple silicon arm64, macOS 14.0+: `docs/release/macos/adr/0001-target-architecture.md`, `0002-minimum-macos.md`, `environment-macos.txt`.)*
- [x] Build a self-contained `.app` containing Qt frameworks/plugins, Python, the backend and platform-compatible ML dependencies; package it as a v0.1 testing `.dmg`. Record exact source/dependency versions and a SHA-256 checksum. *(`dist/Magnite-0.1.0-test.1-arm64.dmg`, SHA-256 `48050836…`; see `docs/release/macos/V0_1_MACOS_TESTING.md` and LOG.md Phases 5, 7 and the ISSUE-011 entry. Built from a modified tree, so that earlier artifact is not claimed reproducible from a commit. The integrated 2026-10-30 DMG was rebuilt from clean `3ee0a4c` and passed native gates; see `docs/development/NATIVE_PACKAGES.md`.)*
- [ ] Verify installation and launch on a clean Mac without a developer checkout or system Python. Test supported inference/training/RAG paths, backend process cleanup, upgrade and removal while preserving user data. Record Metal/MPS and quantization limits separately.
  *Not ticked: the app was verified from the dmg (11/11) and in a second standard account (6/6), with Metal/MPS and the QLoRA limit recorded in `ML_MATRIX.md`, but never on a Mac free of Homebrew/system Python, the Gatekeeper dialog wording was not captured, and the cross-account API check was skipped. See LOG.md Phases 8–10.*
- [ ] Complete Developer ID signing, notarization and Gatekeeper verification before public distribution. *DEFERRED by the maintainer (2026-10-30); users approve the app via `docs/MACOS_FIRST_LAUNCH.md`. Would need an Apple Developer Program enrollment, a Developer ID Application certificate and a `notarytool` profile. The test build is ad-hoc signed.*

### Shared publication gates

- [ ] Publish package checksums, build provenance, third-party notices, and a documented upgrade/rollback path that preserves user data.
- [ ] Publish only verified platform packages as release assets, with installation instructions and explicit OS/hardware/engine limits. Link download-page buttons to those assets if a website is added.

Gate each platform separately. Completing a local test package does not establish
public-release readiness. Three-platform installers are not a prerequisite for
the first Linux source preview, but all three platform previews are targets of
the complete v0.1 rollout.

## Outside v0.1 scope

- Hosted providers, cloud training, remote credentials, billing, and cloud dispatch.
- Public/LAN inference serving and a full OpenAI-compatible API.
- Native vLLM multi-LoRA and llama.cpp adapter conversion/hot-switching.
- Seamless guided training, advanced evaluation, RAG engine upgrades, and agents
  are scheduled through the post-v0.1 milestones above.
- A vector-database replacement without measured need; RAG upgrades start with benchmarks.
- Additional features without defined acceptance criteria. The subsequently requested UI refinement is recorded in docs/release/UI_POLISH.md.

Hosted/cloud services and public network serving remain outside the agreed local
roadmap unless separately scoped. They are not prerequisites for v1.0.

## Execution order and release gate

1. Freeze scope and remove hosted surfaces/promises.
2. Resolve license/publication decisions; make fresh-clone setup and documentation complete.
3. Establish CI and close supported-workflow hardening gaps.
4. Run candidate verification; finish screenshots, examples, release notes, and known limitations.
5. Publish the source preview only after all P0 items are complete or explicitly narrowed by documented release scope. Release the v0.1 Windows, macOS, and Linux packages as their separate gates pass.
6. Gather feedback and deliver the staged roadmap; freeze and verify the integrated v1.0 scope before its stable release.

Product decisions still needed during execution: private reporting contact, final
supported OS/hardware matrix per preview, platform rollout order, and initial
macOS architecture. MIT is selected; v0.1 targets open-source previews on all
three desktop platforms. Documentation uses the existing GitHub origin;
repository visibility is unchanged. These decisions do not block preparing the
rest of the release work.

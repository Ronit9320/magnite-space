# Model hub and Training behaviour fixes: implementation plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Fix behaviour/UX items 1-29 from the task prompt in the Model hub and Training panel, safety first, plus the three decided extras.

**Architecture:** Backend gains facts the UI cannot derive (trainable flag, chip name, per-file pull, server-side task filter). Pure formatting/decision logic moves into small header-only helpers (`app/src/trainingformat.h`, `app/src/modelfacts.h`) so it is unit-testable without a backend. Panels call those helpers; behaviour checks live in the existing offscreen fixtures.

**Tech Stack:** C++20 / Qt6 Widgets, Python FastAPI, huggingface_hub, unittest.

**Spec:** the task prompt (items 1-29) and `docs/superpowers/specs/2026-12-04-hub-training-behaviour-design.md`.

## Global Constraints

- Branch `hub-training-behaviour` from d4835f0. Local commits only; one item or tight group per commit; one-line subject, at most 1-2 body lines; no attribution trailers.
- Stage only own hunks: the tree has unrelated uncommitted edits (README, docs, `app/CMakeLists.txt` repo rename, packaging). Use `git add -p` for `app/CMakeLists.txt`.
- Never commit `brag-output-*`, `BLOG_TOOL_MODE_DRAFT.md`, `BLUEPRINTS_LEARNING_GUIDE.md`, `.release-secrets/`.
- No hex in widget code/QSS: tokens in `theme.h` + `Theme::selfCheck()`. New C++ files go in `MAGNITE_SOURCES`.
- Build: `cmake --build build --target magnite-app_autogen -j 4` then `cmake --build build --target magnite-app -j 4`.
- 8 GB M1: no training/embedding with real models; training tests use `sshleifer/tiny-gpt2`, `MAGNITE_TRAIN_MICRO_BATCH=1`.
- No computer-use; UI inspection via `--screenshot` or offscreen fixtures; delete temporary drivers.
- **Units call (item 5):** all byte sizes in both panels use binary units labelled `KiB/MiB/GiB` (`QLocale::DataSizeIecFormat`), so an 8 GB Mac reads "8 GiB" and labels are correct.
- **Loss call (item 3):** the headline, table and run list all show the last logged step loss from `history` ("Latest loss" while running/queued, "Final loss" when finished). Backend `job.loss` at completion is the trainer's run-average; it is shown only as "Run average" in the run details.

## Review Focus

1. Registry lists the same GGUF repo twice (HF cache entry + local import of the same file): Training must show one entry. Test in Task 1.
2. A run with `total_steps == 0` (queued/failed before planning) must show "—", not 0% or a division by zero. Test in Task 3.
3. A training start with `base_model` given as a raw HF repo id of an embedding model (bypassing the registry) must still be refused when the backend can tell. Test in Task 1.
4. Per-file pull with a path containing `..`, an absolute path, or `mmproj` must be rejected with 400 before any download starts. Test in Task 24.
5. Hub search returning zero results with a task filter active: count reads "No chat models match …", Load more hidden. Test in Task 20.

---

## Tier 1

### Task 1 (item 1): Non-trainable models
**Files:** `backend/src/backend/models/trainability.py` (new), `models/schemas.py`, `models/registry.py` (`list_synced`), `training/jobs.py` (`_validate`), `app/src/panels/trainingpanel.cpp` (`refreshModels`), tests `backend/tests/test_trainability.py`, training fixture in `app/src/testing/uicheck.cpp`.
**Interfaces:** `trainability(record: ModelRecord) -> tuple[bool, str]` (reason empty when trainable). `ModelRecord` gains `trainable: bool = True`, `trainable_reason: str = ""`, filled in `list_synced`. Rules: GGUF-only folder or `.gguf` path → "GGUF files are for inference; training needs the original weights"; `ollama` source → existing message; architecture/config marks an encoder/embedding model (`*Model` without `ForCausalLM`/`LMHeadModel`, `sentence-transformers` in tags, `config_sentence_transformers.json` present, `BertModel`/`XLMRobertaModel`/`NewModel`) → "Embedding models cannot be fine-tuned as chat adapters".
- [ ] Tests: `test_gguf_record_not_trainable`, `test_embedding_record_not_trainable` (temp folder with `config.json` `{"architectures":["XLMRobertaModel"]}` + `config_sentence_transformers.json`), `test_causal_lm_trainable`, `test_start_refuses_embedding_model` and `test_start_refuses_gguf_model` (manager `_validate` raises `ValueError` containing the reason → route 400).
- [ ] Implement; `_validate` resolves registered ids through the registry and calls `trainability`; bare repo ids are checked via the local snapshot if cached.
- [ ] UI: non-trainable models are listed after a disabled separator-free section, disabled (`Qt::ItemIsEnabled` cleared) with the reason as tooltip and " — not trainable" suffix; duplicates removed by `id` and by resolved `path`. Fixture check: bge-m3/GGUF entries disabled, no duplicate labels.
- [ ] Commit `Block training on embedding and GGUF models`.

### Task 2 (item 2): Chat picker names
**Files:** `app/src/panels/chatpanel.cpp/.h`, `app/src/mainwindow.cpp` (toast), test in `uicheck.cpp` chat section.
**Interfaces:** `static QString ChatPanel::pickerLabel(const QJsonObject &model, const QHash<QString,int> &nameCounts)` — duplicate display names get `· <publisher>` (repo owner from `ref`), then `· <source>` if still equal. `QString ChatPanel::modelLabel(const QString &id) const` — label for an id, resolving a path/ref to its registry entry.
- [ ] Confirm repro: load from hub, read `loaded_model` from `/inference/status` (path vs id).
- [ ] `selectModelId` matches by id, then by `path`/`ref` of known models; never puts a raw path in the edit text (falls back to the folder's repo name). Toast uses `modelLabel`.
- [ ] Check: two repos with the same file name show different labels; selecting by snapshot path shows the display name. Commit.

### Task 3 (items 3, 4): Loss and progress
**Files:** `app/src/trainingformat.h` (new, header-only, add to `MAGNITE_SOURCES`), `trainingpanel.cpp` (`renderJob`, `refreshExperimentViews`), `trainingrunpanel.cpp`, test `app/src/testing/training_tests.cpp/.h` (new) run from `--ui-check`.
**Interfaces (namespace `TrainingFormat`):** `std::optional<double> latestLoss(const QJsonArray &history)`; `QString lossLabel(const QString &status)` → "Latest loss"/"Final loss"; `int progressPercent(int step, int total, double backendProgress, const QString &status)` → `step*100/total` when `total>0`, 100 for done, else rounded backend value; `QString epochText(double epoch, int epochs)` → one decimal under 10 (`"0.1 of 5 epochs"`, `"1 epoch"` for 1); `QString plural(int n, const QString &one, const QString &many = {})` reuse `countOf` from `textformat.h`.
- [ ] Tests: `latestLoss` of `[{loss:2},{eval_loss:1},{loss:1.5}]` == 1.5; `progressPercent(1,300,5,"cancelled") == 0`; `progressPercent(150,300,0,"running") == 50`; `epochText(0.016667,5) == "0.0 of 5 epochs"`; `epochText(1,1) == "1 of 1 epoch"`.
- [ ] Use everywhere (headline, run list, table, summary). Commit each item separately.

### Task 4 (item 5): One memory unit
**Files:** `app/src/textformat.h` (`formatBytes(qint64)` IEC), `widgets/modelcard.cpp` (`ModelCard::formatBytes` delegates), `trainingpanel.cpp` lines ~1448, 1730, 1951.
- [ ] Test `formatBytes(8LL<<30) == "8.00 GiB"`-style (exact string from QLocale, asserted), Training telemetry text uses it. Commit.

### Task 5 (items 6, 7): Card facts and quant labels
**Files:** `app/src/modelfacts.h` (new): `QString quantLabel(const QString &path)` regex `(?:UD-)?(I?Q\d(?:_[A-Z0-9]+)*|BF16|F16|F32)` case-insensitive, returns the full token including `IQ`, `UD-` kept consistently; `QString weightFact(const QJsonObject &model)` → for GGUF-only repos "Smallest GGUF" size when known else "—", otherwise FP16 estimate. `modelhubpanel.cpp`: card context — after details load, write `context_length` back into `m_models`/`m_metadata` so card and details agree; search side reads `gguf.context_length`.
- [ ] Tests in `modelhub_tests.cpp`: `quantLabel("x-IQ4_NL.gguf")=="IQ4_NL"`, `"x-UD-Q4_K_XL.gguf"=="UD-Q4_K_XL"`, `"x-Q4_K_M.gguf"=="Q4_K_M"`, `"x-BF16.gguf"=="BF16"`; fixture GGUF card shows no "FP16 weights"; card context equals details context after opening. Commit.

### Task 6 (item 8): Memory verdict everywhere
**Files:** `training/telemetry.py` (system branch adds `available_bytes`, `unified: bool`), `modelfacts.h`: `enum class Fit { Fits, Tight, TooLarge, Unknown }; Fit memoryFit(double needed, double available)` — Fits when `needed <= 0.75*available`, Tight up to `available`, TooLarge above. `modelhubpanel.cpp::updateEstimate` uses it for CUDA (VRAM), unified memory and CPU RAM; label "Fits in memory" / "Tight — close other apps" / "Too large for this device"; keeps "Estimate, not a guarantee".
- [ ] Backend test: system telemetry includes `available_bytes`. C++ test: `memoryFit` boundaries; fixture with SYSTEM telemetry shows a verdict. Commit.

**→ Stop after Task 6: Tier 1 summary to the user.**

## Tier 2 (Training)

### Task 7 (item 9): Stop next to the badge + in overflow menu; Observatory stop (inspect how Observatory is built first; reuse `onStop`).
### Task 8 (item 10): Baseline chooser — combo of other finished runs labelled `name · d MMM HH:mm · #id6`, default none ("Choose a baseline"), persisted per run.
### Task 9 (item 11): Default name `<base> 2`, `<base> 3`… (`TrainingFormat::uniqueRunName(QString base, QStringList existing)`); inline warning on duplicates.
### Task 10 (item 12): Validate dataset on dialog open; stale value cleared with an inline note.
### Task 11 (item 13): `TrainingFormat::memoryAdvice(batch, maxLength, rank, quantAvailable)` → advice list skipping settings already at minimum.
### Task 12 (item 14): Unify labels: "Validation holdout", "Max sequence length", "Import dataset…", "Configure and start" (no arrow).
### Task 13 (item 15): One empty state when no model/dataset chosen (no "Ready" badge, no summary).
### Task 14 (item 16): QLoRA disabled with reason from `/training/capabilities`; Full fine-tuning stays visibly unavailable.
### Task 15 (item 17): Throughput "steps/s" unit and final value; signed delta style via property `trend=good|bad` + tokens; "Try in Conversation" button emitting a load request with the adapter.
### Task 16 (item 18): Display model names (registry lookup, id in tooltip) in run list/summaries.
### Task 17 (item 19): Backend `GET /datasets/{id}/preview` → `{columns, rows[≤3]}`; dialog shows it after import.
### Task 18 (item 20): Model/dataset combos open on click anywhere (non-editable; typing via type-ahead search).
### Task 19 (item 21): One empty state before any run.

Each Tier 2 task: test in `training_tests.cpp` (pure helpers) or the training fixture in `uicheck.cpp` (`MAGNITE_TRAINING_DESIGN_CHECK` / main ui-check), backend unittest for Task 17, commit.

## Tier 3 (Model hub)

### Task 20 (items 22, 24): Server-side task filter (`/models/discover?task=`), default chat models, remembered in `QSettings("hub/task")`; count text "N chat models" / "N of M shown", plural via `countOf`, no footer repeat, no word "loaded". Backend test passes `pipeline_tag` through.
### Task 21 (item 23): `taskName()` used for filter labels.
### Task 22 (item 25): Default variant `Q4_K_M` if present, else smallest that `memoryFit` says fits, else smallest.
### Task 23 (item 26): One progress display + one Cancel; ETA hidden until ≥10 s of samples and two consecutive estimates within 25%.
### Task 24 (decided): Per-file GGUF download per the design note (`PullRequest.file`, worker `allow_patterns`, `meta["gguf_file"]`, `gguf_file()` preference, replace previous quant) + "Download this variant" button. Backend tests: allow_patterns passed, bad paths 400, resolution prefers recorded file, previous quant removed.
### Task 25 (item 27): Remove filler lines.
### Task 26 (item 28): Chip name (`sysctl -n machdep.cpu.brand_string`, Linux `/proc/cpuinfo` model name, Windows `platform.processor()`), plain wording ("Apple M1 · 8 GiB unified memory"; hide "Not reported" GPU rows).
### Task 27 (item 29): Compare dialog actions; 4th Compare disabled with tooltip reason; clear message on clear.
### Task 28 (decided): Native pickers — `AA_DontUseNativeDialogs` only for `offscreen`/`minimal` platforms; update `windowchrome_tests.cpp:132`.

## Final verification
`./build/magnite-app --theme-check`, backend unittests, `./build/magnite-app --ui-check`, `MAGNITE_MODELHUB_DESIGN_CHECK=1 ./build/magnite-app --ui-check`, `MAGNITE_SELFTEST_TRAINING=1` and `MAGNITE_SELFTEST_ADAPTER=1 ./build/magnite-app --selftest` (tiny-gpt2, micro batch 1). Final table + plain-language explanation.

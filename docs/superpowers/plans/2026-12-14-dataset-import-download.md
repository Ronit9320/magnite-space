# Dataset Import and Hub Dataset Download Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Download Hugging Face datasets like models, and make dataset import (preview, column mapping,
row cap, Parquet) a first-class step of the training run popup.

**Architecture:** The backend streams every source through one normalizer (auto-detect or explicit
mapping) into the existing JSONL dataset store; Hub datasets come from the Hub's auto-converted Parquet
shards for one config/split. The desktop adds one import dialog used by Training and the Model Hub, and
a small app-wide tracker for Hub dataset pulls.

**Tech Stack:** FastAPI, huggingface_hub, httpx, pyarrow (lazy, from `[ml]`); C++20/Qt6 Widgets.

**Spec:** `docs/superpowers/specs/2026-12-14-dataset-import-download-design.md`

## Global Constraints

- No `DATA_SCHEMA` change: the `datasets` table keeps its columns; Hub source string `hf:<repo>/<config>/<split>`.
- `pyarrow` is imported lazily; missing → HTTP 400/failure kind `missing_packages` with "Install the training packages to read Parquet datasets."
- Theme tokens only, no hex values; new C++ files go into `MAGNITE_SOURCES`.
- Regenerate `docs/development/CODEMAP.md` after routes/calls change (`tools/codemap.py`).
- Build with the two capped `-j 4` steps.

## Review Focus

- A Hub dataset whose viewer has no Parquet conversion (pending/failed) → clear "not available" error, not a crash. (Task 2 test `test_info_without_parquet`)
- Gated dataset without access → failure kind `access_required` with the dataset page URL. (Task 2 test `test_pull_gated`)
- Mapping names a column that does not exist → 400 naming the column. (Task 1 test `test_mapping_unknown_column`)
- Cancel mid-download leaves no temp files and no dataset record. (Task 2 test `test_cancel_cleans_up`)
- A UTF-8 BOM / non-UTF-8 file / empty file still gives today's messages. (existing `test_datasets.py` stays green)

---

### Task 1: Streaming ingestion, mapping, Parquet, inspect

**Files:** Modify `backend/src/backend/training/datasets.py`, `backend/src/backend/training/schemas.py`,
`backend/src/backend/routes/training.py`. Test: `backend/tests/test_dataset_mapping.py`.

**Interfaces — Produces:**
- `schemas.DatasetMapping(BaseModel)`: `kind: Literal["auto","prompt_response","text","messages"] = "auto"`, `prompt: str = ""`, `response: str = ""`, `system: str = ""`, `text: str = ""`, `messages: str = ""`.
- `DatasetIngestRequest` adds `mapping: DatasetMapping | None = None`, `max_rows: int | None = Field(None, ge=1, le=10_000_000)`; `format` accepts `parquet`.
- `DatasetRecord` adds `skipped: int = 0` (not persisted).
- `DatasetStore.ingest_path(path, name="", fmt="", mapping=None, max_rows=None) -> DatasetRecord`
- `DatasetStore.ingest_files(paths: list[str], name: str, fmt: str, source: str, mapping=None, max_rows=None) -> DatasetRecord`
- `DatasetStore.inspect(path, mapping=None, limit=3) -> dict` with keys `format, columns, detected (DatasetMapping dict), needs_mapping, rows (raw, shortened), samples (preview shape), error`.
- module functions `read_rows(path, fmt) -> Iterator[dict]`, `normalize_row(row, mapping, row_num) -> dict | None`, `detect_mapping(columns) -> DatasetMapping | None`, `preview_samples(samples) -> list[dict]` (shared with Task 2).
- `POST /datasets/inspect` body `{path, mapping?}`.
- `preview()` adds `warnings: list[str]`.

- [ ] Tests: `test_parquet_ingest` (pyarrow-written file, 3 rows → 3 chat rows), `test_mapping_prompt_response` (CSV `question,answer` with mapping → chat rows), `test_mapping_skips_empty` (one empty answer → rows 2, skipped 1), `test_mapping_unknown_column` (ValueError mentions column), `test_max_rows`, `test_sharegpt_auto` (`conversations` human/gpt → user/assistant), `test_json_array`, `test_inspect_needs_mapping` (CSV `q,a` → `needs_mapping` True, columns `["q","a"]`), `test_inspect_detects_alpaca`, `test_preview_warnings_duplicates`.
- [ ] Run, see them fail; implement; run full `backend/tests` green; commit.

### Task 2: Hub dataset search, info, preview and pull jobs

**Files:** Create `backend/src/backend/training/hubdatasets.py`; modify `routes/training.py`, `server.py` (shutdown of jobs if needed). Test: `backend/tests/test_hub_datasets.py` (httpx `MockTransport`, fake `list_datasets`).

**Interfaces — Produces:**
- `HubDatasets(store: DatasetStore, work_dir: str, client_factory=httpx.Client)`
- `.search(q, limit, offset) -> list[dict]` keys `repo, downloads, likes, gated, license, size_category, tasks`.
- `.info(repo) -> dict` `{repo, splits:[{config, split, rows, bytes}], gated}`; raises `HubDatasetError(kind, detail, url="")`.
- `.preview(repo, config, split, mapping) -> dict` same shape as `inspect`.
- `.pull(repo, config, split, mapping, max_rows, name) -> str` job id; `.status(job_id) -> dict` `{id, repo, config, split, state: queued|running|ingesting|done|failed|cancelled, bytes_done, bytes_total, rows_target, dataset (record dict when done), error, error_kind, error_url}`; `.cancel(job_id) -> dict`.
- Routes: `GET /datasets/hub/search?q&limit&offset`, `GET /datasets/hub/info?repo`, `GET /datasets/hub/preview?repo&config&split&kind&prompt&response&system&text&messages`, `POST /datasets/hub/pull`, `GET /datasets/hub/pull/{job_id}`, `POST /datasets/hub/pull/{job_id}/cancel`. Declared before `/{dataset_id}` routes.

- [ ] Tests: `test_info_lists_splits`, `test_info_without_parquet`, `test_preview_maps_rows`, `test_pull_downloads_and_ingests` (two shards, cap stops after the first), `test_pull_gated`, `test_cancel_cleans_up`, `test_routes_validate_repo`.
- [ ] Fail → implement → pass; regenerate codemap; commit.

### Task 3: Desktop dataset tracker and import dialog

**Files:** Create `app/src/dataset_downloads.{h,cpp}`, `app/src/panels/datasetimportdialog.{h,cpp}`; modify `app/CMakeLists.txt`, `app/resources/theme/console.qss` (object names only via existing tokens).

**Interfaces — Produces:**
- `DatasetDownloads(QObject)`: `setBackendClient`, `start(QJsonObject body)`, `cancel(QString job)`, `QList<QJsonObject> jobs() const`, signals `changed()`, `finished(QJsonObject dataset)`, `failed(QString repo, QString message)`.
- `DatasetImportDialog(QWidget *parent, BackendClient*, DatasetDownloads*)`: `openFile(QString path)`, `openHub(QString repo = {})`, `openPaste()`; signal `imported(QString datasetId)`.

- [ ] Build; ui-check exercises it in Task 5.

### Task 4: Run popup dataset card + Training wiring

**Files:** Modify `app/src/panels/trainingpanel.{h,cpp}`, `app/src/trainingformat.h`, `app/src/mainwindow.cpp`.
- Dataset card under the dataset field: summary (rows · kind · size), samples, warnings; buttons From file… / From Hugging Face… / Paste text…; drop a file → `openFile`. Main page "Import dataset…" opens the dialog. `imported(id)` → `refreshDatasets(id)`.

### Task 5: Model Hub Datasets view

**Files:** Modify `app/src/panels/modelhubpanel.{h,cpp}`, `app/src/mainwindow.cpp`.
- Models / Datasets switch in the header; Datasets page: search, result cards (Download… → dialog), active pulls with cancel, downloaded datasets with delete (`DELETE /datasets/{id}`).

### Task 6: Checks

- ui-check fixtures in `app/src/testing/uicheck.cpp` + a `dataset_tests.cpp` check (`MAGNITE_DATASET_CHECK=1`): dialog mapping preview, Hub search → pull → finished selects the dataset in the run popup, Datasets view renders.
- Codemap regenerate; backend tests; ruff; build; `--theme-check`; `--ui-check` (offscreen, and scale 2 for the new check).

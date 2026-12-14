# Dataset import and Hugging Face dataset download — design

## Intent

The dataset decides what a fine-tune learns, yet today it is the weakest step: datasets come only from a
local file picker, only a fixed set of column names is understood, Parquet (how most Hub datasets ship) is
not read, and the run popup shows a bare dropdown. Make getting good training data as easy as getting a
model: download datasets from Hugging Face like models, and make importing a first-class step of the run
popup with a preview, a column mapping and a row cap.

## Goals

- Search and download Hugging Face datasets (choose subset/config and split, cap the rows) with progress
  and cancel; the result lands in the same dataset list training uses.
- Local import of `.jsonl/.json/.csv/.txt/.parquet`, streamed rather than read whole into memory.
- A column mapping step whenever the columns don't match a known format (prompt / response / system,
  text, or a chat-messages column), with a live preview of what training will read.
- ShareGPT-style `conversations` (`from`/`value`, human/gpt) understood automatically.
- The run popup's dataset section becomes a dataset card: row count, kind, size, sample rows and
  warnings, with "From file…", "From Hugging Face…" and "Paste text…" sources and drag-and-drop.
- A Datasets view in the Model Hub to browse and download datasets and remove downloaded ones.

## Non-goals

- Dataset editing, merging, filtering beyond a row cap, or train/eval splitting.
- Hosted datasets other than Hugging Face. Streaming training directly from the Hub.
- A `DATA_SCHEMA` change: the datasets table stays as it is (source is a string such as
  `hf:org/name/config/split`).

## Anti-goals

- Silently training on the wrong column (today's CSV "first non-empty column" fallback is replaced by the
  mapping step).
- Pulling a multi-GB corpus by accident: the row cap is pre-filled and sizes are shown before download.

## Constraints

- Parquet needs `pyarrow`, which ships with the `[ml]` training packages (`datasets` depends on it); the
  backend imports it lazily and explains when it is missing. Training needs those packages anyway.
- `huggingface_hub` (base dependency) for search and the token; the Hub's dataset viewer API
  (`datasets-server.huggingface.co`: `/splits`, `/size`, `/parquet`, `/first-rows`) for configs, splits,
  row counts, the auto-converted Parquet files and preview rows. Gated datasets use the saved token.
- New routes are indexed in `docs/development/CODEMAP.md`; theme tokens only, no hex values.

## Approaches considered

1. **Use the `datasets` library (`load_dataset`)** — handles every format and script, but it is only in
   `[ml]`, caches large Arrow copies, cannot easily report byte progress or cancel, and runs remote code
   for script datasets. Rejected.
2. **Download repository files with `snapshot_download`** — reuses the model pull worker, but raw repos
   mix formats, folders and scripts; we would have to guess which files make a split. Rejected.
3. **Download the Hub's auto-converted Parquet shards for one config/split (chosen)** — every public
   dataset has them, each split is a clean list of files with sizes and row counts, shards can be
   fetched one at a time and stopped once the row cap is met, with byte progress and cancel.

## Design

### Backend

- `backend/training/datasets.py`: ingestion becomes streaming: readers yield raw rows (JSONL line by line,
  a JSON array, CSV via a file handle, Parquet in record batches, text paragraphs); a normalizer turns
  each into a sample using either auto-detection (existing shapes + ShareGPT) or an explicit mapping;
  samples are written to the temp file as they come; `max_rows` stops early. With an explicit mapping,
  rows whose mapped fields are empty are skipped and counted (`skipped` on the returned record) instead of
  failing the import; auto mode keeps today's strictness.
- `inspect(path, mapping)` reads the first rows of a local file: format, columns, the detected mapping,
  whether a mapping is needed, raw sample rows and the mapped samples (or the error the mapping gives).
- `preview` gains `warnings` (very long rows, duplicate rows, single-turn chat/text counts) over the
  first 2,000 rows.
- `backend/training/hubdatasets.py`: search (`HfApi.list_datasets`), info (configs/splits with rows and
  bytes), preview (columns, detected mapping, raw rows, mapped rows) and a pull job manager: a thread per
  job downloads the split's Parquet shards with `httpx` streaming (token from `huggingface_hub`), reports
  bytes and rows, stops after enough rows, then ingests through the store. Cancel stops at the next chunk
  and removes the temporary files. Failures carry a kind (`access_required`, `network`, `missing_packages`,
  `invalid`) and, for gated datasets, the page to request access.
- Routes (`/datasets` router): `POST /datasets/inspect`, `GET /datasets/hub/search`,
  `GET /datasets/hub/info`, `GET /datasets/hub/preview`, `POST /datasets/hub/pull`,
  `GET /datasets/hub/pull/{job_id}`, `POST /datasets/hub/pull/{job_id}/cancel`. `POST /datasets/ingest`
  accepts `mapping` and `max_rows`; formats include `parquet`.

### Desktop

- `DatasetDownloads` (app-wide, like `DownloadManager` but small): starts Hub dataset pulls, polls them,
  emits progress / finished / failed. Owned by the main window, shared by Training and the Model Hub.
- `DatasetImportDialog`: one dialog for both sources.
  - *File*: path, detected format, mapping controls, row cap, name, live preview.
  - *Hugging Face*: search box and result list (downloads, size category, licence, gated), then config
    and split choices with row counts and sizes, mapping, row cap (pre-filled 10,000 when the split is
    larger), name, live preview; Download starts a `DatasetDownloads` job and shows its progress in the
    dialog; closing the dialog leaves the download running.
  - Mapping controls: Format (Auto / Prompt and response / Plain text / Chat messages column) and the
    column choices that format needs; the preview below updates on every change.
- Run popup (`TrainingPanel::openRunDialog`): the dataset field gets a card under it with the summary
  line (rows · kind · size), up to two sample rows and warnings; source buttons From file… / From Hugging
  Face… / Paste text…; dropping a dataset file onto the popup opens the import dialog for it. The main
  Training page's "Import dataset…" button opens the same dialog.
- Model Hub: a Models / Datasets switch in the header. Datasets shows a search and result cards
  (Download… opens the dialog on that repository), active dataset downloads with cancel, and the
  downloaded datasets with delete.

## Left to the builder

Exact layout and copy within existing components and tokens; warning thresholds; the pre-filled row cap.

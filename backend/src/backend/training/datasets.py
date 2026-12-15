from __future__ import annotations

import csv
import io
import json
import os
import re
import sqlite3
import threading
import time
import uuid
from itertools import islice
from typing import Iterable, Iterator, Optional

from backend.database import connection, open_or_quarantine
from backend.textcheck import ensure_utf8
from backend.training.schemas import DatasetMapping, DatasetRecord

_SCHEMA = """
CREATE TABLE IF NOT EXISTS datasets (
    id         TEXT PRIMARY KEY,
    name       TEXT NOT NULL,
    format     TEXT NOT NULL,
    path       TEXT NOT NULL,
    rows       INTEGER NOT NULL DEFAULT 0,
    size_kb    REAL NOT NULL DEFAULT 0,
    source     TEXT NOT NULL DEFAULT '',
    created_at TEXT NOT NULL DEFAULT ''
);
"""

FORMATS = ("jsonl", "csv", "text", "parquet")
PARQUET_PACKAGES = "Install the training packages to read Parquet datasets."


class RowError(ValueError):
    """A row that cannot become a training sample, with its position in the appended rows."""
    def __init__(self, index: int, message: str):
        super().__init__(message)
        self.index = index


APPEND_LIMIT = 5000

# Preview warnings look at the first rows only, so they stay instant for large datasets.
WARNING_SCAN = 2000
LONG_ROW_CHARS = 8000     # ~2,000 tokens: longer rows are cut at the training sequence length
FEW_ROWS = 20


def _warnings(total: int, scanned: int, duplicates: int, long_rows: int, unanswered: int) -> list[str]:
    where = "" if scanned >= total else f" in the first {scanned:,}"
    notes = []
    if total < FEW_ROWS:
        notes.append(f"Only {total} row{'s' if total != 1 else ''}: training may barely change the model.")
    if duplicates:
        notes.append(f"{duplicates:,} duplicate row{'s' if duplicates != 1 else ''}{where}.")
    if long_rows:
        notes.append(f"{long_rows:,} very long row{'s' if long_rows != 1 else ''}{where}; "
                     "text past the sequence length is cut off.")
    if unanswered:
        notes.append(f"{unanswered:,} chat row{'s' if unanswered != 1 else ''}{where} with no assistant reply.")
    return notes


def _now() -> str:
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())


class DatasetStore:
    """Ingests JSONL/JSON/CSV/Parquet/plain-text datasets and normalizes them to JSONL."""

    def __init__(self, data_dir: str, db_path: str):
        self._data_dir = data_dir
        self._db_path = db_path
        os.makedirs(data_dir, exist_ok=True)
        self._lock = threading.RLock()
        self._users: dict[str, int] = {}
        self._init_db()

    def _init_db(self) -> None:
        with self._lock:
            open_or_quarantine(self._db_path, lambda conn: conn.execute(_SCHEMA),
                               hint="Dataset files on disk were not touched, but they are no longer listed.")

    def _conn(self):
        return connection(self._db_path)

    # ---- ingestion ------------------------------------------------------

    def ingest_path(self, path: str, name: str = "", fmt: str = "",
                    mapping: DatasetMapping | None = None, max_rows: int | None = None) -> DatasetRecord:
        path = os.path.abspath(path)
        if not os.path.isfile(path):
            raise ValueError(f"Dataset file not found: {path}")
        fmt = _check_format(fmt or _detect_format(path))
        return self._ingest(read_rows(path, fmt), fmt=fmt, mapping=mapping, max_rows=max_rows, source=path,
                            name=name or os.path.splitext(os.path.basename(path))[0])

    def ingest_files(self, paths: list[str], name: str, fmt: str, source: str,
                     mapping: DatasetMapping | None = None, max_rows: int | None = None) -> DatasetRecord:
        """One dataset from several files of one format, read in order (a split's Parquet shards)."""
        fmt = _check_format(fmt)
        return self._ingest(_chain_rows(paths, fmt), fmt=fmt, mapping=mapping, max_rows=max_rows,
                            source=source, name=name)

    def ingest_content(self, name: str, content: str, fmt: str = "text", source: str = "",
                       mapping: DatasetMapping | None = None, max_rows: int | None = None) -> DatasetRecord:
        content = content.removeprefix("﻿")
        ensure_utf8(content, "Dataset")
        fmt = _check_format(fmt.lower())
        if fmt == "parquet":
            raise ValueError("Parquet datasets must be imported from a file")
        return self._ingest(_rows_from_handle(io.StringIO(content), fmt), fmt=fmt, mapping=mapping,
                            max_rows=max_rows, source=source, name=name)

    def _ingest(self, rows: Iterable[tuple[int, object]], *, fmt: str, name: str, source: str,
                mapping: DatasetMapping | None, max_rows: int | None) -> DatasetRecord:
        dataset_id = uuid.uuid4().hex[:12]
        out_path = os.path.join(self._data_dir, f"{dataset_id}.jsonl")
        explicit = mapping is not None and mapping.kind != "auto"
        count = skipped = 0
        tmp_path = out_path + ".tmp"
        try:
            # Samples are written as they are read, so a large file never sits in memory whole.
            # Everything goes to a temporary file first: a bad row must not leave a half-written orphan.
            with open(tmp_path, "w", encoding="utf-8") as out:
                for row_num, obj in rows:
                    if max_rows and count >= max_rows:
                        break
                    sample = normalize_row(obj, mapping if fmt != "text" else None, row_num)
                    if sample is None:
                        if explicit:
                            skipped += 1
                            continue
                        raise ValueError(f"Row {row_num}: unsupported or empty training sample")
                    line = json.dumps(sample, ensure_ascii=False) + "\n"
                    ensure_utf8(line, "Dataset")
                    out.write(line)
                    count += 1
            if not count:
                raise ValueError("Dataset contains no usable samples")
            os.replace(tmp_path, out_path)
        finally:
            if os.path.exists(tmp_path):
                os.unlink(tmp_path)

        rec = DatasetRecord(
            id=dataset_id,
            name=name or f"dataset-{dataset_id[:6]}",
            format=fmt,
            path=out_path,
            rows=count,
            size_kb=round(os.path.getsize(out_path) / 1024.0, 1),
            source=source,
            created_at=_now(),
        )
        self._upsert(rec)
        return rec.model_copy(update={"skipped": skipped})

    def inspect(self, path: str, mapping: DatasetMapping | None = None, limit: int = 3) -> dict:
        """The first rows of a local file before it is imported: its format, columns, whether the
        known shapes cover it, and the samples a mapping (or auto-detection) would make."""
        path = os.path.abspath(path)
        if not os.path.isfile(path):
            raise ValueError(f"Dataset file not found: {path}")
        fmt = _detect_format(path)
        rows: list = []
        columns: list[str] = []
        error = ""
        try:
            rows = list(islice(read_rows(path, fmt), 20))
            columns = _parquet_columns(path) if fmt == "parquet" else _columns(path, fmt, rows)
        except ValueError as exc:
            error = str(exc)
        return describe_rows([obj for _, obj in rows], columns, fmt, mapping, limit, error)

    # ---- appending ------------------------------------------------------

    def append_rows(self, rows: list, *, dataset_id: str | None = None,
                    name: str | None = None) -> tuple[DatasetRecord, int]:
        """Add rows to a dataset, chosen by id or found by name (created when no dataset has that name).
        Each row is normalized like an uploaded JSONL line; one that fits no sample shape fails the call."""
        if not isinstance(rows, list) or not rows:
            raise RowError(0, "Provide at least one row")
        if len(rows) > APPEND_LIMIT:
            raise RowError(APPEND_LIMIT, f"Save at most {APPEND_LIMIT} rows at a time")
        samples = []
        for index, row in enumerate(rows):
            try:
                sample = _normalize_sample(row, index + 1)
            except ValueError as exc:
                raise RowError(index, str(exc)) from exc
            if sample is None:
                raise RowError(index, "Each row needs messages, instruction and output, prompt and response, "
                                      "prompt and completion, or text")
            samples.append(sample)
        payload = "".join(json.dumps(s, ensure_ascii=False) + "\n" for s in samples)
        ensure_utf8(payload, "Dataset")
        with self._lock:
            if dataset_id is not None:
                record = self.get(dataset_id)
                if record is None:
                    raise ValueError(f"Training dataset '{dataset_id}' does not exist")
            else:
                record = next((r for r in self.list() if r.name == name), None)
                if record is None:
                    return self.ingest_content(name, payload, fmt="jsonl", source="blueprint"), len(samples)
            if self._users.get(record.id):
                raise ValueError(f"'{record.name}' is being read by a run or a training job; "
                                 "save to it after that finishes")
            with open(record.path, "r", encoding="utf-8") as handle:
                existing = handle.read()
            if existing and not existing.endswith("\n"):
                existing += "\n"
            tmp_path = record.path + ".tmp"
            try:
                with open(tmp_path, "w", encoding="utf-8") as handle:
                    handle.write(existing + payload)
                os.replace(tmp_path, record.path)
            finally:
                if os.path.exists(tmp_path):
                    os.unlink(tmp_path)
            record = record.model_copy(update={
                "rows": record.rows + len(samples),
                "size_kb": round(os.path.getsize(record.path) / 1024.0, 1)})
            self._upsert(record)
            return record, len(samples)

    # ---- queries --------------------------------------------------------

    def get(self, dataset_id: str) -> Optional[DatasetRecord]:
        with self._lock, self._conn() as conn:
            row = conn.execute(
                "SELECT * FROM datasets WHERE id = ?", (dataset_id,)
            ).fetchone()
        return self._from_row(row) if row else None

    def preview(self, dataset_id: str, limit: int = 3) -> Optional[dict]:
        """What training will read: the samples' kind ("chat", "text" or "mixed"), the first
        rows (1-10, long text shortened), the total row count and warnings about the data.
        None for an unknown dataset."""
        rec = self.get(dataset_id)
        if rec is None:
            return None
        limit = max(1, min(int(limit), 10))
        kinds: set[str] = set()
        rows: list[dict] = []
        seen: set[int] = set()
        scanned = duplicates = long_rows = unanswered = 0
        with open(rec.path, encoding="utf-8") as f:
            for line in f:
                if scanned >= WARNING_SCAN:   # enough to judge; large files are not read through
                    break
                if not line.strip():
                    continue
                scanned += 1
                sample = json.loads(line)
                kinds.add("chat" if "messages" in sample else "text")
                if len(rows) < limit:
                    rows.append(preview_sample(sample))
                key = hash(line)
                duplicates += key in seen
                seen.add(key)
                long_rows += len(line) > LONG_ROW_CHARS
                if "messages" in sample:
                    unanswered += not any(m.get("role") == "assistant" and m.get("content", "").strip()
                                          for m in sample["messages"])
        kind = kinds.pop() if len(kinds) == 1 else "mixed"
        return {"kind": kind, "rows": rows, "total": rec.rows,
                "warnings": _warnings(rec.rows, scanned, duplicates, long_rows, unanswered)}

    def list(self) -> list[DatasetRecord]:
        with self._lock, self._conn() as conn:
            rows = conn.execute(
                "SELECT * FROM datasets ORDER BY created_at DESC"
            ).fetchall()
        return [self._from_row(r) for r in rows]

    def acquire(self, dataset_id: str) -> DatasetRecord:
        with self._lock:
            rec = self.get(dataset_id)
            if rec is None:
                raise ValueError(f"Unknown dataset '{dataset_id}'")
            self._users[dataset_id] = self._users.get(dataset_id, 0) + 1
            return rec

    def release(self, dataset_id: str) -> None:
        with self._lock:
            count = self._users.get(dataset_id, 0)
            if count <= 1:
                self._users.pop(dataset_id, None)
            else:
                self._users[dataset_id] = count - 1

    def delete(self, dataset_id: str) -> bool:
        with self._lock:
            if self._users.get(dataset_id):
                raise RuntimeError("Dataset is in use by a queued or running training job")
            rec = self.get(dataset_id)
            with self._conn() as conn:
                cur = conn.execute("DELETE FROM datasets WHERE id = ?", (dataset_id,))
            if cur.rowcount > 0 and rec and rec.path and os.path.isfile(rec.path):
                os.remove(rec.path)
            return cur.rowcount > 0

    # ---- internals ------------------------------------------------------

    def _upsert(self, rec: DatasetRecord) -> None:
        with self._lock, self._conn() as conn:
            conn.execute(
                """
                INSERT INTO datasets (id, name, format, path, rows, size_kb,
                                      source, created_at)
                VALUES (:id, :name, :format, :path, :rows, :size_kb,
                        :source, :created_at)
                ON CONFLICT(id) DO UPDATE SET
                    name=excluded.name, format=excluded.format, path=excluded.path,
                    rows=excluded.rows, size_kb=excluded.size_kb,
                    source=excluded.source, created_at=excluded.created_at
                """,
                {
                    "id": rec.id,
                    "name": rec.name,
                    "format": rec.format,
                    "path": rec.path,
                    "rows": rec.rows,
                    "size_kb": rec.size_kb,
                    "source": rec.source,
                    "created_at": rec.created_at,
                },
            )
            conn.commit()

    @staticmethod
    def _from_row(row: sqlite3.Row) -> DatasetRecord:
        return DatasetRecord(
            id=row["id"],
            name=row["name"],
            format=row["format"],
            path=row["path"],
            rows=row["rows"],
            size_kb=row["size_kb"],
            source=row["source"],
            created_at=row["created_at"],
        )



def _shorten(text: str, limit: int = 240) -> str:
    text = " ".join(text.split())
    return text if len(text) <= limit else text[:limit].rstrip() + "…"


def _detect_format(path: str) -> str:
    ext = os.path.splitext(path)[1].lower()
    if ext in (".jsonl", ".ndjson", ".json"):
        return "jsonl"
    if ext == ".csv":
        return "csv"
    if ext in (".parquet", ".pq"):
        return "parquet"
    return "text"


def _check_format(fmt: str) -> str:
    fmt = fmt.lower()
    if fmt == "json":
        fmt = "jsonl"
    if fmt not in FORMATS:
        raise ValueError(f"Unsupported dataset format '{fmt}'")
    return fmt


# ---- reading rows ----------------------------------------------------------
# Readers yield (row number, raw row) pairs; row numbers are what the person sees in their file
# (JSONL line, CSV line with the header as 1, Parquet/JSON-array position from 1).


def read_rows(path: str, fmt: str) -> Iterator[tuple[int, object]]:
    if fmt == "parquet":
        return _parquet_rows(path)
    return _file_rows(path, fmt)


def _file_rows(path: str, fmt: str) -> Iterator[tuple[int, object]]:
    try:
        with open(path, "r", encoding="utf-8-sig", newline="" if fmt == "csv" else None) as handle:
            yield from _rows_from_handle(handle, fmt)
    except UnicodeDecodeError as exc:
        raise ValueError("Dataset file must be UTF-8 encoded text "
                         "(JSONL/CSV/plain text)") from exc


def _chain_rows(paths: list[str], fmt: str) -> Iterator[tuple[int, object]]:
    offset = 0
    for path in paths:
        last = 0
        for row_num, obj in read_rows(path, fmt):
            last = row_num
            yield offset + row_num, obj
        offset += last


def _rows_from_handle(handle, fmt: str) -> Iterator[tuple[int, object]]:
    if fmt == "jsonl":
        head = handle.read(4096)
        handle.seek(0)
        if head.lstrip().startswith("["):
            yield from _json_array_rows(handle.read())
        else:
            yield from _jsonl_rows(handle)
    elif fmt == "csv":
        yield from _csv_rows(handle)
    else:
        for index, sample in enumerate(_normalize_text(handle.read()), 1):
            yield index, sample


def _jsonl_rows(handle) -> Iterator[tuple[int, object]]:
    # Lines end at "\n" only, as the trainer reads them: U+2028 and similar may appear raw inside strings.
    for i, line in enumerate(handle, 1):
        line = line.strip()
        if not line:
            continue
        try:
            yield i, json.loads(line)
        except json.JSONDecodeError as exc:
            raise ValueError(f"Row {i}: invalid JSON: {exc.msg}") from exc


def _json_array_rows(content: str) -> Iterator[tuple[int, object]]:
    try:
        data = json.loads(content)
    except json.JSONDecodeError as exc:
        raise ValueError(f"Invalid JSON: {exc.msg} (line {exc.lineno})") from exc
    if not isinstance(data, list):
        raise ValueError("A JSON dataset must be a list of rows or one JSON object per line")
    yield from enumerate(data, 1)


# Explicit per-field limit in characters; parser failures are user input errors.
CSV_FIELD_LIMIT = 128 * 1024
csv.field_size_limit(CSV_FIELD_LIMIT)


def _csv_rows(handle) -> Iterator[tuple[int, object]]:
    reader = csv.DictReader(handle, strict=True)
    try:
        if not reader.fieldnames:
            return
        for row_num, row in enumerate(reader, 2):
            if None in row or any(value is None for value in row.values()):
                raise ValueError(f"Row {row_num}: missing or extra CSV fields")
            yield row_num, row
    except csv.Error as exc:
        raise ValueError(f"Row {reader.line_num}: invalid CSV ({exc}); "
                         f"maximum field size is {CSV_FIELD_LIMIT} characters") from exc


def _pyarrow_parquet():
    try:
        import pyarrow.parquet as pq
    except ImportError as exc:
        raise ValueError(PARQUET_PACKAGES) from exc
    return pq


def _parquet_rows(path: str) -> Iterator[tuple[int, object]]:
    pq = _pyarrow_parquet()
    try:
        source = pq.ParquetFile(path)
    except Exception as exc:  # pyarrow raises its own error types for unreadable files
        raise ValueError(f"Not a readable Parquet file: {exc}") from exc
    row_num = 0
    for batch in source.iter_batches(batch_size=512):
        for row in batch.to_pylist():
            row_num += 1
            yield row_num, row


def _parquet_columns(path: str) -> list[str]:
    try:
        return list(_pyarrow_parquet().ParquetFile(path).schema_arrow.names)
    except ValueError:
        raise
    except Exception as exc:
        raise ValueError(f"Not a readable Parquet file: {exc}") from exc


def _columns(path: str, fmt: str, rows: list) -> list[str]:
    if fmt == "csv":
        with open(path, "r", encoding="utf-8-sig", newline="") as handle:
            return list(csv.DictReader(handle).fieldnames or [])
    return _row_columns([obj for _, obj in rows])


def _row_columns(rows: list) -> list[str]:
    columns: list[str] = []
    for obj in rows:
        if isinstance(obj, dict):
            columns += [key for key in obj if key not in columns]
    return columns


# ---- turning rows into samples -----------------------------------------------

_ROLES = {"system": "system", "user": "user", "human": "user", "assistant": "assistant",
          "gpt": "assistant", "bot": "assistant", "model": "assistant", "chatgpt": "assistant"}


def _chat(turns, row_num: int) -> list[dict]:
    """A chat from a list of {role, content} or ShareGPT {from, value} turns."""
    if not isinstance(turns, list) or not turns:
        raise ValueError(f"Row {row_num}: invalid chat messages")
    messages = []
    for turn in turns:
        if not isinstance(turn, dict):
            raise ValueError(f"Row {row_num}: invalid chat messages")
        role = turn.get("role", turn.get("from"))
        content = turn.get("content", turn.get("value"))
        role = _ROLES.get(role.lower()) if isinstance(role, str) else None
        if role is None or not isinstance(content, str):
            raise ValueError(f"Row {row_num}: invalid chat messages")
        messages.append({"role": role, "content": content})
    return messages


def _normalize_sample(obj: dict, row_num: int) -> Optional[dict]:
    if not isinstance(obj, dict):
        return None
    if "messages" in obj and isinstance(obj["messages"], list):
        if not obj["messages"] or any(not isinstance(m, dict) or m.get("role") not in
                ("system", "user", "assistant") or not isinstance(m.get("content"), str)
                for m in obj["messages"]):
            raise ValueError(f"Row {row_num}: invalid chat messages")
        return {"messages": obj["messages"]}
    if "conversations" in obj and isinstance(obj["conversations"], list):
        return {"messages": _chat(obj["conversations"], row_num)}
    if "instruction" in obj and "output" in obj:
        if not all(isinstance(obj.get(k, ""), str) for k in ("instruction", "input", "output")):
            raise ValueError(f"Row {row_num}: instruction fields must be strings")
        prompt = "\n".join(s for s in (obj["instruction"].strip(), obj.get("input", "").strip()) if s)
        if not prompt or not obj["output"].strip():
            raise ValueError(f"Row {row_num}: instruction and output are required")
        return {"messages": [{"role": "user", "content": prompt},
                             {"role": "assistant", "content": obj["output"]}]}
    if "text" in obj:
        if not isinstance(obj["text"], str):
            raise ValueError(f"Row {row_num}: text must be a string")
        return {"text": obj["text"]} if obj["text"].strip() else None
    if "prompt" in obj and "completion" in obj:
        if not all(isinstance(obj[k], str) for k in ("prompt", "completion")):
            raise ValueError(f"Row {row_num}: prompt and completion must be strings")
        text = f"{obj['prompt']}\n{obj['completion']}".strip()
        return {"text": text} if text else None
    if "prompt" in obj and "response" in obj:
        if not all(isinstance(obj[k], str) and obj[k].strip() for k in ("prompt", "response")):
            raise ValueError(f"Row {row_num}: prompt and response must be nonempty strings")
        return {"messages": [{"role": "user", "content": obj["prompt"]},
                             {"role": "assistant", "content": obj["response"]}]}
    for key in ("input", "instruction", "content"):
        if key in obj:
            if not isinstance(obj[key], str) or not obj[key].strip():
                raise ValueError(f"Row {row_num}: {key} must be a nonempty string")
            return {"text": obj[key]}
    return None


def _field(obj: dict, column: str, row_num: int) -> str:
    if column not in obj:
        raise ValueError(f"Row {row_num}: there is no column '{column}'")
    value = obj[column]
    if value is None:
        return ""
    if isinstance(value, str):
        return value
    if isinstance(value, (list, dict)):
        return json.dumps(value, ensure_ascii=False)
    return str(value)


def normalize_row(obj, mapping: DatasetMapping | None, row_num: int) -> Optional[dict]:
    """One training sample from one raw row. Auto mode recognises the known shapes and raises
    for a malformed one; an explicit mapping returns None for a row whose mapped fields are empty."""
    if mapping is None or mapping.kind == "auto":
        return _normalize_sample(obj, row_num)
    if not isinstance(obj, dict):
        raise ValueError(f"Row {row_num}: expected an object with columns")
    if mapping.kind == "text":
        if not mapping.text:
            raise ValueError("Choose the column that holds the text")
        text = _field(obj, mapping.text, row_num)
        return {"text": text} if text.strip() else None
    if mapping.kind == "messages":
        if not mapping.messages:
            raise ValueError("Choose the column that holds the chat")
        if mapping.messages not in obj:
            raise ValueError(f"Row {row_num}: there is no column '{mapping.messages}'")
        turns = obj[mapping.messages]
        return {"messages": _chat(turns, row_num)} if turns else None
    if not mapping.prompt or not mapping.response:
        raise ValueError("Choose the prompt and response columns")
    prompt = _field(obj, mapping.prompt, row_num)
    response = _field(obj, mapping.response, row_num)
    system = _field(obj, mapping.system, row_num) if mapping.system else ""
    if not prompt.strip() or not response.strip():
        return None
    messages = [{"role": "system", "content": system}] if system.strip() else []
    return {"messages": messages + [{"role": "user", "content": prompt},
                                    {"role": "assistant", "content": response}]}


def _normalize_jsonl(content: str) -> list[dict]:
    return _normalized(_rows_from_handle(io.StringIO(content), "jsonl"))


def _normalize_csv(content: str) -> list[dict]:
    return _normalized(_rows_from_handle(io.StringIO(content), "csv"))


def _normalized(rows: Iterable[tuple[int, object]]) -> list[dict]:
    samples = []
    for row_num, obj in rows:
        sample = _normalize_sample(obj, row_num)
        if sample is None:
            raise ValueError(f"Row {row_num}: unsupported or empty training sample")
        samples.append(sample)
    return samples


def _normalize_text(content: str) -> list[dict]:
    samples = []
    for para in content.replace("\r\n", "\n").split("\n\n"):
        para = " ".join(para.split())
        if not para:
            continue
        # Split overly long paragraphs into sentence-sized chunks.
        chunk = ""
        for sentence in _sentences(para):
            candidate = f"{chunk} {sentence}".strip()
            if len(candidate) > 900 and chunk:
                samples.append({"text": chunk})
                chunk = sentence
            else:
                chunk = candidate
        if chunk:
            samples.append({"text": chunk})
    return samples


def _sentences(paragraph: str) -> list[str]:
    return [s.strip() for s in re.split(r"(?<=[.!?])\s+", paragraph) if s.strip()]


# ---- describing rows before import ---------------------------------------------

_PROMPT_NAMES = ("prompt", "question", "query", "instruction", "input", "user", "q", "source", "context")
_RESPONSE_NAMES = ("response", "answer", "output", "completion", "assistant", "target", "a", "reply", "label")
_SYSTEM_NAMES = ("system", "system_prompt")
_CHAT_NAMES = ("messages", "conversations", "conversation", "chat", "dialog", "dialogue", "turns")


def column_format(columns: list[str]) -> str:
    """What a dataset trains as, judged from its column names alone: "chat" (a list of messages),
    "instruction" (a prompt column and a reply column), "text" (one text column) or "other";
    empty when the columns are not known."""
    if not columns:
        return ""
    lower = {c.lower() for c in columns}
    if lower & set(_CHAT_NAMES):
        return "chat"
    prompts, replies = lower & set(_PROMPT_NAMES), lower & set(_RESPONSE_NAMES)
    if prompts and replies and (len(prompts | replies) > 1):
        return "instruction"
    if lower & {"text", "content", "document", "story", "article", "body"}:
        return "text"
    return "other"


def suggest_mapping(columns: list[str], rows: list) -> DatasetMapping:
    """A best guess for a file whose columns are not a known shape, to pre-fill the mapping form."""
    lower = {c.lower(): c for c in columns}
    pick = lambda names: next((lower[n] for n in names if n in lower), "")  # noqa: E731
    chat = pick(_CHAT_NAMES)
    if not chat:
        chat = next((c for c in columns if rows and isinstance(rows[0], dict)
                     and isinstance(rows[0].get(c), list) and rows[0][c] and isinstance(rows[0][c][0], dict)), "")
    if chat:
        return DatasetMapping(kind="messages", messages=chat)
    prompt, response = pick(_PROMPT_NAMES), pick(_RESPONSE_NAMES)
    if prompt and response and prompt != response:
        return DatasetMapping(kind="prompt_response", prompt=prompt, response=response, system=pick(_SYSTEM_NAMES))
    text_columns = [c for c in columns if rows and isinstance(rows[0], dict) and isinstance(rows[0].get(c), str)]
    longest = max(text_columns, key=lambda c: len(rows[0][c]), default=columns[0] if columns else "")
    return DatasetMapping(kind="text", text=longest)


def preview_sample(sample: dict) -> dict:
    if "messages" in sample:
        return {"messages": [{"role": m["role"], "content": _shorten(m["content"])} for m in sample["messages"]]}
    return {"text": _shorten(sample.get("text", ""))}


def _raw_preview(obj) -> object:
    if not isinstance(obj, dict):
        return _shorten(json.dumps(obj, ensure_ascii=False), 160)
    return {key: _shorten(value if isinstance(value, str) else json.dumps(value, ensure_ascii=False, default=str), 160)
            for key, value in obj.items()}


def describe_rows(rows: list, columns: list[str], fmt: str, mapping: DatasetMapping | None,
                  limit: int = 3, error: str = "") -> dict:
    """What the import form shows for the first rows of a file or a Hub split."""
    detected: DatasetMapping | None = DatasetMapping(kind="auto")
    if fmt != "text" and rows:
        try:
            if any(_normalize_sample(obj, i) is None for i, obj in enumerate(rows[:5], 1)):
                detected = None
        except ValueError:
            detected = None
    suggested = detected or suggest_mapping(columns, rows)
    use = mapping or detected
    samples: list[dict] = []
    skipped = 0
    if use is not None and not error:
        try:
            for index, obj in enumerate(rows, 1):
                sample = normalize_row(obj, use if fmt != "text" else None, index)
                if sample is None:
                    skipped += 1
                elif len(samples) < limit:
                    samples.append(preview_sample(sample))
        except ValueError as exc:
            error = str(exc)
    return {
        "format": fmt,
        "columns": columns,
        "detected": detected.model_dump() if detected else None,
        "suggested": suggested.model_dump(),
        "needs_mapping": detected is None,
        "rows": [_raw_preview(obj) for obj in rows[:limit]],
        "samples": samples,
        "skipped": skipped,
        "error": error,
    }

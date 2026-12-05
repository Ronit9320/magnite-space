from __future__ import annotations

import csv
import io
import json
import os
import sqlite3

from backend.database import connection, open_or_quarantine
from backend.textcheck import ensure_utf8
import threading
import time
import uuid
from typing import Optional

from backend.training.schemas import DatasetRecord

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


class RowError(ValueError):
    """A row that cannot become a training sample, with its position in the appended rows."""
    def __init__(self, index: int, message: str):
        super().__init__(message)
        self.index = index


APPEND_LIMIT = 5000


def _now() -> str:
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())


class DatasetStore:
    """Ingests JSONL/CSV/plain-text datasets and normalizes them to JSONL."""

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

    def ingest_path(self, path: str, name: str = "", fmt: str = "") -> DatasetRecord:
        path = os.path.abspath(path)
        if not os.path.isfile(path):
            raise ValueError(f"Dataset file not found: {path}")
        fmt = fmt or _detect_format(path)
        try:
            with open(path, "r", encoding="utf-8-sig") as f:
                content = f.read()
        except UnicodeDecodeError as exc:
            raise ValueError("Dataset file must be UTF-8 encoded text "
                             "(JSONL/CSV/plain text)") from exc
        return self.ingest_content(name=name or os.path.splitext(os.path.basename(path))[0],
                                   content=content, fmt=fmt, source=path)

    def ingest_content(self, name: str, content: str, fmt: str = "text",
                       source: str = "") -> DatasetRecord:
        content = content.removeprefix("\ufeff")
        ensure_utf8(content, "Dataset")
        fmt = fmt.lower()
        if fmt not in ("jsonl", "csv", "text"):
            raise ValueError(f"Unsupported dataset format '{fmt}'")

        # Normalize to a list of {"text": ...} / {"messages": [...]} dicts.
        if fmt == "jsonl":
            samples = _normalize_jsonl(content)
        elif fmt == "csv":
            samples = _normalize_csv(content)
        else:
            samples = _normalize_text(content)

        if not samples:
            raise ValueError("Dataset contains no usable samples")

        dataset_id = uuid.uuid4().hex[:12]
        out_path = os.path.join(self._data_dir, f"{dataset_id}.jsonl")
        # Encode everything before creating a file: a JSON \\ud800 escape inside a JSONL sample only
        # becomes a lone surrogate after parsing, and must not leave a half-written orphan behind.
        payload = "".join(json.dumps(s, ensure_ascii=False) + "\n" for s in samples)
        ensure_utf8(payload, "Dataset")
        tmp_path = out_path + ".tmp"
        try:
            with open(tmp_path, "w", encoding="utf-8") as f:
                f.write(payload)
            os.replace(tmp_path, out_path)
        finally:
            if os.path.exists(tmp_path):
                os.unlink(tmp_path)

        rec = DatasetRecord(
            id=dataset_id,
            name=name or f"dataset-{dataset_id[:6]}",
            format=fmt,
            path=out_path,
            rows=len(samples),
            size_kb=round(os.path.getsize(out_path) / 1024.0, 1),
            source=source,
            created_at=_now(),
        )
        self._upsert(rec)
        return rec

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
        rows (1-10, long text shortened) and the total row count. None for an unknown dataset."""
        rec = self.get(dataset_id)
        if rec is None:
            return None
        limit = max(1, min(int(limit), 10))
        kinds: set[str] = set()
        rows: list[dict] = []
        with open(rec.path, encoding="utf-8") as f:
            for index, line in enumerate(f):
                if index >= 200:   # enough to tell the kind; large files are not read through
                    break
                if not line.strip():
                    continue
                sample = json.loads(line)
                kinds.add("chat" if "messages" in sample else "text")
                if len(rows) < limit:
                    rows.append({"messages": [{"role": m["role"], "content": _shorten(m["content"])}
                                              for m in sample["messages"]]}
                                if "messages" in sample else {"text": _shorten(sample.get("text", ""))})
        kind = kinds.pop() if len(kinds) == 1 else "mixed"
        return {"kind": kind, "rows": rows, "total": rec.rows}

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
    return "text"


def _normalize_sample(obj: dict, row_num: int) -> Optional[dict]:
    if not isinstance(obj, dict):
        return None
    if "messages" in obj and isinstance(obj["messages"], list):
        if not obj["messages"] or any(not isinstance(m, dict) or m.get("role") not in
                ("system", "user", "assistant") or not isinstance(m.get("content"), str)
                for m in obj["messages"]):
            raise ValueError(f"Row {row_num}: invalid chat messages")
        return {"messages": obj["messages"]}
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


def _normalize_jsonl(content: str) -> list[dict]:
    samples = []
    # Lines end at "\n" only, as the trainer reads them: U+2028 and similar may appear raw inside strings.
    for i, line in enumerate(content.split("\n"), 1):
        line = line.strip()
        if not line:
            continue
        try:
            obj = json.loads(line)
        except json.JSONDecodeError as exc:
            raise ValueError(f"Row {i}: invalid JSON: {exc.msg}") from exc
        s = _normalize_sample(obj, i)
        if s is not None:
            samples.append(s)
        else:
            raise ValueError(f"Row {i}: unsupported or empty training sample")
    return samples


# Explicit per-field limit in characters; parser failures are user input errors.
CSV_FIELD_LIMIT = 128 * 1024
csv.field_size_limit(CSV_FIELD_LIMIT)


def _normalize_csv(content: str) -> list[dict]:
    samples = []
    reader = csv.DictReader(io.StringIO(content), strict=True)
    try:
        cols = reader.fieldnames
        if not cols:
            return samples
        for row_num, row in enumerate(reader, 2):
            if None in row or any(value is None for value in row.values()):
                raise ValueError(f"Row {row_num}: missing or extra CSV fields")
            if any(key in cols for key in ("text", "instruction", "prompt", "content", "input")):
                sample = _normalize_sample(row, row_num)
            else:
                text = next((row[c] for c in cols if row[c].strip()), "")
                sample = {"text": text} if text else None
            if sample is None:
                raise ValueError(f"Row {row_num}: unsupported or empty training sample")
            samples.append(sample)
    except csv.Error as exc:
        raise ValueError(f"Row {reader.line_num}: invalid CSV ({exc}); maximum field size is {CSV_FIELD_LIMIT} characters") from exc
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
    import re

    return [s.strip() for s in re.split(r"(?<=[.!?])\s+", paragraph) if s.strip()]

"""Hugging Face datasets: search, splits, preview and download for training.

A download takes one config/split as the Hub's auto-converted Parquet shards (every dataset the
Hub's dataset viewer can read has them under ``refs/convert/parquet``), fetched one at a time and
stopped once the row cap is met, then imported through the DatasetStore like a local file. The
dataset viewer API (``datasets-server.huggingface.co``) lists splits, sizes, shards and first rows;
the saved Hugging Face token is sent so gated datasets work once access is granted.
"""
from __future__ import annotations

import importlib.util
import os
import re
import shutil
import threading
import time
import uuid
from concurrent.futures import ThreadPoolExecutor
from typing import Callable, Optional

import httpx

from backend.training import cardtext
from backend.training.datasets import PARQUET_PACKAGES, DatasetStore, column_format, describe_rows
from backend.training.schemas import DatasetMapping

VIEWER = "https://datasets-server.huggingface.co"
HUB = "https://huggingface.co"
DONE_STATES = ("done", "failed", "cancelled")
SEARCH_FIELDS = ["author", "cardData", "description", "downloads", "gated", "lastModified", "likes", "tags"]
# The suggestions shown before a search leave out web-scale pre-training corpora: they are far
# larger than anything a local fine-tune uses. A search still finds them.
PRETRAINING_SIZES = {"100M<n<1B", "1B<n<10B", "10B<n<100B", "100B<n<1T", "n>1T"}
EXAMPLE_ROWS = 5
README_LIMIT = 40_000
PREVIEW_ROWS = 8
DETAIL_TTL = 600.0   # seconds a dataset page is served from memory
KEEP_FINISHED = 50


class HubDatasetError(Exception):
    """kind: access_required | not_found | not_available | network | missing_packages | invalid."""

    def __init__(self, kind: str, detail: str, url: str = ""):
        super().__init__(detail)
        self.kind = kind
        self.detail = detail
        self.url = url

    @property
    def status(self) -> int:
        return {"access_required": 403, "not_found": 404, "network": 502,
                "not_available": 409}.get(self.kind, 400)


class _Cancelled(Exception):
    pass


def _page(repo: str) -> str:
    return f"{HUB}/datasets/{repo}"


def _token() -> Optional[str]:
    try:
        from huggingface_hub import get_token
        return get_token()
    except Exception:  # an unreadable token file must not break anonymous use
        return None


def _tag(tags: list[str], prefix: str) -> str:
    return next((t[len(prefix):] for t in tags if t.startswith(prefix)), "")


def _iso(value) -> str:
    if value is None:
        return ""
    return value.isoformat() if hasattr(value, "isoformat") else str(value)


def _card(info) -> dict:
    card = getattr(info, "card_data", None) or getattr(info, "cardData", None)
    if card is None:
        return {}
    if hasattr(card, "to_dict"):
        card = card.to_dict()
    return card if isinstance(card, dict) else {}


_HEADINGS = re.compile(r"^(?:(?:Dataset Card for|Dataset Summary|Dataset Description|Dataset Details|Summary|"
                       r"Description|Overview)\b\s*)+", re.IGNORECASE)


def _summary(text: str, title: str) -> str:
    """The card's opening sentences as one short paragraph, without its leading headings."""
    text = " ".join((text or "").split())
    for _ in range(4):
        before = text
        if title and text.lower().startswith(f"dataset card for {title.lower()}"):
            text = text[len("dataset card for ") + len(title):].lstrip()
        text = _HEADINGS.sub("", text).lstrip(" :-")
        if text == before:
            break
    return text if len(text) <= 320 else text[:320].rsplit(" ", 1)[0] + "…"


def _type_name(kind) -> str:
    if isinstance(kind, list):
        return "list"
    if not isinstance(kind, dict):
        return "unknown"
    name = kind.get("_type", "")
    if name == "Value":
        return kind.get("dtype", "value")
    if name in ("Sequence", "List", "LargeList"):
        return "list"
    if name == "ClassLabel":
        return "label"
    if name:
        return name.lower()
    return "struct"


def _number(value) -> int:
    try:
        return max(0, int(value or 0))
    except (TypeError, ValueError):
        return 0


def _card_numbers(card: dict) -> dict:
    """Exact counts from the card's own dataset_info, when the publisher wrote one: the train
    split's rows (or every split's), the download size and the column names of the default
    subset (or the first)."""
    info = card.get("dataset_info")
    configs = [c for c in (info if isinstance(info, list) else [info]) if isinstance(c, dict)]
    # Several subsets with none marked default (one per language, say): no one subset's numbers
    # stand for the dataset, so the card shows the Hub's size band instead.
    marked = {c.get("config_name") for c in card.get("configs") or [] if isinstance(c, dict) and c.get("default")}
    chosen = next((c for c in configs if c.get("config_name", "default") in marked | {"default"}),
                  configs[0] if len(configs) == 1 else {})
    splits = [s for s in chosen.get("splits") or [] if isinstance(s, dict)]
    train = next((s for s in splits if s.get("name") == "train"), None)
    rows = _number(train.get("num_examples")) if train else sum(_number(s.get("num_examples")) for s in splits)
    def names(config: dict) -> tuple:
        features = config.get("features")
        if isinstance(features, list):
            return tuple(f["name"] for f in features if isinstance(f, dict) and isinstance(f.get("name"), str))
        return tuple(n for n in features if isinstance(n, str)) if isinstance(features, dict) else ()
    # The format holds for the dataset when its subsets share their columns.
    columns = {names(c) for c in configs}
    shared = list(next(iter(columns))) if len(columns) == 1 else list(names(chosen)) if chosen else []
    return {"row_count": rows, "row_count_split": ("train" if train else "all") if rows else "",
            "download_bytes": _number(chosen.get("download_size")), "format": column_format(shared),
            "subsets": len(configs)}


def _strings(value) -> list[str]:
    if isinstance(value, str):
        return [value] if value else []
    return [v for v in value if isinstance(v, str) and v] if isinstance(value, list) else []


def _describe(info) -> dict:
    tags = list(getattr(info, "tags", None) or [])
    card = _card(info)
    repo = info.id
    pretty = cardtext.strip_emoji(card.get("pretty_name")) if isinstance(card.get("pretty_name"), str) else ""
    if pretty == repo:
        pretty = ""
    result = {
        "repo": repo,
        "author": getattr(info, "author", None) or repo.split("/")[0],
        "pretty_name": pretty,
        "summary": cardtext.summary(getattr(info, "description", None) or "", pretty, repo),
        "downloads": getattr(info, "downloads", 0) or 0,
        "likes": getattr(info, "likes", 0) or 0,
        "gated": bool(getattr(info, "gated", False)),
        "license": _tag(tags, "license:"),
        "size_category": _tag(tags, "size_categories:"),
        "tasks": [t[len("task_categories:"):] for t in tags if t.startswith("task_categories:")],
        "languages": [t[len("language:"):] for t in tags if t.startswith("language:")],
        "modalities": [t[len("modality:"):] for t in tags if t.startswith("modality:")],
        "formats": [t[len("format:"):] for t in tags if t.startswith("format:")],
        "papers": [t[len("arxiv:"):] for t in tags if t.startswith("arxiv:")][:3],
        "annotations": _strings(card.get("annotations_creators")),
        "sources": [s for s in _strings(card.get("source_datasets")) if s != "original"][:4],
        "original": "original" in _strings(card.get("source_datasets")),
        "last_modified": _iso(getattr(info, "last_modified", None)),
    }
    result.update(_card_numbers(card))
    return result


def default_name(repo: str, config: str, split: str) -> str:
    name = repo.rsplit("/", 1)[-1]
    if config and config != "default":
        name += f"-{config}"
    if split and split != "train":
        name += f"-{split}"
    return name


class HubDatasets:
    def __init__(self, store: DatasetStore, work_dir: str,
                 client_factory: Optional[Callable[[], httpx.Client]] = None,
                 api_factory: Optional[Callable[[], object]] = None):
        self._store = store
        self._work_dir = work_dir
        self._client_factory = client_factory
        self._api_factory = api_factory
        self._jobs: dict[str, dict] = {}
        self._details: dict[str, tuple[float, dict]] = {}
        self._cancel: dict[str, threading.Event] = {}
        self._lock = threading.Lock()

    # ---- Hub reads ----------------------------------------------------------

    def _client(self) -> httpx.Client:
        if self._client_factory is not None:
            return self._client_factory()
        return httpx.Client(timeout=httpx.Timeout(30.0, read=60.0), follow_redirects=True)

    def _headers(self) -> dict:
        token = _token()
        return {"Authorization": f"Bearer {token}"} if token else {}

    def _viewer(self, path: str, repo: str, **params) -> dict:
        try:
            with self._client() as client:
                response = client.get(VIEWER + path, params={"dataset": repo, **params}, headers=self._headers())
        except httpx.HTTPError as exc:
            raise HubDatasetError("network", f"Could not reach Hugging Face: {exc}") from exc
        if response.status_code in (401, 403):
            raise HubDatasetError("access_required",
                                  f"'{repo}' was not found, or it is gated or private. If it exists, request "
                                  "access on its page and sign in to Hugging Face in Settings.", _page(repo))
        if response.status_code == 404:
            raise HubDatasetError("not_found", f"No dataset '{repo}' on Hugging Face.", _page(repo))
        try:
            data = response.json()
        except ValueError:
            data = {}
        if response.status_code >= 400:
            message = data.get("error", "") if isinstance(data, dict) else ""
            kind = "network" if response.status_code >= 500 and not message else "not_available"
            raise HubDatasetError(kind, f"Hugging Face cannot serve this dataset for download: "
                                        f"{message or f'HTTP {response.status_code}'}", _page(repo))
        return data if isinstance(data, dict) else {}

    def _api(self):
        return self._api_factory() if self._api_factory else __import__("huggingface_hub").HfApi()

    def search(self, q: str, limit: int = 20, offset: int = 0) -> list[dict]:
        kwargs = {"search": q} if q else {"filter": "task_categories:text-generation"}
        fetch = offset + limit if q else (offset + limit) * 3 + 24   # room for the corpora left out
        try:
            found = [_describe(info) for info in self._api().list_datasets(sort="downloads", limit=fetch,
                                                                            expand=SEARCH_FIELDS, **kwargs)]
        except (httpx.HTTPError, OSError) as exc:
            raise HubDatasetError("network", f"Could not reach the Hugging Face Hub: {exc}") from exc
        if not q:
            found = [d for d in found if d["size_category"] not in PRETRAINING_SIZES]
        return found[offset:offset + limit]

    def detail(self, repo: str) -> dict:
        """Everything the dataset page shows: the card's facts and text, splits with sizes, the
        columns with their types, the first rows and how they would map onto training samples.
        Kept for a few minutes, so opening a page again is instant."""
        with self._lock:
            cached = self._details.get(repo)
            if cached and time.monotonic() - cached[0] < DETAIL_TTL:
                return cached[1]
        result = self._detail(repo)
        with self._lock:
            self._details[repo] = (time.monotonic(), result)
        return result

    def _detail(self, repo: str) -> dict:
        # The card, its text and the split list are independent: fetch them together.
        with ThreadPoolExecutor(max_workers=3, thread_name_prefix="dataset-detail") as pool:
            info_call = pool.submit(self._api().dataset_info, repo)
            readme_call = pool.submit(self._readme, repo)
            splits_call = pool.submit(self.info, repo)
            try:
                info = info_call.result()
            except (httpx.HTTPError, OSError) as exc:
                status = getattr(getattr(exc, "response", None), "status_code", None)
                if status in (401, 403):
                    raise HubDatasetError("access_required", f"'{repo}' is private or gated.", _page(repo)) from exc
                if status == 404:
                    raise HubDatasetError("not_found", f"No dataset '{repo}' on Hugging Face.", _page(repo)) from exc
                raise HubDatasetError("network", f"Could not reach the Hugging Face Hub: {exc}") from exc
            result = _describe(info)
            readme = readme_call.result()
            result.update(cardtext.sections(readme))
            result.update({"page": _page(repo), "readme": cardtext.readable_readme(readme),
                           "file_count": len(getattr(info, "siblings", None) or []),
                           "storage_bytes": getattr(info, "used_storage", None) or 0,
                           "created": _iso(getattr(info, "created_at", None)),
                           "splits": [], "columns": [], "rows": [], "examples": [], "viewer_error": ""})
            try:
                result["splits"] = splits_call.result()["splits"]
            except HubDatasetError as exc:
                result["viewer_error"] = exc.detail
                return result
        first = next((s for s in result["splits"] if s["split"] == "train"), result["splits"][0])
        result["preview_split"] = {"config": first["config"], "split": first["split"]}
        # The viewer's counts are exact: they replace the card's own for the split the page previews.
        if first["rows"]:
            result.update(row_count=first["rows"], row_count_split=first["split"],
                          download_bytes=first["bytes"] or result["download_bytes"])
        result["subsets"] = len({s["config"] for s in result["splits"]})
        try:
            data = self._viewer("/first-rows", repo, config=first["config"], split=first["split"])
        except HubDatasetError as exc:
            result["viewer_error"] = exc.detail
            return result
        features = [f for f in data.get("features", []) if f.get("name")]
        result["columns"] = [{"name": f["name"], "type": _type_name(f.get("type"))} for f in features]
        rows = [r.get("row", {}) for r in data.get("rows", [])[:20]]
        described = describe_rows(rows, [f["name"] for f in features], "parquet", None, limit=PREVIEW_ROWS)
        result["rows"] = described["rows"]
        result["samples"] = described["samples"][:3]
        for key in ("detected", "suggested", "needs_mapping"):
            result[key] = described[key]
        if described["needs_mapping"] and not result["samples"]:   # show what the suggested columns make
            suggested = DatasetMapping(**described["suggested"])
            result["samples"] = describe_rows(rows, [f["name"] for f in features], "parquet", suggested,
                                              limit=PREVIEW_ROWS)["samples"][:3]
        result["format"] = column_format([f["name"] for f in features]) or result["format"]
        result["examples"] = cardtext.example_rows(rows, [f["name"] for f in features], limit=EXAMPLE_ROWS)
        return result

    def _readme(self, repo: str) -> str:
        """The dataset card's Markdown without its YAML header, shortened; empty when unavailable."""
        try:
            with self._client() as client:
                response = client.get(f"{HUB}/datasets/{repo}/raw/main/README.md", headers=self._headers())
        except httpx.HTTPError:
            return ""
        if response.status_code != 200:
            return ""
        text = response.text
        if text.startswith("---"):
            end = text.find("\n---", 3)
            text = text[end + 4:] if end >= 0 else text
        text = text.strip()
        return text if len(text) <= README_LIMIT else text[:README_LIMIT].rstrip() + "\n\n…"

    def info(self, repo: str) -> dict:
        """The repo's configs and splits with row counts and download sizes."""
        size = self._viewer("/size", repo)
        splits = [{"config": s.get("config", ""), "split": s.get("split", ""),
                   "rows": s.get("num_rows") or 0, "bytes": s.get("num_bytes_parquet_files") or 0}
                  for s in (size.get("size") or {}).get("splits", [])]
        if not splits:
            listed = self._viewer("/splits", repo)
            splits = [{"config": s.get("config", ""), "split": s.get("split", ""), "rows": 0, "bytes": 0}
                      for s in listed.get("splits", [])]
        if not splits:
            raise HubDatasetError("not_available", "Hugging Face has not prepared this dataset for download "
                                                   "(its dataset viewer has no splits). Try again later or "
                                                   "download its files yourself and import them.", _page(repo))
        return {"repo": repo, "splits": splits, "page": _page(repo)}

    def preview(self, repo: str, config: str, split: str, mapping: DatasetMapping | None = None) -> dict:
        data = self._viewer("/first-rows", repo, config=config, split=split)
        columns = [f.get("name", "") for f in data.get("features", []) if f.get("name")]
        rows = [r.get("row", {}) for r in data.get("rows", [])[:20]]
        return describe_rows(rows, columns, "parquet", mapping)

    def _shards(self, repo: str, config: str, split: str) -> list[dict]:
        data = self._viewer("/parquet", repo, config=config)
        files = [f for f in data.get("parquet_files", []) if f.get("config") == config and f.get("split") == split]
        if not files:
            raise HubDatasetError("not_available", f"Hugging Face has no download files for {config}/{split} "
                                                   "of this dataset yet.", _page(repo))
        return sorted(files, key=lambda f: f.get("url", ""))

    # ---- downloads ----------------------------------------------------------

    def pull(self, repo: str, config: str, split: str, mapping: DatasetMapping | None = None,
             max_rows: int | None = None, name: str = "") -> str:
        if importlib.util.find_spec("pyarrow") is None:
            raise HubDatasetError("missing_packages", PARQUET_PACKAGES)
        job_id = uuid.uuid4().hex[:12]
        job = {"id": job_id, "repo": repo, "config": config, "split": split,
               "name": name.strip() or default_name(repo, config, split), "state": "queued",
               "bytes_done": 0, "bytes_total": 0, "rows_target": max_rows or 0, "rows_done": 0,
               "message": "Waiting to start", "dataset": None, "error": "", "error_kind": "", "error_url": "",
               "started": time.time(), "finished": None}
        with self._lock:
            finished = [k for k, j in self._jobs.items() if j["state"] in DONE_STATES]
            for old in finished[:-KEEP_FINISHED]:   # oldest first: dicts keep insertion order
                self._jobs.pop(old, None)
                self._cancel.pop(old, None)
            self._jobs[job_id] = job
            self._cancel[job_id] = threading.Event()
        threading.Thread(target=self._run, args=(job_id, mapping, max_rows), daemon=True,
                         name=f"dataset-pull-{job_id}").start()
        return job_id

    def status(self, job_id: str) -> Optional[dict]:
        with self._lock:
            job = self._jobs.get(job_id)
            return dict(job) if job else None

    def jobs(self) -> list[dict]:
        with self._lock:
            return [dict(job) for job in self._jobs.values()]

    def cancel(self, job_id: str) -> Optional[dict]:
        with self._lock:
            job = self._jobs.get(job_id)
            if job is None:
                return None
            if job["state"] not in DONE_STATES:
                self._cancel[job_id].set()
                job["message"] = "Cancelling"
            return dict(job)

    def _update(self, job_id: str, **changes) -> None:
        with self._lock:
            self._jobs[job_id].update(changes)

    def _run(self, job_id: str, mapping: DatasetMapping | None, max_rows: int | None) -> None:
        job = self.status(job_id) or {}
        repo, config, split = job["repo"], job["config"], job["split"]
        cancel = self._cancel[job_id]
        folder = os.path.join(self._work_dir, job_id)
        try:
            os.makedirs(folder, exist_ok=True)
            self._update(job_id, state="running", message="Finding files")
            shards = self._shards(repo, config, split)
            planned = _planned(shards, max_rows, self._split_size(repo, config, split))
            self._update(job_id, bytes_total=sum(f.get("size") or 0 for f in planned), message="Downloading")
            paths: list[str] = []
            rows = 0
            for index, shard in enumerate(shards):
                if max_rows and rows >= max_rows:
                    break
                if index >= len(planned):   # the estimate fell short: count this shard in the total too
                    total = (self.status(job_id) or {}).get("bytes_total", 0)
                    self._update(job_id, bytes_total=total + (shard.get("size") or 0))
                path = os.path.join(folder, f"{index:05d}.parquet")
                self._download(job_id, repo, shard["url"], path, cancel)
                paths.append(path)
                rows += _parquet_rows(path)
                self._update(job_id, rows_done=min(rows, max_rows) if max_rows else rows)
            if cancel.is_set():
                raise _Cancelled()
            self._update(job_id, state="ingesting", message="Preparing rows for training")
            record = self._store.ingest_files(paths, name=job["name"], fmt="parquet",
                                              source=f"hf:{repo}/{config}/{split}",
                                              mapping=mapping, max_rows=max_rows)
            self._update(job_id, state="done", message="Ready to train", dataset=record.model_dump(),
                         rows_done=record.rows, finished=time.time())
        except _Cancelled:
            self._update(job_id, state="cancelled", message="Cancelled", finished=time.time())
        except HubDatasetError as exc:
            self._update(job_id, state="failed", message="Failed", error=exc.detail, error_kind=exc.kind,
                         error_url=exc.url, finished=time.time())
        except ValueError as exc:
            self._update(job_id, state="failed", message="Failed", error=str(exc), error_kind="invalid",
                         finished=time.time())
        except Exception as exc:  # the job reports every failure; the server keeps running
            self._update(job_id, state="failed", message="Failed", error=f"Download failed: {exc}",
                         error_kind="network", finished=time.time())
        finally:
            shutil.rmtree(folder, ignore_errors=True)

    def _split_size(self, repo: str, config: str, split: str) -> tuple[int, int]:
        try:
            size = self._viewer("/size", repo, config=config)
        except HubDatasetError:
            return 0, 0
        for s in (size.get("size") or {}).get("splits", []):
            if s.get("config") == config and s.get("split") == split:
                return s.get("num_rows") or 0, s.get("num_bytes_parquet_files") or 0
        return 0, 0

    def _download(self, job_id: str, repo: str, url: str, path: str, cancel: threading.Event) -> None:
        part = path + ".part"
        try:
            with self._client() as client, client.stream("GET", url, headers=self._headers()) as response:
                if response.status_code in (401, 403):
                    raise HubDatasetError("access_required",
                                          f"'{repo}' is gated. Request access on its page and sign in to "
                                          "Hugging Face in Settings, then try again.", _page(repo))
                if response.status_code >= 400:
                    raise HubDatasetError("network", f"Download failed (HTTP {response.status_code}).", _page(repo))
                with open(part, "wb") as out:
                    for chunk in response.iter_bytes():
                        if cancel.is_set():
                            raise _Cancelled()
                        out.write(chunk)
                        with self._lock:
                            self._jobs[job_id]["bytes_done"] += len(chunk)
            os.replace(part, path)
        except httpx.HTTPError as exc:
            raise HubDatasetError("network", f"Download interrupted: {exc}", _page(repo)) from exc
        finally:
            if os.path.exists(part):
                os.unlink(part)


def _planned(shards: list[dict], max_rows: int | None, split_size: tuple[int, int]) -> list[dict]:
    """The shards expected to hold max_rows rows, assuming rows spread evenly over the bytes."""
    rows, size = split_size
    if not max_rows or not rows or not size or max_rows >= rows:
        return shards
    wanted = size * max_rows / rows
    planned, total = [], 0
    for shard in shards:
        planned.append(shard)
        total += shard.get("size") or 0
        if total >= wanted:
            break
    return planned


def _parquet_rows(path: str) -> int:
    import pyarrow.parquet as pq
    try:
        return pq.ParquetFile(path).metadata.num_rows
    except Exception as exc:
        raise ValueError(f"A downloaded file is not readable Parquet: {exc}") from exc

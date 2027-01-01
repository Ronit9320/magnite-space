from __future__ import annotations

import collections
import concurrent.futures
import itertools
import hashlib
from datetime import datetime, timezone
import json
import logging
import os
from pathlib import Path
import shutil
import subprocess
import sys
import threading
import time
import uuid
from typing import Callable, Optional

import httpx
from huggingface_hub import HfApi, scan_cache_dir
from huggingface_hub.constants import HF_HUB_CACHE
from huggingface_hub.errors import CacheNotFound

from backend.models.adapterfiles import ADAPTER_NOT_MODEL, ADAPTER_WEIGHTS, is_adapter_gguf, is_adapter_only
from backend.models.hubmetadata import tagged_base
from backend.models.hubsize import repo_size_bytes
from backend.models.resolution import has_transformer_weights
from backend.models.schemas import HubSearchResult, ModelRecord, PullJob, model_id
from backend.models.store import ModelStore

OLLAMA_HOST = os.environ.get("MAGNITE_OLLAMA_URL", "http://127.0.0.1:11434")
logger = logging.getLogger(__name__)


def _default_pull_command(repo_id: str, cache_dir: str, *file: str) -> list[str]:
    flags = ["-B"]
    if sys.flags.isolated:
        flags.append("-I")
    return [sys.executable, *flags, "-m", "backend.models.pull_worker", repo_id, cache_dir, *file]


def _drop_other_variants(snapshot: str, keep: str) -> None:
    """Remove every GGUF variant in a snapshot except `keep` (projector files stay).

    Snapshot entries are usually symlinks into the repo's blobs: a blob goes too unless
    another snapshot entry of the repo still points at it.
    """
    snap = Path(snapshot)
    keep_path = (snap / keep).absolute()
    repo_root = snap.parent.parent.resolve()   # blobs are compared by real path
    doomed = [p for p in snap.rglob("*.gguf")
              if p.absolute() != keep_path and "mmproj" not in p.name.lower()]
    if not doomed:
        return
    blobs = {p.resolve() for p in doomed if p.is_symlink()}
    for entry in doomed:
        try:
            entry.unlink()
        except OSError as exc:
            logger.warning("Could not remove the previous variant %s: %s", entry, exc)
    still_used = {p.resolve() for p in repo_root.glob("snapshots/*/**/*") if p.is_symlink()}
    for blob in blobs - still_used:
        try:
            if blob.is_file() and repo_root in blob.parents:
                blob.unlink()
        except OSError as exc:
            logger.warning("Could not remove the previous variant's data %s: %s", blob, exc)


# Waits before each further attempt after a transient failure. Partial files are kept,
# so each attempt resumes. The count is of attempts in a row that made no progress: an
# attempt that downloaded anything starts the count again, so a slow, flaky link still
# finishes a large model, while one that gets nowhere gives up after len + 1 tries.
_RETRY_DELAYS = (3.0, 8.0, 20.0, 45.0)

# An attempt that receives no data for this long is stopped and resumed. Connections
# can hang without an error, which would otherwise leave a download waiting forever.
_STALL_SECONDS = 60.0

# Plain HTTP on every attempt. Xet opens dozens of parallel range requests; on slower
# links the CDN drops them mid-body ("error decoding response body"), and the bytes it
# had fetched were largely fetched again. HTTP resumes each partial file with a Range
# request and was as fast in our measurements.
_DOWNLOAD_ENV = {"HF_HUB_DISABLE_XET": "1"}


def _utc_text(moment) -> str:
    """A Hub timestamp as "YYYY-MM-DDTHH:MM:SSZ"; a naive one is taken as UTC; anything else is ""."""
    import datetime
    if not isinstance(moment, datetime.datetime):
        return ""
    if moment.tzinfo is None:
        moment = moment.replace(tzinfo=datetime.timezone.utc)
    return moment.astimezone(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


class _WorkerFailed(RuntimeError):
    def __init__(self, message: str, retryable: bool, kind: Optional[str] = None,
                 url: Optional[str] = None, detail: Optional[str] = None) -> None:
        super().__init__(message)
        self.retryable = retryable
        self.kind, self.url, self.detail = kind, url, detail or message


class _PullFailed(RuntimeError):
    """A failed download, described for the user (see pull_worker.describe_failure)."""

    def __init__(self, message: str, kind: Optional[str], url: Optional[str], detail: str) -> None:
        super().__init__(message)
        self.kind, self.url, self.detail = kind, url, detail


class _Cancelled(Exception):
    """Raised inside a pull when the user cancelled it."""


class _PullControl:
    """Cancel flag and worker process for one download."""

    def __init__(self) -> None:
        self.cancel = threading.Event()
        self.lock = threading.Lock()
        self.proc: Optional[subprocess.Popen] = None
        self.thread: Optional[threading.Thread] = None

    def kill(self) -> None:
        with self.lock:
            proc = self.proc
        if proc is not None and proc.poll() is None:
            try:
                proc.kill()
            except OSError:
                pass


class CacheTransaction:
    """What a Hub cache held for one repo before a download started.

    Remove new files in the repo and its lock folder. Shared cache-root blobs
    cannot be attributed to this download: other Hub clients may be using the
    same cache concurrently. Leave those alone, even if created during this job.
    """

    def __init__(self, cache_dir: str, repo_id: str) -> None:
        self.cache = Path(cache_dir).expanduser()
        # No path separators survive, so the folder is always one level below the cache.
        folder = "models--" + repo_id.replace("/", "--").replace("\\", "--")
        self.repo = self.cache / folder
        self.locks_root = self.cache / ".locks"
        self.locks = self.locks_root / folder
        self._before = self._scan()
        self._refs = {}
        for path in self._before:
            if path.is_relative_to(self.repo / "refs") and path.is_file() and not path.is_symlink():
                try:
                    self._refs[path] = path.read_bytes()
                except OSError:
                    pass  # A concurrent cache client may have removed the ref.

    def _scan(self) -> set[Path]:
        found: set[Path] = set()
        for top in (self.locks_root,):
            if os.path.lexists(top):
                found.add(top)
        for root in (self.repo, self.locks):
            if not os.path.lexists(root):
                continue
            found.add(root)
            if root.is_dir() and not root.is_symlink():
                for dirpath, dirnames, filenames in os.walk(root, followlinks=False):
                    for name in dirnames + filenames:
                        found.add(Path(dirpath) / name)
        return found

    def rollback(self) -> None:
        created = sorted(self._scan() - self._before, key=lambda p: len(p.parts), reverse=True)
        for path in created:   # deepest first: files empty their folders before the folders go
            try:
                if path.is_symlink() or path.is_file():
                    path.unlink()
                elif path.is_dir():
                    path.rmdir()   # refuses non-empty folders, which is the safe outcome
            except FileNotFoundError:
                continue
            except OSError as exc:
                logger.warning("Cannot remove partial download %s: %s", path, exc)
        # Hub downloads can overwrite refs/main before all files arrive. A
        # cancelled repull must not leave it pointing at a removed snapshot.
        for ref, content in self._refs.items():
            try:
                revision = ref.read_text().strip()
                if (revision and "/" not in revision and "\\" not in revision
                        and not (self.repo / "snapshots" / revision).exists()):
                    ref.write_bytes(content)
            except OSError as exc:
                logger.warning("Cannot restore cached reference %s: %s", ref, exc)


class ModelRegistry:
    """Coordinates HF/Ollama downloads with the local SQLite store."""

    def __init__(self, store: ModelStore, hf_cache: Optional[str] = None,
                 pull_command: Optional[Callable[[str, str], list[str]]] = None,
                 retry_delays: tuple[float, ...] = _RETRY_DELAYS,
                 stall_seconds: float = _STALL_SECONDS):
        self._store = store
        self._api = HfApi()
        self._hf_cache = hf_cache if hf_cache is not None else HF_HUB_CACHE
        self._sync_lock = threading.RLock()
        self._jobs: dict[str, PullJob] = {}
        self._controls: dict[str, _PullControl] = {}
        self._pull_lock = threading.Lock()
        self._pull_keys: dict[str, tuple] = {}
        self._pull_command = pull_command or _default_pull_command
        self._retry_delays = tuple(retry_delays)
        self._stall_seconds = stall_seconds
        # Hub repo sizes by lower-cased repo id; only successful lookups are kept.
        self._size_cache: dict[str, int] = {}
        self._size_cache_limit = 2000
        self._size_lock = threading.Lock()

    @property
    def hub_api(self) -> HfApi:
        return self._api

    # ---- Job management ------------------------------------------------

    def has_active_pulls(self) -> bool:
        return any(job.status in ("queued", "running") for job in list(self._jobs.values()))

    def _active_job(self, source: str) -> Optional[PullJob]:
        for job in list(self._jobs.values()):
            if job.source == source and job.status in ("queued", "running"):
                return job
        return None

    def _active_hf_repos(self) -> set[str]:
        return {j.ref.lower() for j in list(self._jobs.values())
                if j.source == "huggingface" and j.status in ("queued", "running")}

    def _create_job(self, ref: str, source: str) -> str:
        job_id = uuid.uuid4().hex[:12]
        self._jobs[job_id] = PullJob(
            id=job_id, ref=ref, source=source, status="queued",
            progress=0.0, message="Queued",
        )
        self._controls[job_id] = _PullControl()
        return job_id

    def _start_pull(self, source: str, ref: str, target, *, key=(), check=None) -> str:
        """Start a download thread. One download per source at a time: asking for the
        one already running returns it, and asking for another is refused."""
        with self._pull_lock:
            active = self._active_job(source)
            if active is not None:
                if active.ref == ref and self._pull_keys.get(source) == key:
                    return active.id
                raise RuntimeError(
                    f"Another download is in progress ({active.ref}). Wait for it or cancel it first.")
            if check:
                check()
            job_id = self._create_job(ref, source)
            self._pull_keys[source] = key
        thread = threading.Thread(target=target, args=(ref, job_id), daemon=True)
        self._controls[job_id].thread = thread
        thread.start()
        return job_id

    def job_status(self, job_id: str) -> Optional[PullJob]:
        job = self._jobs.get(job_id)
        if job is None:
            return None
        # Re-read so callers get the latest progress.
        return job.model_copy()

    def cancel_pull(self, job_id: str) -> Optional[PullJob]:
        """Ask a running download to stop. Returns the job, or None if unknown.

        The download is killed at once; the job turns "cancelled" when its partial
        files have been removed. Cancelling a finished job changes nothing.
        """
        job, control = self._jobs.get(job_id), self._controls.get(job_id)
        if job is None:
            return None
        if control is not None:
            with control.lock:
                if job.status in ("queued", "running"):
                    control.cancel.set()
                    job.message = "Cancelling…"
            if control.cancel.is_set():
                control.kill()
        return job.model_copy()

    def shutdown(self, timeout: float = 10.0) -> None:
        """Stop every running download (backend exit) and let it clean up."""
        controls = list(self._controls.values())
        for control in controls:
            control.cancel.set()
            control.kill()
        deadline = time.monotonic() + timeout
        for control in controls:
            if control.thread is not None and control.thread is not threading.current_thread():
                control.thread.join(max(0.0, deadline - time.monotonic()))

    # ---- HuggingFace Hub ----------------------------------------------

    def search_hub(self, query: str, limit: int = 20, offset: int = 0, *,
                   discover: bool = False, task: str = "") -> list[HubSearchResult]:
        """One page of Hub results, each marked if it is already downloaded.

        The Hub client has no offset, only a lazy iterator, so a page is a slice
        of the first ``offset + limit`` results. The order is the Hub's own, which
        is what keeps consecutive pages from overlapping.
        """
        options = {"search": query, "limit": offset + limit}
        if task:
            options["pipeline_tag"] = task   # filtered by the Hub, so paging and counts follow it
        if discover:
            options.update(sort="downloads", expand=[
                "downloads", "likes", "gated", "cardData", "tags", "config",
                "safetensors", "gguf", "pipeline_tag", "library_name", "lastModified", "siblings",
            ])
        infos = itertools.islice(self._api.list_models(**options), offset, offset + limit)
        downloaded = self._downloaded_hub_repos()
        results = []
        for info in infos:
            from backend.models.hubmetadata import search_metadata
            metadata = search_metadata(info)
            results.append(
                HubSearchResult(
                    id=model_id("huggingface", info.id),
                    repo_id=info.id,
                    downloads=getattr(info, "downloads", 0) or 0,
                    likes=getattr(info, "likes", 0) or 0,
                    gated=bool(getattr(info, "gated", False)),
                    **metadata,
                    tags=list(getattr(info, "tags", []) or []),
                    downloaded=info.id.lower() in downloaded,
                    last_modified=_utc_text(getattr(info, "last_modified", None)),
                )
            )
        return results

    def hub_details(self, repo_id: str) -> dict:
        from backend.models.hubmetadata import model_details
        result = model_details(self._api, repo_id, self._hf_cache)
        result["downloaded"] = repo_id.lower() in self._downloaded_hub_repos()
        return result

    def repo_sizes(self, repo_ids: list[str], timeout: float = 25.0) -> dict[str, Optional[int]]:
        """Exact download size in bytes for each repo, or None where it cannot be found.

        One metadata request per uncached repo, six at a time. A failure (offline,
        gated, slow) is None for that repo only and is not cached, so a retry can
        succeed; whatever is still running when the timeout hits finishes in the
        background and lands in the cache for next time.
        """
        wanted = list(dict.fromkeys(r.strip() for r in repo_ids if r and r.strip()))
        result: dict[str, Optional[int]] = {}
        missing: list[str] = []
        with self._size_lock:
            for repo in wanted:
                cached = self._size_cache.get(repo.lower())
                if cached is None:
                    missing.append(repo)
                else:
                    result[repo] = cached
        if missing:
            pool = concurrent.futures.ThreadPoolExecutor(max_workers=6, thread_name_prefix="hub-size")
            futures = {pool.submit(self._fetch_repo_size, repo): repo for repo in missing}
            done, pending = concurrent.futures.wait(futures, timeout=timeout)
            for future in done:
                result[futures[future]] = future.result()
            for future in pending:
                future.cancel()
                result[futures[future]] = None
            pool.shutdown(wait=False, cancel_futures=True)
        return {repo: result[repo] for repo in wanted}

    def _fetch_repo_size(self, repo: str) -> Optional[int]:
        try:
            size = repo_size_bytes(self._api, repo)
        except Exception as exc:  # noqa: BLE001 -- a missing size must never break search
            logger.debug("No size for %s: %s", repo, exc)
            return None
        if size <= 0:
            return None
        with self._size_lock:
            if len(self._size_cache) >= self._size_cache_limit:
                self._size_cache.pop(next(iter(self._size_cache)))
            self._size_cache[repo.lower()] = size
        return size

    def _downloaded_hub_repos(self) -> set[str]:
        """Lower-cased repo ids of ready Hugging Face models in the local library.

        Uses the same synced view as the Library list, so models downloaded outside
        the app count too. This is a decoration on search results: if the local
        scan fails, results are still returned, just without the marker.
        """
        try:
            return {m.ref.lower() for m in self.list_synced(source="huggingface")
                    if m.status == "ready" and not m.adapter_only} - self._active_hf_repos()
        except Exception as exc:  # noqa: BLE001
            logger.warning("Cannot determine downloaded models for search results: %s", exc)
            return set()

    def _hf_snapshot_path(self, repo_id: str, job_id: str, file: Optional[str] = None,
                          cache_dir: Optional[str] = None) -> str:
        """Download in a child process and return the snapshot folder.

        Transient failures are retried after a pause, resuming from the partial
        files. Returns "" if the download was cancelled; raises RuntimeError on
        failure. Byte progress is copied onto the job as it arrives.
        """
        job, control = self._jobs[job_id], self._controls[job_id]
        limit = len(self._retry_delays) + 1      # tries in a row without progress
        stuck = 0
        attempt = 0
        while True:
            attempt += 1
            env = dict(os.environ)
            env.update(_DOWNLOAD_ENV)
            before = job.bytes_done
            try:
                return self._run_pull_worker(repo_id, job, control, env, file, cache_dir or self._hf_cache)
            except _WorkerFailed as exc:
                stuck = 0 if job.bytes_done > before else stuck + 1
                if not exc.retryable or not self._retry_delays or stuck >= limit or control.cancel.is_set():
                    if exc.retryable and exc.kind is None:
                        raise _PullFailed(
                            f"The connection to Hugging Face kept dropping: {stuck} tries in a row made "
                            "no progress. Retry to resume where it stopped.",
                            "network", None, exc.detail) from None
                    raise _PullFailed(str(exc), exc.kind, exc.url, exc.detail) from None
                delay = self._retry_delays[min(stuck, len(self._retry_delays) - 1)]
                logger.warning("Download of %s failed (attempt %d, %d without progress), retrying in %.0fs: %s",
                               repo_id, attempt, stuck, delay, exc)
                job.message = f"Connection interrupted. Retrying in {delay:.0f}s"
                if control.cancel.wait(delay):
                    return ""
                job.message = "Resuming download"

    def _run_pull_worker(self, repo_id: str, job: PullJob, control: "_PullControl",
                         env: dict[str, str], file: Optional[str], cache_dir: str) -> str:
        command = self._pull_command(repo_id, cache_dir, *([file] if file else []))
        with control.lock:
            if control.cancel.is_set():
                return ""
            try:
                control.proc = subprocess.Popen(
                    command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, env=env,
                    stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace", bufsize=1)
            except OSError as exc:
                raise RuntimeError(f"Could not start the download worker: {exc}") from exc
            proc = control.proc

        # Stop an attempt that stops receiving data; it then fails as retryable and resumes.
        stalled = threading.Event()

        def watch() -> None:
            seen, since = job.bytes_done, time.monotonic()
            while proc.poll() is None and not control.cancel.is_set():
                time.sleep(min(1.0, self._stall_seconds / 4))
                if job.bytes_done > seen:
                    seen, since = job.bytes_done, time.monotonic()
                elif time.monotonic() - since >= self._stall_seconds:
                    stalled.set()
                    proc.kill()
                    return

        threading.Thread(target=watch, name="pull-stall-watch", daemon=True).start()

        result_path, error, retryable, failure = "", "", False, {}
        noise: collections.deque[str] = collections.deque(maxlen=3)
        for line in proc.stdout:
            try:
                message = json.loads(line)
                if not isinstance(message, dict):
                    raise ValueError
            except ValueError:
                if line.strip():
                    noise.append(line.strip())
                continue
            if "total" in message:
                job.bytes_total = max(job.bytes_total, int(message["total"]))
            if "done" in message:
                done = int(message["done"])
                job.bytes_done = max(job.bytes_done, min(done, job.bytes_total) if job.bytes_total else done)
                if job.bytes_total:
                    job.progress = min(99.0, round(100.0 * job.bytes_done / job.bytes_total, 1))
            if "error" in message:
                error = str(message["error"])
                retryable = message.get("retryable") is True
                failure = {key: message.get(key) for key in ("kind", "url", "detail")
                           if isinstance(message.get(key), str)}
            if message.get("result") == "ok":
                result_path = str(message.get("path", ""))
        try:
            code = proc.wait(timeout=30)
        except subprocess.TimeoutExpired:
            proc.kill()
            code = proc.wait()
        if control.cancel.is_set():
            return ""
        if stalled.is_set():
            raise _WorkerFailed(f"No data arrived for {self._stall_seconds:.0f} seconds", True)
        if error:
            raise _WorkerFailed(error, retryable, **failure)
        if code != 0:
            detail = f": {noise[-1]}" if noise else ""
            raise RuntimeError(f"The download worker exited unexpectedly (code {code}){detail}")
        if not result_path or not os.path.isdir(result_path):
            raise RuntimeError("The download finished but produced no model folder")
        return result_path

    def _inspect_hf(self, path: str) -> tuple[str, float]:
        """Return (architecture, approx size in MB)."""
        architecture = ""
        config_path = os.path.join(path, "config.json")
        try:
            with open(config_path, "r", encoding="utf-8") as f:
                cfg = json.load(f)
            archs = cfg.get("architectures", []) if isinstance(cfg, dict) else []
            if archs:
                architecture = archs[0] if isinstance(archs, list) else str(archs)
        except (OSError, json.JSONDecodeError):
            pass

        total = 0.0
        for root, _dirs, files in os.walk(path):
            for name in files:
                fpath = os.path.join(root, name)
                try:
                    total += os.path.getsize(fpath)
                except OSError:
                    pass
        return architecture, round(total / (1024 * 1024), 1)

    @staticmethod
    def _has_model_weights(path: Path) -> bool:
        """Recognize local base weights without downloading or importing ML.

        A Hub snapshot can contain only a tokenizer, an adapter, or one shard.
        This is a file-presence check, not validation of model compatibility.
        """
        if any(p.is_file() and p.stat().st_size > 0 and not is_adapter_gguf(p) for p in path.rglob("*.gguf")):
            return True
        return has_transformer_weights(path)

    def _record_hf_models(self) -> None:
        """Discover externally downloaded models; never mutate the shared cache."""
        if not Path(self._hf_cache).expanduser().exists():
            return
        try:
            cache = scan_cache_dir(self._hf_cache)
        except (OSError, ValueError, CacheNotFound) as exc:
            logger.warning("Cannot scan Hugging Face cache: %s", exc)
            return
        for warning in cache.warnings:
            logger.warning("Hugging Face cache: %s", warning)
        downloading = self._active_hf_repos()
        for repo in sorted(cache.repos, key=lambda r: r.repo_id):
            if repo.repo_type != "model":
                continue
            if repo.repo_id.lower() in downloading:
                continue   # still arriving: not a usable model yet
            identifier = model_id("huggingface", repo.repo_id)
            existing = self._store.get(identifier)
            try:
                revisions = [r for r in repo.revisions if self._has_model_weights(r.snapshot_path)]
                if not revisions:
                    continue
                # Keep an explicitly registered revision; otherwise prefer main.
                revision = max(revisions, key=lambda r: (
                    bool(existing and Path(existing.path) == r.snapshot_path),
                    "main" in r.refs, r.last_modified, r.commit_hash,
                ))
                architecture, size_mb = self._inspect_hf(str(revision.snapshot_path))
                rec = ModelRecord(
                    id=identifier, name=existing.name if existing else repo.repo_id.rsplit("/", 1)[-1],
                    source="huggingface", ref=repo.repo_id, path=str(revision.snapshot_path),
                    architecture=architecture, size_mb=size_mb,
                    license=existing.license if existing else "",
                    meta={**(existing.meta if existing else {}), "cache_revision": revision.commit_hash},
                    downloaded_at=(existing.downloaded_at if existing else "") or
                        time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(revision.last_modified)),
                    status="ready",
                )
                if existing != rec:
                    self._store.upsert(rec)
            except (OSError, ValueError) as exc:
                # A concurrent external download/deletion must not break the list.
                logger.warning("Cannot inspect cached model %s: %s", repo.repo_id, exc)

    def pull_hf(self, repo_id: str, file: Optional[str] = None, *, replace: bool = True) -> str:
        """Download a repository, or only one GGUF variant of it (`file`), which then
        replaces any other variant of that repository already downloaded."""
        def check_replacement():
            if file and not replace:
                folder = "models--" + repo_id.replace("/", "--").replace("\\", "--")
                snapshots = Path(self._hf_cache).expanduser() / folder / "snapshots"
                for snapshot in snapshots.iterdir() if snapshots.is_dir() else ():
                    self._protect_variants(snapshot, file)

        return self._start_pull("huggingface", repo_id,
                                lambda ref, job_id: self._run_hf_pull(ref, job_id, file, replace),
                                key=("model", file), check=check_replacement)

    @staticmethod
    def _protect_variants(snapshot: Path, keep: str) -> None:
        if any(p != snapshot / keep and "mmproj" not in p.name.lower() for p in snapshot.rglob("*.gguf")):
            raise RuntimeError("Another GGUF variant is present. Confirm with --replace.")

    def _run_hf_pull(self, repo_id: str, job_id: str, file: Optional[str] = None,
                     replace: bool = True) -> None:
        job, control = self._jobs[job_id], self._controls[job_id]
        identifier = model_id("huggingface", repo_id)
        transaction = CacheTransaction(self._hf_cache, repo_id)
        had_record = self._store.get(identifier) is not None
        try:
            job.status = "running"
            job.message = "Downloading from HuggingFace Hub"
            path = self._hf_snapshot_path(repo_id, job_id, file)
            if control.cancel.is_set() or not path:
                raise _Cancelled()
            if file:
                if not (Path(path) / file).is_file():
                    raise RuntimeError(f"The repository has no file named {file}")
                if is_adapter_gguf(Path(path) / file):   # before the variant it would replace is removed
                    transaction.rollback()
                    raise RuntimeError(f"{file} is an adapter for a model, not a model. It was not kept.")
            if is_adapter_only(Path(path)):
                transaction.rollback()
                raise RuntimeError(self._adapter_repository_message(repo_id))

            job.message = "Inspecting model"
            architecture, size_mb = self._inspect_hf(path)

            info = self._api.model_info(repo_id, files_metadata=False)
            card = info.cardData or {}
            license_val = card.get("license", "") or ""
            name = repo_id.rsplit("/", 1)[-1]

            rec = ModelRecord(
                id=identifier,
                name=name,
                source="huggingface",
                ref=repo_id,
                path=path,
                architecture=architecture,
                size_mb=size_mb,
                license=license_val,
                meta={"downloads": getattr(info, "downloads", 0) or 0,
                      "likes": getattr(info, "likes", 0) or 0,
                      "gated": bool(getattr(info, "gated", False)),
                      "tags": list(getattr(info, "tags", []) or []),
                      **({"gguf_file": file} if file else {})},
                downloaded_at=time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
                status="ready",
            )
            with control.lock:
                if control.cancel.is_set():
                    raise _Cancelled()
                if file:
                    if replace:
                        _drop_other_variants(path, file)
                    else:
                        # Another cache client may have added weights since admission.
                        self._protect_variants(Path(path), file)
                    rec.size_mb = self._inspect_hf(path)[1]
                self._store.upsert(rec)
                job.status = "done"
                job.progress = 100.0
                job.bytes_done = job.bytes_total = max(job.bytes_total, job.bytes_done)
                job.message = f"Ready — {rec.name} ({size_mb} MB)"
        except _Cancelled:
            self._finish_cancelled(job, transaction, identifier, had_record)
        except Exception as exc:  # noqa: BLE001
            if control.cancel.is_set():
                self._finish_cancelled(job, transaction, identifier, had_record)
            else:
                self._finish_failed(job, exc)

    def _adapter_repository_message(self, repo_id: str) -> str:
        try:
            base = tagged_base(self._api.model_info(repo_id, files_metadata=False).tags or [], "adapter")
        except Exception:  # noqa: BLE001 -- only the wording depends on it
            base = ""
        return (f"This repository is an adapter for {base or 'another model'}. "
                "Download it from that model's Adapters tab.")

    @staticmethod
    def _finish_failed(job: PullJob, exc: Exception) -> None:
        """Partial files stay: a retry resumes from them."""
        job.status = "error"
        job.error = str(exc)
        job.error_kind = getattr(exc, "kind", None)
        job.error_url = getattr(exc, "url", None)
        job.error_detail = getattr(exc, "detail", None) or str(exc)
        job.message = f"Failed: {exc}"
        if job.error_detail != job.error:
            logger.warning("Download of %s failed (%s): %s", job.ref, job.error_kind, job.error_detail)

    def pull_adapter(self, repo_id: str, cache_dir: str, install: Callable[[Path], str],
                     file: str = ADAPTER_WEIGHTS) -> str:
        """Download an adapter, PEFT or one GGUF file, into a private cache, then hand the snapshot to
        `install`, which takes the files over and returns the adapter's name. Never adds a model."""
        # The job names the file, so asking for another one of the same repository is not taken for this one.
        ref = repo_id if file == ADAPTER_WEIGHTS else f"{repo_id}/{file}"
        return self._start_pull("huggingface", ref, lambda _ref, job_id: self._run_adapter_pull(
            repo_id, job_id, cache_dir, install, file))

    def _run_adapter_pull(self, repo_id: str, job_id: str, cache_dir: str,
                          install: Callable[[Path], str], file: str) -> None:
        job, control = self._jobs[job_id], self._controls[job_id]
        transaction = CacheTransaction(cache_dir, repo_id)

        def clean() -> None:
            for folder in (transaction.repo, transaction.locks):
                shutil.rmtree(folder, ignore_errors=True)

        try:
            job.status = "running"
            job.message = "Downloading from HuggingFace Hub"
            path = self._hf_snapshot_path(repo_id, job_id, file, cache_dir)
            job.message = "Checking adapter"
            with control.lock:
                if control.cancel.is_set() or not path:
                    raise _Cancelled()
                try:
                    name = install(Path(path))
                finally:
                    clean()
                job.status = "done"
                job.progress = 100.0
                job.bytes_done = job.bytes_total = max(job.bytes_total, job.bytes_done)
                job.message = f"Ready — {name}"
        except Exception as exc:  # noqa: BLE001
            if control.cancel.is_set():
                clean()
                job.status = "cancelled"
                job.error = None
                job.message = "Cancelled. Partial files removed."
            else:
                self._finish_failed(job, exc)

    def _finish_cancelled(self, job: PullJob, transaction: CacheTransaction,
                          identifier: str, had_record: bool) -> None:
        transaction.rollback()
        if not had_record:
            self._store.delete(identifier)
        job.status = "cancelled"
        job.error = None
        job.message = "Cancelled. Repository partial files removed; shared cache retained."

    def _remove_hf(self, rec: ModelRecord, *, all_revisions: bool = False) -> None:
        """Remove a model's snapshot from the Hub cache.

        By default only the registered revision goes, and blobs still used by another
        revision stay. Deleting a model from the library passes ``all_revisions`` so no
        older revision is left behind to reappear on the next refresh (the library shows
        one entry per repo). Hugging Face has no CLI delete, so this uses the cache API.
        """
        import dataclasses
        from pathlib import Path
        from huggingface_hub import scan_cache_dir

        # Resolve symlinked ancestors (macOS /var -> /private/var, a symlinked HF_HOME):
        # scan_cache_dir reports resolved snapshot paths.
        snapshot = Path(rec.path).resolve()
        if not snapshot.exists():
            return
        if snapshot.parent.name != "snapshots":
            raise ValueError("Model path is not a managed Hugging Face snapshot")
        repo_folder = snapshot.parent.parent
        cache_root = repo_folder.parent
        cache = scan_cache_dir(cache_root)
        for repo in cache.repos:
            if Path(repo.repo_path).resolve() != repo_folder:
                continue
            if all_revisions:
                hashes = [revision.commit_hash for revision in repo.revisions]
            else:
                hashes = [revision.commit_hash for revision in repo.revisions
                          if Path(revision.snapshot_path).resolve() == snapshot]
            if not hashes:
                break
            # delete_revisions() finds revisions by commit hash across every repo it is
            # given, taking the first match in arbitrary order. Forks and mirrors share
            # commit hashes, so give it only this repo or it may delete the wrong one's files.
            only_this_repo = dataclasses.replace(cache, repos=frozenset({repo}))
            strategy = only_this_repo.delete_revisions(*hashes)
            retained_blobs = {
                Path(file.blob_path).resolve()
                for other in cache.repos if other != repo
                for revision in other.revisions for file in revision.files
            }
            if any(blob.is_relative_to(repo_folder) for blob in retained_blobs):
                raise ValueError("Another cached model references this repository's files; deletion refused")
            strategy = dataclasses.replace(strategy, blobs=frozenset(
                blob for blob in strategy.blobs if Path(blob).resolve() not in retained_blobs))
            strategy.execute()
            if all_revisions:
                # The download leaves one lock file per blob behind; only noise once it is gone.
                shutil.rmtree(cache_root / ".locks" / repo_folder.name, ignore_errors=True)
            return
        raise ValueError("Cannot safely identify cached model revision; files were not removed")

    # ---- Ollama --------------------------------------------------------

    def ollama_available(self) -> bool:
        try:
            r = httpx.get(f"{OLLAMA_HOST}/api/tags", timeout=2.0)
            return r.status_code == 200
        except httpx.HTTPError:
            return False

    def list_ollama(self) -> list[ModelRecord]:
        try:
            r = httpx.get(f"{OLLAMA_HOST}/api/tags", timeout=5.0)
            r.raise_for_status()
        except httpx.HTTPError:
            return []
        records = []
        for m in r.json().get("models", []):
            name = m.get("name", "")
            if not name:
                continue
            details = m.get("details") or {}
            rec = ModelRecord(
                id=model_id("ollama", name),
                name=name.split(":")[0],
                source="ollama",
                ref=name,
                path=name,  # Ollama owns the storage; store the name handle
                architecture=details.get("family", ""),
                size_mb=round((m.get("size") or 0) / (1024 * 1024), 1),
                license=details.get("license", ""),
                meta={"parameter_size": details.get("parameter_size", ""),
                      "quantization": details.get("quantization_level", "")},
                downloaded_at=time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
                status="ready",
            )
            records.append(rec)
        return records

    def _record_ollama_models(self) -> None:
        for rec in self.list_ollama():
            self._store.upsert(rec)

    def pull_ollama(self, name: str) -> str:
        return self._start_pull("ollama", name, self._run_ollama_pull)

    def _run_ollama_pull(self, model_name: str, job_id: str) -> None:
        job, control = self._jobs[job_id], self._controls[job_id]
        try:
            job.status = "running"
            job.message = f"Requesting {model_name} from Ollama"
            # Push a placeholder so C++ gets a running status immediately.
            with httpx.stream(
                "POST", f"{OLLAMA_HOST}/api/pull",
                json={"name": model_name, "stream": True},
                timeout=httpx.Timeout(10.0, connect=5.0),
            ) as resp:
                resp.raise_for_status()
                for line in resp.iter_lines():
                    if control.cancel.is_set():
                        break
                    if not line:
                        continue
                    try:
                        payload = json.loads(line)
                    except json.JSONDecodeError:
                        continue
                    if "status" in payload:
                        job.message = payload["status"]
                    total = payload.get("total") or 0
                    completed = payload.get("completed") or 0
                    if total:
                        job.progress = min(99.0, round(100.0 * completed / total, 1))
                        job.bytes_total, job.bytes_done = int(total), int(completed)
            with control.lock:
                if control.cancel.is_set():
                    # Ollama keeps fetched layers and resumes them next time.
                    job.status = "cancelled"
                    job.message = "Cancelled."
                    return
                self._record_ollama_models()
                job.status = "done"
                job.progress = 100.0
                job.message = f"Ready — {model_name}"
        except Exception as exc:  # noqa: BLE001
            job.status = "error"
            job.error = str(exc)
            job.message = f"Failed: {exc}"

    # ---- registry helpers ------------------------------------------------

    def list_models(self, source: Optional[str] = None) -> list[ModelRecord]:
        return self._store.list(source=source)

    def get_model(self, identifier: str) -> Optional[ModelRecord]:
        return self._store.get(identifier)

    def import_gguf(self, filename: str) -> ModelRecord:
        """Register a GGUF in place. Removing its record never deletes the file."""
        path = Path(filename)
        if not path.is_absolute() or path.suffix.lower() != ".gguf":
            raise ValueError("Choose a local GGUF file.")
        path = path.resolve(strict=True)
        if not path.is_file():
            raise ValueError("Choose a regular GGUF file.")
        with path.open("rb") as weights:
            if weights.read(4) != b"GGUF":
                raise ValueError("This file does not have a GGUF header.")
        if is_adapter_gguf(path):
            raise ValueError(ADAPTER_NOT_MODEL)
        identifier = "local:" + hashlib.sha256(os.fsencode(os.path.normcase(path))).hexdigest()
        with self._sync_lock:
            record = self._store.get(identifier)
            if record is not None:
                return record
            record = ModelRecord(id=identifier, name=path.stem, source="local",
                                 ref=path.name, path=str(path), architecture="GGUF",
                                 size_mb=path.stat().st_size / 1e6,
                                 downloaded_at=datetime.now(timezone.utc).isoformat())
            self._store.upsert(record)
            return record

    def link_local(self, path: Path, place: str, projector: str = "") -> ModelRecord:
        """Add a GGUF file or a Transformers folder found on the device, used where it is.
        A model already added by hand keeps its record. Removing a link never deletes files."""
        path = Path(path).resolve(strict=True)
        if path.is_file() and is_adapter_gguf(path):
            raise ValueError(ADAPTER_NOT_MODEL)
        identifier = "local:" + hashlib.sha256(os.fsencode(os.path.normcase(path))).hexdigest()
        with self._sync_lock:
            existing = self._store.get(identifier)
            if existing is not None and not existing.meta.get("linked"):
                return existing
            if path.is_file():
                architecture, size_mb = "GGUF", path.stat().st_size / 1e6
            else:
                architecture, size_mb = self._inspect_hf(str(path))
            meta = {"linked": True, "found_in": place, **({"projector": projector} if projector else {})}
            name, ref = (path.stem if path.is_file() else path.name), path.name
            if path.parent.name == "snapshots" and path.parent.parent.name.startswith("models--"):
                ref = path.parent.parent.name[len("models--"):].replace("--", "/", 1)   # another Hub cache
                name = ref.rsplit("/", 1)[-1]
            record = ModelRecord(
                id=identifier, name=existing.name if existing else name,
                source="local", ref=ref, path=str(path), architecture=architecture, size_mb=size_mb,
                meta=meta, downloaded_at=existing.downloaded_at if existing else
                datetime.now(timezone.utc).isoformat())
            if record != existing:
                self._store.upsert(record)
            return record

    def list_synced(self, source: Optional[str] = None, q: str = "") -> list[ModelRecord]:
        """Refresh local HF snapshots and Ollama before applying list filters."""
        if source in (None, "huggingface"):
            with self._sync_lock:
                self._record_hf_models()
        if source in (None, "ollama"):
            try:
                self._record_ollama_models()
            except Exception:  # noqa: BLE001 -- ollama may just be offline
                pass
        from backend.models.trainability import record_trainability
        from backend.models.schemas import selection_revision
        records = []
        for record in self._store.list(source=source, q=q):
            trainable, reason = record_trainability(record)
            missing = record.source != "ollama" and not os.path.exists(record.path)
            if variant := record.meta.get("gguf_file"):
                missing = missing or not (Path(record.path) / variant).is_file()
            adapter_only = record.source != "ollama" and is_adapter_only(Path(record.path))
            records.append(record.model_copy(update={"revision": selection_revision(record), "trainable": trainable, "trainable_reason": reason,
                                                     "missing": missing, "adapter_only": adapter_only}))
        return records

    # ---- Partial downloads ---------------------------------------------

    def _repo_folder(self, repo_id: str) -> Path:
        if not repo_id or "/" not in repo_id or "\\" in repo_id or ".." in repo_id.split("/"):
            raise ValueError(f"Invalid repository id '{repo_id}'")
        return Path(self._hf_cache).expanduser() / ("models--" + repo_id.replace("/", "--"))

    @staticmethod
    def _incomplete_blobs(folder: Path) -> list[Path]:
        blobs = folder / "blobs"
        if not blobs.is_dir() or blobs.is_symlink():
            return []
        return [p for p in blobs.iterdir() if p.name.endswith(".incomplete") and p.is_file() and not p.is_symlink()]

    @staticmethod
    def _has_snapshot_files(folder: Path) -> bool:
        snapshots = folder / "snapshots"
        return snapshots.is_dir() and any(p.is_file() for p in snapshots.rglob("*"))

    def list_partial_downloads(self) -> list[dict]:
        """Hub repositories holding unfinished (*.incomplete) blobs left by an interrupted
        or failed download. Repositories that are downloading right now are skipped."""
        cache = Path(self._hf_cache).expanduser()
        if not cache.is_dir():
            return []
        active = self._active_hf_repos()
        found = []
        for folder in sorted(cache.glob("models--*")):
            if not folder.is_dir() or folder.is_symlink():
                continue
            repo_id = folder.name[len("models--"):].replace("--", "/", 1)
            if repo_id.lower() in active:
                continue
            try:
                partial = self._incomplete_blobs(folder)
                if not partial:
                    continue
                size = sum(p.stat().st_size for p in partial)
                modified = max(p.stat().st_mtime for p in partial)
                complete = self._has_snapshot_files(folder)
            except OSError as exc:
                logger.warning("Cannot inspect partial download %s: %s", folder, exc)
                continue
            found.append({
                "repo": repo_id, "bytes": size, "files": len(partial),
                "modified": datetime.fromtimestamp(modified, timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
                # True when finished files from an earlier download remain usable.
                "has_complete_files": complete,
                "registered": self._store.get(model_id("huggingface", repo_id)) is not None,
            })
        return found

    def delete_partial_download(self, repo_id: str) -> dict:
        """Remove a repository's unfinished blobs. When nothing usable remains and the
        model is not in the library, the leftover repository and lock folders go too."""
        folder = self._repo_folder(repo_id)
        with self._sync_lock:
            if repo_id.lower() in self._active_hf_repos():
                raise RuntimeError("This model is being downloaded. Cancel the download first.")
            if not folder.is_dir() or folder.is_symlink():
                raise FileNotFoundError(repo_id)
            freed = removed = 0
            for blob in self._incomplete_blobs(folder):
                try:
                    size = blob.stat().st_size
                    blob.unlink()
                    freed += size
                    removed += 1
                except FileNotFoundError:
                    continue
            registered = self._store.get(model_id("huggingface", repo_id)) is not None
            folder_removed = False
            if not registered and not self._has_snapshot_files(folder):
                freed += sum(p.stat().st_size for p in folder.rglob("*") if p.is_file() and not p.is_symlink())
                shutil.rmtree(folder)
                shutil.rmtree(Path(self._hf_cache).expanduser() / ".locks" / folder.name, ignore_errors=True)
                folder_removed = True
            return {"repo": repo_id, "bytes_freed": freed, "files_removed": removed,
                    "folder_removed": folder_removed}

    def delete_model(self, model_id: str) -> bool:
        with self._sync_lock:
            return self._delete_model(model_id)

    def _delete_model(self, model_id: str) -> bool:
        rec = self._store.get(model_id)
        if rec is None:
            return False
        if rec.source == "huggingface":
            if rec.ref.lower() in self._active_hf_repos():
                raise RuntimeError("This model is being downloaded. Cancel the download before deleting it.")
            self._remove_hf(rec, all_revisions=True)
        elif rec.source == "ollama":
            response = httpx.request("DELETE", f"{OLLAMA_HOST}/api/delete", json={"model": rec.ref}, timeout=30.0)
            if response.status_code != 404:
                response.raise_for_status()
        return self._store.delete(model_id)

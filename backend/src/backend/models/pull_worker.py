"""Child process that downloads one Hugging Face repo and reports byte progress.

The backend runs this separately so a cancel can simply kill it. Python-level
callbacks cannot interrupt a native (Xet) transfer, and the Hub client swallows
exceptions raised inside its progress callbacks, so killing the process is the
only cancel that takes effect immediately.

Protocol, one JSON object per stdout line (anything else is ignored):

    {"total": N}                  expected bytes, from repo metadata
    {"done": D, "total": T}       progress so far
    {"result": "ok", "path": P}   finished; P is the snapshot directory
    {"error": "...", "retryable": B, "kind": K, "url": U, "detail": "..."}
                                  failed: a plain message, whether trying again may help,
                                  what went wrong (None when unknown), a page that fixes
                                  it (or None) and the Hub client's own text

Usage: python -m backend.models.pull_worker <repo_id> <cache_dir> [file]

With a file (one GGUF variant, or an adapter's weights), only that file and the small files that
describe it are fetched.
"""
from __future__ import annotations

import glob
import json
import os
import sys
import threading
import time
from pathlib import Path

from huggingface_hub import HfApi, get_token, snapshot_download
from tqdm import tqdm

from backend.models.adapterfiles import ADAPTER_WEIGHTS, is_adapter_name
from backend.models.hubsize import DEFAULT_TIMEOUT, downloaded_siblings, ignored_patterns

_PARENT_POLL_SECONDS = 1.0
_null_sink = None


def _null():
    """A shared write sink so progress bars track state without drawing anything."""
    global _null_sink
    if _null_sink is None:
        _null_sink = open(os.devnull, "w")
    return _null_sink


class Reporter:
    """Writes protocol lines. Progress is throttled; the latest value is never lost."""

    def __init__(self, out, interval: float = 0.25):
        self._out = out
        self._interval = interval
        self._lock = threading.Lock()
        self._last_emit: float | None = None
        self._pending: dict | None = None
        self._sent: dict | None = None
        self._expected = 0
        self._cached = 0

    def _write(self, payload: dict) -> None:
        try:
            self._out.write(json.dumps(payload) + "\n")
            self._out.flush()
        except (OSError, ValueError):
            pass   # the backend went away; the parent watch ends this process

    def message(self, payload: dict) -> None:
        with self._lock:
            self._write(payload)

    def expect(self, total: int) -> None:
        """Announce the expected size (from repo metadata)."""
        with self._lock:
            self._expected = max(self._expected, total)
            self._write({"total": self._expected})

    def resume_from(self, cached: int) -> None:
        """Count bytes already complete in the cache; the bars only see the rest."""
        with self._lock:
            self._cached = max(0, int(cached))
            self._write({"done": self._cached, "total": max(self._cached, self._expected)})

    def update(self, done: int, total: int) -> None:
        with self._lock:
            self._pending = {"done": int(done) + self._cached,
                             "total": int(max(total + self._cached, self._expected))}
            now = time.monotonic()
            if self._last_emit is None or now - self._last_emit >= self._interval:
                self._emit_pending(now)

    def flush(self) -> None:
        with self._lock:
            if self._pending is not None and self._pending != self._sent:
                self._emit_pending(time.monotonic())

    def _emit_pending(self, now: float) -> None:
        self._write(self._pending)
        self._sent = self._pending
        self._last_emit = now


def _progress_bar_class(reporter: Reporter):
    """tqdm subclass feeding the reporter.

    The Hub client uses one shared byte bar whose total grows as files are
    discovered, plus a file-count bar and (for Xet files) a second byte bar that
    counts the same bytes. Only byte bars count, and progress is the largest
    absolute value among them, so nothing is double-counted.
    """
    bars: list = []
    guard = threading.Lock()

    class ProgressBar(tqdm):
        def __init__(self, *args, **kwargs):
            kwargs.pop("file", None)
            kwargs["disable"] = False   # a disabled bar would not track its position
            super().__init__(*args, file=_null(), **kwargs)
            if self.unit == "B":
                with guard:
                    bars.append(self)

        def update(self, n=1):
            result = super().update(n)
            if self.unit == "B":
                with guard:
                    done = max(int(b.n) for b in bars)
                    total = max(int(b.total or 0) for b in bars)
                reporter.update(done, total)
            return result

    return ProgressBar


# Besides the chosen variant: the small files a GGUF repo describes itself with.
_VARIANT_EXTRAS = ["*.json", "README.md", "LICENSE*"]
# An adapter repo's other JSON files are its base model's tokenizer.
_ADAPTER_EXTRAS = ["adapter_config.json", "README.md", "LICENSE*"]
_GGUF_ADAPTER_EXTRAS = ["README.md", "LICENSE*"]


def _wanted(file: str) -> list[str]:
    """What to fetch along with one file. Its name is not a pattern, whatever characters it has."""
    extras = (_ADAPTER_EXTRAS if file == ADAPTER_WEIGHTS else
              _GGUF_ADAPTER_EXTRAS if is_adapter_name(file) else _VARIANT_EXTRAS)
    return [glob.escape(file), *extras]


def _blob_name(sibling) -> str:
    """The file's name under the cache's blobs/ folder: the LFS sha256, else the git blob id."""
    lfs = getattr(sibling, "lfs", None)
    return str(getattr(lfs, "sha256", "") or getattr(sibling, "blob_id", "") or "")


def _expected_bytes(repo_id: str, cache_dir: str, file: str | None = None) -> tuple[int, int]:
    """(expected size, bytes already complete in the cache) from metadata, for the repo
    or just the variant file; (0, 0) if unavailable (progress then uses the bar's total).

    The Hub client opens no progress bar for a file that is already cached, so a
    resumed download must count those files itself or its progress restarts low.
    """
    try:
        info = HfApi().model_info(repo_id, files_metadata=True, timeout=DEFAULT_TIMEOUT)
    except Exception:  # noqa: BLE001 -- metadata is a nicety, never a reason to fail
        return 0, 0
    siblings = [s for s in (info.siblings or [])
                if file is None or getattr(s, "rfilename", None) == file]
    if file is None:
        siblings = downloaded_siblings(siblings)
    blobs = Path(cache_dir) / ("models--" + repo_id.replace("/", "--")) / "blobs"
    total = cached = 0
    for sibling in siblings:
        size = int(getattr(sibling, "size", 0) or 0)
        total += size
        name = _blob_name(sibling)
        try:
            if size and name and (blobs / name).stat().st_size == size:
                cached += size
        except OSError:
            pass
    return total, cached


def _ignore_for(repo_id: str) -> list[str]:
    """Patterns a whole-repo download skips (see hubsize.ignored_patterns); none if unknown."""
    try:
        info = HfApi().model_info(repo_id, files_metadata=False, timeout=DEFAULT_TIMEOUT)
    except Exception:  # noqa: BLE001 -- without metadata the whole repo is fetched, as before
        return []
    return ignored_patterns([getattr(s, "rfilename", "") or "" for s in (info.siblings or [])])


def _retryable(exc: BaseException) -> bool:
    """Whether a failed download may succeed if tried again.

    Missing or gated repositories, refused access and a full disk fail the same
    way every time. Everything else (dropped connections, timeouts, Xet transfer
    errors, server hiccups) is worth another attempt.
    """
    import errno
    from huggingface_hub import errors as hub_errors

    permanent = tuple(getattr(hub_errors, name) for name in (
        "RepositoryNotFoundError", "GatedRepoError", "RevisionNotFoundError",
        "EntryNotFoundError", "DisabledRepoError") if hasattr(hub_errors, name))
    if isinstance(exc, permanent):
        return False
    response = getattr(exc, "response", None)
    status = getattr(response, "status_code", None)
    if isinstance(status, int) and status in (400, 401, 403, 404, 451):
        return False
    if isinstance(exc, OSError) and exc.errno in (errno.ENOSPC, errno.EDQUOT, errno.EACCES, errno.EROFS):
        return False
    return not isinstance(exc, (ValueError, TypeError, KeyboardInterrupt))


_TOKENS_PAGE = "https://huggingface.co/settings/tokens"


def describe_failure(exc: BaseException, repo_id: str, signed_in: bool) -> dict:
    """A message a person can act on, instead of the Hub client's HTTP error text.

    kind is None for failures without a known cause (connection drops are retried
    and named by the backend once retries run out); the message is then the raw text.
    """
    import errno
    from huggingface_hub import errors as hub_errors

    page = f"https://huggingface.co/{repo_id}"
    status = getattr(getattr(exc, "response", None), "status_code", None)
    text = str(exc)

    def result(kind, message, url=None):
        return {"error": message, "kind": kind, "url": url, "detail": text}

    gated = getattr(hub_errors, "GatedRepoError", ())
    missing = getattr(hub_errors, "RepositoryNotFoundError", ())
    if isinstance(exc, gated):
        if "fine-grained" in text.lower():
            return result("token_permission",
                          "Your access token can't read gated models. Allow \u201cRead access to contents of all "
                          "public gated repos you can access\u201d for it on Hugging Face, or sign in with a read token.",
                          _TOKENS_PAGE)
        if status == 401 or not signed_in:
            return result("sign_in_required",
                          "This model is gated. Sign in to Hugging Face in Settings, then request access "
                          "on its model page.", page)
        return result("access_required",
                      "Your Hugging Face account doesn't have access to this model yet. Request access on its "
                      "model page, then retry once the owner approves it.", page)
    if isinstance(exc, missing):
        return result("not_found",
                      "This model wasn't found on Hugging Face. It may have been renamed or removed, or be "
                      "private" + ("." if signed_in else " (sign in to Hugging Face to see your private models)."))
    if status == 401 and signed_in:
        return result("token_rejected", "Hugging Face rejected your saved token. Sign in again in Settings.")
    if isinstance(exc, OSError) and exc.errno in (errno.ENOSPC, errno.EDQUOT):
        return result("disk_full", "There isn't enough disk space to finish. Free some space and retry; "
                                   "the parts already downloaded are kept.")
    if isinstance(exc, OSError) and exc.errno in (errno.EACCES, errno.EROFS):
        return result("cache_unwritable", "The model cache folder can't be written to. Check its permissions "
                                          "(Settings \u2192 Storage & privacy shows where it is).")
    return result(None, text or type(exc).__name__)


def _start_parent_watch(interval: float = _PARENT_POLL_SECONDS) -> None:
    """Exit if the backend dies, so a killed backend cannot leave a download running."""
    parent = os.getppid()
    if parent == 1:
        os._exit(3)

    def watch():
        if sys.platform == "win32":
            # Windows retains the original parent PID after it exits. Wait on
            # its process handle instead of polling getppid().
            import ctypes
            from ctypes import wintypes
            kernel = ctypes.WinDLL("kernel32", use_last_error=True)
            kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
            kernel.OpenProcess.restype = wintypes.HANDLE
            kernel.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
            kernel.WaitForSingleObject.restype = wintypes.DWORD
            kernel.CloseHandle.argtypes = [wintypes.HANDLE]
            kernel.CloseHandle.restype = wintypes.BOOL
            handle = kernel.OpenProcess(0x00100000, False, parent)  # SYNCHRONIZE
            if handle:
                try:
                    kernel.WaitForSingleObject(handle, 0xFFFFFFFF)
                finally:
                    kernel.CloseHandle(handle)
            os._exit(3)
        while os.getppid() == parent:
            time.sleep(interval)
        os._exit(3)

    threading.Thread(target=watch, name="parent-watch", daemon=True).start()


def main(argv: list[str] | None = None, out=None) -> int:
    argv = sys.argv[1:] if argv is None else argv
    reporter = Reporter(out if out is not None else sys.stdout)
    if len(argv) not in (2, 3):
        reporter.message({"error": "usage: pull_worker <repo_id> <cache_dir> [file]"})
        return 2
    repo_id, cache_dir = argv[0], argv[1]
    file = argv[2] if len(argv) == 3 else None
    _start_parent_watch()
    try:
        total, cached = _expected_bytes(repo_id, cache_dir, file)
        if total:
            reporter.expect(total)
        if cached:
            reporter.resume_from(cached)
        options = ({"allow_patterns": _wanted(file)} if file else
                   {"ignore_patterns": ignore} if (ignore := _ignore_for(repo_id)) else {})
        path = snapshot_download(
            repo_id=repo_id, cache_dir=cache_dir,
            tqdm_class=_progress_bar_class(reporter), local_files_only=False, **options)
        reporter.flush()
        reporter.message({"result": "ok", "path": str(path)})
        return 0
    except Exception as exc:  # noqa: BLE001
        reporter.flush()
        try:
            signed_in = get_token() is not None
        except Exception:  # noqa: BLE001
            signed_in = False
        reporter.message({**describe_failure(exc, repo_id, signed_in), "retryable": _retryable(exc)})
        return 1


if __name__ == "__main__":
    sys.exit(main())

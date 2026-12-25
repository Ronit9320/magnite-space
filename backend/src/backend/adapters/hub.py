"""LoRA adapters published on the Hugging Face Hub: which ones exist for a model, and installing one."""
from __future__ import annotations

import concurrent.futures
from datetime import datetime, timezone
import hashlib
import itertools
import json
import logging
from pathlib import Path
import shutil

from backend.adapters.linking import config_fields
from backend.adapters.schemas import AdapterRecord
from backend.adapters.validation import validate_weights
from backend.models.adapterfiles import is_adapter_name, repo_adapter_kind
from backend.models.hubmetadata import tagged_base
from backend.models.resolution import has_transformer_weights

logger = logging.getLogger(__name__)

WEIGHTS = "adapter_model.safetensors"
_SCAN_PAGES = 3          # merged full models carry the adapter tag too: look past this many pages of them
_SIZE_TIMEOUT = 8.0
MAX_OFFSET = 1000


def hub_adapter_id(repo: str) -> str:
    return "hub-" + hashlib.sha256(repo.lower().encode("utf-8")).hexdigest()[:12]


def original_model(repo: str, tags: list[str]) -> str:
    """The model a quantized repository was made from: adapters are published for that one."""
    return tagged_base(tags, "quantized") or repo


def base_is_downloaded(registry, base: str) -> bool:
    """Whether the original weights PEFT needs are in the Library (a GGUF of the model is not enough)."""
    return base_record(registry, base) is not None


def base_record(registry, base: str):
    for record in registry.list_models():
        if (record.source != "ollama" and record.ref.lower() == base.lower() and record.status == "ready"
                and has_transformer_weights(Path(record.path))):
            return record
    return None


def install_adapter(store, root: Path, snapshot: Path, repo: str, base_model: str) -> AdapterRecord:
    """Check a downloaded adapter, move it to its own folder under `root` and register it.
    A copy that is already installed is only replaced once the new one is in place."""
    validate_weights(snapshot)
    config = json.loads((snapshot / "adapter_config.json").read_text(encoding="utf-8"))
    adapter_id = hub_adapter_id(repo)
    target, fresh, old = root / adapter_id, root / f".new-{adapter_id}", root / f".old-{adapter_id}"
    for leftover in (fresh, old):
        shutil.rmtree(leftover, ignore_errors=True)
    fresh.mkdir(parents=True)
    try:
        for entry in snapshot.iterdir():
            if entry.is_file():   # usually a link into the private cache's blobs, which are ours to move
                shutil.move(entry.resolve(), fresh / entry.name)
        existing = store.get(adapter_id)
        record = AdapterRecord(
            id=adapter_id, name=existing.name if existing else repo.rsplit("/", 1)[-1], base_model=base_model,
            **config_fields(config), path=str(target),
            size_mb=round((fresh / WEIGHTS).stat().st_size / 1e6, 1),
            trained_at=datetime.now(timezone.utc).isoformat(),
            meta={"hub": {"repo": repo, "revision": snapshot.name,
                          "config_base": str(config.get("base_model_name_or_path") or "")}})
        if target.exists():
            target.rename(old)
        try:
            fresh.rename(target)
            store.upsert(record)
        except Exception:
            shutil.rmtree(target, ignore_errors=True)
            if old.exists():
                old.rename(target)
            raise
    finally:
        shutil.rmtree(fresh, ignore_errors=True)
    shutil.rmtree(old, ignore_errors=True)
    return record


def _names(info) -> list[str]:
    return [getattr(s, "rfilename", "") or "" for s in (getattr(info, "siblings", None) or [])]


def _weights_size(api, repo: str) -> int | None:
    try:
        info = api.model_info(repo, files_metadata=True, timeout=_SIZE_TIMEOUT)
        return next((s.size for s in info.siblings or [] if s.rfilename == WEIGHTS), None)
    except Exception as exc:  # noqa: BLE001 -- a missing size must never break the list
        logger.debug("No adapter size for %s: %s", repo, exc)
        return None


def _add_sizes(api, rows: list[dict]) -> None:
    wanted = [row for row in rows if row["kind"] == "peft"]
    if not wanted:
        return
    pool = concurrent.futures.ThreadPoolExecutor(max_workers=6, thread_name_prefix="adapter-size")
    futures = {pool.submit(_weights_size, api, row["repo_id"]): row for row in wanted}
    done, _ = concurrent.futures.wait(futures, timeout=_SIZE_TIMEOUT)
    for future in done:
        futures[future]["size_bytes"] = future.result()
    pool.shutdown(wait=False, cancel_futures=True)


def list_hub_adapters(registry, store, repo: str, limit: int, offset: int) -> dict:
    """One page of the adapters made for a model, most downloaded first."""
    from backend.models.registry import _utc_text

    api = registry.hub_api
    info = api.model_info(repo, files_metadata=True, timeout=12)
    base = original_model(repo, list(getattr(info, "tags", None) or []))
    in_repo = [{"path": s.rfilename, "size_bytes": s.size, "kind": "gguf"}
               for s in (info.siblings or []) if is_adapter_name(s.rfilename)]
    scan = limit * _SCAN_PAGES
    found = api.list_models(filter=f"base_model:adapter:{base}", sort="downloads", limit=offset + scan + 1,
                            expand=["siblings", "downloads", "likes", "gated", "tags", "lastModified"])
    rows: list[dict] = []
    seen = 0
    more = False
    for item in itertools.islice(found, offset, None):
        if len(rows) == limit or seen == scan:
            more = True
            break
        seen += 1
        kind = repo_adapter_kind(_names(item))
        if not kind:
            continue
        record = store.get(hub_adapter_id(item.id))
        rows.append({
            "repo_id": item.id, "kind": kind, "size_bytes": None,
            "downloads": getattr(item, "downloads", 0) or 0, "likes": getattr(item, "likes", 0) or 0,
            "gated": bool(getattr(item, "gated", False)),
            "last_modified": _utc_text(getattr(item, "last_modified", None)),
            "downloaded": record is not None, "adapter_id": record.id if record else "",
        })
    _add_sizes(api, rows)
    downloaded = base_is_downloaded(registry, base)
    following = offset + seen
    return {"base": base, "base_downloaded": downloaded,
            "base_bytes": None if downloaded else registry.repo_sizes([base], timeout=_SIZE_TIMEOUT)[base],
            "in_repo": in_repo, "adapters": rows, "next_offset": following if more and following <= MAX_OFFSET else None}

"""LoRA adapters published on the Hugging Face Hub: which ones exist for a model, and installing one."""
from __future__ import annotations

import concurrent.futures
from datetime import datetime, timezone
import hashlib
import itertools
import json
import logging
from pathlib import Path, PurePosixPath
import re
import shutil

from backend.adapters.gguf_fit import DAMAGED, check_adapter_file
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
# File names that say nothing about the adapter, such as "ggml-adapter-model-f16.gguf".
_GENERIC_NAME = re.compile(r"(?:(?:ggml|gguf|adapter|model|lora|bf16|f16|f32|q8_0)(?:[-_.]|$))+", re.IGNORECASE)


def hub_adapter_id(repo: str, file: str = "") -> str:
    """One ID per repository, and one for each GGUF file in it."""
    key = repo.lower() + (f"\n{file}" if file else "")
    return "hub-" + hashlib.sha256(key.encode("utf-8")).hexdigest()[:12]


def is_gguf(rec: AdapterRecord) -> bool:
    """Whether llama.cpp runs this adapter, on a GGUF model. All others are PEFT adapters."""
    return rec.meta.get("format") == "gguf"


def gguf_path(rec: AdapterRecord) -> Path:
    return Path(rec.path) / str(rec.meta.get("file") or "")


def gguf_name(repo: str, file: str) -> str:
    stem = PurePosixPath(file).stem
    return repo.rsplit("/", 1)[-1] if _GENERIC_NAME.fullmatch(stem) else stem


def repo_files(info) -> dict[str, int | None]:
    """A repository's file names and sizes, as far as the Hub gave them."""
    return {s.rfilename: getattr(s, "size", None) for s in (getattr(info, "siblings", None) or [])}


def gguf_files(store, repo: str, files: dict[str, int | None]) -> list[dict]:
    """The GGUF adapters among a repository's files, and which of them are installed."""
    found = []
    for path, size in files.items():
        if (is_adapter_name(path) and "mmproj" not in path.lower() and "\\" not in path
                and ".." not in PurePosixPath(path).parts and not path.startswith("/")):
            record = store.get(hub_adapter_id(repo, path))
            found.append({"path": path, "size_bytes": size,
                          "downloaded": record is not None, "adapter_id": record.id if record else ""})
    return found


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
    """Check a downloaded PEFT adapter, move it to its own folder under `root` and register it."""
    validate_weights(snapshot)
    config = json.loads((snapshot / "adapter_config.json").read_text(encoding="utf-8"))
    adapter_id = hub_adapter_id(repo)
    existing = store.get(adapter_id)
    return _install(store, root, [entry for entry in snapshot.iterdir() if entry.is_file()], AdapterRecord(
        id=adapter_id, name=existing.name if existing else repo.rsplit("/", 1)[-1], base_model=base_model,
        **config_fields(config), path=str(root / adapter_id),
        size_mb=round((snapshot / WEIGHTS).stat().st_size / 1e6, 1),
        trained_at=datetime.now(timezone.utc).isoformat(),
        meta={"hub": {"repo": repo, "revision": snapshot.name,
                      "config_base": str(config.get("base_model_name_or_path") or "")}}))


def install_gguf_adapter(store, root: Path, snapshot: Path, repo: str, file: str, base_model: str) -> AdapterRecord:
    """The same for one GGUF adapter file of a repository."""
    source = snapshot / file
    if not source.is_file():
        raise ValueError(DAMAGED)
    adapter = check_adapter_file(source)
    adapter_id, name = hub_adapter_id(repo, file), PurePosixPath(file).name
    existing = store.get(adapter_id)
    remembered = {"model": existing.meta["model"]} if existing and existing.meta.get("model") else {}
    extras = [entry for entry in snapshot.iterdir() if entry.is_file() and entry.name != name]
    return _install(store, root, [source, *extras], AdapterRecord(
        id=adapter_id, name=existing.name if existing else gguf_name(repo, file), base_model=base_model,
        architecture=adapter.architecture, rank=adapter.rank, alpha=round(adapter.alpha),
        target_modules=",".join(adapter.targets), path=str(root / adapter_id),
        size_mb=round(source.stat().st_size / 1e6, 1), trained_at=datetime.now(timezone.utc).isoformat(),
        meta={"format": "gguf", "file": name, "hub": {"repo": repo, "revision": snapshot.name, "file": file},
              **remembered}))


def _install(store, root: Path, files: list[Path], record: AdapterRecord) -> AdapterRecord:
    """Move the files into the record's folder and register it.
    A copy that is already installed is only replaced once the new one is in place."""
    target, fresh, old = root / record.id, root / f".new-{record.id}", root / f".old-{record.id}"
    for leftover in (fresh, old):
        shutil.rmtree(leftover, ignore_errors=True)
    fresh.mkdir(parents=True)
    try:
        for entry in files:   # usually a link into the private cache's blobs, which are ours to move
            shutil.move(entry.resolve(), fresh / entry.name)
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


def _file_sizes(api, repo: str) -> dict[str, int | None]:
    try:
        return repo_files(api.model_info(repo, files_metadata=True, timeout=_SIZE_TIMEOUT))
    except Exception as exc:  # noqa: BLE001 -- a missing size must never break the list
        logger.debug("No adapter sizes for %s: %s", repo, exc)
        return {}


def _add_sizes(api, rows: list[dict]) -> None:
    wanted = [row for row in rows if row["kind"] == "peft" or row["files"]]
    if not wanted:
        return
    pool = concurrent.futures.ThreadPoolExecutor(max_workers=6, thread_name_prefix="adapter-size")
    futures = {pool.submit(_file_sizes, api, row["repo_id"]): row for row in wanted}
    done, _ = concurrent.futures.wait(futures, timeout=_SIZE_TIMEOUT)
    for future in done:
        row, sizes = futures[future], future.result()
        if row["kind"] == "peft":
            row["size_bytes"] = sizes.get(WEIGHTS)
        for file in row["files"]:
            file["size_bytes"] = sizes.get(file["path"])
    pool.shutdown(wait=False, cancel_futures=True)


def list_hub_adapters(registry, store, repo: str, limit: int, offset: int) -> dict:
    """One page of the adapters made for a model, most downloaded first."""
    from backend.models.registry import _utc_text

    api = registry.hub_api
    info = api.model_info(repo, files_metadata=True, timeout=12)
    base = original_model(repo, list(getattr(info, "tags", None) or []))
    in_repo = [{**file, "kind": "gguf"} for file in gguf_files(store, repo, repo_files(info))]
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
        kind = repo_adapter_kind(repo_files(item))
        if not kind:
            continue
        record = store.get(hub_adapter_id(item.id))
        rows.append({
            "repo_id": item.id, "kind": kind, "size_bytes": None,
            "downloads": getattr(item, "downloads", 0) or 0, "likes": getattr(item, "likes", 0) or 0,
            "gated": bool(getattr(item, "gated", False)),
            "last_modified": _utc_text(getattr(item, "last_modified", None)),
            "downloaded": record is not None, "adapter_id": record.id if record else "",
            "files": gguf_files(store, item.id, repo_files(item)),
        })
    _add_sizes(api, rows)
    downloaded = base_is_downloaded(registry, base)
    following = offset + seen
    return {"base": base, "base_downloaded": downloaded,
            "base_bytes": None if downloaded else registry.repo_sizes([base], timeout=_SIZE_TIMEOUT)[base],
            "in_repo": in_repo, "adapters": rows, "next_offset": following if more and following <= MAX_OFFSET else None}

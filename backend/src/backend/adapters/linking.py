"""Adapters found on the device, added to the list where they are (linked, never copied)."""
from __future__ import annotations

import hashlib
import json
import os
from datetime import datetime, timezone
from pathlib import Path

from backend.adapters.schemas import AdapterRecord
from backend.adapters.store import AdapterStore

WEIGHTS = ("adapter_model.safetensors", "adapter_model.bin")


def config_fields(config: dict) -> dict:
    """The record fields an adapter_config.json describes."""
    targets = config.get("target_modules") or []
    return {"rank": int(config.get("r") or 0), "alpha": int(config.get("lora_alpha") or 0),
            "target_modules": ",".join(targets) if isinstance(targets, list) else str(targets)}


def link_adapter(store: AdapterStore, path: Path, place: str, base_model: str) -> AdapterRecord:
    """Add (or refresh) a linked PEFT adapter folder. Its rank, alpha and target modules come from
    its own adapter_config.json; removing the record later never deletes the folder."""
    path = Path(path).resolve(strict=True)
    try:
        config = json.loads((path / "adapter_config.json").read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        raise ValueError(f"Unreadable adapter_config.json in {path}") from exc
    if not isinstance(config, dict):
        raise ValueError(f"Unreadable adapter_config.json in {path}")
    adapter_id = "lnk-" + hashlib.sha256(os.fsencode(os.path.normcase(path))).hexdigest()[:12]
    existing = store.get(adapter_id)
    weights = sum((path / name).stat().st_size for name in WEIGHTS if (path / name).is_file())
    record = AdapterRecord(
        id=adapter_id,
        name=existing.name if existing else path.name,
        base_model=base_model or str(config.get("base_model_name_or_path") or ""),
        **config_fields(config),
        method="lora",
        path=str(path),
        size_mb=round(weights / 1e6, 1),
        trained_at=existing.trained_at if existing else datetime.now(timezone.utc).isoformat(),
        meta={"linked": True, "found_in": place},
    )
    store.upsert(record)
    return record

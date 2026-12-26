"""POST /attachments/extract: read a file the user attached to a message (see backend.attachments)."""
from __future__ import annotations

from fastapi import APIRouter, HTTPException
from pydantic import BaseModel, Field

from backend.attachments import AttachmentError, extract, measure
from backend.inference.engines.base import EngineUnloaded
from backend.inference.supervisor import get_supervisor

router = APIRouter(prefix="/attachments", tags=["attachments"])


class ExtractRequest(BaseModel):
    path: str = Field(min_length=1, max_length=4096)
    max_tokens: int = Field(default=256, ge=1, le=8192, description="Tokens kept free for the reply")


def _engine():
    try:
        return get_supervisor().current_engine()
    except RuntimeError:   # nothing loaded
        return None


@router.post("/extract")
def extract_attachment(body: ExtractRequest):
    # A plain def: PDF extraction and tokenizing block, so FastAPI runs this in its thread pool.
    try:
        item = extract(body.path)
        try:
            fit = measure(item, _engine(), body.max_tokens)
        except EngineUnloaded:   # unloaded between looking the engine up and counting
            fit = measure(item, None, body.max_tokens)
    except AttachmentError as exc:
        headers = {"X-Magnite-Runtime": "rag"} if exc.code == "pdf_unavailable" else None
        raise HTTPException(status_code=422, detail={"code": exc.code, "message": exc.message}, headers=headers) from None
    return {"name": item.name, "path": item.path, "kind": item.kind, "bytes": item.bytes,
            "chars": len(item.text), **fit, "text": item.text}

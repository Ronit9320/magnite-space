from __future__ import annotations

import json
import time
import uuid
import asyncio
import anyio
from contextlib import aclosing, suppress
from typing import Literal

from fastapi import APIRouter, HTTPException, Request
from fastapi.responses import JSONResponse, StreamingResponse, Response
from pydantic import BaseModel, Field, field_validator

from backend.inference.context import (drop_to_fit, fill_of, split_for_compaction, strip_thinking,
                                       summarize_prompt, summary_message)
from backend.inference.schemas import (ChatMessage, ChatRequest, ChatRole, CompactRequest, CompactResult,
                                       CompletionRequest, ContextUsage, ContextUsageRequest,
                                       ExpectedSelection, InferenceStatus)
from backend.inference.engines.base import EngineUnloaded
from backend.inference.engines.llamacpp import GraphicsLoadError
from backend.inference.engines.streaming import run_blocking
from backend.inference.supervisor import EngineUnavailable, InferenceBusy, ModelChanged, TorchUnavailable, get_supervisor
from backend.rag.context import EmbeddingsUnavailable, pack_context, retrieve_chunks
from backend.request_work import request_work, watch_disconnect, ClientDisconnected

router = APIRouter(prefix="/inference", tags=["inference"])


# Above this many characters the context meter estimates instead of tokenizing (~250k tokens).
MAX_METER_CHARS = 1_000_000


class AdapterActivateRequest(BaseModel):
    expected_adapter_revision: str | None = None
    expected_selection: ExpectedSelection | None = None
    expected_revision: str | None = None
    adapter_id: str = ""
    # The Library ID of the GGUF model to use it with, or "original" for the model a standard adapter was
    # trained on. Left out: the last choice.
    model: str = Field(default="", max_length=500)


def _sse(data: str) -> str:
    return f"data: {json.dumps(data)}\n\n"


def _with_rag_context(req: ChatRequest, engine, citations=None) -> list[ChatMessage]:
    messages = list(req.messages)
    limit = engine.context_size() - req.max_tokens
    if engine.count_messages(messages) > limit:
        raise ValueError("Conversation plus requested output exceeds the model context. Start a new chat or reduce max tokens.")
    if not (req.rag and req.rag.enabled):
        return messages
    last_user = next((m for m in reversed(messages) if m.role == ChatRole.user), None)
    if last_user is None:
        raise ValueError("RAG requires a user message")
    chunks = retrieve_chunks(last_user.content, req.rag.top_k, req.rag.min_score, req.rag.document_ids)

    def fits(text: str) -> bool:
        return engine.count_messages([ChatMessage(role=ChatRole.system, content=text)] + messages) <= limit

    context, used = pack_context(chunks, fits)
    if citations is not None:
        for chunk in used:
            citations.append({"document_name": chunk.document_name, "index": chunk.index, "text": chunk.text})
    return [ChatMessage(role=ChatRole.system, content=context)] + messages


@router.get("/status", response_model=InferenceStatus)
def status():
    return get_supervisor().status()


@router.post("/context-usage", response_model=ContextUsage)
def context_usage(req: ContextUsageRequest):
    """How full the loaded model's context is. Read-only: never takes the operation lock."""
    try:
        engine = get_supervisor().current_engine()
    except RuntimeError as exc:
        raise HTTPException(status_code=409, detail=str(exc)) from exc
    try:
        limit = engine.context_size()
        chars = sum(len(m.content) for m in req.messages)
        if chars > MAX_METER_CHARS:
            # Far beyond any local model's context: report "full" without spending seconds tokenizing it.
            used = chars // 3
            return ContextUsage(used=used, reserved=req.max_tokens, limit=limit,
                                fill=fill_of(used, req.max_tokens, limit), exact=False)
        used = engine.count_messages(req.messages)
    except EngineUnloaded as exc:   # unloaded between looking the engine up and counting
        raise HTTPException(status_code=409, detail=str(exc)) from exc
    return ContextUsage(used=used, reserved=req.max_tokens, limit=limit,
                        fill=fill_of(used, req.max_tokens, limit),
                        exact=engine.name == "torch" or engine.name == "vllm" and not engine.estimates_tokens)


async def _summarize(engine, prompt: list[ChatMessage]) -> str:
    parts: list[str] = []
    async with aclosing(engine.chat_stream(prompt, max_tokens=256, temperature=0.2, top_p=0.95)) as stream:
        async for delta in stream:
            parts.append(delta)
    return strip_thinking("".join(parts))


@router.post("/compact", response_model=CompactResult)
async def compact(req: CompactRequest, request: Request):
    """Summarize the older part of a chat so it fits again; fall back to dropping old messages."""
    sup = get_supervisor()
    try:
        with sup.operation():
            engine = sup.current_engine()
            split = split_for_compaction(req.messages, req.keep_recent)
            if split == 0:
                return CompactResult(summary=req.previous_summary, covered=0, method="summary")
            limit = engine.context_size()
            # Compaction cannot help when the reply reserve alone fills the window, or the
            # recent messages we must keep already exceed the target: skip the slow summary.
            if req.max_tokens >= limit or fill_of(await run_blocking(engine.count_messages, req.messages[split:]),
                                                 req.max_tokens, limit) >= req.target_fill:
                return CompactResult(summary=req.previous_summary, covered=0, method="summary")
            work = asyncio.create_task(_summarize(engine, summarize_prompt(req.messages[:split], req.previous_summary)))
            stop_watching = asyncio.Event()
            watcher = asyncio.create_task(watch_disconnect(request, stop_watching))
            try:
                done, _ = await asyncio.wait((work, watcher), return_when=asyncio.FIRST_COMPLETED)
                if work not in done:
                    work.cancel()
                    with anyio.CancelScope(shield=True), suppress(asyncio.CancelledError, Exception):
                        await work
                    return Response(status_code=499)
                try:
                    summary = work.result()
                except Exception:  # noqa: BLE001 - any engine failure falls back to dropping
                    summary = ""
            finally:
                stop_watching.set()
                with anyio.CancelScope(shield=True), suppress(asyncio.CancelledError):
                    await watcher
            if summary:
                remaining = [summary_message(summary)] + req.messages[split:]
                if fill_of(await run_blocking(engine.count_messages, remaining),
                           req.max_tokens, limit) < req.target_fill:
                    return CompactResult(summary=summary, covered=split, method="summary")
            covered = await run_blocking(drop_to_fit, engine.count_messages, req.messages, req.previous_summary,
                                         req.max_tokens, limit, req.target_fill)
            return CompactResult(summary=req.previous_summary, covered=covered, method="dropped")
    except InferenceBusy as exc:
        return _busy(exc)
    except RuntimeError as exc:
        raise HTTPException(status_code=409, detail=str(exc)) from exc


def _busy(exc: InferenceBusy):
    return JSONResponse(status_code=409, content={"code": "busy", "detail": str(exc)})


@router.post("/adapter", response_model=InferenceStatus)
async def set_adapter(body: AdapterActivateRequest, request: Request):
    """Activate (or clear) an adapter for the current inference session.

    Switching adapters restarts the engine: on the adapter's base model for PEFT weights, or on the
    chosen GGUF model, for which a PEFT adapter is converted first. An empty ``adapter_id`` clears the active adapter.
    """
    sup = get_supervisor()
    adapter_id = (body.adapter_id or "").strip()
    try:
        if not adapter_id:
            await request_work(request, lambda cancelled: sup.deactivate_adapter(body.expected_selection))
        else:
            await request_work(request, lambda cancelled: sup.activate_adapter(
                adapter_id, cancelled, body.model.strip(), body.expected_selection, body.expected_revision,
                body.expected_adapter_revision))
    except ModelChanged as exc:
        return JSONResponse(status_code=409, content={"code": "model_changed", "detail": str(exc)})
    except InferenceBusy as exc:
        return _busy(exc)
    except ClientDisconnected:
        return Response(status_code=499)
    except TorchUnavailable as exc:
        raise HTTPException(status_code=409, detail=str(exc), headers={"X-Magnite-Runtime": "torch-ml"}) from exc
    except GraphicsLoadError as exc:
        raise HTTPException(status_code=409, detail=str(exc), headers={"X-Magnite-Runtime": "graphics"}) from exc
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc
    except Exception as exc:  # noqa: BLE001
        raise HTTPException(status_code=500, detail=str(exc)) from exc
    return sup.status()


class SelectionGuard(BaseModel):
    expected_selection: ExpectedSelection | None = None


class LoadRequest(SelectionGuard):
    expected_revision: str | None = None
    model: str = Field(min_length=1)
    engine: Literal["llamacpp", "vllm", "torch", "ollama"] | None = None


class RuntimeSettings(BaseModel):
    engine_override: int = Field(0, ge=0, le=2)
    # Tokens for the next load, 0 for automatic. Left out: unchanged.
    context_size: int | None = Field(None, ge=0, le=1_048_576)

    use_gpu: bool | None = None   # for the next llama.cpp load; left out: unchanged

    @field_validator("context_size")
    @classmethod
    def _usable(cls, value):
        if value and value < 512:
            raise ValueError("Context size must be 0 (automatic) or at least 512 tokens")
        return value


@router.post("/settings")
def runtime_settings(body: RuntimeSettings):
    sup = get_supervisor()
    sup.engine_override = body.engine_override
    if body.context_size is not None:
        sup.context_size = body.context_size
    if body.use_gpu is not None:
        sup.use_gpu = body.use_gpu
    return {"engine_override": sup.engine_override, "context_size": sup.context_size, "use_gpu": sup.use_gpu}


@router.post("/load")
async def load_model(body: LoadRequest, request: Request):
    try:
        await request_work(request, lambda cancelled:
                           get_supervisor().load_model(body.model.strip(), body.engine, cancelled,
                                                       body.expected_selection, body.expected_revision))
    except ModelChanged as exc:
        return JSONResponse(status_code=409, content={"code": "model_changed", "detail": str(exc)})
    except InferenceBusy as exc:
        return _busy(exc)
    except GraphicsLoadError as exc:
        raise HTTPException(status_code=409, detail=str(exc), headers={"X-Magnite-Runtime": "graphics"}) from exc
    except ClientDisconnected:
        return Response(status_code=499)
    except TorchUnavailable as exc:
        raise HTTPException(status_code=409, detail=str(exc), headers={"X-Magnite-Runtime": "torch-ml"}) from exc
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc
    except Exception as exc:
        raise HTTPException(status_code=500, detail=str(exc)) from exc
    return get_supervisor().status()


@router.post("/unload")
def unload_model(body: SelectionGuard | None = None):
    try:
        get_supervisor().unload(body.expected_selection if body else None)
    except ModelChanged as exc:
        return JSONResponse(status_code=409, content={"code": "model_changed", "detail": str(exc)})
    except InferenceBusy as exc:
        return _busy(exc)
    return {"status": "unloaded"}


class InferenceStreamResponse(StreamingResponse):
    """Close workers even when ASGI send fails between generator iterations."""

    def __init__(self, events, source):
        super().__init__(events, media_type="text/event-stream")
        self.source = source

    async def __call__(self, scope, receive, send):
        try:
            await super().__call__(scope, receive, send)
        finally:
            with anyio.CancelScope(shield=True):
                await self.body_iterator.aclose()
                await self.source.aclose()


async def _first_token(gen, request):
    stop_watching = asyncio.Event()
    token = asyncio.create_task(anext(gen, None))
    disconnect = asyncio.create_task(watch_disconnect(request, stop_watching))
    try:
        done, _ = await asyncio.wait((token, disconnect), return_when=asyncio.FIRST_COMPLETED)
        if token in done:
            return await token
        raise asyncio.CancelledError("Client disconnected before generation started")
    finally:
        # Request.is_disconnected uses an AnyIO cancellation scope. A task.cancel
        # racing that scope can be swallowed, so stop this watcher explicitly.
        stop_watching.set()
        if not token.done():
            token.cancel()
        with anyio.CancelScope(shield=True):
            with suppress(asyncio.CancelledError):
                await disconnect
            with suppress(asyncio.CancelledError, Exception):
                await token


async def _response(gen, stream, model, chat_response=True, request=None, citations=None, outcome=None):
    # "length" means the reply used up max_tokens, so it stops mid-way.
    def finish_reason():
        return (outcome or {}).get("finish_reason") or "stop"

    # Advance once before sending HTTP headers so startup errors get a proper status.
    try:
        first = await _first_token(gen, request) if request is not None else await anext(gen, None)
    except asyncio.CancelledError:
        with anyio.CancelScope(shield=True):
            await gen.aclose()
        return Response(status_code=499)
    except InferenceBusy as exc:
        await gen.aclose()
        return _busy(exc)
    except (ValueError, EngineUnavailable, EngineUnloaded, EmbeddingsUnavailable) as exc:
        await gen.aclose()
        headers = {"X-Magnite-Runtime": "rag"} if isinstance(exc, EmbeddingsUnavailable) else None
        raise HTTPException(status_code=400, detail=str(exc), headers=headers) from exc
    except Exception as exc:
        await gen.aclose()
        raise HTTPException(status_code=500, detail=str(exc)) from exc

    if not stream:
        try:
            async with aclosing(gen):
                parts = [first or ""]
                while True:
                    delta = (await _first_token(gen, request) if request is not None
                             else await anext(gen, None))
                    if delta is None:
                        break
                    parts.append(delta)
                text = "".join(parts)
        except asyncio.CancelledError:
            with anyio.CancelScope(shield=True):
                await gen.aclose()
            return Response(status_code=499)
        except Exception as exc:
            raise HTTPException(status_code=500, detail=str(exc)) from exc
        choice = {"index": 0, "finish_reason": finish_reason()}
        choice.update({"message": {"role": "assistant", "content": text}} if chat_response else {"text": text})
        return {"id": "magnite-" + uuid.uuid4().hex, "created": int(time.time()),
                "model": model, "object": "chat.completion" if chat_response else "text_completion",
                "choices": [choice]}

    async def events():
        async with aclosing(gen):
            try:
                if citations:
                    yield _sse({"sources": citations})
                if first:
                    yield _sse({"delta": first})
                async for delta in gen:
                    yield _sse({"delta": delta})
                yield _sse({"done": True, "finish_reason": finish_reason()})
            except Exception as exc:
                yield _sse({"error": str(exc)})
    return InferenceStreamResponse(events(), gen)


def _validate_model(requested, sup):
    if not requested or requested == sup.model_ref:
        return
    from backend.models.resolution import resolve_base, registered_model
    resolved = (registered_model(requested).ref if requested.startswith("ollama:")
                else resolve_base(requested))
    if resolved != sup.model_ref:
        raise ValueError(f"Requested model '{requested}' is not the loaded model '{sup.model_ref}'")


def _prepare_chat(req, sup, engine, citations):
    _validate_model(req.model, sup)
    return _with_rag_context(req, engine, citations)


@router.post("/chat")
async def chat(req: ChatRequest, request: Request):
    sup = get_supervisor()
    citations = []
    outcome = {}
    gen = sup.chat_stream(req.messages, max_tokens=req.max_tokens,
                          temperature=req.temperature, top_p=req.top_p, outcome=outcome,
                          prepare=lambda engine: _prepare_chat(req, sup, engine, citations))
    return await _response(gen, req.stream, sup.model_ref, request=request, citations=citations,
                           outcome=outcome)


@router.post("/completion")
async def completion(req: CompletionRequest, request: Request):
    if not req.prompt.strip():
        raise HTTPException(status_code=400, detail="prompt must not be empty")
    sup = get_supervisor()
    def prepare(engine):
        _validate_model(req.model, sup)
        if engine.count_tokens(req.prompt) + req.max_tokens > engine.context_size():
            raise ValueError("Prompt and requested output exceed the model context window")
        return req.prompt
    outcome = {}
    gen = sup.complete_stream(req.prompt, max_tokens=req.max_tokens,
                              temperature=req.temperature, prepare=prepare, outcome=outcome)
    return await _response(gen, req.stream, sup.model_ref, chat_response=False, request=request, outcome=outcome)

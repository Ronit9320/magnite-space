from __future__ import annotations

import json
import logging
import re
import threading
import time
from contextlib import aclosing

import httpx

from backend.inference.engines.base import FALLBACK_CONTEXT, BaseEngine
from backend.inference.engines.remote import raise_for_status, refusal
from backend.models.registry import OLLAMA_HOST

logger = logging.getLogger(__name__)

# Context asked for when neither Magnite's Context size, the model nor the Ollama service sets one.
# Ollama's own default is 4,096 tokens on GPUs under 24 GB.
DEFAULT_CONTEXT = 8192
_PROBE_SECONDS = 3.0
_probe_lock = threading.Lock()
_probed: tuple[float, bool] = (float("-inf"), False)


def not_running() -> str:
    return f"Ollama is not answering at {OLLAMA_HOST}. Start Ollama and try again."


def is_running() -> bool:
    """Whether the Ollama service answers. The result is kept for a few seconds: status is polled."""
    global _probed
    with _probe_lock:
        if time.monotonic() - _probed[0] < _PROBE_SECONDS:
            return _probed[1]
        try:
            running = httpx.get(f"{OLLAMA_HOST}/api/version", timeout=0.5).status_code == 200
        except httpx.HTTPError:
            running = False
        _probed = (time.monotonic(), running)
        return running


def trained_context(show: dict) -> int | None:
    """The model's own maximum, from ``/api/show``."""
    info = show.get("model_info") or {}
    value = info.get(f"{info.get('general.architecture')}.context_length")
    if value is None:
        value = next((v for key, v in info.items() if key.endswith(".context_length")), None)
    return value if isinstance(value, int) and value > 0 else None


def configured_context(show: dict) -> int | None:
    """What the Ollama service or the model's own file sets, if either does."""
    serving = show.get("serving_context_length")
    if isinstance(serving, int) and serving > 0:
        return serving
    match = re.search(r"(?m)^num_ctx\s+\"?(\d+)", show.get("parameters") or "")
    return int(match[1]) if match else None


class OllamaEngine(BaseEngine):
    name = "ollama"

    def __init__(self, model_ref: str, context_size: int = 0):
        super().__init__(model_ref)
        self.requested_context = context_size
        self._context = FALLBACK_CONTEXT
        self._remote = False

    def load(self):
        try:
            response = httpx.post(f"{OLLAMA_HOST}/api/show", json={"model": self.model_ref}, timeout=30)
        except httpx.TransportError as exc:
            raise RuntimeError(not_running()) from exc
        if response.status_code == 404:
            raise RuntimeError(f"Ollama does not have the model '{self.model_ref}'. Download it in Discover, "
                               f"or run: ollama pull {self.model_ref}")
        if not response.is_success:
            raise refusal("Ollama", response.status_code, response.content)
        show = response.json()
        trained = trained_context(show)
        # A model Ollama runs in its cloud always has its full context, and takes no num_ctx.
        self._remote = bool(show.get("remote_model"))
        if self._remote:
            self._context = trained or DEFAULT_CONTEXT
        else:
            wanted = self.requested_context or configured_context(show) or DEFAULT_CONTEXT
            self._context = min(wanted, trained) if trained else wanted
        self._loaded = True

    def context_size(self):
        return self._context

    async def _stream(self, route, payload):
        """Text as it arrives. A thinking model's reasoning comes first, inside <think> tags like other engines'."""
        thinking = ended = False
        async with httpx.AsyncClient(timeout=httpx.Timeout(120, connect=10)) as client:
            try:
                async with client.stream("POST", f"{OLLAMA_HOST}/api/{route}", json=payload) as response:
                    await raise_for_status("Ollama", response)
                    async for line in response.aiter_lines():
                        if not line:
                            continue
                        event = json.loads(line)
                        if event.get("error"):
                            raise RuntimeError(event["error"])
                        part = event.get("message") or {} if route == "chat" else event
                        thought = part.get("thinking") or ""
                        text = part.get("content" if route == "chat" else "response") or ""
                        if thought:
                            yield thought if thinking else "<think>" + thought
                            thinking = True
                        if text:
                            yield "</think>\n\n" + text if thinking else text
                            thinking = False
                        if event.get("done"):
                            ended = True
                            self.finish_reason = "length" if event.get("done_reason") == "length" else "stop"
                            if thinking and self.finish_reason == "stop":
                                yield "</think>"
            except httpx.ReadTimeout as exc:
                raise RuntimeError("Ollama did not answer within two minutes. It may still be loading the model; "
                                   "try again.") from exc
            except httpx.TransportError as exc:
                raise RuntimeError(not_running()) from exc
        if not ended:
            raise RuntimeError("Ollama stopped before the reply was finished. Try again.")

    async def chat_stream(self, messages, **kwargs):
        payload = self._payload(kwargs)
        payload["messages"] = [m.model_dump(mode="json") for m in messages]
        if kwargs.get("tool_mode"):
            payload["think"] = False
        async with aclosing(self._stream("chat", payload)) as stream:
            async for text in stream:
                yield text

    async def complete_stream(self, prompt, **kwargs):
        payload = self._payload(kwargs)
        payload["prompt"] = prompt
        async with aclosing(self._stream("generate", payload)) as stream:
            async for text in stream:
                yield text

    def _payload(self, kwargs):
        options = {"num_predict": kwargs.get("max_tokens", 256),
                   "temperature": kwargs.get("temperature", .7),
                   "top_p": kwargs.get("top_p", .95)}
        if not self._remote:
            options["num_ctx"] = self._context
        # Ollama would otherwise drop the oldest messages, or the start of a long reply, without saying so.
        return {"model": self.model_ref, "stream": True, "truncate": False, "shift": False, "options": options}

    def unload(self):
        if self.loaded and not self._remote:
            try:
                httpx.post(f"{OLLAMA_HOST}/api/generate",
                           json={"model": self.model_ref, "keep_alive": 0}, timeout=30).raise_for_status()
            except httpx.HTTPError as exc:
                # Ollama stopped, or the model was removed: it holds no memory for us, so there is nothing to undo.
                logger.warning("Ollama could not unload %s: %s", self.model_ref, exc)
        super().unload()

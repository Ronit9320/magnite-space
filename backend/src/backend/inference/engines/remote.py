"""What the engines behind an HTTP server (Ollama, vLLM) share."""
from __future__ import annotations

import httpx


def server_message(body: bytes | str) -> str:
    """The reason in a server's error body, or an empty string.

    Ollama sends ``{"error": "…"}``, vLLM ``{"error": {"message": "…"}}``, and older vLLM versions
    ``{"object": "error", "message": "…"}``.
    """
    import json

    try:
        value = json.loads(body)
    except ValueError:
        return ""
    if not isinstance(value, dict):
        return ""
    error = value.get("error", value)
    message = error.get("message") if isinstance(error, dict) else error
    return message.strip() if isinstance(message, str) else ""


def refusal(server: str, status: int, body: bytes | str) -> RuntimeError:
    reason = server_message(body)
    return RuntimeError(f"{server} refused the request: {reason}" if reason
                        else f"{server} refused the request (HTTP {status})")


async def raise_for_status(server: str, response: httpx.Response) -> None:
    if not response.is_success:
        raise refusal(server, response.status_code, await response.aread())

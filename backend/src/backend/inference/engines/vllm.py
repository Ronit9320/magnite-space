from __future__ import annotations

import atexit
import json
import os
from pathlib import Path
import re
import socket
from contextlib import aclosing
from typing import TYPE_CHECKING, AsyncIterator, Optional

import httpx

from backend.inference.engines.base import FALLBACK_CONTEXT, BaseEngine, trained_context
from backend.inference.engines.remote import raise_for_status
from backend.paths import app_home

if TYPE_CHECKING:
    import subprocess

DEFAULT_HOST = "127.0.0.1"
DEFAULT_PORT = 0
_GUARD = Path(__file__).with_name("vllm_guard.py")


def vllm_version() -> tuple[int, int]:
    """(major, minor) of the installed vLLM; (0, 0) when it cannot be told."""
    from backend.runtime_packages import installed_version

    match = re.match(r"(\d+)\.(\d+)", installed_version("vllm") or "")
    return (int(match[1]), int(match[2])) if match else (0, 0)


class VllmEngine(BaseEngine):
    """Serves a model through a locally-run vLLM OpenAI-compatible server.

    vLLM runs in a separate subprocess and is reached over its HTTP API.
    Requires `vllm` to be installed and an appropriate GPU/VRAM budget.
    """

    name = "vllm"

    def __init__(self, model_ref: str, host: str = DEFAULT_HOST,
                 port: int = DEFAULT_PORT, gpu_memory_utilization: float = 0.8, context_size: int = 0):
        super().__init__(model_ref)
        self.host = host
        if not port:
            with socket.socket() as sock:
                sock.bind((host, 0))
                port = sock.getsockname()[1]
        self.port = port
        self.gpu_memory_utilization = gpu_memory_utilization
        self.requested_context = context_size
        self._context = FALLBACK_CONTEXT
        self._tokenizes = True
        self._proc: Optional["subprocess.Popen"] = None
        self._log = None
        atexit.register(self.unload)
        self._root_url = f"http://{host}:{port}"
        self._base_url = f"{self._root_url}/v1"

    @staticmethod
    def is_available() -> bool:
        import importlib.util
        from backend.runtime_bundles import vllm_path
        if folder := vllm_path():
            return (folder / "vllm" / "__init__.py").is_file()

        # Started with this same interpreter, so a `python` command on PATH does not matter.
        return importlib.util.find_spec("vllm") is not None

    def _trained_context(self) -> int | None:
        """What the model's own config allows, when its files are local."""
        try:
            return trained_context(json.loads((Path(self.model_ref) / "config.json").read_text(encoding="utf-8")))
        except (OSError, ValueError):
            return None

    def command(self) -> list[str]:
        import sys

        modern = vllm_version() >= (0, 14)
        # `vllm serve`. The older module still works before 0.37, which removes it.
        cmd = ([sys.executable, "-m", "vllm.entrypoints.cli.main", "serve", self.model_ref] if modern else
               [sys.executable, "-m", "vllm.entrypoints.openai.api_server", "--model", self.model_ref])
        cmd += ["--host", self.host, "--port", str(self.port),
                "--gpu-memory-utilization", str(self.gpu_memory_utilization),
                "--served-model-name", self.model_ref]
        if self.requested_context:
            # vLLM refuses to start with more than the model was trained for.
            cmd += ["--max-model-len", str(min(self.requested_context, self._trained_context() or self.requested_context))]
        elif modern:
            # The model's own maximum, or the most that fits in GPU memory. Older versions stop instead.
            cmd += ["--max-model-len", "auto"]
        return cmd

    @property
    def log_path(self) -> str:
        return os.path.join(app_home(), "vllm.log")

    def load(self) -> None:
        import subprocess
        import sys

        os.makedirs(app_home(), exist_ok=True)
        self._log = open(self.log_path, "ab")
        # The server is a separate process: let it import packages installed from Settings.
        from backend.runtime_packages import packages_dir
        from backend.runtime_bundles import vllm_path
        env = dict(os.environ)
        if self.offline_only:
            env["HF_HUB_OFFLINE"] = "1"
        if folder := vllm_path():
            env["PYTHONPATH"] = str(folder)
            env["PYTHONNOUSERSITE"] = "1"
            env["PYTHONSAFEPATH"] = "1"
        else:
            env["PYTHONPATH"] = os.pathsep.join(filter(None, [env.get("PYTHONPATH"), str(packages_dir())]))
        # The guard stops vLLM when this pipe closes, which happens however the backend ends.
        self._proc = subprocess.Popen(
            [sys.executable, str(_GUARD), *self.command()],
            stdin=subprocess.PIPE,
            stdout=subprocess.DEVNULL,
            stderr=self._log,
            env=env,
        )
        # Wait until the server is responsive.
        try:
            self._wait_ready(timeout_seconds=240)
            self._loaded = True
        except Exception:
            self.unload()
            raise

    def _wait_ready(self, timeout_seconds: int) -> None:
        import time

        deadline = time.time() + timeout_seconds
        with httpx.Client(timeout=2.0, trust_env=False) as client:
            while time.time() < deadline:
                cancelled = getattr(self, "cancel_load", None)
                if cancelled is not None and cancelled.is_set():
                    raise RuntimeError("vLLM loading cancelled")
                if self._proc is None or self._proc.poll() is not None:
                    raise RuntimeError(f"vLLM stopped while loading the model. The reason is at the end of {self.log_path}")
                try:
                    r = client.get(f"{self._base_url}/models")
                    if r.status_code == 200:
                        self._context = self._served_context(r)
                        return
                except httpx.HTTPError:
                    pass
                time.sleep(0.25)
        raise RuntimeError(f"vLLM was not ready after {timeout_seconds // 60} minutes. See {self.log_path}")

    def _served_context(self, response: httpx.Response) -> int:
        try:
            served = response.json()["data"][0].get("max_model_len")
        except (ValueError, LookupError, TypeError, AttributeError):
            served = None
        if isinstance(served, int) and served > 0:
            return served
        # Not reported: what we asked for, within what the model's own files allow.
        known = [size for size in (self.requested_context, self._trained_context()) if size]
        return min(known, default=FALLBACK_CONTEXT)

    def failure(self) -> str | None:
        if self._loaded and (self._proc is None or self._proc.poll() is not None):
            return f"vLLM stopped unexpectedly. Load the model again. The reason is at the end of {self.log_path}"
        return None

    def context_size(self) -> int:
        return self._context

    @property
    def estimates_tokens(self) -> bool:
        return not self._tokenizes

    def _tokenize(self, body: dict) -> int | None:
        """vLLM's own count, or None when this server or its chat template cannot give one."""
        try:
            response = httpx.post(f"{self._root_url}/tokenize", json={"model": self.model_ref, **body},
                                  timeout=5, trust_env=False)
            count = response.json().get("count") if response.is_success else None
        except (httpx.HTTPError, ValueError, AttributeError):
            count = None
        self._tokenizes = isinstance(count, int)
        return count if self._tokenizes else None

    def count_tokens(self, text: str) -> int:
        if not text:
            return 0
        count = self._tokenize({"prompt": text, "add_special_tokens": False})
        return super().count_tokens(text) if count is None else count

    def count_messages(self, messages) -> int:
        if messages:
            count = self._tokenize({"messages": [{"role": m.role.value, "content": m.content} for m in messages]})
            if count is not None:
                return count
        return 128 + sum(super(VllmEngine, self).count_tokens(m.content) + 32 for m in messages)

    async def _stream(self, route: str, payload: dict, text_of) -> AsyncIterator[str]:
        ended = False
        try:
            async with httpx.AsyncClient(timeout=httpx.Timeout(120.0, connect=10.0), trust_env=False) as client:
                async with client.stream("POST", f"{self._base_url}/{route}", json=payload) as resp:
                    await raise_for_status("vLLM", resp)
                    async for line in resp.aiter_lines():
                        if not line or not line.startswith("data:"):
                            continue
                        data = line[5:].strip()
                        if data == "[DONE]":
                            ended = True
                            break
                        obj = json.loads(data)
                        if error := obj.get("error"):
                            raise RuntimeError(error.get("message") or str(error) if isinstance(error, dict) else str(error))
                        # A usage-only event has an empty list.
                        for choice in (obj.get("choices") or [])[:1]:
                            if text := text_of(choice):
                                yield text
                            if reason := choice.get("finish_reason"):
                                self.finish_reason = "length" if reason == "length" else "stop"
        except httpx.ReadTimeout as exc:
            raise RuntimeError("vLLM did not answer within two minutes") from exc
        except httpx.TransportError as exc:
            raise RuntimeError(await self._why_unreachable()) from exc
        if not ended:  # The connection closed mid-reply: never pass that off as a finished answer.
            raise RuntimeError(await self._why_unreachable())

    async def _why_unreachable(self) -> str:
        import asyncio

        # A crashing server drops the connection a moment before its process ends.
        for _ in range(20):
            if reason := self.failure():
                return reason
            await asyncio.sleep(0.1)
        return f"vLLM did not answer. See {self.log_path}"

    async def chat_stream(self, messages, **kwargs) -> AsyncIterator[str]:
        payload = {
            "model": self.model_ref,
            "messages": [{"role": m.role.value, "content": m.content} for m in messages],
            "max_tokens": kwargs.get("max_tokens", 256),
            "temperature": kwargs.get("temperature", 0.7),
            "top_p": kwargs.get("top_p", 0.95),
            "stream": True,
        }
        if kwargs.get("tool_mode"):
            # Templates without a thinking switch ignore the extra variable.
            payload["chat_template_kwargs"] = {"enable_thinking": False}
        async with aclosing(self._stream("chat/completions", payload,
                                         lambda choice: (choice.get("delta") or {}).get("content"))) as stream:
            async for text in stream:
                yield text

    async def complete_stream(self, prompt, **kwargs) -> AsyncIterator[str]:
        payload = {
            "model": self.model_ref,
            "prompt": prompt,
            "max_tokens": kwargs.get("max_tokens", 256),
            "temperature": kwargs.get("temperature", 0.7),
            "stream": True,
        }
        async with aclosing(self._stream("completions", payload, lambda choice: choice.get("text"))) as stream:
            async for text in stream:
                yield text

    def unload(self) -> None:
        super().unload()
        if self._proc is not None:
            if self._proc.stdin is not None:
                try:
                    self._proc.stdin.close()  # Asks the guard to stop vLLM and its workers.
                except OSError:
                    pass
            try:
                self._proc.wait(timeout=15)
            except Exception:  # noqa: BLE001
                self._proc.kill()
                self._proc.wait()
            self._proc = None
        if self._log is not None:
            self._log.close()
            self._log = None

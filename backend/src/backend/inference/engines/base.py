from __future__ import annotations

import re
from abc import ABC, abstractmethod
from typing import AsyncIterator

from backend.inference.schemas import ChatMessage

# Used only when nothing says how much a model holds.
FALLBACK_CONTEXT = 2048
_CONTEXT_KEYS = ("max_position_embeddings", "n_positions", "max_seq_len", "seq_length", "max_sequence_length")
# Scripts that common tokenizers split into more than one token per character.
_DENSE = re.compile("[\u0900-\u0dff\U00010000-\U0010ffff]")
_WORD = re.compile(r"[A-Za-z]+")
_DIGIT = re.compile(r"[0-9]")
_ASCII_OTHER = re.compile(r"[!-/:-@\[-`{-~]|[\t\r\n]+")
_NON_ASCII = re.compile(r"[^\x00-\x7f]")


class EngineUnloaded(RuntimeError):
    """The engine was unloaded while a read-only call (token counting) was using it."""


def estimate_tokens(text: str) -> int:
    """Tokens in ``text`` when no tokenizer is at hand.

    Checked against the SmolLM2, Qwen3 and GPT-2 tokenizers: 5 to 30% high for English and code, and
    near or above modern tokenizers for other scripts.
    """
    words = sum(max(1.0, len(word) / 4.5) for word in _WORD.findall(text))
    dense = len(_DENSE.findall(text))
    other = len(_NON_ASCII.findall(text)) - dense
    return round(words + len(_DIGIT.findall(text)) + 0.8 * len(_ASCII_OTHER.findall(text)) + other + 1.5 * dense)


def text_config(config):
    """The language model's part of a Transformers config. Multimodal checkpoints (Gemma 3, Gemma 4) nest it."""
    getter = getattr(config, "get_text_config", None)
    if getter is None:
        return config
    try:
        return getter(decoder=True)
    except ValueError:  # Several nested text models: keep what the checkpoint says at the top.
        return config


def trained_context(config) -> int | None:
    """How many tokens a model was trained for, from its config object or a parsed ``config.json``."""
    if isinstance(config, dict):
        nested = config.get("text_config")
        sections = [config, nested] if isinstance(nested, dict) else [config]
        values = [section.get(key) for section in sections for key in _CONTEXT_KEYS]
    else:
        section = text_config(config)
        values = [getattr(section, key, None) for key in _CONTEXT_KEYS]
    return next((value for value in values if isinstance(value, int) and value > 0), None)


class BaseEngine(ABC):
    """Interface every inference engine implements."""

    name: str = "base"

    def __init__(self, model_ref: str):
        self.model_ref = model_ref
        self.offline_only = False
        self.loaded_revision: str | None = None
        self._loaded = False
        # Why the last reply ended: "stop", "length" (it used up max_tokens), or None when unknown.
        self.finish_reason: str | None = None

    @property
    def loaded(self) -> bool:
        return self._loaded

    @property
    def estimates_tokens(self) -> bool:
        """Whether count_tokens is a guess rather than the model's own tokenizer."""
        return type(self).count_tokens is BaseEngine.count_tokens

    @abstractmethod
    def load(self) -> None:
        """Bring the model into memory. Raises on failure."""

    @abstractmethod
    def chat_stream(self, messages: list[ChatMessage], **kwargs) -> AsyncIterator[str]:
        """Yield incremental text deltas for a chat-style conversation."""

    @abstractmethod
    def complete_stream(self, prompt: str, **kwargs) -> AsyncIterator[str]:
        """Yield incremental text deltas for a bare completion."""

    def unload(self) -> None:
        self._loaded = False

    def failure(self) -> str | None:
        """Why a loaded engine can no longer answer, for engines that run in another process."""
        return None

    def count_tokens(self, text: str) -> int:
        return estimate_tokens(text)

    def context_size(self) -> int:
        return FALLBACK_CONTEXT

    def count_messages(self, messages) -> int:
        return 128 + sum(self.count_tokens(m.content) + 32 for m in messages)

    def render_tool_prompt(self, messages: list[dict], tools: list[dict]) -> str | None:
        """Render a tool turn with the model's own chat template and thinking off.

        ``messages`` use the OpenAI/Hugging Face shape, including assistant
        ``tool_calls`` and ``tool`` results. Return None when the engine cannot
        render the model's native tool format; callers then use a plain JSON protocol.
        """
        return None

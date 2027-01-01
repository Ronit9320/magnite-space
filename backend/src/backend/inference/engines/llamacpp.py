from __future__ import annotations

import os
import threading
from pathlib import Path
from contextlib import aclosing
from typing import AsyncIterator

from backend.inference.engines.base import BaseEngine, EngineUnloaded
from backend.inference.engines.streaming import threaded_stream

_GUARD = threading.Lock()
# llama.cpp reserves its cache for the whole context at load, so this is modest until Settings says otherwise.
DEFAULT_CONTEXT = 8192
_TURN_ENDS = ("<|im_end|>", "<|eot_id|>", "<|end|>", "<end_of_turn>", "<|endoftext|>")

# HF repos known to host a GGUF we can pull by convention.
# Fallback filename patterns used if repo listing is unavailable.
_FALLBACK_FILENAMES = (
    "model.gguf",
    "*.gguf",
)


class GraphicsLoadError(RuntimeError):
    """Both the automatic offload and the zero-layer retry failed."""


class _AdapterRefused(RuntimeError):
    """llama.cpp loaded the model but not the adapter."""


class LlamaCppEngine(BaseEngine):
    """In-process llama.cpp engine via llama-cpp-python. Requires a GGUF file."""

    name = "llamacpp"

    def __init__(self, model_ref: str, n_ctx: int = DEFAULT_CONTEXT, n_threads: int = 0,
                 n_gpu_layers: int = 0, fit_gpu: bool = False, use_gpu: bool = True, lora_path: str = ""):
        super().__init__(model_ref)
        self.n_ctx = n_ctx
        self.n_threads = n_threads
        self.n_gpu_layers = n_gpu_layers
        # Choose n_gpu_layers at load time from the model's size and the free GPU memory.
        self.fit_gpu = fit_gpu
        self.use_gpu = use_gpu
        self.lora_path = lora_path   # a GGUF adapter, applied for as long as the model is loaded
        self._llm = None

    @staticmethod
    def is_available() -> bool:
        try:
            import llama_cpp  # noqa: F401
            return True
        except ImportError:
            return False

    def _resolve_gguf_path(self) -> str:
        """If model_ref is a local path, use it. Otherwise pull a GGUF from HF."""
        if os.path.isfile(self.model_ref):
            return self.model_ref

        if os.path.isdir(self.model_ref):
            from backend.models.resolution import gguf_file

            found = gguf_file(Path(self.model_ref))
            if found is None:
                raise ValueError("This model has no GGUF weights. Select the torch engine or a GGUF model.")
            return str(found)

        if self.offline_only:
            raise ValueError("Registered GGUF files are unavailable")

        # model_ref is an HF repo id; download a gguf file from it.
        from huggingface_hub import hf_hub_download, list_repo_files

        files = list(list_repo_files(self.model_ref))
        ggufs = [f for f in files if f.lower().endswith(".gguf")]
        if not ggufs:
            raise RuntimeError(
                f"No .gguf file found in '{self.model_ref}'. "
                "Convert the model or point to a GGUF repo.")

        # Prefer a stable default name, else the smallest file.
        chosen = next((f for f in ggufs if f == "model.gguf"), None)
        if chosen is None:
            chosen = min(ggufs, key=lambda f: len(f))
            if not chosen.lower().endswith(".gguf"):
                chosen = ggufs[0]
        return hf_hub_download(self.model_ref, chosen)

    def load(self) -> None:
        import llama_cpp

        from backend.inference.gguf import free_gpu_bytes, layers_that_fit, parse_metadata, weights_bytes

        path = self._resolve_gguf_path()
        # Building/binding the model is CPU-bound and can block the event loop.
        with _GUARD:
            # Never reserve more context than the model was trained for. Reading only the
            # vocabulary gets the metadata without loading any weights.
            try:
                probe = llama_cpp.Llama(model_path=path, vocab_only=True, verbose=False)
            except ValueError:
                from backend.models.adapterfiles import read_gguf_header

                header = read_gguf_header(Path(path))
                if header is None or not header.architecture:
                    raise
                raise RuntimeError("llama.cpp could not open this model. This version may not support its "
                                   f'architecture ("{header.architecture}") yet.') from None
            metadata = dict(probe.metadata or {})
            probe.close()
            trained = str(metadata.get(f"{metadata.get('general.architecture')}.context_length", ""))
            if trained.isdigit() and int(trained) > 0:
                self.n_ctx = min(self.n_ctx, int(trained))
            if self.fit_gpu:
                weights = weights_bytes(path) + (os.path.getsize(self.lora_path) if self.lora_path else 0)
                self.n_gpu_layers = (layers_that_fit(parse_metadata(metadata), weights, self.n_ctx, free_gpu_bytes())
                                     if llama_cpp.llama_supports_gpu_offload() else 0)
            self._llm = self._create(llama_cpp.Llama, path)
        self._loaded = True

    def _create(self, factory, path: str):
        options = dict(model_path=path, n_ctx=self.n_ctx, n_threads=self.n_threads or None, verbose=False)
        if not self.use_gpu:   # with no layers on the card, llama.cpp would still use it for long prompts
            options.update(offload_kqv=False, op_offload=False)
        if self.lora_path:
            options.update(lora_path=self.lora_path)

        def create(layers: int):
            llm = factory(n_gpu_layers=layers, **options)
            # The binding misses llama.cpp refusing an adapter: it keeps a null pointer, and generating would crash.
            if self.lora_path and not llm._lora_adapter:
                llm.close()
                raise _AdapterRefused(f"This adapter could not be applied to {os.path.basename(path)}.")
            return llm

        try:
            return create(self.n_gpu_layers)
        except (ValueError, _AdapterRefused) as exc:
            message = (f"llama.cpp could not load this model with a {self.n_ctx:,}-token context. If memory is "
                       "short, choose a smaller Context size in Settings → Runtime.")
            if self.fit_gpu and self.n_gpu_layers:
                # Free GPU memory is only an estimate: the processor can still run the model.
                self.n_gpu_layers = 0
                try:
                    return create(0)
                except ValueError:
                    raise GraphicsLoadError(message + " You can also turn off the Graphics card there.") from None
            if isinstance(exc, _AdapterRefused):
                raise
            raise RuntimeError(message) from None

    def _ensure(self):
        if self._llm is None:
            self.load()
        return self._llm

    def _render(self, messages: list[dict], **options) -> str | None:
        """Render the GGUF's embedded chat template, or None when it has none."""
        llm = self._llm
        if llm is None:
            raise EngineUnloaded("The model was unloaded")
        template = llm.metadata.get("tokenizer.chat_template")
        if not template:
            return None
        from llama_cpp.llama_chat_format import Jinja2ChatFormatter

        model = llm._model
        eos, bos = llm.token_eos(), llm.token_bos()
        bos_text = model.token_get_text(bos) if bos != -1 else ""
        formatter = Jinja2ChatFormatter(template=template, bos_token=bos_text,
                                        eos_token=model.token_get_text(eos) if eos != -1 else "")
        try:
            prompt = formatter(messages=messages, **options).prompt
        except Exception:
            return None
        # create_completion adds BOS itself.
        return prompt[len(bos_text):] if bos_text and prompt.startswith(bos_text) else prompt

    def generate_blueprint(self, messages: list[dict], *, max_tokens: int, reasoning: bool, stop,
                           schema: dict | None = None) -> str:
        """Greedy completion of a Blueprint step through the model's own chat template."""
        prompt = self._render(messages, enable_thinking=reasoning)
        if prompt is None:
            if reasoning:
                raise ValueError("This GGUF model has no chat template with a thinking mode")
            # No embedded template: a plain prompt, so base and toy models still run.
            prompt = "\n\n".join(m["content"] for m in messages) + "\n\n"
        prompt_tokens = len(self._llm.tokenize(prompt.encode("utf-8")))
        if prompt_tokens + max_tokens > self.n_ctx:
            raise ValueError(f"Prompt ({prompt_tokens} tokens) and output budget ({max_tokens} tokens) "
                             f"exceed the model context ({self.n_ctx} tokens)")
        if stop.is_set():
            raise RuntimeError("Blueprint generation cancelled")
        grammar = None
        if schema is not None and not reasoning:
            # A grammar would also bind the thinking block, so Reasoning answers rely on validation instead.
            import json

            from llama_cpp import LlamaGrammar

            grammar = LlamaGrammar.from_json_schema(json.dumps(schema), verbose=False)
        text = "".join(self._complete(prompt, stop, templated=True, temperature=0, top_p=1.0,
                                      max_tokens=max_tokens, grammar=grammar))
        if reasoning:
            if "</think>" not in text:
                raise ValueError("The reasoning model did not finish its thinking within the token budget")
            text = text.rsplit("</think>", 1)[1]
        return text.strip()

    def render_tool_prompt(self, messages, tools):
        from backend.inference.engines.torch import tools_rendered

        prompt = self._render(messages, tools=tools, enable_thinking=False)
        return prompt if prompt is not None and tools_rendered(prompt, tools) else None

    def _chat(self, messages, stop, **kwargs) -> AsyncIterator[str]:
        llm = self._ensure()
        api_messages = [{"role": m.role.value, "content": m.content} for m in messages]
        if kwargs.pop("tool_mode", False):
            # The default chat handler cannot turn off a model's thinking mode.
            prompt = self._render(api_messages, enable_thinking=False)
            if prompt is not None:
                yield from self._complete(prompt, stop, templated=True, **kwargs)
                return
        stream = llm.create_chat_completion(
            messages=api_messages,
            max_tokens=kwargs.get("max_tokens", 256),
            temperature=kwargs.get("temperature", 0.7),
            top_p=kwargs.get("top_p", 0.95),
            stream=True,
        )
        for chunk in stream:
            if stop.is_set():
                break
            choices = chunk.get("choices")
            if not choices:
                continue
            delta = choices[0].get("delta") or {}
            text = delta.get("content")
            if text:
                yield text
            self._note_finish(choices[0])

    def _complete(self, prompt, stop, **kwargs) -> AsyncIterator[str]:
        llm = self._ensure()
        # A chat-template prompt ends its turn with a marker that may differ from EOS.
        ends = list(_TURN_ENDS) if kwargs.get("templated") else None
        stream = llm.create_completion(
            prompt=prompt,
            max_tokens=kwargs.get("max_tokens", 256),
            temperature=kwargs.get("temperature", 0.7),
            top_p=kwargs.get("top_p", 0.95),
            stop=ends,
            stream=True,
            **({"grammar": kwargs["grammar"]} if kwargs.get("grammar") is not None else {}),
        )
        for chunk in stream:
            if stop.is_set():
                break
            choices = chunk.get("choices")
            if not choices:
                continue
            text = choices[0].get("text")
            if text:
                yield text
            self._note_finish(choices[0])

    def _note_finish(self, choice: dict) -> None:
        if reason := choice.get("finish_reason"):
            self.finish_reason = "length" if reason == "length" else "stop"

    async def chat_stream(self, messages, **kwargs):
        async with aclosing(threaded_stream(lambda stop: self._chat(messages, stop, **kwargs))) as stream:
            async for text in stream:
                yield text

    async def complete_stream(self, prompt, **kwargs):
        async with aclosing(threaded_stream(lambda stop: self._complete(prompt, stop, **kwargs))) as stream:
            async for text in stream:
                yield text

    def count_tokens(self, text):
        # No lock: this runs outside the supervisor's operation lock (the meter polls while the
        # user types), and a lock would let a polling meter starve unload(). Holding our own
        # reference keeps the llama context alive until tokenizing finishes even if unload()
        # drops self._llm meanwhile; unload() must therefore never close() it explicitly.
        llm = self._llm
        if llm is None:
            raise EngineUnloaded("The model was unloaded")
        return len(llm.tokenize(text.encode("utf-8")))

    def context_size(self):
        return self.n_ctx

    def unload(self) -> None:
        super().unload()
        self._llm = None

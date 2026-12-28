# Preview limitations

For magnite-spacev0.3 (v0.3-preview), not published yet. Last full review: 2026-11-20, for v0.2-preview;
reviewed on 2026-12-25 for what v0.3-preview adds.
See [native package evidence](development/NATIVE_PACKAGES.md) for exact builds
and [the release checklist](../RELEASE_CHECKLIST.md) for remaining acceptance work.

## Distribution and platform coverage

- v0.3-preview packages are a Linux x86-64 CPU AppImage, a macOS Apple-silicon DMG
  and a Windows x86-64 per-user CPU installer from one source commit, each with
  signed in-app preview updates.
- Blueprints, Tool mode and the bundled Node.js/Pi worker are new in this release
  and less tested than chat and training. An action you approve runs with your own
  user's permissions; it is not sandboxed. Triggers run only while the app is open.
- The macOS build is ad-hoc signed and not notarized; the Windows installer is
  not Authenticode-signed. Both systems warn on first launch
  ([macOS](MACOS_FIRST_LAUNCH.md), [Windows](WINDOWS_FIRST_LAUNCH.md)). Windows
  Smart App Control blocks the installer entirely.
- In-app updates: Linux and macOS roll back a version that does not start;
  Windows reports it but does not roll back. macOS can ask for App Management
  permission, and an app opened from the disk image or a read-only location
  can't update itself. The macOS and Windows install steps are covered by hosted
  checks and script tests, not yet by an update between two published releases
  on physical machines.
- v0.1-preview cannot update to v0.2-preview or later in place because `DATA_SCHEMA`
  changed; install the new package manually. There is no migration framework.
- v0.2-preview cannot update to v0.3-preview from inside the app either: the project's
  GitHub address changed, and v0.2 accepts updates only from the old one. Install
  v0.3-preview from the releases page; your data stays.
- Linux CI builds on Ubuntu 22.04 and gates ELF glibc requirements at 2.35.
  Broader native desktop/distro checks remain open.
- Hosted checks do not establish clean consumer-machine installation, every OS
  version, or physical GPU support. In Linux and Windows packages GGUF models can use a
  graphics card through Vulkan: checked on one NVIDIA laptop card on Linux, not on AMD or
  Intel cards or on Windows. Integrated graphics are never used; the one measured was slower
  than the processor. Training, adapters and embeddings run on the processor there until
  GPU support is installed from Settings → Runtime. That needs an NVIDIA card of compute
  capability 7.5 or newer with driver 580 or newer; it was checked on the same card, not on
  Windows. There is no GPU training on AMD or Intel cards.
  The macOS package uses Metal/MPS, checked on an M1 with small models.
- Source installation depends on the checkout layout. Packaging uses isolated
  Python runtimes and platform dependency locks; editable source installs retain
  broad dependency bounds unless constraints are explicitly supplied.

## Local API and privacy

- The local FastAPI API exists; see [API examples](LOCAL_API.md). It uses custom
  routes/SSE frames and is not a drop-in OpenAI API. Public/LAN serving is outside scope.
- Every desktop launch supplies a new `MAGNITE_API_TOKEN`; all routes except
  `/health` require its Bearer credential. The network middleware rejects
  non-loopback `Host` values. A hand-started backend without a token has no
  credential check. These protections do not sandbox code running as your user.
- One backend per data directory is enforced with POSIX/Windows file locks.
  Lifecycle/authentication regressions and native package checks are recorded
  separately from broader security certification. No encryption-at-rest or
  application telemetry feature is implemented.

## Models, training, and retrieval

- vLLM and Ollama integrations are tested against stand-in servers that speak their
  HTTP APIs; they still need checks against the real servers. Ollama cannot count
  tokens for the app, so the context meter shows an estimate that is usually a little high.
- The context size is one setting for all engines (Settings → Runtime), used by the next
  model you load. Automatic is 8,192 tokens for GGUF files. A larger size needs more memory,
  and loading fails when there is not enough.
- Training is LoRA/QLoRA adapter training, not cloud/full-model training. QLoRA
  needs supported hardware and bitsandbytes; it is explicitly unsupported on macOS.
- Ordinary chat adapter activation restarts the Torch engine. Blueprint Model
  nodes can select compatible PEFT adapters within a run. Clearing the chat
  adapter unloads inference. [Blueprint capabilities](BLUEPRINTS.md#supported-runtimes-and-checkpoints)
- Adapters are LoRA adapters in one of two formats. Standard (safetensors, PEFT) adapters run
  on the model's original weights with PyTorch or, in Chat, on a GGUF model through a
  converted copy. GGUF adapters run on GGUF models only, in Chat only. On a GGUF model an
  adapter runs alone and at full strength. Blueprints use standard adapters on the original
  weights. The app checks the model's type, size and parts, but cannot tell whether an adapter
  was made for another fine-tune of the same model.
- Standard adapters can be converted for Llama, Mistral, Qwen 2 and 3, Gemma 2 and 3, and Phi-3
  models. Adapters that a GGUF file cannot hold exactly are refused with the reason: DoRA,
  PiSSA and similar kinds, and ones that also change embeddings, bias values or whole layers.
  Downloaded adapters do not say which type of model they are for, so they are offered only
  for GGUF versions of the model they were made for, recognised by name.
- An adapter on a GGUF model slows down replies, on a graphics card through Vulkan
  (the packages) by up to about half in one test.
- Cancellation is cooperative. Download progress and independent job
  management need further work. A download can be cancelled (partial files are removed)
  or resumed from Library → Downloads, but the backend does not keep model-pull job history
  across restarts.
  RAG ingest and reindex report progress (`GET /rag/activity`) and stop within one
  embedding batch; the Knowledge panel shows that progress with a Cancel button.
- RAG indexing-time hints are estimates: until a real ingest or reindex has run, the
  Knowledge panel uses speeds measured on an Apple M1 with 8 GB, which can be far off on
  other hardware (especially CUDA). The measured speed is kept in memory only and is
  lost when the backend restarts.
- RAG: scanned/image-only PDFs have no OCR, and `pypdf` extraction can mangle tables and
  multi-column layouts. Retrieval is exact and in memory (float16 index capped at 512 MB,
  about 250,000 chunks at 1,024 dimensions; larger libraries are streamed from disk and
  slow down); there is no approximate index or reranker, and collections beyond roughly
  300,000 chunks need a different design. Retrieval is hybrid (SQLite FTS5 keyword plus
  vector, fused with Reciprocal Rank Fusion) and falls back to vector only when the SQLite
  build lacks FTS5. Keyword matching is weak for Chinese, Japanese and Korean text, which
  the tokenizer indexes as whole runs; the vector search still covers it. `min_score` is a
  cosine-similarity floor, so an exact-term match with a low similarity is dropped when a
  threshold is set (the default, 0, keeps everything).
- RAG embedding models: the long-context presets (BGE-M3, Qwen3-Embedding) need about
  3 GB of RAM and index only about 2 chunks per second on an 8 GB Apple M1, so 8 GB
  machines default to the 256-token MiniLM with ~150-word chunks, which finds long-document
  details less precisely. Embedding stops with an error if free memory is too low. The
  quality comparison used 47 questions, partly synthetic, and should be rerun on your own
  documents (`backend/evals/`).
- Large-corpus retrieval beyond 50,000 chunks, large-model OOM recovery, active-work forced termination,
  and concurrent training/inference need broader verification. Existing lifecycle
  checks do not establish every engine/operation combination.
- Interrupted training requires a new job. Restore chat history and other
  local records with the same application revision and path layout first.
  `DATA_SCHEMA` gates update compatibility.
  [Storage and backup](STORAGE_AND_PRIVACY.md)
- Tiny-model test passes establish workflow delivery, not useful answer quality
  or fine-tuning effectiveness. Recorded M1 Metal/MPS results do not establish
  all Apple/GPU/model configurations.

# Changelog

## v0.3-preview — magnite-spacev0.3 (not released yet)

v0.2-preview cannot update to this version from inside the app, because the project's
GitHub address changed. Install it by hand once; the data format is the same.

### Added

- Blueprints: saved workflows built on a canvas, in projects with their own folder,
  with approvals, run history, triggers, evaluations, templates, export and import.
- Tool mode in Chat: a local model proposes actions, and each waits for approval.
- File attachments in Chat, Tool mode and workflow inputs.
- Settings → Runtime → Context size, for llama.cpp, vLLM and Ollama.
- A notice when a reply stops at its length limit; `finish_reason` in the local API.
- Cancel for a running evaluation, and a What's new article in Docs.
- An Adapters tab on every model page in Discover: LoRA adapters published on
  Hugging Face for that model, downloaded into Library → Adapters, in standard
  (safetensors) or GGUF format.
- GGUF adapters in Chat: choose which of your GGUF models to use one with. The app checks
  that it fits before the current model is unloaded.
- GGUF models run on NVIDIA, AMD and separate Intel graphics cards in the Linux and
  Windows packages, through Vulkan, in Chat and in Blueprints. Without a usable card
  or driver they run on the processor as before. AMD and Intel cards are not tested on
  real hardware yet.
- Settings → Runtime → Graphics card: which card is used, and a switch to turn it off.
- Runtime setup, on first launch and in Settings → Runtime: optional downloads for
  Transformers models, training and Knowledge, checked before they are used.
- Training, adapters and embeddings on NVIDIA cards in the Linux and Windows packages,
  as an optional download of about 3 GB. New training run and a one-time message offer
  it. Not tested on Windows with a real card yet.
- Adapters are switched on and off from the chat header. Turning one off keeps the
  model loaded.
- Each reply in a chat keeps the name of the model and adapter that wrote it, and shows it
  when the chat is opened again. Chats from earlier versions have no names to show. Steps of
  a Blueprint run name their model too.
- Names in the Library are links: a model or dataset from Hugging Face opens its page in
  Discover, and a trained adapter opens its training run.
- The storage card in the Library and Home's storage meter open Settings → Storage & privacy.
- Side panels can be resized by dragging their edge, and keep their width: the sidebar,
  Training's runs and details, Chat's settings and Knowledge, Library, Docs, model and
  dataset pages, and the Blueprints panels. Double-click the edge for the normal width.
- Settings → Chat → Chat width: a centered column or the whole window.
- A button in Chat that goes back to the latest message after scrolling up.
- Archive a chat from its menu in Recents or its title. It leaves Recents, Home and
  search; Settings → Chat → Archived chats restores or deletes it.
- Hovering the context ring opens it into a card: what the chat uses, what is kept for
  the reply and what is free.
- The hardware card in the sidebar opens a System window: graphics card, processor,
  memory, disk space and engine versions.

### Changed

- Redesigned interface: title-bar search and model chip, Home, Models (Library
  and Discover), Training, Conversation and dialogs.
- Replies are written smoothly: words come in at an even pace and fade in, finished
  paragraphs stay put, half-written formatting no longer flickers, and the view glides
  along until you scroll up. Stop takes the place of Send while a reply is written.
- Replies are set for reading: larger text, real headings, spaced paragraphs and lists,
  tables, quotes, and code in cards with its language, colours and a Copy button. Web
  links open in the browser when clicked.
- Menus, dropdown lists and tooltips have round corners and a light outline.
- Downloads is a window instead of a tab: a button in Models opens what is downloading
  and the download history, and shows how many are running.
- Cards, badges, chips, tabs and buttons are set apart by their fill instead of
  an outline.
- The model and the hardware readings are shown once each, in the title bar and
  the sidebar. The status bar keeps the local service, background work and the
  version.
- vLLM and Ollama use the model's real context instead of 2,048 tokens, and
  llama.cpp puts as many layers on the GPU as fit instead of always 20.
- Installing or removing a runtime download restarts only the local service.
- Images in model replies are shown as links, and HTML in names, tooltips and
  sample rows as plain text; the app never opens an image from any of them.

### Fixed

- Recents kept a chat highlighted while another workspace was open. It now marks what is
  on screen: the chat, the training run or the Blueprints project.
- The context card closed when the pointer moved onto it.
- The close button of a workflow tab in Blueprints sat on the tab's edge.
- A reply that began with a code block had the top of its card cut off.
- The engine list opened over the model list, and submenus sat too low and overlapped
  their menu on Wayland.
- A workflow that runs another workflow with an Open, command or approval step.
- One triggered run waiting for approval no longer holds up the others.
- Listing a folder with a broken link, and importing a damaged, encrypted or
  unsupported project archive, which now says what is wrong with it.
- Read files checks its 8 MiB limit before loading large files.
- vLLM stops with the backend, and a crashed vLLM is no longer shown as loaded.
- Thinking from Ollama models, and loading after Ollama was stopped.
- GGUF adapters are no longer offered, stored or loaded as models. One that is
  already in the Library is marked as an adapter and can be deleted.
- A repository that holds a model and a smaller LoRA file loads the model.
- A GGUF model that llama.cpp cannot open names its architecture in the message.
- Training estimates and the default embedding model no longer count on an NVIDIA
  card that the installed PyTorch cannot use.
- Settings → Storage & privacy keeps up with a light/dark switch; its cards and
  headings used to stay in the old theme.
- Settings opens inside the main window, so no window manager adds a second title
  bar above it.
- The search results open centred under the search field.
- Dataset downloads are listed in Downloads, while they run and afterwards.
- The engine can be chosen in the model list before a model is loaded, and one chosen
  for a GGUF model no longer blocks the next model. The default engine in Settings is
  skipped for models it cannot open.
- The loss chart of a long run is readable from its first steps: the axis follows the
  run instead of reserving room for all of it, and the curve is smoothed throughout.

## v0.2-preview — magnite-spacev0.2

First preview for Linux, macOS (Apple silicon) and Windows. See the
[release notes](docs/release/RELEASE_NOTES.md) for the full list.

### Added

- Native macOS DMG and Windows per-user installer alongside the Linux AppImage,
  all built and tested from one commit and published together.
- In-app updates on macOS (bundle swap with rollback) and Windows (silent
  installer run), using the same signed update metadata as Linux.
- Conversation: Markdown replies, copy/retry, edit-and-resend with versions,
  collapsible thinking, a context meter with automatic compaction, pinned chats,
  projects and recents.
- Knowledge inside Conversation: hybrid keyword + vector search, sentence-aware
  chunking, embedding model choice with reindexing, cancellable ingest.
- Training Studio and Observatory, prompt/response datasets, training in a child
  process.
- Redesigned Model hub and Library; offline Docs reference; Settings window with
  diagnostics, storage controls and runtime package installs.
- Per-launch API credentials, loopback Host checks, data-directory locks and
  backend crash recovery.

### Release process

- Releases are published only from `release/**` branches by the manual
  `release.yml` workflow, which builds all three platforms from one commit and
  refuses reused versions or update sequences. `dev` and `master` keep their
  automatic build-and-test runs and never publish.
- A build profile (`backend/src/backend/_features.py`) switches Blueprints, Tool
  mode and the bundled Node.js/Pi off for this release; they stay on in `dev`.

### Changed

- `DATA_SCHEMA` 2: v0.1-preview cannot update in place; install v0.2-preview manually.

### Known gaps

- macOS build not notarized, Windows installer not code-signed.
- No automatic rollback for a Windows update that installs but fails to start.
- Linux and Windows packages are CPU-only; macOS uses Metal/MPS.

## v0.1-preview — Linux development preview

### Available workflows

- Hugging Face model registry/downloads and optional Ollama integration.
- Local inference through llama.cpp, torch, and optional vLLM.
- LoRA/QLoRA training, durable job history, and adapter import/export/activation.
- Local document ingestion, SQLite/NumPy retrieval, and RAG chat context.
- Studio 03 light/dark interface with reduced motion and keyboard navigation.

### Release preparation

- MIT project license, contributor guidance, issue/PR templates, and draft security policy.
- Public installation, workflows, API, storage/privacy, and troubleshooting documentation.
- Synthetic example data, current preview screenshots, and explicit release limitations.
- CI workflow for base regressions/build/theme/IPC, plus documented checks in a fresh base source/venv installation. Hosted source and Linux CPU package checks passed on 2026-10-23.

Preview delivery adds GitHub Actions/AppImage releases, a single version source,
signed metadata, in-app update controls, an idle gate and atomic installation
with startup recovery. The first GitHub prerelease was published after hosted
verification passed. See
[remaining gates](RELEASE_CHECKLIST.md).

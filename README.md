<div align="center">

<img src="docs/assets/brand/symbol.svg" alt="" width="96" height="96">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/brand/wordmark-on-dark.svg">
  <img src="docs/assets/brand/wordmark-on-light.svg" alt="Magnite Space" width="360">
</picture>

### Train, run and talk to language models on your own machine.

A native C++20 / Qt 6 desktop app with a local Python engine for model downloads,<br>
LoRA fine-tuning, streaming inference and chat over your own documents.

[![Latest release](https://img.shields.io/github/v/release/Ronit9320/magnite-space?include_prereleases&label=release&color=FF4A0E)](https://github.com/Ronit9320/magnite-space/releases)
[![License: MIT](https://img.shields.io/badge/license-MIT-201411)](LICENSE)
![Platforms](https://img.shields.io/badge/platforms-Linux%20%7C%20macOS%20%7C%20Windows-555)
![C++20 / Qt 6](https://img.shields.io/badge/C%2B%2B20-Qt%206-41CD52?logo=qt&logoColor=white)
![Python 3.10+](https://img.shields.io/badge/python-3.10%2B-3776AB?logo=python&logoColor=white)

[**Download**](https://github.com/Ronit9320/magnite-space/releases) ·
[Install guide](docs/INSTALL.md) ·
[Workflows](docs/WORKFLOWS.md) ·
[Local API](docs/LOCAL_API.md) ·
[Limitations](docs/LIMITATIONS.md) ·
[Roadmap](ROADMAP.md) ·
[Contributing](CONTRIBUTING.md)

<br>

<picture>
  <source media="(prefers-color-scheme: light)" srcset="docs/assets/screenshots/training-studio-light.png">
  <img src="docs/assets/screenshots/training-studio-dark.png" alt="Magnite Space Training: a live run with its loss curve, event log and GPU usage" width="880">
</picture>

</div>

> [!NOTE]
> **Magnite Space is a development preview.** The current release is
> [**magnite-spacev0.2 (v0.2-preview)**](https://github.com/Ronit9320/magnite-space/releases/tag/v0.2-preview)
> for Linux x86-64, macOS on Apple silicon and Windows x86-64. Expect rough edges,
> and read the [known limitations](docs/LIMITATIONS.md) before relying on it.

## Contents

- [Why Magnite Space](#why-magnite-space)
- [Features](#features)
- [Screenshots](#screenshots)
- [Download](#download)
- [Build from source](#build-from-source)
- [Supported workflows](#supported-workflows)
- [How it works](#how-it-works)
- [Privacy](#privacy)
- [Documentation](#documentation)
- [Contributing](#contributing)
- [License](#license)

## Why Magnite Space

- **Everything stays local.** Training, inference and document search run on your
  computer. There is no account, no cloud training and no telemetry.
- **One app for the whole loop.** Find a model, fine-tune an adapter on your data,
  compare runs, then chat with the result. No notebooks or glue scripts.
- **Native, not a web wrapper.** A Qt 6 desktop client supervises a FastAPI backend
  on a random loopback port, guarded by a per-launch secret.
- **Clear about what it can do.** Every engine and platform claim is backed by recorded
  checks, and what is not verified yet is listed in [limitations](docs/LIMITATIONS.md).

## Features

| Feature | What it does |
| --- | --- |
| 🧭 **Models** | Search Hugging Face, see parameter counts, context size, license and a memory estimate for *your* device, compare models side by side and download them in the background. Connect an existing Ollama service. |
| 📚 **Library** | Local models and adapters organized by project and folder, plus a Downloads view with resume, cancel and history. |
| 🎯 **Training studio** | LoRA and QLoRA fine-tuning from JSONL, CSV or plain text, with live loss, learning rate, gradient norm, throughput and GPU memory. |
| 🔭 **Run observatory** | Review finished runs, compare against a baseline and reuse a run's settings for the next experiment. |
| 💬 **Conversation** | Streaming chat with llama.cpp, torch or vLLM. Markdown replies, edit-and-resend with versions, collapsible thinking, pinned chats and projects. A context meter compacts older messages when a chat gets long. |
| 🗂️ **Knowledge (RAG)** | Add PDF, text, Markdown and HTML files. Hybrid keyword + vector search, a choice of embedding models, and a "try a question" panel that shows exactly which passages the model will see. |
| 🧩 **Adapters** | Activate a trained adapter in chat, export it as a portable archive and import it elsewhere. |
| 📖 **Docs** | An offline reference built into the app: a guided first hour, ML concepts, dataset quality, reading training results and primary sources. |
| 🎨 **Studio interface** | Light and dark themes, reduced motion, keyboard navigation and a Settings window with diagnostics, storage controls and signed in-app updates. |

**New in v0.3-preview** (the v0.2-preview packages do not have them):

| Feature | What it does |
| --- | --- |
| 🧪 **Blueprints** | Build typed local workflows on a canvas from model, knowledge, transform, tool and output steps. Test them, rerun them and inspect a full trace of every run. [Blueprints guide](docs/BLUEPRINTS.md) |
| 🛠️ **Tool mode** | Let a local model propose commands and file edits, and review each request before it runs. |

## Screenshots

<table>
  <tr>
    <td width="50%"><img src="docs/assets/screenshots/home.png" alt="Home with work to continue, recent activity and this machine"><br><sub><b>Home</b>: what you were doing and what this machine is running</sub></td>
    <td width="50%"><img src="docs/assets/screenshots/model-details.png" alt="Model details with weight variant and memory estimate"><br><sub><b>Model details</b>: pick a weight variant and see the memory it needs</sub></td>
  </tr>
  <tr>
    <td><img src="docs/assets/screenshots/conversation-knowledge.png" alt="Conversation with the Knowledge drawer open"><br><sub><b>Conversation + Knowledge</b>: chat with your documents</sub></td>
    <td><img src="docs/assets/screenshots/training-observatory.png" alt="Two training runs compared"><br><sub><b>Compare runs</b>: put an experiment beside its baseline</sub></td>
  </tr>
  <tr>
    <td><img src="docs/assets/screenshots/docs-reference.png" alt="Built-in offline Docs reference"><br><sub><b>Docs</b>: the offline reference, inside the full app window</sub></td>
    <td><img src="docs/assets/screenshots/settings.png" alt="Settings window on the Runtime page"><br><sub><b>Settings</b>: runtime, storage, diagnostics and updates</sub></td>
  </tr>
</table>

<details>
<summary><b>Blueprints and Tool mode</b> (new in v0.3-preview)</summary>
<br>

<table>
  <tr>
    <td width="50%"><img src="docs/assets/screenshots/blueprints-canvas.png" alt="Blueprint canvas with model and transform steps"><br><sub><b>Blueprint canvas</b>: typed steps with a per-node model and adapter</sub></td>
    <td width="50%"><img src="docs/assets/screenshots/blueprints-run.png" alt="Blueprint run with per-step timings and a failed step"><br><sub><b>Run trace</b>: inputs, outputs and timing for every step</sub></td>
  </tr>
  <tr>
    <td><img src="docs/assets/screenshots/tool-approval.png" alt="Tool mode command waiting for approval"><br><sub><b>Tool mode</b>: every command waits for your approval</sub></td>
    <td><img src="docs/assets/screenshots/blueprints-projects.png" alt="Blueprint projects with their workflows and folders"><br><sub><b>Projects</b>: workflows, runs and files kept together</sub></td>
  </tr>
</table>

</details>

<sub>Screenshots use the app's built-in synthetic fixture data.</sub>

## Download

Get the packages from the [releases page](https://github.com/Ronit9320/magnite-space/releases).
Each one bundles Qt and its own Python runtime and updates itself from
**Settings → Updates**, with signed update metadata. v0.2-preview is the exception:
[install v0.3-preview by hand](docs/INSTALL.md#updating) to move on from it.

| Platform | Package | Acceleration | First launch |
| --- | --- | --- | --- |
| 🐧 Linux x86-64 (glibc 2.35+) | `.AppImage` | GGUF: graphics card (Vulkan) or CPU; the rest: CPU | `chmod +x`, then run it from a writable folder |
| 🍎 macOS 14+, Apple silicon | `.dmg` | Metal / MPS | [Not notarized: approve once](docs/MACOS_FIRST_LAUNCH.md) |
| 🪟 Windows 10 (1809+) / 11, x64 | `-setup.exe` | GGUF: graphics card (Vulkan) or CPU; the rest: CPU | [Not code-signed: approve once](docs/WINDOWS_FIRST_LAUNCH.md) |

Check each download against the release's `SHA256SUMS`. The full
[installation guide](docs/INSTALL.md) covers updates, FUSE-less Linux systems and
where data is stored.

You can skip [optional runtime setup](docs/INSTALL.md#engines-and-first-downloads)
and use local GGUF models offline. Open **Settings → Runtime → Set up runtime**
later to add Transformers, training or Knowledge support.

## Build from source

You need Python 3.10+, CMake 3.20+, a C++20 compiler, Qt 6 (Widgets, Network, Svg)
development packages and OpenSSL Crypto development files.

```bash
git clone https://github.com/Ronit9320/magnite-space.git
cd magnite-space
python3 -m venv .venv
source .venv/bin/activate
python -m pip install -e 'backend[ml]'   # use -e backend for GGUF chat only
cmake -S app -B build
cmake --build build -j4
./build/magnite-app
```

Keep the binary in `build/` and the virtual environment in `.venv/`: a source build
finds its backend from that layout. vLLM and Ollama are separate installs. On Windows,
see [BUILD_WINDOWS.md](BUILD_WINDOWS.md).

<details>
<summary><b>Run the checks</b></summary>

```bash
PYTHONPATH=backend/src .venv/bin/python -m unittest discover -s backend/tests -v
QT_QPA_PLATFORM=offscreen ./build/magnite-app --theme-check
QT_QPA_PLATFORM=offscreen ./build/magnite-app --ui-check
QT_QPA_PLATFORM=offscreen ./build/magnite-app --selftest
```

End-to-end checks with tiny real models (`MAGNITE_SELFTEST_INFERENCE=1`,
`_TRAINING`, `_ADAPTER`, `_RAG` and more) are listed in
[CONTRIBUTING.md](CONTRIBUTING.md#verification).

</details>

New here? Follow the [workflow guide](docs/WORKFLOWS.md) with the small
[example inputs](examples/README.md). If something fails, see
[troubleshooting](docs/TROUBLESHOOTING.md).

## Supported workflows

| Workflow | Needs | Status |
| --- | --- | --- |
| GGUF inference | GGUF weights, llama-cpp-python | Checked with tiny models on Linux; up to 1.5B models with Metal on an M1 |
| Transformer inference | HF/local transformer weights, `[ml]` | torch path checked with tiny models |
| LoRA training | Transformer base model + JSONL/CSV/text dataset, `[ml]` | Tiny-model workflow checked; runs on MPS on Apple silicon |
| QLoRA training | Supported GPU + bitsandbytes, `[ml]` | Historical tiny-model check; not supported on macOS |
| Adapter chat | PEFT adapter + matching base model, `[ml]`; or PEFT or GGUF adapter + GGUF model | Activating loads the model again |
| RAG | sentence-transformers, pypdf (in `[ml]`) | Local SQLite + NumPy; first use may download embedding weights |
| vLLM / Ollama | Installed separately | Integrations exist; live release checks pending |

GGUF weights are for inference, not training. The local service uses its own SSE
protocol and is not a drop-in OpenAI API: see the [API examples](docs/LOCAL_API.md).

## How it works

```mermaid
flowchart LR
    subgraph Desktop["Qt 6 desktop app (C++20)"]
        UI["Model hub · Library · Training<br/>Conversation + Knowledge · Docs · Settings"]
        BC["BackendClient<br/>HTTP + SSE"]
        BM["BackendManager<br/>spawns and supervises"]
    end
    subgraph Backend["FastAPI backend on 127.0.0.1:random port"]
        R["/models /datasets /training<br/>/adapters /inference /rag /health"]
    end
    subgraph Local["On your disk"]
        E["llama.cpp · torch/PEFT · vLLM"]
        S[("SQLite stores<br/>model and embedding caches")]
    end
    UI --> BC -- "Bearer token, loopback only" --> R
    BM -. starts .-> Backend
    R --> E
    R --> S
```

The desktop client starts and supervises the backend and never does ML itself.
Heavy libraries (torch, transformers, PEFT, bitsandbytes) load lazily, so the app starts
without the `[ml]` extras. The [architecture notes](docs/development/architecture.md)
and the [backend process map](docs/development/BACKEND_PROCESS.md) go deeper.

## Privacy

- Training, inference and document processing run locally. There is no telemetry.
- Model searches and downloads contact Hugging Face. Ollama uses the service URL you
  configure. Update checks contact GitHub and can be switched off.
- An app-launched backend accepts only loopback requests carrying a per-launch secret.
- Data lives in `~/.magnite` (Linux/macOS) or `%APPDATA%/Magnite` (Windows);
  `MAGNITE_HOME` overrides it.

Details, backups and deletion: [storage and privacy](docs/STORAGE_AND_PRIVACY.md).

## Documentation

| Using the app | Building and releasing |
| --- | --- |
| [Installation](docs/INSTALL.md) | [Contributing and verification](CONTRIBUTING.md) |
| [Workflows](docs/WORKFLOWS.md) | [Windows source build](BUILD_WINDOWS.md) |
| [Blueprints and Tool mode](docs/BLUEPRINTS.md) | [Developer docs index](docs/development/README.md) |
| [Local API](docs/LOCAL_API.md) | [Release pipeline](docs/development/RELEASE_PIPELINE.md) |
| [Storage and privacy](docs/STORAGE_AND_PRIVACY.md) | [Native package evidence](docs/development/NATIVE_PACKAGES.md) |
| [Troubleshooting](docs/TROUBLESHOOTING.md) | [Release checklist](RELEASE_CHECKLIST.md) |
| [Known limitations](docs/LIMITATIONS.md) · [Roadmap](ROADMAP.md) | [Release notes](docs/release/RELEASE_NOTES.md) · [Changelog](CHANGELOG.md) |

## Contributing

Contributions are welcome. Branch from `dev`, follow the theme rules and run the checks
in [CONTRIBUTING.md](CONTRIBUTING.md). Report security issues privately as described
in [SECURITY.md](SECURITY.md).

## License

Magnite Space's code, documentation and example inputs are [MIT licensed](LICENSE).
Third-party assets and dependencies keep their own terms; see
[third-party notices](THIRD_PARTY_NOTICES.md). Model and dataset licenses are separate
from the app's.

<div align="center">
<br>
<sub>Built for people who want their models, data and experiments on their own machine.</sub>
</div>

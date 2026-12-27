# Installation

This guide covers **magnite-spacev0.3 (v0.3-preview)**, a development preview
for Linux, macOS and Windows. It is not published yet: until it is, the
[releases page](https://github.com/Ronit9320/magnite-space/releases) has
v0.2-preview, so use that version in the file names below. Each package
bundles Qt and its own Python runtime and updates itself
from Settings → Updates. Source builds are described below.

## Preview packages

| Platform | Package | First launch |
| --- | --- | --- |
| Linux x86-64, glibc 2.35+ | `Magnite-v0.3-preview-linux-x86_64.AppImage` | `chmod +x` it, keep it in a folder you can write to, and run it. Without FUSE, run it with `--appimage-extract-and-run`. [Tester notes](../packaging/TESTING.md) |
| macOS 14+, Apple silicon | `Magnite-v0.3-preview-arm64.dmg` | Drag it to Applications, then approve it once. [First launch on macOS](MACOS_FIRST_LAUNCH.md) |
| Windows 10 (1809+) / 11, x64 | `Magnite-v0.3-preview-windows-x86_64-setup.exe` | Per-user installer; approve it once. [First launch on Windows](WINDOWS_FIRST_LAUNCH.md) |

Compare each download with the release's `SHA256SUMS` before opening it. The
macOS and Windows packages are not signed with Apple or Microsoft certificates
yet, so both systems warn on first launch; the linked guides explain the steps.
Linux and Windows packages run GGUF models on an NVIDIA, AMD or separate Intel
graphics card when its normal driver is installed (it includes Vulkan), and everything
else on the CPU. The macOS package uses the Apple GPU (Metal/MPS). Blueprints and Tool mode are included from v0.3-preview on;
their packages carry the Node.js and Pi that Tool mode needs.

## Requirements

- C++20 compiler, CMake 3.20+, and Qt 6 development libraries: Widgets, Network, Svg; OpenSSL Crypto development files.
- Python 3.10+ with venv and pip; native build tools for Python packages.
- Disk space for the Python environment, model/embedding caches, datasets, and adapters.
- Sufficient RAM/VRAM for the specific model, context length, and training configuration.

A clean exported source tree and fresh base-only Python 3.12.12 venv passed the
build, regressions, theme audit, and desktop selftest on the existing Arch Linux
host.
There is no universal minimum VRAM guarantee. CPU GGUF inference does not require
training extras; quantized training is platform/hardware dependent.

Install your distribution's C++ toolchain, CMake, Python/venv support, Qt 6 base
and SVG development packages first. Package names vary by distribution. The
release still needs a tested clean-OS recipe; this guide does not claim
that the existing developer environment proves reproducible installation.

## Source build

```bash
git clone https://github.com/Ronit9320/magnite-space.git
cd magnite-space
python3 -m venv .venv
source .venv/bin/activate
python -m pip install -e 'backend[ml]'
cmake -S app -B build
cmake --build build -j2
./build/magnite-app
```

Use `python -m pip install -e backend` for the smaller GGUF inference setup.
The base install still includes llama-cpp-python, NumPy and safetensors. `[ml]`
adds torch, transformers, PEFT, bitsandbytes, sentence-transformers, datasets,
accelerate and pypdf. It does not install vLLM or the Ollama application.
Editable source dependencies have broad lower bounds. Packaged runtimes use
platform-specific `requirements-*.txt` and full `constraints-*.txt` locks under
`packaging/`, `packaging/macos/` and `packaging/windows/`; the native integration
jobs installed and tested those locked runtimes. This does not lock an
unconstrained editable install or establish every GPU configuration.

Blueprints and Tool mode are switched on or off for a build in
`backend/src/backend/_features.py`. Tool mode in a source checkout needs
Node 22.19 or later and
`npm ci --ignore-scripts --prefix backend/src/backend/tooling/pi`; packages
built with the features on include their own Node and Pi.
[Blueprints and Tool mode](BLUEPRINTS.md)

Run from this layout: `<repo>/build/magnite-app` and `<repo>/.venv/bin/python`.
The app looks for `backend/src` relative to the executable. On POSIX it prefers
`.venv/bin/python`, with `python3` as fallback. Windows probes `.venv312` and
`.venv` interpreters before the `python`/`py` launchers; see
[Windows source builds](../BUILD_WINDOWS.md). An arbitrary copied executable is
not a complete installation.

## Engines and first downloads

On first launch, choose **Continue with GGUF** or press Escape to skip setup.
You can use local GGUF files offline with the included llama.cpp engine.
If setup is skipped automatically, reopen **Settings → Runtime → Set up runtime**.
No package downloads start without confirmation.

- **PyTorch and Transformers** runs compatible model snapshots and adapters.
- **Training** adds fine-tuning. **Knowledge and PDF support** adds embeddings
  and PDF extraction. Each includes the shared PyTorch stack if it is missing.
- **NVIDIA PyTorch acceleration** appears for compatible systems: a card from the
  GTX 16 series or newer with driver 580 or newer, on Linux or Windows. People who
  used an earlier version are asked once whether to install it, and **New training
  run** offers **Set up GPU training** while training would use the processor.
  **vLLM server** uses a separate runtime on eligible Linux NVIDIA machines.

Full builds already include most of these dependencies. Check the estimated
download and disk space, unload your model and finish active jobs first.
You can continue using the workspace during a download. After a successful change,
choose **Restart now**: only the local service restarts, and Magnite Space stays
open. Only one change can wait for restart.

If a download fails or you cancel it, the active packages stay in place.
Check **Show log**, free space and proxy settings before retrying. Use **Repair**
to replace a managed bundle. **Remove** works offline and keeps your models and
documents. Remove dependent bundles before removing the shared PyTorch stack.
Packages shipped with the app stay installed.

For GGUF graphics issues, open **Settings → Runtime → Graphics card**.
The switch applies to the next model load. Restart if prompted. Installing
PyTorch does not enable Vulkan. Ollama requires a separately running service.
`MAGNITE_OLLAMA_URL` defaults to `http://127.0.0.1:11434`.

Hugging Face search/download and the first RAG embedding load need network access
unless all required files are cached. Gated repositories require access granted
to your HF account and authentication available to huggingface_hub in the
backend's environment. Do not put tokens in issue reports or screenshots.

## Standalone backend

With the venv activated:

```bash
magnite-backend --port 0 --home /tmp/magnite-demo
```

The startup log prints the chosen loopback port. This runs separately from the
backend started by the desktop; the desktop does not attach to it automatically.
See [local API examples](LOCAL_API.md).

## Updating

Packaged builds update from **Settings → Updates**: check, download, then choose
**Restart to install** when your work is finished. Every update is verified
against a signature built into the app and its SHA-256 before it is installed,
and your data stays where it is.

- **Linux:** the AppImage must be writable, in a writable folder, and not a
  symlink. A version that doesn't start is rolled back.
- **macOS:** open the app from Applications (or another writable folder), not from
  the disk image. A version that doesn't start is rolled back. macOS may ask to
  allow App Management once.
- **Windows:** updates need the copy made by the installer. The new installer runs
  silently over it; a version that installs but doesn't start is reported, not
  rolled back.
- v0.1-preview cannot update to v0.2-preview or later in place (the data format changed).
  Download the new AppImage; it opens your existing data.
- v0.2-preview cannot update to v0.3-preview from inside the app: the project's GitHub
  address changed, and v0.2 accepts updates only from the old one, so its check ends
  with an error. Download v0.3-preview from the releases page and install it once by
  hand; it opens your existing data, and later updates work from inside the app again.

For source builds: stop running jobs and close the app. Back up the application
store and note cache locations first. Reinstall the editable backend and rebuild
the client after pulling a reviewed revision. Database migration/rollback across
releases has not yet been established; retain your backup.

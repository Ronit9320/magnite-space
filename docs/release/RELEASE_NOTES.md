# magnite-spacev0.3 — Magnite Space v0.3-preview

<!-- Draft for v0.3-preview: check every section against the release branch before release.yml runs. -->

A development preview of Magnite Space for **Linux, macOS and Windows**. Download
models, chat with them, ground answers in your own documents, train LoRA
adapters and build local workflows, all on your own computer. It is unfinished
software meant for testing: expect rough edges and keep backups of anything you
care about.

## Downloads

| Platform | File | Notes |
| --- | --- | --- |
| Linux x86-64 | `Magnite-v0.3-preview-linux-x86_64.AppImage` | glibc 2.35 or newer (Ubuntu 22.04 and later). Make it executable and run it. |
| macOS, Apple silicon | `Magnite-v0.3-preview-arm64.dmg` | macOS 14 or newer. Not notarized: see [first launch on macOS](https://github.com/Ronit9320/magnite-space/blob/release/magnite-spacev0.3/docs/MACOS_FIRST_LAUNCH.md). |
| Windows 10/11 x64 | `Magnite-v0.3-preview-windows-x86_64-setup.exe` | Per-user install, no administrator needed. Not code-signed: see [first launch on Windows](https://github.com/Ronit9320/magnite-space/blob/release/magnite-spacev0.3/docs/WINDOWS_FIRST_LAUNCH.md). |

`SHA256SUMS` lists every file's checksum. Compare it before you open a download.
The `update-*.json` files and their `.sig` signatures are for the in-app updater;
you don't need to download them.

The Linux and Windows packages run GGUF models on an NVIDIA, AMD or separate Intel
graphics card through Vulkan, which comes with the card's normal driver, or on the
CPU when there is none. Everything else, training included, runs on the CPU there. The
macOS package uses the Apple GPU through Metal (GGUF) and MPS (training). Each bundles
its own Python runtime; model weights are downloaded separately from Hugging Face.

## Warnings on first launch

The macOS and Windows builds aren't signed with a paid Apple or Microsoft
certificate yet, so both systems warn you the first time:

- **macOS:** "Apple could not verify Magnite is free of malware". Open it once
  from **System Settings → Privacy & Security → Open Anyway**.
- **Windows:** "Windows protected your PC". Choose **More info → Run anyway**.
  If Smart App Control is on, Windows blocks the installer outright; this preview
  can't be installed on that PC.

Only approve a copy whose checksum matches `SHA256SUMS`. Updates installed from
inside the app don't show these warnings again.

## Updates

Settings → Updates checks GitHub for newer previews (automatically at startup
unless you turn that off). Each update is checked against a signature built
into the app and its SHA-256 before anything is installed, and installs only when
you choose **Restart to install**. Your models, datasets, adapters and chats are
not touched.

- **Linux:** the AppImage replaces itself and rolls back if the new version does
  not start. Keep the AppImage in a folder you can write to.
- **macOS:** the app replaces its bundle and rolls back if the new version does
  not start. Keep it in Applications (or another folder you can write to), and
  open it from there rather than from the disk image. macOS may ask once to allow
  Magnite Space to update apps.
- **Windows:** the app runs the new installer silently over the current
  installation. If the new version installs but does not start, reinstall the
  previous one from its release page.

**Upgrading from v0.2-preview: install v0.3 by hand, once.** The project's GitHub
address changed, and v0.2 accepts updates only from the old one, so its update
check ends with an error. Download the file for your system above and install it
over v0.2 (on Linux, replace the AppImage). v0.3 keeps the same data format and
opens your existing data, and later updates work from inside the app again.

## What's new since v0.2-preview

- **A redesigned workspace.** One sidebar with Home, Chat, Models, Training and
  Blueprints, a Recents list that mixes chats, training runs and projects, and a
  search palette (Ctrl K) that finds chats, models, adapters, runs, blueprints and
  commands. Home shows what you were last doing and what this machine is running.
- **Models in one place.** Library and Discover are tabs of Models, and
  Downloads opens from a button beside them.
  The Library holds models, adapters, datasets and knowledge; Discover finds
  models and datasets on Hugging Face, with download sizes and per-file GGUF
  downloads, and you can import datasets and scan folders other tools downloaded to.
- **GGUF models on your graphics card.** On Linux and Windows, Chat and Blueprints run
  GGUF models on an NVIDIA, AMD or separate Intel card. **Settings → Runtime → Graphics
  card** shows which card is used and can turn it off.
- **Adapters from Hugging Face.** Every model page has an **Adapters** tab with the LoRA
  adapters published for that model. They download into Library → Adapters.
  Standard ones need the model's original weights; GGUF ones run on a GGUF model, which
  you choose when you activate the adapter.
- **Chat attachments.** Attach text files and PDFs to a message; the model reads
  them as part of the prompt.
- **Training.** A new run dialog with a memory estimate for your device, a loss
  chart with validation and a projection to the end of the run, and an event log.
- **Settings** grouped by topic, with search.
- **Longer contexts.** vLLM and Ollama models are no longer held to 2,048 tokens, and
  **Settings → Runtime → Context size** chooses how much a model can read at once.
- **Clearer replies.** A reply cut off at its length limit now says so, thinking from
  Ollama models is shown, and engine errors explain what went wrong.
- **Blueprints and Tool mode.** Both were left out of v0.2 and are in this
  release. Blueprints are saved workflows you build on a canvas from model,
  file, tool and flow nodes, run, review step by step and schedule. Tool mode lets
  a model propose actions on your computer, each one waiting for your approval.

### Blueprint projects

- **Projects group your workflows.** Blueprints opens on a list of projects. Each
  project has its own workflows, run history and a folder on disk for the files
  its runs read and write.
- **Project folders.** New projects get a folder in `~/Magnite/projects` unless
  you choose another. Runs use the project's folder unless you pick a different
  one. A folder that was moved can be found again with **Locate…**, and **Open
  folder…** turns any folder into a project.
- **Run tab.** Fill in a workflow's inputs, attach files, choose the folder and
  follow the run, all inside the project. It replaces Chat's Blueprint mode;
  search's **Run workflow…** command takes you there.
- **Templates, export and import.** Start a project from one of the bundled
  examples, and export a project as a zip of its workflows and files to share or
  move it.
- **Your existing workflows** are in a project called "My workflows", and the
  bundled examples are in "Examples". Nothing about how they run changes.
- **Deleting a project keeps its folder.** Only Magnite's record of the project
  goes; its workflows move to "My workflows".
- **No change to stored data.** Projects are added alongside the existing
  Blueprints data, so v0.2-preview data opens unchanged and an older version
  still lists every workflow.

## Known limitations

- Graphics card support on Linux and Windows was checked on one NVIDIA laptop card on
  Linux, not on AMD or Intel cards or on Windows. Integrated graphics are not used.
- PyTorch in the Linux and Windows packages is a CPU build. Training, adapters and
  Transformers models run on the CPU there, and QLoRA (which needs a supported NVIDIA
  GPU) is not usable; QLoRA is not available on macOS either. macOS GPU use was checked
  on an M1 with small models; CI checks the macOS package on the CPU.
- GGUF adapters work in Chat only, one at a time, and can slow down replies.
- vLLM and Ollama are not bundled. An Ollama service you already run can be
  connected. This release was tested against stand-ins for both, not the real servers.
- An action you approve in Tool mode or Blueprints runs with your own user's
  permissions; it is not sandboxed.
- Windows has no automatic rollback if an updated version fails to start.
- See [current limitations](https://github.com/Ronit9320/magnite-space/blob/release/magnite-spacev0.3/docs/LIMITATIONS.md)
  and [troubleshooting](https://github.com/Ronit9320/magnite-space/blob/release/magnite-spacev0.3/docs/TROUBLESHOOTING.md).

Report problems on [GitHub issues](https://github.com/Ronit9320/magnite-space/issues)
and sensitive ones through the [security policy](https://github.com/Ronit9320/magnite-space/blob/release/magnite-spacev0.3/SECURITY.md).

# Storage, privacy, and backup

## Where data lives

| Data | Location / behavior |
| --- | --- |
| Application data | Linux/macOS: `~/.magnite`; Windows: `%APPDATA%/Magnite` when APPDATA is set; overridden by `MAGNITE_HOME` |
| Saved data-directory preference | Applied on next desktop start; MAGNITE_HOME takes precedence; does not move existing data |
| Registry and datasets | SQLite databases and normalized dataset files under application data |
| Training jobs and adapters | Durable job history and adapter files under application data |
| RAG | SQLite/NumPy index under the application data `rag/` directory; `rag.db` also holds a keyword (full-text) index of the chunk text |
| Adapter imports/exports | Application data `adapters/imports/` and `adapters/exports/` |
| Hugging Face adapters | Application data `adapters/hub/`; unfinished downloads in `adapters/.hub-cache/`, emptied at the next start |
| vLLM logs | Application data `vllm.log` when that engine is used |
| Hugging Face weights | huggingface_hub cache, separate from MAGNITE_HOME |
| Qt preferences | QSettings under organization Magnite, application Magnite LLM; on Linux normally under XDG_CONFIG_HOME or `~/.config` |
| Chat | Desktop conversation history in the application data `chats/` directory |
| Blueprints | From v0.3-preview on. Saved revisions, run snapshots, traces, and approval audits in `blueprints.db`. Drafts, canvas layout, and reusable node templates live in profile-scoped Qt settings. |
| Blueprint project folders | Builds with Blueprints switched on only. Projects and which workflow belongs to which are kept in `blueprints.db`. Each project also has a folder for the files its runs read and write, with a small `magnite-project.json` that names the project. New projects default to `Magnite/projects/<name>` in your home folder (for example `~/Magnite/projects`), outside the application data, so `MAGNITE_HOME` does not move them. The built-in "My workflows" project uses `tool-workspace/` and "Examples" uses `tool-workspace/examples/`. |
| Tool workspace | Builds with Tool mode switched on only. The default working directory for approved commands is `tool-workspace/` under application data. |

The registry uses the Hub library's cache location: `HF_HUB_CACHE` (exact path),
then legacy `HUGGINGFACE_HUB_CACHE`, then `HF_HOME/hub`, then
`XDG_CACHE_HOME/huggingface/hub` or `~/.cache/huggingface/hub`. Set environment
variables before starting the app. Refreshing the model library discovers
existing base-model snapshots without downloading them. See the
[backend process map](development/BACKEND_PROCESS.md) for selection and completeness rules.
Windows package/lifecycle checks passed in the hosted Windows Server environment;
consumer Windows 10/11 desktop acceptance remains separate. See
[native package evidence](development/NATIVE_PACKAGES.md).

## Network activity

Model searches, model downloads, authentication, and initial embedding downloads
may contact Hugging Face and its download infrastructure. Ollama operations use
MAGNITE_OLLAMA_URL, which is loopback by default but can point elsewhere. vLLM is
started locally. The desktop-to-backend connection uses loopback HTTP/SSE.

Optional runtime downloads start only after you choose Install, Repair or Update. They
contact PyPI (`pypi.org`, `files.pythonhosted.org`) and, for PyTorch,
`download-r2.pytorch.org`. Files go to `packages/` in the application data folder;
after a failure or cancel, files that finished downloading stay there for the next try.
They are removed after a successful install, by installing something else, or at a start
more than a week later.

The app has no telemetry implementation. Local files and prompts are used for
local training/inference/RAG; a configured remote Ollama service changes where
its inference happens. This is not a guarantee that third-party libraries never
make network requests. An offline workflow requires cached dependencies and
weights, and should be verified with the intended engines.

No encryption-at-rest feature is implemented. The backend runs with the user's
filesystem permissions. Requests to an app-launched backend need a per-launch secret
on all platforms; `/health` is exempt. Non-loopback `Host` values are refused.
A backend started by hand without `MAGNITE_API_TOKEN` has no credential check.
POSIX and Windows file locks prevent two backends using the same data directory.
Authentication and lifecycle regressions run in the native package jobs; earlier
physical-Mac results are recorded separately in the release evidence.
Keep it local and use operating-system account/storage protections as needed.
Logs and exported adapter metadata may contain local paths, model identifiers,
or error text. Inspect and redact them before sharing.

Blueprint run history also keeps typed inputs and outputs, dataset snapshots,
and local model and adapter paths. Removing a saved blueprint does not delete
its recorded runs. The approval audit keeps decisions and outcomes. Exact
pending tool details are available for review while a decision is pending, and
the original task or step values can still contain sensitive data. The content of
a file a tool asks to write is shown while approval is pending and kept in the
app's memory until it closes. The approval audit stores neither that content nor
its path. Attempts refused before approval are kept in memory only.
What an approved command or read produced is shown on its card from memory and is
not written to the approval audit or its events. A Blueprint run's step history
still keeps the Tool approval node's receipt, output included, and a model's
answer may repeat parts of it. Output can contain serial numbers, user names or
file contents, so check screenshots before sharing them.
[Workflow and permission guide](BLUEPRINTS.md)

Settings → Updates checks GitHub for preview releases and downloads signed update
metadata and application packages. Startup checks are enabled by default and can
be disabled there. GitHub receives ordinary network request information such as
your IP address and the application version in its User-Agent. No prompts,
documents, model weights or authentication tokens are sent by the updater.

## Deletion and backup

Deleting a Hugging Face registry model uses cache-aware revision deletion; shared
blobs may remain because another revision references them. This also applies to
models automatically discovered from other applications' downloads: deletion
removes the selected shared-cache revision, not just the Magnite listing. Deleting an Ollama
model requests deletion from Ollama, not merely hiding it in Magnite. Active
inference/training references can block model deletion.

Deleting an indexed RAG document removes its indexed content; the original source
file remains. Dataset ingestion makes normalized copies. Adapter deletion does
not replace the need to manage separately saved export archives or backups.
Deleting a Blueprint project removes it from Magnite only: its folder and every file in it stay on disk, and its workflows move to "My workflows". Use **Show in folder** to remove the files yourself. An exported project is a zip of its workflows and its folder's files, so check what the folder holds before sharing one.
Deletion is not a secure erase of storage media.

For a consistent backup, stop jobs, unload inference, close the app/backend, then
copy the entire application data directory and the Qt settings directory. Back up
original datasets/documents, Blueprint project folders outside the application data, and needed model caches separately. Restore with the
same application revision and path layout first; records can contain absolute
paths and automatic cross-version/path migration is not established. Changing
the storage setting alone does not migrate a store.

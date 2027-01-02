# Magnite Terminal

Use Python 3.10 or later. From the repository root in an activated virtual environment,
choose the installation that fits the host.

```bash
python -m pip install ./terminal                     # client only
python -m pip install ./backend ./terminal           # client and local service
python -m pip install './backend[ml]' ./terminal     # include training dependencies
```

Run `magnite --help` or `magnite version` offline. The version belongs to
`magnite-terminal` and can differ from the desktop and backend release.
Bare `magnite` prints help. The groups `servers`, `connect`, `tools`, `mcp` and
`knowledge` are reserved and return usage errors until implemented.

## Choose a service

Run the client on the same machine and under the same account as Magnite.
For SSH, connect to the compute host and run the commands in its shell.
An open desktop allows attachment when it can publish a private endpoint.
If it logs “terminal discovery disabled”, close it and use a private local
data folder without symlinks for terminal access. Desktop authentication
and the single-owner lock still apply.

On a headless host, install the backend in the same environment as the CLI
or put `magnite-backend` on PATH. Both `serve` and `doctor` check the Python
environment’s scripts directory first, so `.venv/bin/magnite serve` works
without activation. To start a service, run this in a separate shell.

```bash
magnite serve --home /absolute/private/folder
```

The service stays in the foreground. It owns the data lock and a random
loopback port. Closing a client leaves it running. Logout can still end a
foreground service. For supervision, review the [optional user unit](../packaging/terminal/magnite.service.example)
and [SSH guidance](LOCAL_API.md#running-over-ssh) before relying on it.

```bash
export MAGNITE_HOME=/absolute/private/folder
magnite status
magnite status --json
magnite doctor
magnite stop
```

Each service command accepts `--home DIR` after the command name. It takes
precedence over `MAGNITE_HOME`, then the default is `~/.magnite` on Linux
and macOS or `%APPDATA%/Magnite` on Windows. Only `serve` starts a backend.
Legacy developer launches publish no endpoint. Opening the desktop while
a service owns the same home requires stopping the service first.

## Commands

| Command | Result |
| --- | --- |
| `version` | Installed client version |
| `serve` | Launch the backend and preserve its exit status |
| `status` | Owner, backend release, engine, model, adapter, location and machine-wide resource readings |
| `doctor` | Local installation and endpoint checks, health, packages, runtime capabilities, devices, training readiness and storage |
| `stop` | Request shutdown of an idle serve owner once. Desktop shutdown stays with the app |

When disconnected, doctor reports the client Python and version, whether the
launcher is available, and the connection problem. Backend hardware and ML
state are unknown. Missing optional probes appear in `errors` on a connected
report. Missing training extras are valid on an inference-only host.
Doctor makes no Hub account request, installation, model download or switch.

Read the installed llama.cpp version, the binding's offload support,
the graphics backend and the GPU setting separately. A CUDA torch package
does not establish GGUF acceleration. The binding probe runs in a separate
backend interpreter with a timeout. Unknown results include a reason when
available. Actual model offload requires a separate model run. Device readings
describe the machine and may include other processes.

## Scripts and recovery

Add `--json` to version, status, doctor or stop. Success writes one object
to stdout, for example `{"version":1,"data":{"status":"stopping"}}`.
Errors go to stderr, for example
`{"version":1,"error":{"code":"busy","message":"Training is queued or running."}}`.
Offline doctor adds `error.local`. The outer version identifies the output schema.
A missing location means local on older backends. Additional location fields
are retained subject to redaction.

| Exit | Meaning and recovery |
| ---: | --- |
| 0 | Successful command or accepted shutdown |
| 1 | Operation failed. Check runtime requirements with doctor |
| 2 | Invalid arguments or unavailable command. See help |
| 3 | Missing resource or backend executable. Check the installation and PATH |
| 4 | Missing, stale or unreachable owner. Open Magnite or start magnite serve for this data folder |
| 5 | Unsafe discovery path, denied credentials or attempted desktop stop. Check the account, home and ownership |
| 6 | Busy or conflicting operation. Wait for active work to finish |
| 75 | Another process owns the home. Attach to it or select a different private folder |
| 130 | Client interrupted |

Treat the entire `run/backend.json` file as sensitive. Never paste it into
reports, back it up or forward the service port. Use a private local folder
without links. The client checks ownership, permissions, the live listener and
the exact numeric loopback address before authenticating. It ignores proxies,
refuses redirects and never removes discovery records. A read can rediscover
once after rotation. If a stop response is lost, check status before deciding
whether to issue another request. See [security guidance](../SECURITY.md).

## Adding a command

Add a public module under `terminal/src/magnite_terminal/commands/` with
`register(subparsers)`. Register the parser and set `handler` to a function
taking the parsed arguments and returning an exit code. For connected commands
use `attached_command` with an async handler taking arguments and client.
Set `read_only=False` for any command that can mutate state. Registration
runs in sorted module order, rejects duplicates and replaces reservations
automatically. Keep service and optional UI work out of module initialization.

## Models and downloads

Use the same data folder as the desktop or service. Put `--home DIR` and
`--json` after the subcommand. Run `magnite models list` to find a Library ID.

```bash
magnite models import ~/weights/example.gguf
magnite models pull org/model
magnite models pull org/model-GGUF --file sub/model-Q4.gguf
magnite models progress PULL_ID --json
magnite models cancel PULL_ID
magnite models load LIBRARY_ID --engine llamacpp
magnite models load OTHER_ID --switch
magnite models unload
magnite models remove LIBRARY_ID --yes
```

Only pull downloads weights. A pull starts a Hugging Face job and prints
its ID. Poll that ID while the backend is running. Cancellation can still
be cleaning up when the command returns. Interrupting a viewer leaves the
job running. Choosing a different GGUF file can delete other cached variants.
Use `--replace` to allow this in scripts. Check the job status for errors.

Load accepts a Library ID first, then a unique exact name or reference.
Use automatic engine selection or specify `llamacpp`, `torch`, `vllm` or
`ollama`. Switching the shared engine or clearing an active adapter needs
confirmation. Use `--switch` in scripts. Unload explicitly frees the shared
engine. Update older services before using guarded loads, unloads or variants.
Removal unregisters local files but deletes managed Hub weights or Ollama models.
Use `--yes` in scripts. JSON mode never prompts. If a write loses its response,
check the Library and status before deciding whether to repeat it.

## Training datasets

Inspect files on the backend host before registering them. Inspection reads
up to 20 sample rows and returns up to three normalized examples. The service
recognizes common JSONL chat, instruction, prompt/response and text records,
CSV and plain text. A suggested mapping needs explicit column choices.

```bash
magnite datasets inspect support.csv
magnite datasets inspect support.csv --prompt-column question --response-column answer
magnite datasets import support.csv --prompt-column question --response-column answer --system-column system
magnite datasets import data.txt --text-column text
magnite datasets import conversations.jsonl --messages-column messages
magnite datasets list --json
magnite datasets info DATASET_ID
magnite datasets remove DATASET_ID --yes
```

Choose one mapping per file. System is optional with prompt and response.
For plain text use automatic detection or the column name `text`. Column names
can contain up to 200 characters. Import inspects the same absolute path and
mapping again before asking the backend to validate and store the dataset.
An invalid or empty preview exits with 2. Skipped rows during inspection refer
to the sample. The import receipt contains the final row and skipped counts.

Info shows up to three registered rows and any preview warnings. Samples may
contain private data, including in JSON output. Removal of a dataset in use
exits with 6. Check the list after a lost import response to avoid duplicates.

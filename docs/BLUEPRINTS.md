# Blueprints and Tool mode

> Blueprints and Tool mode are included from **v0.3-preview** on. The v0.2-preview
> packages do not have them.

The **Chat** workspace has two modes. **Chat** lets you test a local model and
its active adapter with ordinary messages. Activate trained weights in
**Library → Adapters** and check the active adapter under **Model settings**.
**Tool mode** uses a loaded local model through Pi for an ad hoc task.
Saved workflows run from **Blueprints**, which shows their inputs, progress,
approvals and result.

Open **Blueprints** from the desktop sidebar to build a workflow from typed steps.
Workflows are kept in projects. Open one, then choose **Create new** (or **+** beside
Workflows) for an empty workflow. An open project lists its workflows with their
revision and last run; search them by name or description. **Recent runs** updates
while it is open. Enter starts a run from an input box and Shift+Enter adds a line
(Settings can change the send key).

## Projects

Every workflow belongs to a **project**. A project has a name, a description, a
color and one folder on disk. Its runs work in that folder: a relative path in a
Files or Tool step starts there. The input files and results are ordinary files
you can open in any app. Workflows, revisions and run history stay in Magnite's
own data, so copying the folder does not copy the workflows; use **Export…** for that.

**Blueprints** opens on the list of projects. Two are always there:

- **My workflows** holds every workflow that is not in another project,
  including those made before projects existed. It uses `tool-workspace` in the
  data folder.
- **Examples** holds the bundled examples and uses `tool-workspace/examples`.

Add your own in one of these ways:

- **New project**: give it a name. Magnite creates
  `~/Magnite/projects/<name>`, or choose another folder with **Browse…**.
- **Templates**: start from a copy of an example, with its sample files in the
  new project's `examples` folder.
- **Open folder…**: use a folder you already have. If it belongs to one of your
  projects, that project opens.
- **Import…**: add a project from a file made with **Export…**.

**Open project** shows its workflows, files and recent runs at the left, and each
open workflow as a tab. **+** beside Workflows adds one. Right-click a workflow
and choose **Move to project** to put it in another project; files are not moved.

- **Edit details…** (in the **…** menu) changes the name, description, tint or
  folder. Choosing another folder does not move any files.
- **Locate…** appears when a project's folder is missing, for example after you
  renamed or moved it. Choose where it is now. Runs are refused until then.
- **Export…** saves a zip with the latest revision of each workflow and the files
  in the project's folder, up to 500 MB. Run history, models and adapters are not
  included. Edits you have not published are left out, and Magnite says so.
- **Import…** always creates a new project in its own folder and never changes an
  existing one.
- **Delete project…** removes the project from the list. The files in its folder
  stay on your disk, and its workflows move to My workflows. Wait for its runs to
  finish, or cancel them, first. The two built-in projects cannot be deleted.

Projects also appear in the sidebar's **Recents**, with a dot while one of their
runs is active, and in search (Ctrl+K, or ⌘K on a Mac). The status bar names a project
while it runs. When a run needs your approval and you are elsewhere in the app, a
notice with **Review** opens it.

## Ask a question about your PDFs

1. Choose **New project** and set **Template** to **Ask my documents** (or start from
   **Templates**).
2. Click **Add PDF…**, or **Choose from Knowledge…** for documents already there.
3. Choose the model that answers. Larger models answer better and need more memory.
4. Click **Create**. New files are added to Knowledge first, which needs Knowledge and PDF
   support (Settings → Runtime). If a file cannot be read, nothing is created and the file
   says why. A scanned PDF has no text to read.
5. The project opens on its **Run** tab. Type a question and choose **Start run**. The
   reply appears under **Answer**.

The answer comes only from the documents you chose. To change them later, select the
**Search documents** node and use **Choose documents…**. The search finds the passages
closest to the question, so it suits questions with an answer in the text, not “summarize
the whole document”.

## Build and run a workflow

1. Open **Add node** on the canvas, or pick a card from the node library on the
   left (search it, or press `/`). Everyday words work in the search: `pdf` finds
   Search documents, `question` finds Read run input, `if` finds Branch and `loop`
   finds For each item. **Saved** holds reusable copies of configured
   nodes; right-click a node and choose **Save to node library…** to add one.
   Click an output dot and then a matching input dot, or right-click
   a node and choose **Connect ports…**. Expand a node in **Workflow nodes** to see incoming
   and outgoing links. Selecting a link in the tree reveals the node at its other
   end.
2. For a Model or Reasoning node, choose a downloaded Transformers or GGUF
   checkpoint in **Configure node…**. Use **Change binding…** for the system prompt,
   response format, output token budget and, for a Transformers checkpoint, a
   LoRA adapter. A Reasoning node requires a checkpoint with explicit thinking
   support. Older workflows can still contain an **Adapter** node wired to the
   model's **LoRA adapter** input; it keeps working, but new workflows choose the
   adapter in the binding.
   A **Search documents** node looks through everything in Knowledge. To search only
   some of it, set **Search in** to **Only these documents** and pick them with
   **Choose documents…**. If one is later removed from Knowledge, the node asks you to
   choose again; it never falls back to searching everything.
3. The check beside the tabs reads **Ready to run** or the number of issues;
   select it to step through missing bindings, incompatible adapters, token
   budgets and runtime requirements. **Ready to run, 1 warning** means the workflow
   can run but may not do what you meant: a file or folder Input passes only its
   location to a model, a search or an Output; **Read files** is given a file instead of
   a folder; or a model gets the passages of a search without the question. Select it to
   go to the node, which explains what to change. Choose **Publish** to save the graph as a
   new revision in the local library. Revisions record the graph and the
   selected binding IDs, and earlier ones are kept. To train an adapter for a
   published Model or Reasoning node, right-click it, choose **Train adapter…**
   and add JSON examples with named `inputs` and `outputs`. When the job
   completes, **Bind completed adapter** makes a new revision that uses it (or
   select the weights on a legacy Adapter node).
4. Choose **Run** to run the whole workflow; a draft with unpublished changes
   asks to **Save and run** first. The **Run** tab holds the run setup:
   choose the workflow, the whole blueprint or one node, and your input, then
   **Start run**. It runs the latest published revision, and says so when you have
   unpublished edits. An isolated node test accepts inputs keyed by port name. A full
   run accepts a JSON object keyed by Input node ID. Both accept plain text when
   there is only one string input. The paperclip fills a file or folder Input with
   a path; a menu asks which one when there are several. **Run history** reopens a
   run and its trace, even if the graph has since changed.
5. **Working folder** on the Run tab shows where the run's Files and Tool steps
   work: the project's folder. **Change…** uses another folder until you
   choose **Use project folder** or open another workflow. Progress, approvals and
   results appear on the same tab. Each Output is shown under its name: text as it
   reads, and tables and other structured values as JSON.

A Dataset node can supply inline JSON rows or use a dataset registered in
Training. Set the row schema on the Dataset's output port.

The [support ticket routing example](development/blueprints/WORKFLOW_EXAMPLES.md)
connects two local Model nodes through a typed JSON transform. It includes a
portable graph, sample tickets with expected results, and fixture and live
tests for trying linked LoRA adapters.

## Assemble a request-record workflow

Choose **Create new** and add the steps in the table below. Select the Model node
(**Summarize request**), choose a local Transformers or GGUF checkpoint in
**Configure node…**, set **Response format** to **Plain text**, then choose
**Publish**. Changing the response format also changes the format instruction in
the system prompt and keeps the rest of it. Open the **Run** tab, enter a request such as
“Please send replacement labels for order 245.”, and choose **Start run**. The run returns a JSON object
with a model-written `summary` and a fixed `status` of `Needs review`. Each
step shows its inputs and outputs in the run trace. To run it
again later, choose **Run workflow…** in search (Ctrl+K, or ⌘K on a Mac), or open its
project and the **Run** tab.

| Step | Input | Output |
| --- | --- | --- |
| Incoming request | Text supplied at run time | Text on `value` |
| Summarize request | The text on `value`, plus the system prompt saved on the Model node | Text on `value` (Plain text response) |
| Review status | A JSON string saved on the Constant node | Text on `value` |
| Build record | Text on `summary` and `status` | JSON object with those two keys |
| Record | The assembled object | The workflow result |

Model, Reasoning, and Build an object nodes let you add named data ports. In
**Configure**, the key is used in connections, JSON and node tests. The label is
shown on the canvas. Each input has one source, and an output can feed several
inputs. An integer output can feed a number input. Use the inspector to refine
schemas for arrays and objects, including item types and required properties.
For a Model or Reasoning node with multiple outputs, ask for a JSON object
keyed by those output keys. Plain-text response mode uses one text output.

A **Reasoning** node uses the same checkpoint picker as a Model node. Only
checkpoints whose chat template supports explicit thinking can be selected;
others are listed as “no thinking”.

The Pi Agent node was removed. Older graphs that contain one still open, and
the node shows a validation error until you replace it with a Model node that
uses **Plain text** responses and holds the instructions in its system prompt.
Workflows run from **Run** on the canvas or the **Run** tab.

## Examples

The first time the app connects, the **Examples** project gets nine example
blueprints, with sample files in `tool-workspace/examples/`. To keep your own
version, start a project from **Templates** instead of editing an example. The
examples are:

- **Example A · Summarize one file**: try folder `examples/documents` and file
  `report.md`. It saves `summary.md`.
- **Example B · Literature table** (with its child **Read one paper**): try
  `examples/papers`. It writes `literature.csv`, newest first, and a
  `synthesis.md`.
- **Example C**, a support inbox: **Triage one email**, **Answer one email**
  (from your Knowledge documents; without any it says a person will follow up),
  **Apply rules** (a refund over 100 or priority 4 and up needs a person),
  **Process one email** (all three for one email), **Morning inbox** (try
  `examples/inbox` and `[]`; it writes a triage table and a report and runs
  `examples/scripts/notify.sh`), and **Learn from corrections** (saves corrected
  rows and trains an adapter). Triage one email comes with three labeled cases
  for **Evaluate**.

Model steps use the smallest local checkpoint you have, or ask you to choose
one. Each example is saved once; one you delete does not come back.

## Connections

**Connections** (beside Recent runs in an open project) shows every
saved blueprint as a card and every Run blueprint or For each step as a line to
the blueprint it runs, labeled with the step and the revision it pins. Callers
are on the left and the blueprints they run on the right. A dashed amber line
pins an older revision than the latest; a dashed red line runs a blueprint that
was deleted. Cards say when a blueprint runs automatically.

Double-click a card (or select it and choose **Open**) to open that blueprint.
Select a line to:

- **Use the latest revision** of the blueprint it runs.
- **Replace** it with another blueprint. The step's pins follow the new
  blueprint, and wires to pins that no longer exist are removed. If the caller
  would then be incomplete, nothing changes and the message says what to
  connect in the editor.

Either change saves a new revision of the calling blueprint. A blueprint that
already calls the caller cannot be chosen, since the two would call each other.

## Learning, automatic runs and evaluation

- **Save to dataset** adds rows to a Training dataset, found by name or created
  the first time. Rows use the Training panel's shapes (prompt and response,
  messages, instruction and output, or text). It changes only the app's own
  data, so it asks for no approval, but runs only in local runs.
- **Train adapter** queues a LoRA adapter on a base checkpoint from a Training
  dataset after you approve it (the card shows the dataset, its rows, the
  checkpoint and the settings) and returns at once; follow the job in Training.
- An **Input** can be a file or a folder. The paperclip on the
  **Run** tab fills in the path. **Read files** can take an optional `names`
  list: when it is not empty, only those files in the folder are read.
- **Run automatically…** (on the Run tab, for a published blueprint) starts the
  latest revision on a schedule (every day at a time, or every few minutes) or
  when new files arrive in a folder and stay unchanged for a few seconds. A
  folder trigger passes the folder to one Input and the new file names to
  another. Triggers run only while Magnite is open; a daily time missed while
  it was closed runs once at start-up. Standing approvals let these runs read
  the watched folder and write files in one chosen folder without asking.
  Commands, opening files and training always wait for a person, for up to 12
  hours.
- **Evaluate…** runs the saved revision once per labeled case (`inputs` and the
  `expected` Output values) and reports the pass rate overall and per field,
  the failing cases, and the previous revision's result. Text is compared
  without case or surrounding spaces. Blueprints with Files or Tool steps
  cannot be evaluated, because they would ask for approval once per case.

## Actions: Run command and Open

**Tool** steps act outside the app, so they run only in local mode and each one
asks for approval:

- **Run command** runs one program with values from wires, for example
  `scripts/notify.sh {path}`. Add an input port for each `{field}`. The command
  is split into words when you save it (quotes group words), and each value
  fills only its own word. No shell runs, so a value with spaces, `;`, `|` or
  `$(...)` is passed as plain text and can never add a command. The first word
  is the program and cannot take a value. Programs that run their arguments as
  code (shells such as `sh -c` or `cmd /c`, interpreters such as `python -c`,
  and `env`, `xargs`, `ssh`, `git`, `find`, `awk`, `sed`) are refused when an
  argument takes a value: put the steps in a script and pass it the value. A
  value that starts with `-` reaches the program as an option, so check the
  arguments on the approval card. On Windows, write paths with forward slashes. The approval card shows the exact
  program, every argument, the working folder and the time limit (1 to 600
  seconds, default 60). The receipt has the exit code and the program's output.
  A non-zero exit stops the step unless **If it exits with an error** is
  **Continue with the exit code**; a timeout always stops it.
- **Open** opens a file from the working folder, or an http(s) address, in its
  usual app.

The older **Request approval** step, which took a hand-built action object,
still runs in saved graphs but is no longer in the node library.

## Batch work: files and reusable blueprints

**Files** steps read and write real files, so they run only in local mode and
each read or write asks for approval:

- **Read files** takes a folder and returns one row per matching file with its
  `path`, `name` and `text`. One approval covers the folder; the card shows
  the pattern, the number of files and the first names. PDF and HTML files
  become text; binary files come back with empty text and `skipped: "binary"`.
  At most 1,000 files (default 200) and 8 MiB of text, so the rows fit the run trace when the next step records them again.
- **Write a file** saves a value as text, JSON, CSV or Markdown to a path in an
  existing folder. The approval card shows the exact path, size and a preview.
  An existing file is replaced only when **Overwrite** is Yes. At most 16 MiB.

**Workflow** steps reuse saved blueprints:

- **Run a blueprint** runs a saved revision inline as one step. Its pins are
  the child's Input and Output nodes. The step pins the revision you picked,
  so publishing the child again does not change it.
- **For each item** runs a saved revision once per item of a list, in order,
  and returns `results` and `errors`. **If an item fails** stops the run, or
  skips the item and records it in `errors`. At most 1,000 items (default
  200). Its child cannot contain Files or Tool steps; read and write files
  outside For each.

Workflows nest at most three levels deep, and a blueprint cannot call itself.
Runs with Tool, Files or Workflow steps start only from the desktop app.
Approvals that a child asks for appear on the parent step, on the Run tab and
on the canvas. While a For each step runs, the canvas shows `12 / 200` on the
node, and the run trace lists the items (the first 200, then a count of the rest).

## Paths, failures and reliable JSON

- **Branch** sends its value down the true or the false path. Steps on the
  other path are **skipped**: they don't run, so a model there costs nothing,
  and the trace marks them "Skipped · not on the path taken". A skipped Output
  leaves no result.
- **Merge** continues with the value from whichever path ran (the first of its
  inputs, `a` to `h`, that has one).
- **If this step fails** (in the inspector, on most steps) either stops the
  run or **takes the failure path**: the step gets a **Failed** pin carrying the
  error and the step's inputs, and the steps wired to it run instead of the
  run stopping. Model and Reasoning steps can also **retry** 1 to 3 times; each
  retry tells the model why its last answer was rejected. The trace shows
  "Passed after 2 retries" or "Took the failure path".
- **Constrained JSON**: Model answers in JSON are kept to the output ports'
  shape while they are generated (types, required fields, no unknown fields).
  Value rules such as a minimum are checked afterwards and can be retried.
  Reasoning answers are constrained after the thinking on Torch, and checked
  afterwards on GGUF.

Together these make the small-model-first pattern possible: a small Model with
one retry and a failure path into a Reasoning step, joined again with Merge.

## Working with data

The Transform family has general steps for records and text:

| Step | What it does |
| --- | --- |
| Get field | Reads a value by path, such as `customer.address.city` or `items[0].price`, with an optional value for when it is missing. |
| Pick item | Takes the first, last or n-th item of a list (negative counts from the end). |
| Pluck field | Takes one field from every row, as a list. |
| Summarize rows | Counts rows and totals, averages, smallest or largest values, overall or per group (`count; sum amount as total`). |
| Filter rows | Keeps rows that pass all, or any, of several rules, one per line. |
| Split text | Cuts text by lines, paragraphs, sentences, chunks of a size (with overlap) or a separator; at most 10,000 pieces. |
| Join | Turns a list into one text, optionally writing each item with a template such as `- {title} ({year})`. |
| Extract with pattern | Finds the first match, every match, or named groups of a regular expression; a pattern that runs longer than 1 second stops. |
| Calculate | Works out a number or true/false from named inputs: `+ - * / // % **`, comparisons, `and or not`, `min max abs round floor ceil`. Nothing else is accepted. |
| Merge objects | Combines 2 to 8 records; later inputs win. |
| Current date | The time the run started, formatted as `iso`, `date`, `time` or a pattern like `YYYY-MM-DD`; the same for every step and item. |

Get first item and Count items are replaced by Pick item and Summarize rows; older graphs that use them still run.

**Take from a wire.** Some settings can come from an earlier step instead of being typed in: Get field's
path and default, Pick item's position and index, Pluck field's path, Split text's chunk size and
separator, Join's separator, Extract's pattern, Filter rows' match, Read files' pattern and file
limit, Write a file's format and For each's item limit. Turn on **Take from a wire** under the setting
and the step gets an input pin of that name. A wired value that breaks the setting's rules (such as a
file limit of 5000) fails the step at that input.

## Supported runtimes and checkpoints

The results below refer to local inference in the desktop. A supported engine
can still produce text that fails a node's schema or Pi's structured response
format.

| Engine or checkpoint | Ordinary chat | Blueprint Model and Reasoning | Tool mode |
| --- | --- | --- | --- |
| Torch/PEFT with SmolLM2-135M-Instruct | Local text | Model with a trained LoRA verified on Linux CPU. Its template lacks explicit thinking. | Eligible when loaded and Pi is available |
| Torch/PEFT with Qwen3-0.6B | Local text | Reasoning with a typed JSON result verified on Linux CPU | Real ad hoc Pi reply verified on Linux CPU |
| llama.cpp with GGUF | Local chat | Model and Reasoning nodes run GGUF files through llama.cpp with greedy decoding, with the Context size from Settings → Runtime (8,192 tokens on Automatic). They use the graphics card as Chat does, following Settings → Runtime → Graphics card. No LoRA adapters; Reasoning needs a chat template with a thinking mode | Eligible when loaded and Pi is available |
| Local vLLM | Local text | Use Torch/PEFT for Model and Reasoning nodes | Eligible when loaded and Pi is available |
| Ollama | Local text | Use a Transformers or GGUF checkpoint for Model and Reasoning nodes | Use a supported loaded engine for Pi |
| Package without optional ML dependencies | GGUF with llama.cpp | Model and Reasoning nodes run GGUF checkpoints. Use a package with ML support for Transformers checkpoints, adapters or training. | Pi can use a supported loaded GGUF model |

Use a complete unquantized Safetensors checkpoint for a decoder-only
Transformers model, including its local tokenizer files, or a GGUF file. When a
registered model has both, the Transformers weights are used. A GGUF without a
chat template runs Model steps with a plain prompt.
Adapters need PEFT LoRA weights with the same base checkpoint, compatible
tokenizer, and no shared bias. The readiness check estimates required memory
from the checkpoint weights, device, and output budget. If the estimate exceeds
available memory, choose a smaller checkpoint or lower the output budget. Leave
enough context for the input and output together. Blueprint generation releases
its checkpoint when the run ends. The runner can hold up to eight active or
queued runs and executes one at a time. Runs started by a trigger are counted
apart and also work one at a time; one that waits for your approval lets the
others go on, and takes its turn again once you decide. Linked dataset snapshots are limited to
16 MiB per run. Step trace values are limited to 32 MiB per run.

## Tool requests and approvals

Choose **Tool mode** in Chat and load a supported local model from the
model toolbar. Send a task and follow up in the same conversation, or choose
**New task** for a fresh context. **Task history** opens a recent turn.
Select **+** (or drop files) to attach files to a task; they work as in Chat
(see Workflows) and the task includes each file's path.
If you run Magnite from source, install Node 22.19 or later
and the [locked Pi dependencies](development/blueprints/PI_INTEGRATION.md#development-runtime).
Native packages that include Pi ship their own Node runtime.

A tool call appears inline in Tool mode and in the Blueprint run that requests
it. Review the exact target or the resolved executable, argument list, and
working directory. **Approve once**
allows that specific action for this run. **Deny** rejects it. An approval
expires after 90 seconds. A new proposal, including a repeated request for the
same action, needs a separate decision. The run can be cancelled while waiting.
You can switch between chat and **Open full run** while a decision is pending.
If one reply asks for several actions, each gets its own card and approval, one
after another, in the order asked. An exact repeat in the same reply is asked
once. Denying one still asks about the rest; cancel the run to stop it.

**Seeing what happened.** A finished command or read card shows what ran and an
**Output** box with what it produced, plus the exit code when a command failed.
Compare the answer with it: a model can misreport what a command printed. The
cards keep this in memory only, so it is gone after the app closes. Output can
hold sensitive details such as serial numbers or file contents, so check
screenshots before sharing them.

**Writing files.** A tool can create a text file or replace one. The card says
**Create file** or **Replace file**, shows the resolved path and the exact
content, and warns before replacing. The folder must already exist, content is
limited to 16,000 bytes, and Magnite's own data folder is protected apart from
`tool-workspace/`. One model reply is capped, so in practice a model can only
write short files, roughly 2–3 KB. There is no partial edit.

**Attempts that did not run** appear as **Not run** cards with the reason, such
as a missing file or a command that needs a shell (`|`, `>`, `<`, `&`, `;`).
They are kept only until the app closes. An answer from a task where nothing ran
is marked **No actions ran**: small models sometimes describe results they never
produced, so check that line and the cards. Very small models often miss steps;
Qwen3 1.7B or larger is recommended.

Opening a target uses the operating system's file, folder, or HTTP(S) handler.
Reading returns a file's text or a folder listing to the run. Approved commands
run with your desktop account's permissions, with a direct argument list and a
30-second time limit. Their output returns to the run and the model. A command
can change files or start other programs. Review all its arguments and deny
requests you don't intend to run. The default working directory is
`tool-workspace/` inside the app data folder. A task has at most six model
turns and four actions.

Run history keeps input values, output values, revisions, and a redacted
decision record. Treat it as local user data when you move, back up, or share
the profile. See the [storage guide](STORAGE_AND_PRIVACY.md) and
[local API](LOCAL_API.md#tool-chat-and-approvals).

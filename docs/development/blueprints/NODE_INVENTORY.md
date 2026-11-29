# Blueprint node inventory and gap plan

Snapshot of `dev` at `42629c9` (November 25, 2026). This lists every node Blueprints
has, what it does, whether it earns its place, and what is missing for the
workflows Blueprints is meant to produce. Nothing here is built yet. The owner
accepted all five recommendations in §5 on November 25, 2026. The work happens on
the `feature/blueprint-workflow-nodes` feature branch.

**Goal.** A Blueprint automates a repetitive task with local models. Small,
specialized steps (a model or LoRA per narrow job, plain rules for everything
else) chain into a pipeline that can do the whole job, check its own handoffs,
and be tested and rerun.

## 1. What the runtime can do today

These limits shape what any node can achieve, so they come before the node list.

| Area | Today |
| --- | --- |
| Graph | Acyclic, at most 64 nodes and 512 links, at most 16 ports per side. |
| Values | Typed JSON on every port: text, integer, number, boolean, object, array, null. Checked at every handoff. |
| Execution | Every node runs exactly once per run, in dependency order. A failed step skips everything after it. No branching, loops, retries, or fallback paths. |
| Starting a run | By hand in **Test & run** (whole graph or one node), from Blueprint mode in Conversation, or through the local API. No schedule, no folder watch. |
| Run inputs | JSON typed into a text box. No file or folder input. |
| Results | Stored in run history. Nothing is written to disk unless a Tool step runs an approved command. |
| Models | Model and Reasoning nodes run only Transformers Safetensors checkpoints through Torch/PEFT, one checkpoint loaded at a time, adapters switched per node, greedy decoding. GGUF (llama.cpp), vLLM, and Ollama models cannot be used in a node. |
| External actions | Tool approval: run a command, read a file or folder, or open a path or URL. A person approves each action; it expires after 90 seconds. |
| Testing | Node test, full run, compare two runs. No batch evaluation over a set of cases with expected outputs. |
| Reuse | Saved node templates. No way to call one Blueprint from another. |

## 2. Current nodes

Nine cards in **Add node**, 22 visible operations, four hidden legacy operations.

Verdicts: **Keep**; **Improve** (keep, but it falls short of its purpose);
**Merge** (fold into another node); **Remove** (no purpose of its own; keep
loading old graphs); **Remove (decided)** marks an owner decision from §5.

### Sources and results

| Card · operation | What it does | Verdict | Why |
| --- | --- | --- | --- |
| Input · Read run input | Emits a value supplied when the run starts. | Keep | Every workflow needs an entry point. Later: a file/folder input type (see §4). |
| Dataset · Provide JSON rows | Emits inline JSON rows or a dataset registered in Training. | Improve | Rows can be filtered and sorted, but no node can process them one by one, so a dataset cannot feed a model today. Becomes useful with **For each**. |
| Output · Return value | Exposes a value as a run result. Several Output nodes are allowed. | Keep | — |

### Transform

| Operation | What it does | Verdict | Why |
| --- | --- | --- | --- |
| Pass through | Forwards a value unchanged. | Remove | No job of its own: connect the ports directly, or use **Validate data** to narrow a type. |
| Parse JSON | Text → typed JSON. | Keep | The handoff from a plain-text model reply to typed data. |
| Get object field | One top-level field of an object. | Improve | Needs paths such as `customer.address.city` or `items[0].price`. |
| Get first item | First element of an array. | Merge | Into **Pick item** (first, last, or index). |
| Count items | Array length. | Merge | Into **Summarize rows** (count, sum, average, min, max). |
| Format as text | Value → text; structured values become JSON. | Remove | **Fill a text template** with `{value}` does the same. |
| Provide a constant | Emits a fixed JSON value. | Keep | Thresholds, labels, defaults. |
| Build an object | Named inputs → one object. | Keep | Assembles records and final results. |
| Fill a text template | Named inputs → text with `{key}` placeholders. | Keep | Builds prompts and reports without a model. |
| Compare two values | Equality, ordering, contains → boolean. | Keep | Rule checks. |
| Choose a value | Boolean picks one of two computed values. | Keep | Labels and statuses. Both inputs are still computed; it does not skip work. That is the job of **Branch**. |
| Validate data | Checks a value against saved rules; fails at the field path. | Keep | Explicit quality gate after a model step. |
| Filter rows | Keeps rows that pass one rule. | Improve | Allow several conditions joined by all/any. |
| Sort rows | Orders rows by one field. | Keep | — |

### Models and knowledge

| Card · operation | What it does | Verdict | Why |
| --- | --- | --- | --- |
| Model · Generate a response | Runs a local checkpoint with an optional LoRA; returns typed JSON or text; can queue LoRA training from its examples. | Improve | The core node, but: no GGUF models (most local models people have), no constrained JSON output, no retry when the reply fails its schema, no few-shot examples outside training. |
| Reasoning · Reason through a task | Same as Model with explicit thinking on and a larger budget; only thinking checkpoints can be chosen. | Keep | The owner wants it as its own card. It already shares Model's implementation. |
| Adapter · Attach trained LoRA | Emits an adapter reference to wire into Model or Reasoning. | Remove (decided) | Duplicates the adapter picker in **Change binding**. Keep direct binding, which training jobs use, and show the adapter's name on the Model node. Old graphs keep loading. |
| Knowledge · Search documents | Query → scored passages and a numbered `context` text from the Knowledge library. | Improve | Searches the whole library; needs a way to limit it to chosen documents. |

### Actions

| Card · operation | What it does | Verdict | Why |
| --- | --- | --- | --- |
| Tool · Request approval | Takes an action object (`command`, `read`, or `open`), waits for a person's approval, runs it, returns a receipt with exit code and output. | Improve | Needed, but authors must hand-build the action object with Build object or Constant. Split into explicit operations whose fields can take connected values: **Run command** and **Open**. Reading and writing files become the **Read files** and **Write file** nodes in §4. Same approval for each. |

### Hidden legacy operations

These are not offered in **Add node** but still load in older graphs.

| Operation | What it was | Verdict |
| --- | --- | --- |
| Tool · Ask the local tool model (`agent`) | A Pi tool-agent step using the model loaded in Chat. Same engine as Tool mode. | Remove (decided). Tool mode owns agent work; revisit after For each and Branch exist |
| Retired Pi Agent (`pi-reply`) | Text-only Pi step; already rejected by validation. | Remove after one release |
| Look up order clause (`order-clause`) | Hard-coded helper for the retired order example. | Remove; **Pick item** and **Get field** cover the generic need |
| Validate and price order (`order-price`) | Hard-coded pricing for the order example. | Remove; **Calculate** covers the generic need |

## 3. Target workflows and what they need

The workflows Blueprints should be able to produce, from one item to fully
automated batches. "Today" means buildable with current nodes.

| # | Workflow | Example | Today | Missing |
| --- | --- | --- | --- | --- |
| W1 | Extract or classify one item | Route a support ticket to a queue and priority | Yes | — |
| W2 | Apply rules to extracted data | Flag invoices over a limit or without a PO for review | Yes | — |
| W3 | Answer from local documents | Answer a policy question with cited passages | Yes | Document scope on Knowledge search |
| W4 | Process every row of a dataset | Classify 500 tickets and return a table plus counts per queue | No | **For each**, **Summarize rows**, **Write file** |
| W5 | Process a folder of files | Summarize every email or PDF in a folder into one report | No | **Read files**, **For each**, **Write file**, **Join** |
| W6 | Cheap model first, escalate when needed | Small model extracts; if validation fails, send the item to Reasoning | No | **Branch**/**Merge**, or **On failure** with retry and fallback |
| W7 | Act on the result | Write the cleaned CSV, run a script on it, after approval | Partly | Explicit **Write file** and **Run command** operations with templated arguments |
| W8 | Recurring automation | Every morning, process new files in a folder | No | Triggers (schedule, folder watch) plus W5 |
| W9 | Measure and improve a step | Run 50 labeled cases, see accuracy per node, train a LoRA where it fails | Partly | Batch **Evaluate** over a case file; collecting training examples from runs |

W4 and W5 are the core promise ("repetitive tasks", "the whole work"), and
nothing in the current set can do them.

## 4. What to add, in order

### Priority 1: batch work (unblocks W4, W5, W8)

**Built** on `feature/blueprint-workflow-nodes` (November 2026) as `PRIORITY1_PLAN.md`
describes: Read files, Write a file, Run a blueprint, For each item, GGUF checkpoints
in Model and Reasoning, and the removals in §5. W4 and W5 run in the live check.

| Addition | Contract | Notes |
| --- | --- | --- |
| Run blueprint (sub-workflow) | Named inputs → the called Blueprint's outputs. Pins a saved revision. | Lets big pipelines be built from tested small ones. Also the basis for For each. |
| For each | Array + a sub-workflow → array of results, one per item. | Needs an item limit, cancellation, and per-item errors (continue or stop). Results keep item order. |
| Read files | Folder path + pattern (`*.md`, `*.pdf`, `*.csv`, `*.json`, `*.txt`) → rows of `{path, name, text}`. CSV/JSON can return parsed rows. | One approval for the folder. Reuse the Knowledge panel's PDF and HTML text extraction. |
| Write file | Value + path + format (text, JSON, CSV, Markdown) → receipt. | Approval for the exact path; refuses to overwrite unless allowed. |
| GGUF models in Model and Reasoning nodes | Runtime change, not a node. | Run nodes through llama.cpp. Adapters are fixed at load time there, so adapter switching stays on Torch/PEFT. |

### Priority 2: control flow and reliability (unblocks W6)

| Addition | Contract | Notes |
| --- | --- | --- |
| Branch | Boolean → two paths; the path not taken is marked skipped, not failed. | Requires defining skipped-step states in the trace. |
| Merge | Several optional inputs → the first one that ran. | Pairs with Branch. |
| On failure (node setting) | Retry up to N times, feeding the validation error back to the model; then stop or take a fallback path. | Biggest reliability gain for small models. |
| Constrained JSON (Model setting) | Generation restricted to the output schema. | Removes most invalid replies from small models. |

### Priority 3: data helpers

| Addition | Contract |
| --- | --- |
| Get field with paths | Replaces Get object field; `a.b[0].c`. |
| Pick item | Array + first/last/index → item. Replaces Get first item. |
| Summarize rows | Array → count, sum, average, min, max, optionally grouped by a field. Replaces Count items. |
| Pluck field | Array of objects + field → array of that field's values. |
| Split text | Text → array by lines, paragraphs, sentences, size chunks, or a separator. |
| Join | Array → text with a separator (e.g., one report from many summaries). |
| Extract with pattern | Text + regular expression → first match, all matches, or named groups. |
| Calculate | Named numbers + an arithmetic expression → number. Replaces order-price. |
| Merge objects | Several objects → one (later keys win). |
| Current date and time | → ISO text, optionally formatted. For reports and file names. |

### Priority 4: around the nodes (unblocks W8, W9)

| Addition | Notes |
| --- | --- |
| Triggers | Workflow start settings: run on a schedule, or when files appear in a folder. Requires the app (or a background service) to be running. |
| Evaluate | Run a case file with expected outputs; report pass rate overall and per node; keep the report with the revision. |
| Collect training examples | Save a node's checked inputs and outputs from runs into a dataset for LoRA training. |
| File input type | Let Input nodes and Conversation take a file or folder picker instead of JSON. |

## 5. Decisions (accepted November 25, 2026)

1. **Adapter:** remove the Adapter card and keep direct adapter binding, which
   training jobs bind to. Show the adapter's name on the Model node.
2. **Agent step:** remove the hidden Pi tool-agent operation from Blueprints.
   Tool mode owns agent work. Revisit after For each and Branch exist.
3. **Removals:** remove Pass through and Format as text from **Add node**.
   Old graphs keep loading.
4. **Target workflows:** the nine in §3 stand. W4 (every row of a dataset)
   and W5 (a folder of files) are the first goal.
5. **GGUF:** support GGUF models in Model and Reasoning nodes alongside the
   batch nodes in Priority 1.

Every removal keeps older graphs loading; the removed operations only leave
**Add node**.

## After the decisions

With the decisions in §5, the set goes from 22 to 33 visible operations:

- 5 removed or merged: Pass through, Format as text, Get first item, Count items, and the Adapter card.
- 16 added: Run blueprint, For each, Read files, Write file; Run command and Open (replacing Request approval, so one net addition); Branch, Merge; Pick item, Summarize rows, Pluck field, Split text, Join, Extract with pattern, Calculate, Merge objects, Current date and time.
- Changed in place: Get object field (paths), Filter rows (several conditions), Model and Reasoning (GGUF, constrained JSON, retry), Knowledge search (document scope).

Every remaining operation maps to at least one workflow in §3.

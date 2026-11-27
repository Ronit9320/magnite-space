# Blueprint node catalog and next additions

Add nodes from the **node library** dock, grouped by family, or from the
**quick-add** menu, and finish them in the inspector. **Saved** holds reusable
copies of configured nodes. The details window explains every operation.

## Available now

| Card | Operation | Input and output |
| --- | --- | --- |
| Input | Read run input | Takes a value supplied when the run starts and emits it on `value`. |
| Dataset | Provide JSON rows | Reads inline JSON or a dataset registered in Training and emits a typed `rows` array. |
| Transform | Parse JSON | Takes JSON text and returns a value of the selected type. |
| Transform | Get object field | Takes an object and returns the value of one named field. |
| Transform | Get first item | Takes an array and returns its first item. An empty array fails the step. |
| Transform | Count items | Takes an array and returns an integer count. |
| Transform | Provide a constant | Emits a fixed JSON value saved on the node. |
| Transform | Build an object | Takes named, typed inputs and returns an object with those input keys. |
| Transform | Fill a text template | Takes named inputs and returns text. `{key}` inserts an input (structured values as JSON); `{{` and `}}` are literal braces. Every placeholder needs an input port. |
| Transform | Compare two values | Takes `left` and `right` and returns a boolean. Equals and Does not equal use JSON equality (`true` is not `1`). The four ordering comparisons take numbers. Contains looks for text in text or a value in an array. |
| Transform | Choose a value | Takes a boolean `condition` and two values of the output type, and returns `if_true` or `if_false`. Both inputs are computed; this is not branching. |
| Transform | Validate data | Takes a value and saved rules (the JSON Schema subset used by ports: `type`, `properties`, `required`, `additionalProperties`, `items`, `minimum`, `minLength`). Returns the value unchanged or fails the step at the field path, skipping later steps. |
| Transform | Filter rows | Takes an array of objects and keeps rows whose field passes a one-line rule such as `amount >= 100`, `status = "open"`, or `tags contains "urgent"`. Comparisons: `=` `!=` `>` `>=` `<` `<=` `contains`. Rows without the field are left out. |
| Transform | Sort rows | Takes an array of objects and orders it by one field, for example `amount desc` or `name`. Rows without the field go last. Mixed value kinds fail the step. |
| Knowledge | Search documents | Takes a text `query` and searches the Knowledge panel's documents with its embedder and search mode. Returns `results` (document, chunk, text, score) and `context`, numbered passages ready for a Model prompt. An empty library fails the step; no match returns empty results. |
| Model | Generate a response | Takes named inputs and produces typed JSON or a single text output using a local Transformers or GGUF checkpoint. A Transformers checkpoint can switch a LoRA adapter, chosen in its binding. |
| Reasoning | Reason through a task | Takes named inputs and produces a typed final answer using a checkpoint with explicit thinking support. The checkpoint picker disables checkpoints without it. |
| Tool | Run command | Runs one program from a command template; each `{field}` fills only its own word, no shell; approved as the exact command. |
| Dataset | Save to dataset | Adds rows to a Training dataset found by name or created on first use; no approval, local only. |
| Training | Train adapter | Queues a LoRA adapter on a base checkpoint from a Training dataset after approval. |
| Tool | Open | Opens a file in the working folder or an http(s) address after approval. |
| Tool | Request approval (legacy) | Takes a structured action and emits a receipt after approval. Kept for older graphs only. |
| Files | Read files | Takes a folder and returns one `{path, name, text}` row per file matching a pattern, after one approval. Local runs only. |
| Files | Write a file | Takes a value and a path and saves it as text, JSON, CSV or Markdown after an approval that shows the exact path and a preview. Local runs only. |
| Workflow | Run a blueprint | Runs a pinned revision of a saved blueprint as one step. Its pins are the child's Input and Output nodes. |
| Workflow | For each item | Runs a pinned revision once per item of a list and returns `results` and `errors`. Stops at the first failure or skips failed items; at most 1,000 items. The child may not read or write files. |
| Transform | Get field, Pick item, Pluck field, Summarize rows | Read a value by path; take one item; take one field from every row; count, total, average, min and max, overall or per group. |
| Transform | Split text, Join, Extract with pattern | Cut text into pieces; join a list into text; find matches or named groups with a regular expression. |
| Transform | Calculate, Merge objects, Current date | Arithmetic and logic over named inputs; combine records; the run's start time. |
| Flow | Branch | Takes a boolean condition and a value, and sends the value down the true or the false path. Steps on the other path are skipped. |
| Flow | Merge | Takes 2 to 8 inputs and continues with the one from the path that ran. |
| Output | Return value | Takes a typed value and exposes it in the run result. |

Older graphs keep loading with retired operations: **Pass through**, **Format
as text** and the **Adapter** node (choose the adapter in the Model binding
instead) still run but are no longer offered. Saved workflows from the retired
Order intake starter can still run **Look up order clause** and **Validate and
price order**. The **Pi Agent** node was
removed; older graphs containing it open with a `retired_node` validation error
until it is replaced with a Model node using Plain text responses. Older graphs may also contain
**Ask the local tool model**, a Tool operation that uses Pi with the approval flow.

The [support ticket routing example](WORKFLOW_EXAMPLES.md) shows how Model,
Adapter, Parse JSON, and Build an object compose in one graph. Its test cases
cover typed handoffs and shared or separate adapters.

## Recommended additions

The next nodes are planned in phases in [NODE_ARCHITECTURE.md](NODE_ARCHITECTURE.md):
Branch, Merge, On failure and constrained JSON (Phase 2); data helpers such as
Get field with paths, Split text, Join and Calculate, plus Knowledge search
limited to chosen documents (Phase 3); Run command and Open (Phase 4); and
saving rows to a dataset, training an adapter, triggers and evaluation (Phase 5).

Text template, Compare, Choose a value, and Validate data are available. A
Blueprint can now validate an incoming record, template a model prompt from
named fields, compare a value against a review rule, and choose the status in
its final object without another generation. Scheduling
and file-arrival triggers belong to workflow start settings and can be designed
once a saved workflow's inputs and run behavior are stable.

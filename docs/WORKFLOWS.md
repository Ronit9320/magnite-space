# Local workflows

These instructions describe the current app. Use the [example inputs](../examples/README.md)
for a small walkthrough; they are format demonstrations, not a useful training corpus.
The sidebar opens Home, Chat, Models (Library, Discover and Downloads), Training and
Blueprints, with your recent work below. Knowledge (document retrieval) and Tool mode
live in Chat, workflows live in Blueprints projects, and Settings opens
in its own window. For Blueprints and Tool mode see
the [Blueprints guide](BLUEPRINTS.md).

## Download, load, and chat

1. Open Model hub, search for a model, open it with View model, and choose a
   weight variant. The local setup panel estimates the memory it needs on this
   device. Select Download repository.
2. Follow progress from the top-bar downloads indicator or Library → Downloads,
   where interrupted downloads can be resumed. Finished models appear in
   Library → Models.
3. Open a conversation, select the downloaded model and Load model. Auto picks
   the engine; choose another in the conversation's model settings. GGUF uses
   llama.cpp; transformer weights use torch/vLLM.
4. Send a short prompt. Enter sends; Shift+Enter inserts a newline.
5. Stop generation before switching models. Unload to release the inference model.

A reply can be at most **Response tokens** long (Model settings, 256 at first). When one
stops at that limit, a notice above the message box says so; raise the limit and retry.
A thinking model can use the whole limit before it answers.

**Settings → Runtime → Context size** sets how much text the next model you load can read
at once: the conversation, attached files and the reply together. Automatic uses 8,192
tokens for GGUF files, and what the server chooses for vLLM and Ollama. A model never gets
more than it was trained for. Larger sizes use more memory.

Auto respects the global engine override. If an incompatible override was saved,
choose an explicit compatible engine or reset Settings to Auto.

### Attach files to a message

Select **+** at the left of the composer, or drop files onto it, to give the model
a file to work with. Each file appears as a chip above the text box; select × to
remove it. The file's text is sent ahead of your message, and the sent message
shows the chips rather than the file's contents.

- Supported: plain text, Markdown, code and other text formats, PDF (text layer)
  and HTML. Images and Word, Excel or PowerPoint files are not supported yet:
  save them as PDF or plain text first. Scanned PDFs without a text layer have no
  readable text.
- Limits: 2 MB for text files, 25 MB for PDFs, and up to 10 files per message.
  A file that does not fit in the loaded model's context, together with the
  other attached files and the Response tokens reserve, is refused with a
  message giving its size. Files count toward the context meter while you write.
- Saved chats keep each file's text, so reopening, editing or retrying a message
  sends the same content even if the original file has moved or changed.

Tool mode attaches files the same way; the task includes each file's path, so
the model can also propose changes to it. In Blueprints, the
paperclip on the Run tab fills a workflow's file or folder Input with a path instead.

## Run a saved workflow

In Blueprints:

1. Open Blueprints and choose a project, or **New project**. Each project has a
   folder for its input files and results, by default
   `~/Magnite/projects/<name>`.
2. Open a workflow and its **Run** tab. Enter the input, or attach a file or folder
   with the paperclip, and check the working folder.
3. Select **Start run**. Steps that read or write files, run commands or open
   something ask for your approval first.
4. Follow the steps on the same tab. **Run history** reopens earlier runs.

**Export…** and **Import…** move a project, with its workflows and files, to
another computer. Deleting a project keeps its files on your disk. The Blueprints
guide explains both.

## Prepare data and train

1. Download a compatible transformer base model; do not select a GGUF snapshot.
2. In Training → Studio, start a New run and import `examples/training.jsonl`, `examples/training.csv`, or
   `examples/training.txt`. Select the imported dataset and base model.
3. Start with LoRA and quantization None on a compatible setup. Choose a small
   rank/batch/context configuration appropriate to the model and hardware.
4. Set the adapter name and training parameters, then start. Observe status,
   loss, learning rate, gradient norm, throughput and device memory. A job may
   queue behind another training job.
5. Review finished runs in Training → Observatory, compare one against a
   baseline, or reuse its settings for the next run. The adapter appears in
   Library → Adapters. Cancel requests cooperative stopping;
   an active native operation may need to return first.

Supported JSONL records include `{"text":"..."}`, valid role/content message
lists under `messages`, and `instruction`/`input`/`output` records. CSV supports
text and instruction fields. Plain text is normalized into training examples.
UTF-8 BOMs are accepted. Missing or non-string sample values are rejected with row details.
CSV fields are limited to 131,072 characters; larger fields return an import error.
Datasets referenced by queued or running jobs cannot be deleted.
Malformed JSONL is rejected. Review dataset contents and rights before training.
The current automatic target-module fallback may choose `all-linear` when named
modules do not exist; inspect the resulting run rather than assuming a specific
architecture's module names work everywhere.

QLoRA requires a working quantization backend and compatible hardware. The
“8-bit (bitsandbytes)” option selects bitsandbytes 8-bit loading.

## Download an adapter from Hugging Face

An adapter is a small add-on that changes one particular model and needs that model to
run. In Models → Discover, open the model and choose its **Adapters** tab. A quantized
(GGUF) repository shows the adapters made for its original model.

- **Download** saves the adapter to Library → Adapters, never to Models. If the model's
  original weights are not on this computer, **Download both** fetches them too. With a GGUF
  version of a supported model, the adapter alone is enough.
- When you activate an adapter, choose which model to use it with. Models it does not fit are
  left out. A GGUF adapter runs on GGUF models only.
- Some repositories tagged as adapters are full models with the adapter merged in. The
  tab leaves those out; find them with search.
- In Library, "Made with" appears when the adapter names a different model than the page
  you downloaded it from. Results can then differ from what its publisher describes.

## Use, export, and import adapters

1. Activate a completed adapter from Library → Adapters and choose the original model or one of
   your GGUF models. The original needs PyTorch and its weights. For a GGUF model the app first
   makes a GGUF copy of the adapter, keeps it for next time and deletes it with the adapter.
   The adapter itself does not change. Activating restarts inference; it is not zero-restart
   native multi-LoRA.
2. Chat and confirm the active adapter is shown.
3. Clear/deactivate the adapter when finished. This unloads inference; load a
   base model again to continue without the adapter.
4. Export an adapter archive and save it. Import expects a Magnite export ZIP
   with metadata and weights. Importing an already registered ID is rejected.

Exported adapters do not include the full base model. The matching model must
remain accessible. Keep a copy of the export before deleting the adapter; do
not delete your only working copy merely to try the import flow.

Adapter imports require a valid LoRA configuration and `adapter_model.safetensors`.
Pickle (`adapter_model.bin`) imports are rejected. Exports validate the source files
and produce a new immutable download URL each time. Adapter metadata retains the
resolved base snapshot path; that snapshot must remain accessible for activation.

## Add documents and use RAG

1. In a conversation, open the Knowledge drawer and Add files. Try
   `examples/observatory.md`.
2. Wait for embedding. The drawer shows progress and a Cancel button. First use
   may download the embedding model (MiniLM by default on smaller machines).
3. Under Retrieval settings, set chunk size and overlap in **words**, with
   overlap smaller than size, and choose top-k. Chunk size is clamped to the
   embedding model's limit.
4. Search “When is the observatory library open?” under Try a question.
   Inspect the retrieved passage: the example says Tuesday and Thursday, 18:00–21:00.
5. Turn on Use in this conversation and ask the same question with a loaded model.
6. Compare the response with the retrieved passage. Retrieval success does not
   guarantee that a small/random model will answer faithfully.

Text PDFs are supported; OCR for scanned PDFs is not implemented. The SQLite/NumPy
store is local. Choosing another embedding model re-embeds the stored chunks
(reindexing) without needing the original files. Removing a document deletes its indexed
representation, not the source document on disk.

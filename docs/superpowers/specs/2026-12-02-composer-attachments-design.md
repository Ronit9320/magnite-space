# Composer attachments — design

Date: 2026-12-02 · Branch: `chat-composer-fixes` (uncommitted fixes 1–4 stay as they are; nothing is committed unless asked)

## Intent

Let people hand the model a file the way Claude's composer does: a "+" at the left of the composer, pick (or drop)
files, see them as removable chips, send. The file's content reaches the model as context for that message.
Files the app can't use — wrong type, too big, or too long for the loaded model — get a clear warning and are not
attached. This applies to all three conversation modes: Chat, Tool mode and Blueprint.

## Goals

- "+" button at the left of the Chat and Tool mode composers; picking files extracts their text and attaches it.
- Attached files show as chips inside the composer card, above the text box, each with a remove (×) control.
- Drag-and-drop onto a composer behaves exactly like picking the same files.
- Unsupported or too-large files produce a warning naming the file and the reason; valid files in the same pick still attach.
- Attachments count toward the Chat context meter while drafting.
- Saved chats keep each attachment's extracted text, so reopen, Edit and Retry send the same content even if the
  original file has moved or changed.
- Blueprint mode: "+" fills the selected workflow's file (or folder) Input with the chosen path.

## Non-goals

- Images and multimodal models (no engine reads images today). Images are refused with a specific message.
- Word/Excel/PowerPoint, archives, audio, video.
- Truncating a file to make it fit. A file that can't fit is refused, never silently cut.
- Adding attachments to Knowledge (RAG). Attachments are per-message context only.
- Changing what Blueprint workflows can do with files.

## Anti-goals (failure even if it "works")

- The model sees part of a file while the user thinks it saw all of it.
- A huge dump of file text in the chat bubble or Tool mode transcript instead of a chip.
- A saved chat that older builds can no longer open.
- Hardcoded colours, or an accent/orange border on the "+" icon (AGENTS.md theme rules).

## Constraints found in the code

- Extractors: `backend/src/backend/rag/chunking.py` — `detect_kind`, `extract_text(path, kind)` for txt/md/html/pdf,
  `decode_text_bytes`. PDF needs `pypdf`, which is in the `[ml]` extra only; all packaged builds pin it.
- Token counting: the loaded engine's `count_messages` / `context_size` (as used by `POST /context-usage`).
- Chat persistence: `ChatTree::fromJson` ignores unknown fields (precedent: `citations`), so a new optional per-node
  field keeps old builds able to open new chats. **No `DATA_SCHEMA` bump** and no `ChatStore` `kFileVersion` change.
- Tool mode: `ToolChatRequest.messages` is plain `{role, content}`; Pi caps a task at 64 messages / 128,000 characters
  (`pi_bridge.chat_messages`). Runs (and their messages) are stored by the backend, not by the app.
- Blueprint: Input nodes carry `input_type` ∈ {json, file, folder}; `BlueprintPanel::choosePath()` already fills a
  file/folder Input with a path (single input → plain text, several → JSON key).
- Build: new C++ files go in `MAGNITE_SOURCES`; two-step limited builds only.

## Approaches considered

- **A. Backend extraction route (chosen).** On pick, the app posts the path to a new route that validates, extracts and
  token-counts, returning the text. The app keeps the text on the chip and inlines it at send. One set of rules for
  every mode, real token counts, refusal at attach time. Cost: attaching needs the backend up (already true for sending).
- B. App reads text files itself; backend only for PDF/HTML. Type rules in two places, still needs the backend to
  count tokens — more code for no gain.
- C. Send paths; backend reads at send time. Conflicts with storing extracted text in saved chats, and refusal would
  only happen after pressing Send. Rejected.

The user picked A.

## Decisions made with the user

1. Blueprint: "+" fills the workflow's file Input with a path (no text extraction).
2. Saved chats store each attachment's extracted text (not just the path).
3. A file whose text can't fit in the loaded model's context (minus the reply reserve) is refused with a warning.

## Design

### Backend — `POST /attachments/extract`

New router `backend/src/backend/routes/attachments.py` (registered in `server.py` alongside the others, same desktop
Bearer auth as other routes), logic in a new module `backend/src/backend/attachments.py` so it's unit-testable.

Request: `{ "path": str, "max_tokens": int (reply reserve, default 256) }`.

Response 200: `{ name, path (resolved absolute), kind, bytes, chars, tokens, exact, context_limit }`
plus `text` (the extracted text). `tokens` counts the file as it will be sent (envelope included, see below).
`exact` is false when no model is loaded (then `tokens = chars // 3`, `context_limit = null`).

Response 422 `{ detail: { code, message } }` with a human sentence the app shows verbatim. Codes:
`not_found`, `not_a_file`, `unreadable`, `image`, `office`, `binary`, `unsupported`, `too_large_bytes`, `empty`,
`too_long_for_model`, `pdf_unavailable`, `pdf_unreadable`.

Rules:
- Kinds: `pdf`, `html` (`.html .htm .xhtml`), `md` (`.md .markdown`), `text` (an allowlist of plain-text and code
  extensions — txt, rst, csv, tsv, json, jsonl, yaml/yml, toml, ini, cfg, conf, xml, log, env-like dotfiles, and
  common source extensions: py, js, mjs, cjs, ts, tsx, jsx, c, h, cpp, hpp, cc, cxx, m, mm, java, kt, kts, go, rs, rb,
  php, swift, cs, scala, lua, r, pl, sh, bash, zsh, fish, ps1, bat, sql, css, scss, less, qss, vue, svelte, cmake,
  gradle, proto, graphql, tex). Extensionless files (Makefile, Dockerfile, LICENSE…) are accepted when the first 8 KB
  has no NUL byte and decodes as UTF-8.
- Refusals with specific wording: images (`png jpg jpeg gif webp bmp tiff heic svg`) → "Images aren't supported yet:
  the models here can only read text."; Office (`doc docx xls xlsx ppt pptx odt`) → "Word, Excel and PowerPoint files
  aren't supported yet. Save it as PDF or plain text and attach that."; anything else non-text → "<name> isn't a text,
  PDF or HTML file."
- Raw size caps: text/md/html 2 MB, PDF 25 MB → "<name> is 31 MB; the limit for PDFs is 25 MB."
- Extracted text: HTML via `_strip_html`, PDF via `_extract_pdf`, text via `decode_text_bytes`. Markdown is kept as
  Markdown (not stripped). Empty result → `empty` ("<name> has no readable text" — e.g. a scanned PDF).
- Fit check (model loaded): `tokens > context_limit - max_tokens` → `too_long_for_model`: "<name> is about 41,000
  tokens; the loaded model holds 8,192 (with 256 kept for the reply)." No model loaded: accept; the send path's
  existing measure-then-send catches overflow later.
- Path handling: resolve symlinks, must be a regular file; never follow into devices/FIFOs. Read-only.
- `pypdf` missing → `pdf_unavailable`: "PDF support isn't installed in this backend."

### Envelope — how a file reaches the model

Built in one C++ helper (shared by Chat and Tool mode) and mirrored by the backend for token counting:

```
<attached_file name="notes.md" path="/Users/me/notes.md">
…extracted text…
</attached_file>

<the user's typed text>
```

One block per file, in chip order, then a blank line and the typed text. Attribute values are escaped (`&`, `"`, `<`).
The full path is included so Tool mode's Pi can act on the file (`write_file`) after reading it.

### Shared C++ widget — `AttachmentTray`

New `app/src/widgets/attachmenttray.{h,cpp}` (added to `MAGNITE_SOURCES`). Owns:
- the "+" button (Lucide `plus`, `toolbarIcon` style, neutral `textSecondary` tint, no accent border; objectName
  `composerAttach`, accessible name "Attach files", tooltip listing supported types);
- the chip row (objectName `attachmentChips`, hidden when empty) placed inside the composer card above the text box;
- each chip (objectName `attachmentChip`): file name (elided), a quiet "kind · size" label, and an × button
  (accessible name "Remove <name>"). While extracting, the chip shows "Reading…" and cannot be sent.
- drag-and-drop acceptance on the composer card (URLs of local files only);
- a `warning(QString)` signal the host shows in its existing error/status line (Chat: `setStatus(..., "warning")`;
  run panels: `m_error`). Several refused files in one pick → one warning listing each name and reason.

Modes: `Extract` (Chat, Tool — posts to `/attachments/extract`, through a request function the host supplies, since
Chat uses `BackendClient` and run panels use `BlueprintPreview`) and `PathOnly` (Blueprint — no backend call).

Limits enforced by the tray: at most 10 files per message; duplicates (same resolved path) are ignored with a note;
the combined tokens of all chips must also fit (`sum ≤ context − reserve`), otherwise the newest file is refused with
the same `too_long_for_model` wording.

New theme tokens only if the existing chip/pill tokens don't cover it; any added token is added to `Theme::selfCheck()`.
QSS lives in `console.qss` with `@token` placeholders.

### Chat

- Tray "+" goes first in the composer's action row (left of the Knowledge database icon); chips sit above `m_input`.
- `ChatTree::Node` gains `QJsonArray attachments` (`[{name, path, kind, bytes, chars, tokens, text}]`), written by
  `toJson` and read leniently by `fromJson` (missing → empty; malformed entries → the whole tree is rejected, matching
  the existing strictness for present fields).
- `ChatTree::messages()` builds a user message's content as envelope(attachments) + content. So `effectiveMessages`,
  compaction, retry and the context meter all see the files with no further changes.
- Context meter: the draft sent to `/context-usage` is envelope(chips) + typed text.
- Send is allowed with attachments and empty text. Saved chat title falls back to the first attachment's name when
  the first message has no text.
- User bubbles show the attachment chips (read-only, no ×) above the text. Clicking does nothing in v1.
- Edit keeps the original message's attachments unchanged (editing changes the text only). Retry reuses them.
- Sending clears the chips together with the text; a failed/stopped send behaves like today's text (draft restored rules
  unchanged).

### Tool mode

- Same tray in `ConversationRunPanel` (Tool): "+" at the left of the action row, chips above `m_input`.
- `send()` builds the last user message as envelope + text; the 128,000-character check covers the whole message, with a
  warning naming the limit if attachments push it over.
- The transcript (`rebuildTranscript`, both the `messages` history and `run["input"]`) parses leading
  `<attached_file …>` blocks out of user messages and shows them as read-only chips + the remaining text — the backend
  run record is the persistence, no new storage.
- Task history reopen shows the same chips (same parser).

### Blueprint mode

- "+" (PathOnly) is enabled when the selected workflow has at least one Input with `input_type` file or folder.
  One such Input → "+" opens the matching dialog (file or folder). Several → a small menu named by each Input's label.
  No such Input → "+" is disabled with tooltip "This workflow doesn't take files."
- The chosen path becomes a chip labelled with the Input's name and the file/folder name; × clears it.
- `collectInput` merges chip paths into the inputs (chip wins over anything typed for that key). When the file Input is
  the workflow's only input, the text box is hidden and the hint says "Attach a file with +"; Run needs the chip.
- Dropping a file/folder onto the composer fills the first matching Input; dropping when none matches warns
  "This workflow doesn't take files." (or "…doesn't take folders.").

## Verification

1. Backend unit tests `backend/tests/test_attachments.py`: each kind extracts; markdown kept; HTML stripped; refusals
   for image, office, binary, unknown extension, missing path, directory, oversize bytes, empty PDF; fit check with a
   fake engine (accept / refuse wording); no-engine estimate; `pdf_unavailable` with `pypdf` hidden; envelope token
   count includes the envelope. Run: `PYTHONPATH=backend/src .venv/bin/python -m unittest discover -s backend/tests`.
2. ui-check cases (fixture backend serving `/attachments/extract`): for Chat and Tool mode — "+" present at the left,
   attach shows a chip, × removes it, unsupported file shows the warning and no chip, too-long file warns, drag-drop
   attaches, sent message shows chips not raw text; Chat saved-chat round-trip keeps attachments and an old chat
   without the field still opens. Blueprint — "+" disabled without a file Input, fills the Input with one, × clears,
   wrong-kind drop warns. The 5 known Blueprint failures are pre-existing and ignored.
3. `./build/magnite-app --theme-check` prints 0 failures (new objectNames/tokens covered).
4. Real model: a new `MAGNITE_SELFTEST_ATTACH=1 --selftest` case loads a small GGUF, attaches a temp file holding a
   random codeword, asks for it, and passes when the reply contains it (also exercised by hand in the GUI).
   Respect the 8 GB-M1 memory guard: one small model, one process.

## Phases

1. Backend route + module + unit tests.
2. `AttachmentTray` widget + Chat integration (tree field, envelope, meter, bubbles) + ui-check.
3. Tool mode integration (send, transcript parsing) + ui-check.
4. Blueprint file-input filling + ui-check.
5. Real-model selftest, theme-check, docs touch-up (`docs/` user guide for attaching files).

## Calls made by the designer (check these)

- Supported list above, Markdown kept raw, extensionless UTF-8 files accepted.
- Size caps 2 MB text / 25 MB PDF, 10 files per message.
- Combined-fit rule refuses the newest file.
- Without a loaded model, attach is accepted on an estimate; overflow is caught at send.
- Envelope format with the full path included (lets Pi edit the file).
- Edit keeps attachments unchanged; send allowed with no text.
- Blueprint also handles folder Inputs (the shipped examples use folder Inputs).
- No `DATA_SCHEMA` bump: the new chat field is additive and older builds ignore it.

## Left to the builder

Exact widget layout spacing, chip eliding width, which existing QSS tokens to reuse, the fixture backend shape for
ui-check, the precise selftest model choice.

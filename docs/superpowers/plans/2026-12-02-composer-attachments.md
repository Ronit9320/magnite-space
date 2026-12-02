# Composer Attachments Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A "+" in the Chat, Tool mode and Blueprint composers that attaches files as removable chips; their text reaches the model (Chat/Tool) or fills the workflow's file Input (Blueprint); unsupported/too-large files warn instead.

**Architecture:** A new backend route `POST /attachments/extract` validates, extracts (reusing `rag/chunking.py`) and token-counts a local file. A shared Qt widget `AttachmentTray` owns the "+", chips, drag-and-drop and warnings; Chat and Tool mode wrap each file in an `<attached_file>` envelope before the typed text. Chat stores attachments on `ChatTree` nodes; Tool mode recovers chips from the envelope in the backend's run record.

**Tech Stack:** Python 3.12 / FastAPI / pypdf; C++20 / Qt6 Widgets.

**Spec:** `docs/superpowers/specs/2026-12-02-composer-attachments-design.md`

## Global Constraints

- Branch `chat-composer-fixes`; fixes 1–4 are uncommitted and must be kept. **No commits** unless the user asks — every "Commit" step below is "leave uncommitted".
- Builds: only `cmake --build build --target magnite-app_autogen -j 4` then `cmake --build build --target magnite-app -j 4`.
- New C++ files go in `MAGNITE_SOURCES` in `app/CMakeLists.txt`.
- Never hardcode hex in widget code or QSS; new tokens go in `app/src/theme.h` + `Theme::selfCheck()`. Icons: Lucide SVG, `stroke="currentColor"`, tinted via `Theme::coloredIcon()`. No accent/orange border on icon buttons.
- Raw caps: text/md/html **2 MB**, PDF **25 MB**. At most **10** files per message. Reply reserve default **256** tokens.
- No `DATA_SCHEMA` bump; `ChatStore` `kFileVersion` stays 1.
- Tool mode message cap: 128,000 characters total (existing).
- Backend tests: `PYTHONPATH=backend/src .venv/bin/python -m unittest discover -s backend/tests`. The 5 Blueprint ui-check failures are pre-existing; ignore them.
- Real-model runs on this 8 GB M1: one small model, one process (memory guard).

## Review Focus

1. A file renamed to a text extension but containing binary (e.g. `photo.txt` that is a PNG) → refused as binary, not sent as garbage. (Task 1 test `test_binary_with_text_extension`.)
2. A scanned PDF with no text layer → "has no readable text", not an empty attachment. (Task 1 test `test_pdf_without_text`.)
3. A file name containing `"`, `<` or `&` → envelope attributes escaped so the transcript parser still finds the block. (Task 1 `test_envelope_escapes`; Task 3 ui-check "quoted name round-trips".)
4. Several files each fitting alone but not together → the newest is refused with the fit wording. (Task 2 ui-check "combined fit".)
5. A model unloaded/changed between attach and send → the existing measure-then-send path still guards overflow; send must not crash with stale token counts. (Task 2 ui-check "send after unload is blocked like plain text".)

---

## Phase 1 — Backend

### Task 1: Extraction module and route

**Files:**
- Create: `backend/src/backend/attachments.py`
- Create: `backend/src/backend/routes/attachments.py`
- Modify: `backend/src/backend/server.py` (import + `app.include_router(attachments_router)` after `rag_router`)
- Test: `backend/tests/test_attachments.py`

**Interfaces:**
- Produces (Python):
  - `class AttachmentError(ValueError)` with `.code: str`, `.message: str`.
  - `classify(path: Path) -> str` → one of `"pdf" | "html" | "md" | "text"`; raises `AttachmentError` for `image | office | binary | unsupported`.
  - `envelope(name: str, path: str, text: str) -> str` — exact format:
    `'<attached_file name="{n}" path="{p}">\n{text}\n</attached_file>'` with `&`→`&amp;`, `"`→`&quot;`, `<`→`&lt;` in `n`/`p`.
  - `extract(path: str) -> Extracted` (dataclass: `name, path, kind, bytes, text`), raising `AttachmentError`.
  - `measure(item: Extracted, engine | None, reserve: int) -> dict` → `{tokens, exact, context_limit}`; raises `too_long_for_model`.
- Produces (HTTP): `POST /attachments/extract` body `{path: str (1..4096), max_tokens: int = 256 (1..8192)}` → 200 `{name, path, kind, bytes, chars, tokens, exact, context_limit, text}`; 422 `{"detail": {"code", "message"}}`.
- Consumes: `backend.rag.chunking.decode_text_bytes`, `_strip_html`, `_extract_pdf`; `backend.inference.supervisor.get_supervisor().current_engine()` (raises `RuntimeError` when none) with `engine.context_size()`, `engine.count_messages([ChatMessage])`.

- [ ] **Step 1: Write the failing tests** in `backend/tests/test_attachments.py`. Module-level tests use a `tempfile.TemporaryDirectory`; route tests reuse `test_regressions.ApiTests.asyncSetUp/asyncTearDown` (FakeEngine: `count_messages = sum(len(content)+8)`, `context_size` 2048) and patch `backend.routes.attachments.get_supervisor` to `self.sup`.

  Module tests (assert `code` and key words of `message`):
  - `test_text_and_code_extract` — `notes.txt`, `main.py`, `Makefile` (extensionless UTF-8) → kinds `text`, text equals file content.
  - `test_markdown_kept_raw` — `# Title\n**bold**` kept verbatim, kind `md`.
  - `test_html_stripped` — `<p>Hello <b>there</b></p><script>x()</script>` → contains "Hello there", not "<p>" nor "x()".
  - `test_pdf_extracts` — build a one-page PDF with pypdf-compatible bytes (use `pypdf.PdfWriter` + a page with text via the existing RAG test helper if present, else `self.skipTest` when pypdf lacks a writer for text) → kind `pdf`, text contains the phrase.
  - `test_pdf_without_text` — blank-page PDF (`PdfWriter().add_blank_page(72,72)`) → `empty`, message contains "no readable text".
  - `test_pdf_unavailable` — patch `importlib.util.find_spec` to return None for `"pypdf"` → `pdf_unavailable`, message "PDF support isn't installed in this backend."
  - `test_image_refused` — `cat.png` → `image`, message "Images aren't supported yet: the models here can only read text."
  - `test_office_refused` — `report.docx` → `office`, message contains "Save it as PDF or plain text".
  - `test_unknown_binary_refused` — `blob.bin` with NUL bytes → `unsupported`, message "blob.bin isn't a text, PDF or HTML file."
  - `test_binary_with_text_extension` — `photo.txt` containing `b"\x89PNG\r\n\x1a\n\x00\x00"` → `binary`.
  - `test_missing_and_directory` — nonexistent → `not_found`; a directory → `not_a_file`.
  - `test_size_caps` — 2 MB + 1 byte `.txt` → `too_large_bytes`, message mentions "2 MB"; PDF cap constant equals `25 * 1024**2`.
  - `test_empty_text_file` — empty `.txt` → `empty`.
  - `test_envelope_escapes` — `envelope('a"<&b.md', '/x/a"<&b.md', 'hi')` equals `'<attached_file name="a&quot;&lt;&amp;b.md" path="/x/a&quot;&lt;&amp;b.md">\nhi\n</attached_file>'`.

  Route tests:
  - `test_route_ok` — 100-char `.txt` → 200; `tokens == len(envelope(...)) + 8`; `exact` True; `context_limit` 2048; `text` matches; `path` is resolved absolute.
  - `test_route_too_long_for_model` — 2,000-char file with `max_tokens=256` → 422, `detail.code == "too_long_for_model"`, message contains "tokens" and "2,048".
  - `test_route_no_model_estimates` — `self.sup._engine = None` → 200, `exact` False, `context_limit` None, `tokens == chars // 3`.
  - `test_route_unsupported_422_shape` — `.png` → 422 with `detail == {"code": "image", "message": ...}`.
  - `test_route_rejects_bad_body` — `max_tokens=0` → 422 (pydantic).

- [ ] **Step 2: Run to verify they fail**
  Run: `PYTHONPATH=backend/src .venv/bin/python -m unittest backend.tests.test_attachments -v` (from repo root: `PYTHONPATH=backend/src:backend/tests .venv/bin/python -m unittest test_attachments -v`)
  Expected: ImportError for `backend.attachments`.

- [ ] **Step 3: Implement `backend/src/backend/attachments.py`.**
  Extension tables as module constants (`TEXT_EXTS`, `HTML_EXTS = {"html","htm","xhtml"}`, `MD_EXTS = {"md","markdown"}`, `IMAGE_EXTS`, `OFFICE_EXTS`) with the lists from the spec. `TEXT_CAP = 2 * 1024**2`, `PDF_CAP = 25 * 1024**2`. Classification: known ext → kind; image/office → refuse; no ext or dotfile → sniff first 8 KB (no NUL, decodes UTF-8) else `unsupported`; other ext → `unsupported`. Text kinds decode with `decode_text_bytes` (ValueError → `binary`). PDF: check `importlib.util.find_spec("pypdf")` first; map `_extract_pdf`'s "No text extracted" to `empty`, other ValueErrors to `pdf_unreadable` ("<name> couldn't be read as a PDF (it may be encrypted or damaged)."). Size messages format MB with one decimal at most ("31 MB", "2.4 MB"). `measure`: no engine → `tokens = len(env)//3`, `exact=False`, `context_limit=None`; else if `len(env) > 1_000_000` (the meter's `MAX_METER_CHARS`) estimate `len(env)//3` without tokenizing, otherwise `engine.count_messages([ChatMessage(role=user, content=env)])`; refuse when `tokens > limit - reserve` with message `"{name} is about {tokens:,} tokens; the loaded model holds {limit:,} (with {reserve:,} kept for the reply)."`.

- [ ] **Step 4: Implement the route** `backend/src/backend/routes/attachments.py`: `router = APIRouter(prefix="/attachments", tags=["attachments"])`; `ExtractRequest(BaseModel)` with the bounds above; handler is sync `def` (FastAPI threadpool — PDF extraction is blocking); look up the engine with `try: get_supervisor().current_engine() except RuntimeError: None`; `EngineUnloaded` during count → treat as no engine. `AttachmentError` → `HTTPException(422, detail={"code": e.code, "message": e.message})`. Register in `server.py`.

- [ ] **Step 5: Run the new tests, then the full suite**
  Run: `PYTHONPATH=backend/src:backend/tests .venv/bin/python -m unittest test_attachments -v` → all pass.
  Run: `PYTHONPATH=backend/src .venv/bin/python -m unittest discover -s backend/tests` → same pass count as before + new tests, 0 failures.

- [ ] **Step 6: Leave uncommitted** (user rule).

---

## Phase 2 — Shared tray + Chat

### Task 2: `AttachmentTray` widget and Chat integration

**Files:**
- Create: `app/src/widgets/attachmenttray.h`, `app/src/widgets/attachmenttray.cpp` (add both to `MAGNITE_SOURCES`)
- Modify: `app/src/panels/chattree.{h,cpp}` (node attachments), `app/src/panels/chatpanel.{h,cpp}`, `app/src/panels/chatbubble.{h,cpp}` (read-only chips on user bubbles), `app/src/panels/chatstore.cpp` (title fallback), `app/resources/theme/console.qss`, `app/src/theme.{h,cpp}` (only if new tokens)
- Test: `app/src/testing/uicheck.cpp` (Fixture gains `/attachments/extract`)

**Interfaces:**
- Produces (C++), in `attachmenttray.h`:
  ```cpp
  struct Attachment { QString name, path, kind; qint64 bytes = 0; int chars = 0, tokens = 0; QString text; };
  QJsonObject attachmentToJson(const Attachment &);
  std::optional<Attachment> attachmentFromJson(const QJsonObject &);   // nullopt if any field has the wrong type
  QString attachmentEnvelope(const Attachment &);                       // byte-identical to backend envelope()
  QString composeWithAttachments(const QList<Attachment> &, const QString &text); // blocks joined "\n\n", then "\n\n" + text (text may be empty → no trailing blank)
  // Splits leading <attached_file …>…</attached_file> blocks off `content`; returns the remaining text.
  QString splitAttachments(const QString &content, QList<Attachment> *out);
  QWidget *attachmentChip(const Attachment &, QWidget *parent, bool removable); // objectName "attachmentChip"

  class AttachmentTray : public QObject {
      Q_OBJECT
  public:
      enum class Mode { Extract, PathOnly };
      using Extractor = std::function<void(const QString &path, int reserve,
                                           std::function<void(int status, const QJsonObject &body)>)>;
      AttachmentTray(Mode, QWidget *dropTarget, QObject *parent);
      QPushButton *button() const;          // objectName "composerAttach", accessible "Attach files"
      QWidget *chips() const;               // objectName "attachmentChips", hidden when empty
      void setExtractor(Extractor);
      void setReserve(int tokens);
      void setContextLimit(int tokens);     // 0 = unknown (no combined check)
      void addPaths(const QStringList &paths);  // what picking and dropping both call
      QList<Attachment> attachments() const;
      bool busy() const;                    // any chip still "Reading…"
      void clear();
  signals:
      void changed();                       // chip added/removed/finished reading
      void warning(const QString &text);    // empty string clears
  };
  ```
  PathOnly mode is driven by Task 4 (its own picker); in that mode `addPaths` records `{name, path, kind:"file"|"folder"}` with no extractor.
- Produces: `ChatTree::setAttachments(NodeId, QJsonArray)`, `QJsonArray ChatTree::attachments(NodeId) const`; `ChatTree::messages()` returns user content as `composeWithAttachments(...)`.
- Consumes: Task 1 HTTP contract; `BackendClient::post`.

- [ ] **Step 1: Write failing ui-check cases** (Fixture answers `/attachments/extract` by reading the posted path: `.txt` → 200 with `tokens = chars/4`, `.png` → 422 image message, a file named `huge.txt` → 422 `too_long_for_model`, `context_limit` 2048). Cases, each a `check(...)`:
  - "Chat composer has + at the left": `composerAttach` exists, visible, and its x is less than `composerKnowledgeToggle`'s x; no `border` with accent in its computed stylesheet property (`themeIconTone` unset).
  - "attach shows a chip" → `tray.addPaths({tmp/notes.txt})` → one visible `attachmentChip` with text "notes.txt".
  - "× removes the chip" → click the chip's "Remove notes.txt" button → zero chips, `attachmentChips` hidden.
  - "unsupported warns, no chip" → `cat.png` → status label contains "Images aren't supported yet", zero chips.
  - "too long warns" → `huge.txt` → status contains "tokens", zero chips.
  - "combined fit refuses the newest" → two files each 1,200 tokens with limit 2048/reserve 256 → first attached, second refused with the fit wording.
  - "drop attaches" → send a `QDropEvent` with a file URL onto the composer card → one chip.
  - "send carries the envelope" → fixture records the `/inference/chat` body; last user content starts with `<attached_file name="notes.txt"` and ends with the typed text; the user bubble shows an `attachmentChip` and does not contain the file text.
  - "send with only an attachment is allowed" → Send enabled with empty text + one chip.
  - "saved chat round-trip keeps attachments" → save, reopen in a new panel → bubble chip present; `effectiveMessages` still contains the envelope.
  - "old chat without attachments still opens" → a tree JSON with no `attachments` key loads.
  - "malformed attachments rejected" → `attachments: [{"name": 3}]` → `fromJson` nullopt.
  - "meter counts the attachment" → fixture records `/inference/context-usage` draft content contains the envelope.
  - "send after unload is blocked like plain text" → unload, Send disabled.

- [ ] **Step 2: Build (two steps) and run `./build/magnite-app --ui-check`; expect the new cases to fail (compile error first, then FAIL lines).**

- [ ] **Step 3: Implement `attachmenttray.{h,cpp}`.** "+" via the same style as `toolbarIcon` (property `conversationIcon`, `themeIcon` "plus", `textSecondary` tint, 34×34) — move `toolbarIcon` into the tray header as `AttachmentTray::iconButton` only if needed to avoid duplication. File dialog: `QFileDialog::getOpenFileNames`, filter "Supported files (*.txt *.md *.pdf *.html …);;All files (*)". Drop: install an event filter on `dropTarget` (setAcceptDrops), accept local-file URLs only. Duplicate resolved path → warning "<name> is already attached." 11th file → "You can attach up to 10 files to one message." Several refusals in one pick → one warning, one line per file. Chip layout: flowing row (wrap with a simple `FlowLayout` if one exists in `app/src/widgets`, else an `QHBoxLayout` inside a horizontal scroll-free container that elides names to 180 px).

- [ ] **Step 4: Chat wiring.** Create the tray in `ChatPanel::setupUi`: `button()` inserted at index 0 of `actions`, `chips()` inserted into the composer card above `m_input`; extractor posts through `m_client`; `warning` → `setStatus(text, "warning")`; `changed` → `updateActions()` + usage refresh. `refreshContextUsage` draft = `composeWithAttachments(tray.attachments(), draft)`. `beginSend`/`startSend`: NewMessage carries `tray.attachments()` into the new user node (`m_tree.setAttachments`), then `tray.clear()`; Edit copies the edited node's attachments to the new version; Send enabled when (`text` non-empty or attachments) and `!tray.busy()`. Reserve = `m_maxTokensSpin->value()`; context limit from the last usage reply's `limit`.

- [ ] **Step 5: ChatTree + bubble + store.** `Node` gets `QJsonArray attachments`; `toJson` writes it; `fromJson` accepts missing, rejects non-array or any entry where `attachmentFromJson` fails. `MessageRow`/`ChatBubble` for user role shows `attachmentChip(..., removable=false)` above the text. `ChatStore` title: when the first user message text is empty, use the first attachment name.

- [ ] **Step 6: QSS** for `#attachmentChips`, `#attachmentChip` and its remove button using existing surface/border/text tokens; extend `Theme::selfCheck()` if a token is added.

- [ ] **Step 7: Build, run `--ui-check` (new Chat cases PASS; only the 5 known Blueprint failures remain), `--theme-check` → "0 failure(s)".**

- [ ] **Step 8: Leave uncommitted.**

---

## Phase 3 — Tool mode

### Task 3: Tray in the Tool mode composer and transcript chips

**Files:**
- Modify: `app/src/panels/blueprintpanel.{h,cpp}` (`ConversationRunPanel`), `app/src/panels/blueprintpreview.h` + `app/src/panels/blueprintbackend.cpp` (public extractor)
- Test: `app/src/testing/toolmode_tests.cpp` (`ToolService` gains `/attachments/extract` + records tool-run bodies)

**Interfaces:**
- Consumes: Task 2 `AttachmentTray`, `composeWithAttachments`, `splitAttachments`, `attachmentChip`.
- Produces: `void BlueprintPreview::extractAttachment(const QString &path, int reserve, std::function<void(int, const QJsonObject &)> done);` — live mode posts `/attachments/extract`; fixture (non-live) mode answers 422 `{"code":"unsupported","message":"Attachments need the local service."}`.

- [ ] **Step 1: Failing cases** in `toolmode_tests.cpp`: "+ at the left of the Tool composer" (`composerAttach` x < `toolTaskInput`'s action row first widget/Send x); "attach shows chip / × removes"; "unsupported warns in m_error"; "128,000-character limit counts attachments" (fixture returns 130,000-char text → `m_error` contains "128,000"); "send carries envelope" (recorded `/inference/tool-runs` last user content starts with `<attached_file`); "transcript shows chip not file text" (bubble has `attachmentChip`, bubble text lacks the file body); "quoted name round-trips" (`a"b.txt` chip label survives `splitAttachments`); "follow-up keeps earlier chips" (second send, first turn still shows its chip).
- [ ] **Step 2: Build + run `--ui-check`; new cases fail.**
- [ ] **Step 3: Implement.** Tray only when `m_mode == Mode::Tool` in this task. `send()`: `original = composeWithAttachments(tray.attachments(), m_input->toPlainText())`; length check on `original`; clear the tray on success alongside the text. `updateActions`: send allowed with attachments and no text, not while `busy()`. `rebuildTranscript` + `addChatBubble` for user turns: `splitAttachments` → chips above remaining text.
- [ ] **Step 4: Build, `--ui-check` (Tool cases PASS), `--theme-check` 0 failures.**
- [ ] **Step 5: Leave uncommitted.**

---

## Phase 4 — Blueprint

### Task 4: "+" fills the workflow's file/folder Input

**Files:**
- Modify: `app/src/panels/blueprintpanel.{h,cpp}` (`ConversationRunPanel` Blueprint mode: `refreshComposer`, `updateActions`, `send`/`collectInput` call)
- Test: `app/src/testing/blueprint_tests.cpp`

**Interfaces:**
- Consumes: `AttachmentTray` in `Mode::PathOnly`, `BlueprintPreview::inputContracts`, graph nodes with `operation == "input"` and `input_type`.
- Produces: `QList<QJsonObject> ConversationRunPanel::pathInputs() const` (file/folder Input nodes of `m_chatGraph`, graph order); chip `Attachment.kind` = Input node id, `name` = "<Input label>: <file name>".

- [ ] **Step 1: Failing cases**: "+ disabled without a file Input" (tooltip "This workflow doesn't take files."); "one file Input: pick fills it" (test hook `tray.addPaths({path})` → chip, `runLive` inputs contain `{inputId: path}`); "× clears the Input"; "only-input workflow hides the text box and Run needs the chip"; "folder Input accepts a folder drop"; "wrong-kind drop warns" (file onto folder-only → "This workflow doesn't take files."); "several Inputs → menu lists each label".
- [ ] **Step 2: Build + `--ui-check`; new cases fail (ignore the 5 known failures).**
- [ ] **Step 3: Implement** as in the spec's Blueprint section; chip path wins over typed JSON for its key.
- [ ] **Step 4: Build, `--ui-check` (Blueprint attachment cases PASS; only the 5 known failures remain), `--theme-check` 0 failures.**
- [ ] **Step 5: Leave uncommitted.**

---

## Phase 5 — Real model and docs

### Task 5: Attachment selftest and user docs

**Files:**
- Modify: the selftest runner (where `MAGNITE_SELFTEST_INFERENCE` lives — `grep -rn MAGNITE_SELFTEST_INFERENCE app/src`), `AGENTS.md` selftest list, `docs/` user guide page for Chat (add "Attaching files")

- [ ] **Step 1:** Add `MAGNITE_SELFTEST_ATTACH=1`: reuse the inference selftest's model load (smallest GGUF it already uses), write a temp `codeword.txt` containing a random word (e.g. `MAGNOLIA-<6 random digits>`), attach through the real Chat panel's tray, send "What is the codeword in the attached file? Reply with the codeword only.", PASS when the reply contains the digits; unload.
- [ ] **Step 2:** Run `MAGNITE_SELFTEST_ATTACH=1 ./build/magnite-app --selftest` → `[selftest] PASS (0 failures)`; also a manual GUI send with a PDF and a `.md` file, screenshot via `--screenshot` or the run skill.
- [ ] **Step 3:** Final sweep: backend suite, `--ui-check`, `--theme-check`. Report counts.
- [ ] **Step 4:** Leave uncommitted.

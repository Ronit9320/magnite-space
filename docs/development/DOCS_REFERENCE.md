# Docs reference panel

Docs is the sixth native workspace. It follows the approved edition 04 reference-library mockup: subject navigation, the data-focused overview, connected standalone articles, and questions that open relevant sections. It has no course progress, completion controls, or required article order.

## Content and distribution

`app/resources/docs/catalog.json` contains 32 original articles (25 in builds without Blueprints and Tool mode), their sections, related articles, source links and three downloadable dataset examples. Seven subjects run from Getting started and Using Magnite Space through models and learning, understanding data, training and evaluation, and adaptation and inference to Help & reference. Blueprints has six articles: the guide, the node reference, the bundled examples step by step (checked against `backend/src/backend/blueprints/examples.py`), running, debugging and automating runs, approvals and run records, and models and checkpoints. Help & reference adds Keyboard shortcuts and Install, first launch and updates. Articles carry the app's real defaults, ranges and limits (training recipe, retrieval settings, dataset record shapes, chat settings), worked examples and troubleshooting tables, checked against the backend schemas and `docs/`. Small diagrams are painted by Qt; text uses `QTextBrowser`, with no browser engine, JavaScript runtime, backend request or background download.

Six Markdown references are bundled under `app/resources/docs/reference/`: `WORKFLOWS`, `LOCAL_API`, `INSTALL`, `LIMITATIONS`, `STORAGE_AND_PRIVACY` and `TROUBLESHOOTING`. These are snapshots of the corresponding repository documents, not runtime filesystem lookups. Official ML sources open in the user's browser only when clicked. Bundled Markdown opens in a matching opaque, rounded app-owned dialog. Linked documents outside the bundle are identified as unavailable locally.

The catalog is about 155 KB and the whole Docs payload, with the bundled references, about 230 KB before Qt resource compression. It adds no videos, screenshots, model files or documentation framework. Packaged builds get the same offline library through `resources.qrc`; the localhost design preview is not needed.

Keep explanations grounded in the backend contract and current app behavior. When behavior changes, update affected sections and refresh the bundled Markdown from `docs/` in the same change. Review external reference URLs and the catalog's `reviewed` date. Do not copy entire external documentation pages into the bundle. The preview and native library are intentionally separate; native content changes go into the catalog.

## Layout

- The left topic list shows subjects only when Docs opens: every subject starts collapsed on each launch, and expanding one lasts for the session. Opening an article expands its subject. Subjects use chevron icons; their articles sit in an indented branch with a guide line so they read as children.
- **All articles** and **Saved articles** follow the Library layout: a page title and subtitle, a facts strip, subject and format filters, then one rounded list surface per subject with its description and article count. Each row shows the article's icon, title, description and format, a bookmark toggle that saves it, and opens the article when selected.
- Article text is selectable with mouse and keyboard but never shows an editing caret (`cursorWidth` 0), including the dataset example.
- Once a page is scrolled down by more than half a screen, a round back-to-top arrow (`docsBackToTop`) floats in the reading area's lower corner. It scrolls back smoothly, instantly with Reduce motion, and hides while the compact topic drawer is open.

## Reading tools

- Search ranks titles and matching sections locally. `/` or the platform's Ctrl/Command+K focuses search while Docs is active.
- The app's Ctrl/Command+6 opens Docs; Settings moves to Ctrl/Command+7. Ctrl/Command+, still opens Settings. Alt+Left/Right browses Docs history.
- Saved articles and quiet reading positions are stored under `docs/` in the existing local `QSettings` preferences; expanded subjects are not stored. They do not change training data or model files.
- The reader uses the standard app text size; there is no separate Aa control. A future release will add font-size settings.
- The reader has a fixed control bar, active section links, related reading, sources and focus mode. Escape exits focus mode or closes the compact topic drawer. Focus mode restores the app sidebar when leaving Docs without changing its stored collapsed preference.
- Dataset examples offer prompt/response JSONL, chat JSONL and CSV, copy, wrap and atomic UTF-8 download. Arrow keys switch example tabs. These are illustrative records, not the user's imported data.
- Section links use `magnite-docs://article/<id>?section=<section>`. Copy a section link and paste it into Docs search, then press Enter. This is an internal link format, not an OS-registered URL scheme.

## Verification

```bash
cmake -S app -B build
cmake --build build --target magnite-app_autogen -j 4
cmake --build build --target magnite-app -j 4
QT_QPA_PLATFORM=offscreen MAGNITE_DOCS_DESIGN_CHECK=1 ./build/magnite-app --ui-check /tmp/docs-captures
QT_QPA_PLATFORM=offscreen ./build/magnite-app --theme-check
QT_QPA_PLATFORM=offscreen ./build/magnite-app --ui-check
QT_QPA_PLATFORM=offscreen QT_SCALE_FACTOR=2 ./build/magnite-app --ui-check
./build/magnite-app --selftest
```

The focused Docs checks run before any loopback fixture is started, exercising the library without a backend. They cover all articles and section links, collapsed subjects and indented topics, caretless text, the back-to-top arrow, the article list and its bookmarks, search, dataset examples, saved articles, reading restoration, focus mode, compact navigation and source behavior. Captures include the overview, All articles (wide and compact), several articles and the end of a long article, in both themes. Full UI verification also includes these checks; existing desktop selftests exercise six workspaces plus the Settings window. `--screenshot` now captures Docs as `panel-5.png` and Settings as `panel-6.png`.

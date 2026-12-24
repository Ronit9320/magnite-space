# Docs reference panel

Docs is the sixth native workspace: subject navigation, the All articles list as its home page (there is no separate overview), and connected standalone articles. It has no course progress, completion controls, or required article order.

## Content and distribution

`app/resources/docs/catalog.json` contains 33 original articles (26 in builds without Blueprints and Tool mode), their sections, related articles, source links and three downloadable dataset examples. Seven subjects run from Getting started and Using Magnite Space through models and learning, understanding data, training and evaluation, and adaptation and inference to Help & reference. Blueprints has six articles: the guide, the node reference, the bundled examples step by step (checked against `backend/src/backend/blueprints/examples.py`), running, debugging and automating runs, approvals and run records, and models and checkpoints. Help & reference adds Keyboard shortcuts, What’s new (rewrite it for every release; the profile menu opens it) and Install, first launch and updates. Articles carry the app's real defaults, ranges and limits (training recipe, retrieval settings, dataset record shapes, chat settings), worked examples and troubleshooting tables, checked against the backend schemas and `docs/`. Small diagrams are painted by Qt; text uses `QTextBrowser`, with no browser engine, JavaScript runtime, backend request or background download.

Nine Markdown references are bundled under `app/resources/docs/reference/`: `WORKFLOWS`, `LOCAL_API`, `INSTALL`, `LIMITATIONS`, `STORAGE_AND_PRIVACY`, `TROUBLESHOOTING`, `MACOS_FIRST_LAUNCH`, `WINDOWS_FIRST_LAUNCH` and `BLUEPRINTS` (the last only in builds with Blueprints). These are snapshots of the corresponding repository documents, not runtime filesystem lookups. Official ML sources open in the user's browser only when clicked. Bundled Markdown opens in a matching opaque, rounded app-owned dialog. Linked documents outside the bundle are identified as unavailable locally.

The catalog is about 165 KB and the text payload, with the bundled references, about 240 KB before Qt resource compression. Fifteen screenshots under `app/resources/docs/images/` (about 470 KB, 256-colour PNG) illustrate the Blueprints and Tool mode articles; see *Screenshots* below. Docs adds no videos, model files or documentation framework. Packaged builds get the same offline library through `resources.qrc`; the localhost design preview is not needed.

Keep explanations grounded in the backend contract and current app behavior. When behavior changes, update affected sections and refresh the bundled Markdown from `docs/` in the same change. Review external reference URLs and the catalog's `reviewed` date. Do not copy entire external documentation pages into the bundle. The preview and native library are intentionally separate; native content changes go into the catalog.

## Layout

- The left topic list shows subjects only when Docs opens: every subject starts collapsed on each launch, and expanding one lasts for the session. Opening an article expands its subject. Subjects use chevron icons; their articles sit in an indented branch with a guide line so they read as children.
- **All articles** (the Docs home) and **Saved articles** follow the Library layout: a page title and subtitle, a facts strip, a *Continue reading* link to the last article, subject and format filters, then one rounded list surface per subject with its description and article count. Each row shows the article's icon, title, description and format, a bookmark toggle that saves it, and opens the article when selected.
- Article text is selectable with mouse and keyboard but never shows an editing caret (`cursorWidth` 0), including the dataset example.
- Once a page is scrolled down by more than half a screen, a round back-to-top arrow (`docsBackToTop`) floats in the reading area's lower corner. It scrolls back smoothly, instantly with Reduce motion, and hides while the compact topic drawer is open.

## Reading

- Article text is capped at 880 px and centred on wide windows; All articles, Saved articles and search span the page with Library's 32 px margins. Each article opens with its position in the subject, title, description and chips for format, reading time, section count and how many articles link to it. App guides add an **Open …** button that switches to the matching workspace (`DocsPanel::workspaceRequested`).
- Sections are separated by rules. Tables have a header row, inline code a tinted background, and callouts an accent bar. Article text has no field padding or focus tint, so it lines up with headings.
- Articles link to each other in their text (more than 100 links). **Linked from** lists every article that links to the current one and opens it at the linking section (`DocsLibrary::backlinks`). **Related reading** and the sources follow.
- `<figure class="screenshot" data-image="name">` with a `<figcaption>` becomes a `DocsFigure`: the `name-light.png` or `name-dark.png` capture for the current theme (or `name.png`), drawn at the column width with rounded corners. Selecting it, or Enter/Space, opens it full size.
- Text that ships without Blueprints and Tool mode never links to their articles.

## Screenshots

The screenshots come from the app's own `--ui-check` captures with fixture data (for example `blueprints-editor-light.png`, `blueprints-run-dark.png`, `tool-task-approval.png`). Refresh them when the Blueprints or Tool mode interface changes: run `--ui-check <dir>`, then convert each capture with `magick <capture> -strip -colors 256 PNG8:app/resources/docs/images/<name>.png`, keeping the names listed in `resources.qrc`.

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

The focused Docs checks run before any loopback fixture is started, exercising the library without a backend. They cover all articles and section links, collapsed subjects and indented topics, caretless text, the back-to-top arrow, the article list and its bookmarks, search, dataset examples, saved articles, reading restoration, focus mode, compact navigation and source behavior. Captures include All articles (wide and compact), several articles, a Blueprint article with its screenshot and the end of an article with Linked from, in both themes. Further checks cover the absence of the overview, cross-links and backlinks, the Open workspace button, Continue reading, and screenshots (theme variant, size, full-size view). Full UI verification also includes these checks; existing desktop selftests exercise six workspaces plus the Settings window. `--screenshot` now captures Docs as `panel-5.png` and Settings as `panel-6.png`.

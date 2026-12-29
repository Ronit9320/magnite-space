# app/ — Qt desktop client

C++20/Qt6 Widgets shell. It starts and supervises the backend and talks to it over HTTP; it never
does ML. Root `AGENTS.md` has build and verify commands; `CONTRIBUTING.md` has the theme rules.

## Where things live (`src/`)

| Area | Files |
| --- | --- |
| Startup, CLI flags (`--selftest`, `--ui-check`, `--theme-check`, `--screenshot`, …) | `main.cpp` |
| Window, panel wiring, sidebar, notifications | `mainwindow.cpp/.h` |
| The `--selftest` end-to-end flows (methods of `MainWindow`) | `mainwindow_selftest.cpp` |
| Backend process (spawn, port, token, restart) | `backend_manager.*`, `restart_policy.h` |
| HTTP/SSE client used by every panel | `backend_client.*` |
| Model downloads shared by Model Hub and Downloads (Models still pulls on its own) | `download_manager.*` |
| Signed in-app updates | `update_manager.*`, `update_config.h.in`, `packaging/update_helper.cpp` |
| Theme tokens, QSS substitution, icon tinting | `theme.h`, `theme.cpp`, `resources/theme/console.qss` |
| Build profile flag (`MAGNITE_BLUEPRINTS_AND_TOOLS`) | `build_features.h.in` (from `backend/src/backend/_features.py`) |
| Chat attachments (client side) | `attachments.*`, `widgets/attachmenttray.*` |
| Workspaces, one per sidebar entry | `panels/*panel.cpp` (`BasePanel` in `panels/basepanel.*`) |
| Panel sub-parts | `panels/` (cards, chat rows/tree/store, Blueprint editor pieces) |
| Reusable controls (buttons, toggles, charts, window chrome, …) | `widgets/` |
| Self-tests, ui-checks, design audits | `testing/` — see `src/testing/AGENTS.md` |

Workspaces by feature: Home `homepanel` (renders from `AppState`); Chat `chatpanel` (+ `chatbubble`, `messagerow`, `chattree`, `chatstore`,
`chathistorycontroller`, `greeting`); Models `modelspanel`, `modelcard`; Model Hub `modelhubpanel`;
Downloads `downloadspanel`; Library `librarypanel`; Training `trainingpanel` (runs list, run view, inspector);
Knowledge (RAG) `ragpanel`, `ragdoccard`, `ragparams`; Adapters `adapterspanel`, `adaptercard`;
Docs `docspanel`, `docslibrary`, `widgets/docscontentview`; Settings `settingspanel`,
`widgets/settingswindow`; Blueprints `blueprint*` — see `src/panels/AGENTS.md`.
Title-bar search (Ctrl K): `searchindex` (ranking), `searchitems` (backend lists → items),
`widgets/searchfield` + `widgets/searchpalette`; providers and routing in `MainWindow::refreshSearchItems` /
`openSearchItem`. A new searchable kind needs an item list there and a route in `openSearchItem`.

## Talking to the backend

- Every call goes through `BackendClient` with a path string. `docs/development/CODEMAP.md` lists
  each backend route with the C++ files that call it, and each C++ file with its routes.
- A path the backend doesn't serve fails `backend/tests/test_codemap.py`. After adding or renaming a
  route or a call, run `PYTHONPATH=backend/src .venv/bin/python tools/codemap.py` and commit the
  regenerated map.
- Build paths with a string literal head (`"/models/" + id`) or a helper listed in
  `PATH_HELPERS` in `tools/codemap.py`. Otherwise the check can't see the call.
- Callbacks can outlive their panel: guard with `QPointer` (see `chatpanel.cpp`).

## Rules

- New `.cpp`/`.h` files go in `MAGNITE_SOURCES` in `CMakeLists.txt`. Build with the two-step
  `-j 4` commands from the root `AGENTS.md`, never an unbounded `-j`.
- Never hardcode colors: add a token to `theme.h` and extend `Theme::selfCheck()`.
- Labels and tooltips show plain text (`widgets/plaintextlabels.h`). One that needs HTML sets
  `Qt::RichText` itself and escapes what it is given.
- Icons are Lucide-style SVGs with `stroke="currentColor"`, tinted via `Theme::coloredIcon()`.
- Blueprint and Tool mode UI is only shown when `MAGNITE_BLUEPRINTS_AND_TOOLS` is 1. The code always
  compiles.

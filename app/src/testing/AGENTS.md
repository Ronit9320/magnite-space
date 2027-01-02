# app/src/testing/ — desktop verification

These suites are compiled into `magnite-app` and started by CLI flags in `main.cpp`. This is deliberate:
the package smoke tests (`packaging/smoke_appimage.py`, `packaging/windows/smoke_package.py`,
`packaging/macos/verify_installed.sh`) run `--ui-check` and `--selftest` against the installed app,
so don't move them into a separate test-only binary. The only
separate test binary is `magnite-update-tests` (`update_tests.cpp`, CTest).

| Flag / env | What runs | Where |
| --- | --- | --- |
| `--theme-check` | token, QSS, font and icon audit | `Theme::selfCheck()` in `theme.cpp` |
| `--ui-check` | synthetic-backend UI checks for every workspace | `uicheck.cpp` dispatching to `*_tests.cpp` |
| `--ui-check` + `MAGNITE_<AREA>_CHECK` | only one area (e.g. `MAGNITE_HOMEPANEL_CHECK`, `MAGNITE_SEARCH_CHECK`, `MAGNITE_CHAT_CHECK`, `MAGNITE_BLUEPRINTS_DESIGN_CHECK`, `MAGNITE_ATTACH_CHECK`, `MAGNITE_TOOLMODE_CHECK=attach`) | `uicheck.cpp` |
| `--ui-check` + `MAGNITE_BLUEPRINTS_ASK_CHECK=1` | Ask my documents from New project to an answer, with the real backend and a downloaded model (Qwen3-0.6B, or `MAGNITE_ASK_CHECK_MODEL`). Runs only when asked for | `runAskDocumentsCheck` in `blueprint_tests.cpp` |
| `--window-check`, `--restart-policy-check`, `--reasoning-check` | focused unit-style checks | `windowchrome_tests`, `restart_tests`, `reasoning_tests` |
| `--selftest` + `MAGNITE_SELFTEST_<FLOW>=1` | real backend, real tiny models, end to end | `MainWindow::runSelfTest()` in `../mainwindow_selftest.cpp` |

- `uicheck.cpp` runs a fixture HTTP server. Its `path == "/..."` and `startsWith("/...")`
  branches are checked against the backend routes too (`tools/codemap.py`).
- Run headless with `QT_QPA_PLATFORM=offscreen`, and also at `QT_SCALE_FACTOR=2` for layout and
  pixel checks.
- Shared helpers: `blueprint_test_support.h`, `frameaudit.h` (platform-style frames),
  `textfit.h` (clipped text).
- A pass prints `0 failure(s)` (ui/theme checks) or `[selftest] PASS (0 failures)`.

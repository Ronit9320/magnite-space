# Contributing to Magnite Space

Work within the local desktop scope: model management, LoRA/QLoRA training,
local inference, adapters, and RAG. Hosted/cloud features are outside this release.
Start with [installation](docs/INSTALL.md), [the release checklist](RELEASE_CHECKLIST.md),
and [AGENTS.md](AGENTS.md).

## Project structure

- `app/`: C++20/Qt 6 Widgets client. BackendClient handles HTTP/SSE; BackendManager supervises Python.
- `backend/src/backend/`: FastAPI routes and local model, training, inference, adapter, and RAG services.
- `backend/tests/`: offline regressions and the opt-in live workflow.
- `app/resources/`: current theme, fonts, icons, and brand assets.

## Branch workflow

Create a new branch from `dev` for every change, including fixes and cleanup.
Merge completed work into `dev` for integration testing. Promote tested changes
from `dev` to `master`. Do not develop directly on `dev` or `master`, or merge
feature branches directly into `master`. Pushes and PRs to `dev` and `master`
build and test the app on Linux, macOS and Windows (`verify.yml`). The
installers (`native-packages.yml`) are built for every change to `master`, and
on `dev` only when packaging changes. None of this publishes anything. PRs into
`master` and `release/**` must pass the `verify-result` and `packages-result`
checks; documentation-only PRs pass them without building.

Delete completed feature branches after their commits are merged into `dev`.
Check for unmerged commits before deleting a branch; preserve ongoing work.

## Releases

Each public release is cut from a `master` commit whose checks are green onto
its own `release/` branch, for example `release/magnite-spacev0.2` for
v0.2-preview. Pushes and PRs to `release/**` build and test the app and the
installers on all three platforms. Only the **Publish preview release** workflow
(`.github/workflows/release.yml`) publishes, and only from a release branch: run
it by hand, or push a version tag, which stops at a draft. See the [release pipeline](docs/development/RELEASE_PIPELINE.md).

- The release commit sets `RELEASE_VERSION`, `RELEASE_NAME` and a higher
  `UPDATE_SEQUENCE` in `backend/src/backend/_version.py`, writes
  `docs/release/RELEASE_NOTES.md`, and switches off unfinished features in
  `backend/src/backend/_features.py`.
- Bring fixes from `dev` onto the release branch with `git cherry-pick`. Don't
  merge a release branch back into `dev` or `master`: its version and feature
  switches belong only to that release. Changes to the release machinery itself
  (workflows, updater, packaging) land on `dev` first or are cherry-picked there.
- New features still in development can be switched off for a release instead of
  being removed. Gate the UI, routes and packaging on the profile, keep their
  tests running with it on, and add a check for the switched-off state.

Keep ML work in Python and heavyweight imports lazy. New C++ files must be added
to MAGNITE_SOURCES in app/CMakeLists.txt. Preserve explicit error reporting,
cooperative cancellation, and lifecycle serialization. Route/schema changes must
update the client and [API documentation](docs/LOCAL_API.md) together.

## Theme rules

The current interface is finalized; follow the existing components. Add colors to
`app/src/theme.h`, extend Theme::selfCheck, and reference tokens in QSS. Do not
hardcode hex colors in widgets/stylesheets. Icons use `stroke="currentColor"`
and Theme::coloredIcon. Preserve keyboard focus, both themes, and reduced motion.
The implementation in `app/src/theme.h`, `app/resources/theme/console.qss`, and
`app/resources/brand/` defines the current design. Keep new feature styling
consistent with it. The app runs on Fusion everywhere, and the top of `console.qss`
is a base layer that makes every frame and scroll area borderless, so new widgets
need no `setFrameShape(QFrame::NoFrame)`. Fields, buttons and cards have no outline;
only what floats above the page does (menus, dropdown lists, tooltips, popovers: `@popupBorder`,
and `widgets/popupstyle.h` gives every such window its round corners). Lines between regions use the
`@divider` token (`Theme::divider()`), never `@surfaceBorder`. `--ui-check` fails on any frame still drawn by the platform style.
Boolean settings use the shared `ToggleSwitch` in
`app/src/widgets/toggleswitch.h`; it preserves native checked-state and keyboard
behavior while drawing the themed track and thumb. Use shared `Button`,
`ComboBox`, `TabWidget`, `SpinBox`/`DoubleSpinBox` and `ProgressBar` components for
ordinary controls; see [native UI components](docs/development/UI_COMPONENTS.md)
for variants, motion and verification. Local planning files and retired design experiments are
not contribution references.

## Verification

From the repository root:

```bash
cmake -S app -B build
cmake --build build -j2
PYTHONPATH=backend/src .venv/bin/python -m unittest discover -s backend/tests -v
QT_QPA_PLATFORM=offscreen ./build/magnite-app --theme-check
QT_QPA_PLATFORM=offscreen ./build/magnite-app --ui-check
QT_QPA_PLATFORM=offscreen QT_SCALE_FACTOR=2 ./build/magnite-app --ui-check
```

The UI check uses a loopback fixture server and isolated settings, with no model
downloads. Add an output directory after `--ui-check` to capture populated synthetic
previews. It checks both themes, compact layouts, motion and interaction recovery.

Use disposable data/settings for desktop checks:

```bash
export MAGNITE_HOME="$(mktemp -d /tmp/magnite-test-data.XXXXXX)"
export XDG_CONFIG_HOME="$(mktemp -d /tmp/magnite-test-config.XXXXXX)"
QT_QPA_PLATFORM=offscreen ./build/magnite-app --selftest
```

Feature checks use real tiny models and may download weights. Run separately:

```bash
MAGNITE_SELFTEST_PULL=1 QT_QPA_PLATFORM=offscreen ./build/magnite-app --selftest
MAGNITE_SELFTEST_INFERENCE=1 QT_QPA_PLATFORM=offscreen ./build/magnite-app --selftest
MAGNITE_SELFTEST_TRAINING=1 QT_QPA_PLATFORM=offscreen ./build/magnite-app --selftest
MAGNITE_SELFTEST_ADAPTER=1 QT_QPA_PLATFORM=offscreen ./build/magnite-app --selftest
MAGNITE_SELFTEST_RAG=1 QT_QPA_PLATFORM=offscreen ./build/magnite-app --selftest
PYTHONPATH=backend/src .venv/bin/python backend/tests/live_workflow.py
```

The live workflow creates its own temporary store. MAGNITE_HOME does not isolate
shared model caches. Do not use personal weights for destructive deletion tests.
The bare desktop selftest must fail if the backend cannot start; socket-blocked
sandbox failures are not application success. Record environment limitations.

## Pull requests

Explain the user-visible problem, resulting behavior, and relevant verification.
Add regression tests for meaningful behavior changes, especially errors, storage,
and lifecycle behavior. Keep unrelated formatting/refactors separate. Include
screenshots for visible UI changes, and refresh the README images
(`./build/magnite-app --screenshot <dir>`) when a pictured panel changes. Describe unverified hardware/service paths.
Do not add credentials, private datasets, downloaded weights, or generated build trees.

Original contributions are submitted under the project's [MIT license](LICENSE).
Identify third-party sources and preserve their terms. Report sensitive defects
through [SECURITY.md](SECURITY.md), not a public reproduction containing secrets.

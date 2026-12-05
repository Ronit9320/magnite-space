# Model hub and Training behaviour fixes: decisions

Scope: behaviour and UX fixes 1-29 in the Model hub and Training panel (visual
styling was done on `ui-hub-training-polish`). This note records the three
choices the user made before implementation. Everything else follows the
numbered list in the task prompt.

## 1. Default hub list (item 24)

- **Decided:** the hub opens on chat models. `/models/discover` gains an optional
  `task` parameter that is passed to the Hub as `pipeline_tag`, so counts and
  paging reflect the filter. The Task filter becomes a server-side choice:
  "Chat models" (default, `text-generation`), the other common tasks, and
  "All tasks". Changing it reruns the search. The choice is remembered in
  `QSettings`.
- Rejected: chat + embedding (the Knowledge panel downloads its own three
  embedders and cannot use hub downloads); keep showing all.

## 2. Per-file GGUF download: one quant per repo

- **Decided:** a "Download this variant" action next to the details page's
  "Weight variant" dropdown, shown when the selected variant is a single GGUF file.
- `PullRequest` gains an optional `file` (a repo-relative `.gguf` path, validated:
  no absolute paths, no `..`, must end in `.gguf`, not `mmproj`). The pull worker
  passes `allow_patterns=[file, small metadata files]` to `snapshot_download`, and
  its expected size comes from that file only.
- The registry records the chosen file in `meta["gguf_file"]`. `gguf_file()` and
  the load path prefer that file when it exists, otherwise they keep the current
  "smallest GGUF" rule.
- Downloading a second quant of the same repo replaces the first: once the new
  file has arrived, the other `.gguf` blobs of that repo's snapshot are removed
  and `meta["gguf_file"]` points at the new one. Whole-repo download stays
  available as it is today.
- Rejected: one library entry per GGUF file (changes ids, delete, chat picker and
  training list; larger and riskier).

## 3. Native file pickers

- **Decided:** use native pickers on macOS, Windows and Linux.
  `Qt::AA_DontUseNativeDialogs` is set only when the platform is `offscreen`
  or `minimal` (headless checks), so automated runs never wait on a system window.
- Consequence accepted: a native picker does not get the app's own title bar.
  The window-chrome check is changed to assert that pickers are native in normal
  runs and framed in headless ones.
- Rejected: keep Qt's picker and add sidebar shortcuts; leave as is.

## Constraints (from AGENTS.md and the prompt)

- No hardcoded colours: tokens in `theme.h`, extend `Theme::selfCheck()`.
- 8 GB M1: training tests use `sshleifer/tiny-gpt2` with
  `MAGNITE_TRAIN_MICRO_BATCH=1`. Never run real embedding models.
- Local commits only, short messages, no attribution trailers.

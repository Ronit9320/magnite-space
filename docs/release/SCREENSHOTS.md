# Interface screenshots

The screenshots in the [README](../../README.md) live in
[`docs/assets/screenshots/`](../assets/screenshots/). They come from the app's
own capture modes, so they show the current interface with synthetic fixture
data, not a real model or a person's files.

## Capture

Build first, then use disposable data and settings as described in
[CONTRIBUTING.md](../../CONTRIBUTING.md):

```bash
export MAGNITE_HOME="$(mktemp -d)" XDG_CONFIG_HOME="$(mktemp -d)"
QT_QPA_PLATFORM=offscreen ./build/magnite-app --ui-check /tmp/magnite-ui-previews
QT_QPA_PLATFORM=offscreen ./build/magnite-app --screenshot /tmp/magnite-screenshots
```

- `--ui-check <dir>` runs the UI check against a loopback fixture server and saves
  populated previews of each panel in both themes (about 170 images).
- `--screenshot <dir>` captures every panel in the full window, including the
  sidebar, and exits. The backend is usually still starting, so most panels show
  empty states and a Connecting badge; the Docs panel (`panel-5.png`) is complete.

Neither mode is end-to-end model verification. For a recording with real models,
follow the [demo runbook](DEMO.md).

## README images

| README file | Source capture |
| --- | --- |
| `training-studio-dark.png` / `-light.png` | `--ui-check`: `large-dark-training.png` / `large-light-training.png` |
| `training-observatory.png` | `--ui-check`: `large-dark-training-observatory.png` |
| `model-hub.png` | `--ui-check`: `modelhub-discover-dark.png` |
| `model-details.png` | `--ui-check`: `modelhub-details-dark.png` |
| `conversation-knowledge.png` | `--ui-check`: `large-dark-chat-drawer.png` |
| `downloads.png` | `--ui-check`: `downloads-active-dark.png` |
| `settings.png` | `--ui-check`: `dark-1104-settings.png` |
| `blueprints-canvas.png` | `--ui-check`: `blueprints-canvas-dark.png` |
| `blueprints-run.png` | `--ui-check`: `blueprints-run-dark.png` |
| `tool-approval.png` | `--ui-check`: `tool-task-approval.png` |
| `docs-reference.png` | `--screenshot`: the Docs panel (`panel-5.png`) |

Blueprints and Tool mode captures need a build with them switched on (the `dev`
branch). Each README image gets 14 px rounded corners and stripped metadata:

```bash
magick in.png \( +clone -alpha extract \
  -draw "fill black polygon 0,0 0,14 14,0 fill white circle 14,14 14,0" \
  \( +clone -flip \) -compose Multiply -composite \
  \( +clone -flop \) -compose Multiply -composite \) \
  -alpha off -compose CopyOpacity -composite -strip out.png
```

Keep other generated captures outside the source tree. The brand files in
`docs/assets/brand/` are the app's `app/resources/brand/` SVGs with the theme
tokens replaced by their colors, so GitHub can show them.

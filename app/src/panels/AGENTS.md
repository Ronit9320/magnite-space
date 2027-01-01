# app/src/panels/ — workspaces

Each sidebar workspace is a `BasePanel` subclass (`basepanel.*`). `mainwindow.cpp` creates the
panels, hands them the shared `BackendClient`, and wires the signals between them.

## Blueprints editor (the largest workspace)

| Piece | Files |
| --- | --- |
| Workspace shell: library, create page, editor and canvas actions | `blueprintpanel.*` |
| Run tab: workflow, inputs and folder, starting runs, approvals, run detail and history (same class) | `blueprintruns.cpp` |
| The inputs form on the Run tab: typed values, file and folder chips | `workflowinputs.*` (`WorkflowInputsForm`) |
| Shared Blueprint state (saved graphs, runs, node library, fixtures) | `blueprintpreview.h/.cpp` |
| The same class's HTTP half: runs, approvals, events, checkpoints | `blueprintbackend.cpp` (implements `BlueprintPreview`) |
| Inspector and node settings | `blueprintinspector.*`, `blueprintnodefields.*`, `blueprintbindingfields.*`, `blueprintnodedialog.*` |
| Choosing Knowledge documents (Search documents, New project) | `documentpicker.*` |
| Top bar, quick-add, library dock, details | `blueprinttopbar.*`, `blueprintquickadd.*`, `blueprintlibrarydock.*`, `blueprintdetails.*` |
| What Recents, Home, the status bar and the approval notice show about projects and runs | `blueprintactivity.*` (`BlueprintActivity`) |
| Triggers and evaluations | `blueprintautomation.*` |
| Workflow-to-workflow connections | `blueprintconnections.*` |
| Canvas drawing (scene, items, minimap, style) | `../widgets/blueprint*.*` |
| Shared builders (labels, buttons, status, approval view, run traces) | `blueprintui.h/.cpp` (namespace `BlueprintUi`) |
| Tool mode (in Chat) | `conversationrunpanel.cpp` (`ConversationRunPanel`, declared in `blueprintpanel.h`) |

`BlueprintPreview` is declared in one header and implemented in two `.cpp` files. Look in both
before you add a method. `issues()` lists what stops a run; `warnings()` lists wiring that runs but
probably does not do what was meant, and must never stop one.

Backend counterpart: `backend/src/backend/blueprints/` (see its `AGENTS.md`) and
`routes/blueprints.py`. Node kinds and their settings are listed in
`app/resources/blueprints/node-catalog.json`.

Tests: `../testing/blueprint_tests.cpp` (behaviour) and `../testing/blueprint_editor_tests.cpp`
(editor UI), run by `--ui-check`. Live checks use `MAGNITE_BLUEPRINTS_LIVE_CHECK`.

## Other workspaces

- Chat: `chatpanel` sends; `chatstore` persists conversations as files; `chattree` holds the
  branching history; `messagerow`/`chatbubble` render. Tool mode is behind the
  feature flag.
- Training: `trainingpanel` lists runs and follows the selected one (run view, inspector, comparison).
- Knowledge: `ragpanel`; `ragparams` holds the query parameters that are shared and tested.

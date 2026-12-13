# Development documentation

Architecture, build processes, and technical references for
the app. Source paths and shell commands in these documents are relative to the
repository root unless stated otherwise.

| Document | Contents |
| --- | --- |
| [Architecture](architecture.md) | System boundaries, components, storage, and service interactions |
| [Code map](CODEMAP.md) | Generated: backend routes → handlers → desktop callers, and backend modules → tests |
| [CMake build process](CMAKE_BUILD_PROCESS.md) | Desktop configuration, compilation, and build lifecycle |
| [UI components](UI_COMPONENTS.md) | Shared native controls, variants, motion and verification |
| [Docs reference](DOCS_REFERENCE.md) | Offline article library, native reading tools, content maintenance and verification |
| [Settings window](SETTINGS_WINDOW.md) | Native settings, data actions, diagnostics, notifications and verification |
| [Training visualisation](TRAINING_VISUALISATION.md) | Studio, Observatory, measured charts, configuration and verification |
| [Backend process](BACKEND_PROCESS.md) | Startup, function calls, request flows, and shutdown |
| [Backend walkthrough](BACKEND_WALKTHROUGH.md) | Architecture, security and every Qt call site into the backend (Blueprints on) |
| [Blueprints design notes](blueprints/) | Node architecture, Pi integration and workflow examples |
| [Native packages](NATIVE_PACKAGES.md) | Integrated Linux/Mac/Windows testing artifacts and hosted verification |
| [Release pipeline](RELEASE_PIPELINE.md) | Linux, macOS and Windows preview publication and signed updates |

Local-only planning documents also live here when present: `app.md` and
`BUILD_PLAN.md`. They remain gitignored and are not available in fresh clones.
The [contribution rules](../../CONTRIBUTING.md) describe the finalized theme and
the feature branch → `dev` → `master` workflow.

For setup and contribution instructions, see [installation](../INSTALL.md) and
[CONTRIBUTING.md](../../CONTRIBUTING.md).

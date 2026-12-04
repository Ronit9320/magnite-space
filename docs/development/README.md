# Development documentation

Architecture, implementation plans, build processes, and technical reviews for
the app. Source paths and shell commands in these documents are relative to the
repository root unless stated otherwise.

| Document | Contents |
| --- | --- |
| [Architecture](architecture.md) | System boundaries, components, storage, and service interactions |
| [Code map](CODEMAP.md) | Generated: backend routes → handlers → desktop callers, and backend modules → tests |
| [CMake build process](CMAKE_BUILD_PROCESS.md) | Desktop configuration, compilation, and build lifecycle |
| [Frontend analysis](FRONTEND_ANALYSIS.md) | Qt client structure and implementation review |
| [UI components](UI_COMPONENTS.md) | Shared native controls, variants, motion and verification |
| [Docs reference](DOCS_REFERENCE.md) | Offline article library, native reading tools, content maintenance and verification |
| [Settings window](SETTINGS_WINDOW.md) | Native settings, data actions, diagnostics, notifications and verification |
| [Training mockup workflow](TRAINING_MOCKUP_WORKFLOW.md) | Separate browser prototype, design review, screenshots and native translation |
| [Training visualisation](TRAINING_VISUALISATION.md) | Studio, Observatory, measured charts, configuration and verification |
| [Backend process](BACKEND_PROCESS.md) | Startup, function calls, request flows, and shutdown |
| [Backend walkthrough](BACKEND_WALKTHROUGH.md) | Architecture, security and every Qt call site into the backend (Blueprints on) |
| [RAG research review](RAG_RESEARCH_REVIEW.md) and [RAG engine plan](RAG_ENGINE_UPDATE_PLAN.md) | Measured embedding and retrieval research, and the implemented large-document RAG plan |
| [Blueprints design notes](blueprints/) | Node architecture, catalog, phase plans, Pi integration and acceptance |
| [CLI and agent access](CLI_AND_AGENT_ACCESS.md) | Proposal for a `magnite` CLI and agent access; not implemented |
| [Native packages](NATIVE_PACKAGES.md) | Integrated Linux/Mac/Windows testing artifacts and hosted verification |
| [Multi-platform release plan](MULTIPLATFORM_RELEASE_PLAN.md) | Completed integration phases and remaining release work |
| [Release pipeline](RELEASE_PIPELINE.md) | Linux, macOS and Windows preview publication and signed updates |

### Archive

Historical snapshots kept for their evidence. They describe the code as it was, not as it is.

| Document | Contents |
| --- | --- |
| [September audit](archive/AUDIT_2026-09-27.md) | 2026-09 review and follow-up findings |
| [October bug report](archive/BUG_REPORT_2026-10.md) and [probe](archive/extreme_bug_probe.py) | BUG-001–013 and their repair verification |
| [Backend audit](archive/BACKEND_AUDIT.md) | 2026-10-05 findings, fixes and then-open gaps |
| [Documentation review](archive/DOCUMENTATION_REVIEW.md) | 2026-11 documentation corrections against `92d01b0` |
| [Integration inventory](archive/MULTIPLATFORM_INTEGRATION_INVENTORY.md) | Phase 0 inventory for the multi-platform merge |
| [Runtime package install spike](archive/RUNTIME_PACKAGE_INSTALL_SPIKE.md) | Spike behind optional runtime packages |

Local-only planning documents also live here when present: `app.md` and
`BUILD_PLAN.md`. They remain gitignored and are not available in fresh clones.
The [contribution rules](../../CONTRIBUTING.md) describe the finalized theme and
the feature branch → `dev` → `master` workflow.

For setup and contribution instructions, see [installation](../INSTALL.md) and
[CONTRIBUTING.md](../../CONTRIBUTING.md).

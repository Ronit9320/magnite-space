# Native packaging

Packages for Linux (AppImage), macOS (DMG plus an update `.zip`) and Windows
(per-user installer) are built by the recipes below and, in CI, by the reusable
`build-{linux,macos,windows}.yml` workflows. They now build
**v0.3-preview** (magnite-spacev0.3, not published yet); the published release is
v0.2-preview from `release/magnite-spacev0.2`. See
[native evidence](../docs/development/NATIVE_PACKAGES.md) and
[the release pipeline](../docs/development/RELEASE_PIPELINE.md) for CI, signing,
updater behavior and publication.

## Linux x86-64

Requires Python 3.12+, CMake, a C++20 compiler, OpenSSL development files,
Qt6 Widgets/Network/Svg development files, binutils, `curl`, and `uv`.
Linux and Windows packages carry two sets of llama.cpp libraries: the processor set inside `llama_cpp`, and a Vulkan set
in `runtime/llama-vulkan` built by `prepare_vulkan.py` from the same pinned source and processor flags. The Vulkan SDK
(`vulkan.lock.json`, about 410 MB on Linux and 280 MB on Windows) is fetched from LunarG, checked, and never shipped; the
Vulkan loader comes with the user's graphics driver. The AppImage's `libstdc++` must be new enough for host graphics
drivers: Mesa's currently need `GLIBCXX_3.4.30`, exactly what Ubuntu 22.04 provides, so do not build on anything older.

The preview CI builds on Ubuntu 22.04 and rejects glibc requirements above 2.35.

```sh
bash packaging/build_appimage.sh
```

Artifacts go to `dist/`; staging, logs and checksum-verified deployment tools
stay under `build/packaging/`. The builder downloads isolated Python 3.12.12,
installs the pinned CPU ML runtime and the backend wheel, builds portable CPU
llama.cpp, then assembles Qt and native libraries into an AppImage. No developer
venv, personal store or model caches are copied.

When `BLUEPRINTS_AND_TOOLS` is on in `backend/src/backend/_features.py`, the
shared runtime builder also stages the pinned Node.js executable and the
production dependencies from the Pi npm lockfile, in both runtime profiles. With
it off (v0.2-preview), neither is staged and the Pi smoke check confirms they are
absent. The command below builds a GGUF package without optional ML
dependencies in separate staging and output directories.

```sh
MAGNITE_PACKAGE_WITHOUT_ML=1 \
MAGNITE_PACKAGE_DIR="$PWD/build/packaging/base" \
MAGNITE_DIST_DIR="$PWD/build/packaging/base/dist" \
bash packaging/build_appimage.sh
```

Use a separate staging directory for each runtime profile. `build-info`
records the profile and any bundled Node and Pi versions. With the features on,
the relocated smoke starts Blueprints and runs the Pi worker with host Node
removed from PATH; it always
uses `--features` to exercise GGUF on both profiles and LoRA/RAG on the ML
profile. The macOS and Windows smoke checks also run the Pi worker from the
installed package.
[Pinned Node release](https://nodejs.org/en/blog/release/v22.23.5/)

`requirements-cpu.txt` pins direct runtime requirements and `constraints-cpu.txt`
pins their resolved versions. Review both when updating dependencies. AppImage
tool asset-ID URLs, digests and source commits are in `tools.lock.json`. Immutable
GitHub asset IDs avoid silently following a rebuilt `continuous` URL. Every download
is checksum-verified before replacing a cached tool; a stale cache is refreshed
against the current pin, and failed verification preserves the previous file. The build
is not claimed byte-for-byte reproducible: native distribution packages, Python
build dependencies and remote artifact availability still affect reproduction.

Build on the oldest supported Linux environment. AppImage does not bundle glibc.
For a local diagnostic build on a newer host only, set `MAGNITE_GLIBC_MAX` to its
accepted maximum; the compatibility report records the actual ELF requirement.
Do not advertise that artifact as compatible with the older CI baseline.

Version, commit, source dirty state and resolved Python packages are recorded in
`usr/bin/build-info/`. Project/font/Qt notices and Python license metadata are
included. An adjacent packaged runtime is mandatory; packaged startup never
falls back to host Python. Source checkout discovery remains available otherwise.

```sh
python3 packaging/smoke_appimage.py dist/Magnite-v0.3-preview-linux-x86_64.AppImage \
  --logs build/packaging/relocated-tests --cache build/packaging/test-cache --features
```

The smoke test requires loopback access and downloads tiny models. It checks
relocated theme/UI/startup, GGUF inference, and CPU LoRA/adapter/RAG while
supplying deliberately broken host Python paths. Only `release.yml` signs and
publishes, after the exact packages for all three platforms pass. Local builds do not publish or push anything.

## macOS Apple silicon (arm64)

The macOS recipe lives in [`macos/`](macos/README.md). It needs Command Line Tools, CMake, `uv` and the pinned official Qt 6.8.3
(`MAGNITE_QT_ROOT`), then:

```sh
bash packaging/macos/build_app.sh     # Qt + isolated Python 3.12 runtime + backend -> ad-hoc signed Magnite.app, verify_bundle.py gate
bash packaging/macos/build_dmg.sh     # -> dist/Magnite-v0.3-preview-arm64.dmg and dist/SHA256SUMS-macos
bash packaging/macos/check_dmg.sh dist/Magnite-v0.3-preview-arm64.dmg
bash packaging/macos/verify_installed.sh <app> <log-dir> <hf-cache>   # full acceptance set on an installed copy
```

The runtime is installed from `macos/requirements-macos-arm64.txt` under the full lock `macos/constraints-macos-arm64.txt`.
llama-cpp-python is built from source with Metal; bitsandbytes is not included. The client launches the bundled interpreter with `-I -B`
and never falls back to a system Python once `Contents/Resources/runtime` exists. Regressions run through
`bash packaging/macos/run_regressions.sh` (a bare `unittest` run is affected by the `/var` symlink).

These are **testing** builds: ad-hoc signed, not notarized, one architecture, minimum macOS 14.0. Developer ID signing and notarization
are deferred by the maintainer; a public signing path still needs credentials and acceptance. Tester instructions: [`macos/TESTING.md`](macos/TESTING.md). Evidence and limits:
[`docs/release/macos/V0_1_MACOS_TESTING.md`](../docs/release/macos/V0_1_MACOS_TESTING.md).

## Native integration automation

See [native package operations](../docs/development/NATIVE_PACKAGES.md) for the
artifact-only three-platform coordinator and [Windows packaging](windows/README.md)
for the new per-user CPU installer. Reusable jobs check the same source SHA,
require clean provenance and upload independent packages/checksums/evidence.
Hosted success and native device gaps are tracked in the multi-platform plan.

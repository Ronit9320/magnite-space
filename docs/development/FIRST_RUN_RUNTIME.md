# First-run runtime discovery

Phase 0 integrates [PR #48](https://github.com/Ronit9320/magnite-space/pull/48).
Phase 1 adds optional bundles to Settings → Diagnostics. Hardware discovery
remains read-only. Startup never installs packages or contacts a package index.
Desktop requests require the launch credential.

## What each engine can use

| Situation | GGUF | Optional ML downloads |
|---|---|---|
| Discrete AMD or Intel with working Vulkan | Vulkan | Missing features only |
| NVIDIA with Vulkan and bundled CPU torch | Vulkan | CUDA PyTorch candidate if eligible |
| NVIDIA with CUDA torch and a failed Vulkan probe | CPU | No duplicate torch upgrade |
| Apple Silicon | Metal | Missing features with MPS-capable torch |
| Integrated graphics only on Windows or Linux | CPU | Missing features only |

The Graphics card switch applies to GGUF alone. It can disable offload for the
next load even when the Vulkan libraries are selected. Starting with the switch
off may require a restart to enable the card. A torch download cannot fix a
Vulkan driver issue.

## Local API

- Settings keeps `GET /system/gpu` unchanged. Setup reads `GET /system/capabilities`.
  Both use the startup choice from `backend.gpu.llama_libs` and the shared device
  list. Discovery never calls library selection, imports an ML engine or
  constructs a supervisor. A source checkout with no packaged probe can
  report NVIDIA offload from its already loaded binding.
- `engines.llamacpp.backend` corresponds to `/system/gpu.llama`. Combine it with
  `card`, `use_gpu` and `restart_needed` to describe the next load. This is
  independent of the ML profile. An empty packaged device list means CPU
  fallback even if NVIDIA tools can see a card.
- `engines.torch.build` distinguishes missing, unknown, CPU, CUDA and MPS.
  `cudaBuild` records the build version when known. `cudaTarget` identifies a
  candidate, including driver, compute capability and VRAM. A build or
  candidate alone does not prove CUDA execution. `available` uses the
  supervisor probe, including Transformers and PEFT for the torch engine.
- The supervisor reuses the NVIDIA inventory for 45 seconds. GGUF fitting and
  telemetry still read live memory. Discovery refreshes the graphics switch,
  RAM, disk and installed packages on every request.
- `profile` describes the ML recommendation only. Use the first NVIDIA card
  reported by the shared probe for the same conservative budget as training.
  Never combine VRAM or assume the Vulkan device is the CUDA device.
  A CUDA visibility override leaves the target unverified.

## Candidate policy

The `torch-cuda` filter covers Linux and Windows x86-64, driver
branch 580 or newer and a conservative list of compute capabilities. It uses
[NVIDIA's CUDA 13 driver guidance](https://docs.nvidia.com/deploy/cuda-compatibility/latest/minor-version-compatibility.html)
and [PyTorch's architecture matrix](https://github.com/pytorch/pytorch/blob/main/RELEASE.md).
Linux and Windows use the SHA-256 hashes from the official PyTorch
[CPU](https://download.pytorch.org/whl/cpu/torch/) and
[CUDA 13](https://download.pytorch.org/whl/cu130/torch/) indexes for CPython
3.10–3.14. The verifier runs a CUDA tensor operation before accepting a CUDA
download. vLLM requires Linux x86-64, Python 3.11+ and a qualifying 16 GiB card.

Only CPU torch gets an upgrade candidate. A slim installation requests torch
once within the selected feature bundle. The default packages already include
most ML dependencies. Bundle sizes are preliminary planning estimates. Free
space must cover the footprint, twice the download and 1 GB: the cache, pip's
working copy and the result exist at the same time. CUDA PyTorch was measured on
Linux at 3.02 GB downloaded, 5.64 GB installed and an 11.67 GB peak. Its installed
size on Windows has not been measured.
## Managing optional downloads

`GET /system/capabilities` returns `bundles` alongside the four individual
package rows. Check each row's install, repair and removal flags. Confirm an
action before sending an empty JSON object to
`POST /system/bundles/{bundle_id}/{action}` with `install`, `repair` or `remove`.
Use `GET /system/packages/install` for progress and the bounded log tail. While a
job runs, `phase` is `downloading`, `installing`, `checking` or null. `done_bytes`
counts downloaded bytes and `total_bytes` is the estimate; both are null when the
installer prints no byte counts (uv, or files reused from the cache). Use
`POST /system/packages/install/cancel` to stop. The individual vLLM endpoint
uses the same hardware checks and isolated installer.

Installs unpack and cache downloads inside the bundle folder (`tmp` and `cache`),
because the system temp folder is often a small memory disk. `tmp` is removed after
every install and at startup. `cache` stays after a failure or cancel so a retry can
reuse finished downloads, and counts towards the free space that retry needs. It is
removed after a success, by another bundle's install, and at startup after a week.

A bundle whose PyTorch differs from the version the app pins has the state
`outdated`. It stays on disk but never loads, so the bundled runtime is used until it
is repaired or removed. An outdated shared core also turns off the Training and
Knowledge bundles. vLLM is exempt: it runs in its own process with its own PyTorch.
When PyTorch changes, update `TORCH_VERSION` in `bundle_runtime.py` with the recipes
and `torch_wheels.py`. Installing GPU PyTorch also runs one 4-bit layer on the card
when bitsandbytes is present.

| ID | Managed contents | Estimated download |
|---|---|---|
| `torch-cuda` | CUDA PyTorch 2.14.0 over CPU PyTorch | 3 GB (Windows 2 GB) |
| `torch-ml` | PyTorch when needed, Transformers, PEFT and Accelerate | 1 GB plus CUDA if needed |
| `training` | Datasets, plus bitsandbytes for eligible CUDA training | 2 GB plus missing core |
| `rag` | sentence-transformers, scikit-learn and pypdf on Python 3.11+ | 2 GB plus missing core |
| `vllm` | [vLLM 0.35.0](https://pypi.org/project/vllm/0.35.0/) with its own PyTorch stack | 9 GB |

An install stages wheels under the app's packages directory for the running
Python ABI. Only the backend selects specs. An isolated interpreter checks
versions, imports and device support. A failed or cancelled job leaves the
active layers unchanged. Only one verified change can wait for restart. Staged
changes are applied when a backend process starts, so **Restart now** restarts only
the local service. It uses `POST /updates/quiesce`: work in progress refuses the
restart, and a refusal marked `transient` (an open request) is retried for ten seconds.
Restart normally to apply it. The previous directories remain recoverable
until startup reaches the engine checkpoint. An interrupted swap rolls back
on the following launch. Removal needs no installer or network. Remove
dependent features before removing their shared core.

Backend and training workers use the same ML import allowlist. vLLM gets a
private package path in its child process. No setup bundle includes llama.cpp
or changes the Graphics card switch. Full and slim packages retain their
original contents. Phase 2 reuses these actions on the loading screen.

## First launch and Settings

On a new desktop profile the loading page offers runtime setup once, after
the authenticated local backend is ready. The window controls stay in place.
Continue or press Escape during detection to skip every download. Open Settings
takes you to Runtime after the normal name prompt. Reopen the same view with
**Settings → Runtime → Set up runtime**. Diagnostics retains individual packages.

Hardware detection and the existing Model Hub search run concurrently.
An unavailable or malformed report, an unsuccessful search, or either
four-second deadline lets the workspace open automatically. No new internet
probe runs. Once the user engages with an installation, a late Hub failure
cannot dismiss the confirmation or job. Every install, repair or removal
requires confirmation. Continue leaves a running job in the background.
The same job and cancellation control are available in Settings. After a
backend reconnect the view refreshes the hardware and job state.

The desktop records `onboarding/completedVersion` and `onboarding/choice`
in per-user QSettings. The choice records the selected bundle or `gguf-only`,
including an automatic offline skip. Presence of the version suppresses future
prompts across upgrades and changes to `MAGNITE_HOME`. Existing launch,
greeting or saved Chat preferences also bypass the card. Verification runs
do not show it. No app data schema or package profile changes are required.

The Graphics card view uses the actual GGUF backend, switch and pending restart
state. The separate PyTorch build and optional bundle suggestions come from
the same capabilities report. Setup never changes the inference engine, GPU
switch, llama.cpp libraries or Vulkan selection.

## Verification

Run the backend regression suite, regenerate CODEMAP, and run
`backend/tests/live_backend_smoke.py` with the tiny GGUF cached locally.
The smoke test checks route agreement, toggles and restores the switch, then
loads, generates, streams and unloads. Run `packaging/smoke_vulkan.py` with
the staged interpreter to check native library selection and fallback.

On an NVIDIA test machine, supply a trusted unpacked PyTorch candidate to
the staged interpreter. Run once with graphics enabled and once disabled.

```sh
/path/to/runtime/python/bin/python3 -I -B packaging/smoke_gpu_pack.py /path/to/torch-pack
```

Use `runtime/python/python.exe` on Windows. The developer experiment uses
fresh interpreters and restricts candidate imports to torch and accelerator
dependencies. It compares GGUF binding and native library paths with the
baseline, checks a CUDA tensor result through the inference environment,
repeats after restart, and tests recovery from a broken torch import. The
training worker runs its normal startup with a small CUDA calculation in
place of model training and must import the same torch path. Offline tests
use stand-ins. Real CUDA validation and an end-to-end training job require
an NVIDIA host and the relevant dependencies.

### Linux verification on this branch

The staged GGUF-only Python 3.12 runtime loaded the packaged Vulkan libraries
and identified Intel Iris Xe as integrated. It retained the bundled CPU
binding. Offline GGUF completion, streaming chat and unload passed with the
real driver and with Vulkan driver discovery disabled. The torch candidate,
worker and rollback tests used stand-ins. Discrete Vulkan offload and CUDA
execution still need hardware verification.

## Implementation phases

### Phase 1 — Optional packages

Implement isolated CUDA PyTorch, Transformers, training, RAG and separate vLLM
installs. Validate dependencies, download sizes, staging, cancellation, repair
and rollback. Keep vLLM restricted to eligible Linux x86-64 NVIDIA systems.
Never replace llama.cpp, shadow its bindings or override `LLAMA_CPP_LIB_PATH`.
Keep the existing full and slim packaging choices.

### Phase 2 — First launch and Settings

Show the GGUF backend and optional ML acceleration separately. Reuse Runtime →
Graphics card and respect `engine/useGpu` and `restart_needed`. Keep setup
skippable while probing, require explicit consent, and let users reopen it
from Settings without repeating it on launch. Offline users can continue.

### Phase 3 — Contextual help

Direct GGUF graphics questions to the existing switch. Offer ML packages only
for relevant features. Preserve the training and embedding checks for the
effective PyTorch build.

### Phase 4 — Packaged verification

Test real GGUF load, generation, streaming and unload before and after optional
installs, failed upgrades and removal. Cover Vulkan on discrete NVIDIA, AMD
and Intel, disabled graphics, integrated-only systems, missing loaders, CPU
fallback and Apple Metal/MPS. Check mixed cards, restart and offline behavior
on full and slim builds. Record real-device results separately from simulations.


### Repeating the packaged checks

Use the staged interpreter from `packaging/prepare_runtime.py` with the cached
`aladar/tiny-random-LlamaForCausalLM-GGUF` snapshot. Set `HF_HUB_CACHE` to its
Hub cache root when needed. Use separate destinations for full and
`--without-ml` builds. Run these offline checks on each.

```sh
py=/path/to/runtime/python/bin/python3
"$py" -I -B backend/tests/live_backend_smoke.py
"$py" -I -B backend/tests/live_backend_smoke.py --recovery
# Linux and Windows packages with Vulkan
"$py" -I -B packaging/smoke_vulkan.py
```

On Windows use `runtime/python/python.exe`. The recovery check substitutes a
broken PyTorch import in a temporary pending layer. It checks GGUF with
graphics on, off and back on, then verifies rollback on the next process start.
On Linux repeat with `VK_DRIVER_FILES=/nonexistent/magnite-missing.json` to
simulate an unavailable driver.

**Network and disk use** — Each explicit cycle below installs and repairs
real packages and can download several GB. Use a disposable test machine
with space for downloads, caches, staging and the previous runtime. The test
uses a fresh app home with spaces, a per-launch credential, a random loopback
port and the normal shutdown endpoint. A successful install clears its download
cache, so the repair downloads everything again. Run only for missing, eligible
bundles.

```sh
# Slim build
"$py" -I -B backend/tests/live_backend_smoke.py --cycle torch-ml
"$py" -I -B backend/tests/live_backend_smoke.py --cycle training
"$py" -I -B backend/tests/live_backend_smoke.py --cycle rag
# Full build on an eligible NVIDIA host
"$py" -I -B backend/tests/live_backend_smoke.py --cycle torch-cuda
# Eligible Linux NVIDIA host with at least 16 GiB of VRAM
"$py" -I -B backend/tests/live_backend_smoke.py --cycle vllm
```

Each cycle checks GGUF completion, streaming and unload before installation,
while changes await restart, after activation, after cancellation and a failed
repair through an unreachable proxy, after successful repair and after offline
removal. The test checks that dependent bundles protect the shared core.
Staged byte counts are uncompressed file sizes, not network traffic.

### Phase 4 evidence on the feature branch

**Real Linux x86-64 runs** used the staged full and slim Python 3.12.12
runtimes, the local desktop binary and an Intel Iris Xe laptop. Both Vulkan
library probes saw the integrated GPU. Both selected the expected CPU binding.
The slim build installed real pinned wheels with packaged pip in separate,
temporary profiles. All three cycles passed, including restart, cancellation,
failed repair, replacement, offline removal and GGUF checks.

| Slim bundle | Staged bytes including shared core | GGUF load, completion, stream and unload checks |
|---|---:|---:|
| PyTorch and Transformers | 1,116,914,811 | 10 |
| Training | 1,513,170,128 | 11 |
| Knowledge and PDF support | 1,383,442,417 | 11 |

Both offscreen desktop inference self-tests passed with
`MAGNITE_SELFTEST_INFERENCE_MODEL=huggingface:aladar--tiny-random-LlamaForCausalLM-GGUF`
and `HF_HUB_OFFLINE=1`. A bare repository name needs a remote file listing.
The full run crashed inside the host Fcitx Qt plugin with the default offscreen
input method. Both profiles passed with `QT_IM_MODULE=compose` scoped to the
test processes.

**Injected failures and simulations** used a refused proxy connection for
the failed repairs and an import that raises an OS error for startup recovery.
Both profiles kept GGUF usable and restored the original engine on restart.
The full build exposed a Knowledge status error during this test. The fixed
endpoint reports unavailable embeddings while the optional library is broken.
A read-only package directory in a temporary profile with spaces and Unicode
caused a clean install failure. GGUF worked immediately and after restart.
Driver discovery was also disabled for a CPU fallback run. Unit tests covered
denied publication, insufficient space, mixed devices, discrete Vulkan,
CUDA selection and Metal/MPS using fixtures.

**Still to verify** on the merged release candidate are the distributed
AppImage, Windows and macOS packages, hardware CPU-only systems, discrete
NVIDIA, AMD and Intel offload, CUDA and vLLM installation, real mixed-card
systems, Apple Metal/MPS and authenticated corporate proxies. These results
cover runtime activation and GGUF inference. They do not certify model
training or embedding quality.

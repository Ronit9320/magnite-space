# First-run runtime discovery

Phase 0 adds a read-only `GET /system/capabilities` to the local backend. Desktop
requests use the normal launch credential. No startup hook calls the endpoint.
It performs no downloads and does not change engine selection or import order.

The backend caches platform, CPU and GPU probes for 45 seconds. It reads system
RAM separately from video memory, checks free space on the data and model cache
volumes and refreshes distribution metadata on each request. NVIDIA classification
uses the largest reported device, with a 16 GiB threshold. It does not sum devices.
Linux DRM vendor detection is informational for AMD and Intel. Apple Silicon
reports unified memory. A failed NVIDIA probe leaves CPU inference available.

- `packages` retains the existing Diagnostics catalogue and its individual actions.
- `engines.*.available` reports the existing supervisor's startup probe, or null
  before it runs. Torch availability includes Transformers and PEFT. Missing
  distribution names are independent of whether native imports succeeded.
- `gpuCapable` reports a loaded build's offload support, or null when unknown.
  This does not verify driver compatibility or that a model fits.
- `recommendations` describes candidate bundles only. Sizes are preliminary
  decimal byte estimates. The disk check reserves the footprint plus the larger
  of 5 GB or twice the download. All bundle actions remain disabled until the
  installer implements staging, verification and recovery. Do not send these
  IDs to the individual package installer.

## Pack validation before enabling installation

On a supported NVIDIA host, use the staged full package's Python and a trusted
unpacked candidate directory containing both CUDA torch and CUDA llama-cpp-python.
Run from the checkout (substitute the actual paths).

```sh
/path/to/runtime/python/bin/python3 -I -B packaging/smoke_gpu_pack.py /path/to/candidate
```

Use `runtime/python/python.exe` on Windows. This developer tool starts isolated
interpreters, verifies both imports resolve inside the candidate and checks CUDA
availability and llama.cpp offload twice. It then simulates a native import failure
and verifies that a clean process can import the bundled llama.cpp. An invalid
candidate fails the check even if fallback succeeds. This experiment never adds
the candidate to a running backend or changes the signed bundle.

The offline regression uses stand-in modules to exercise process isolation.
It cannot establish real wheel compatibility, actual layer offload, or training
worker behavior. Before shipping a pack, record the OS, driver, wheels and device,
verify real GGUF generation before and after restart and after a broken pack,
and verify the training worker selects the same runtime. Keep ordinary user
packages appended to the import path.

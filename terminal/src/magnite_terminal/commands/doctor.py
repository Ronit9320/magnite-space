import platform
from importlib.metadata import version

from ..cli import attached_command
from ..output import emit
from .status import collect, resources, summary


def register(subparsers):
    attached_command(subparsers, "doctor", "Check the client, runtime and hardware", run)


def local_checks():
    from ..service import backend_executable

    return {
        "terminal": version("magnite-terminal"),
        "python": platform.python_version(),
        "backend_executable": bool(backend_executable()),
    }


def lines(data):
    yield from data["local"].items()
    yield from summary(data)
    health = data.get("health", {})
    yield "Health", health.get("status")
    info = data.get("info", {})
    yield "Backend Python", info.get("python")
    yield from resources(info.get("device"))
    if isinstance(info.get("engines"), dict):
        yield from info["engines"].items()
    gpu = data.get("gpu", {})
    yield "Graphics backend", gpu.get("llama")
    yield "GPU enabled", gpu.get("use_gpu")
    yield "Restart needed", gpu.get("restart_needed")
    build = gpu.get("build")
    if isinstance(build, dict):
        yield "Compiled offload", build.get("offload")
        yield "Binding backend", build.get("backend")
        if build.get("detail"):
            yield "Probe", build["detail"]
    yield "Observed offload", "unknown (no model test)"
    training = data.get("training", {})
    yield "Training ready", training.get("training_ready")
    yield "Quantization", training.get("quantization")
    if training.get("quantization_detail"):
        yield "Reason", training["quantization_detail"]
    yield "Disk free (bytes)", data.get("storage", {}).get("free_bytes")
    packages = data.get("packages", {}).get("packages")
    if isinstance(packages, list):
        for package in packages:
            if isinstance(package, dict):
                yield package.get("id", "Package"), package.get("installed_version") or "missing"
    for source, key in ((health, "notices"), (data.get("capabilities", {}), "warnings")):
        if isinstance(source.get(key), list):
            for warning in source[key]:
                yield "Warning", warning


async def run(args, client):
    data = await collect(
        client,
        {
            "health": "/health",
            "info": "/system/info",
            "gpu": "/system/gpu?diagnostics=true",
            "packages": "/system/packages",
            "capabilities": "/system/capabilities",
            "training": "/training/capabilities",
            "storage": "/system/storage",
        },
    )
    data["local"] = local_checks()
    emit(data, args.json, lines(data))
    return 0

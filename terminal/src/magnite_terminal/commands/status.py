from ..cli import attached_command
from ..output import Failure, emit


def register(subparsers):
    attached_command(subparsers, "status", "Show the connected backend and resources", run)


async def collect(client, probes):
    status = client.status
    data = {key: status.get(key) for key in ("engine", "loaded_model", "active_adapter_id")}
    data.update(
        connected=True,
        mode=client.mode,
        backend_version=client.version,
        location=status.get("location", {"kind": "local"}),
        errors={},
    )
    for name, path in probes.items():
        try:
            result = await client.request("GET", path)
            if not isinstance(result, dict):
                raise Failure(1, "invalid_response", "Invalid diagnostic response.")
            data[name] = result
        except Failure as exc:
            if exc.status == 5 or exc.code in ("rotated", "disconnected"):
                raise
            data["errors"][name] = str(exc)
    return data


def summary(data):
    yield "Owner", data["mode"]
    yield "Backend version", data["backend_version"]
    location = data["location"]
    if isinstance(location, dict):
        yield "Location", location.get("kind")
        for key in ("name", "server_name", "encrypted"):
            if key in location:
                yield key, location[key]
    engine = data["engine"]
    yield "Engine", engine.get("name") if isinstance(engine, dict) else "none"
    yield "Model", data["loaded_model"] or "none"
    yield "Adapter", data["active_adapter_id"] or "none"
    for key, message in data["errors"].items():
        yield key, f"unavailable ({message})"


def resources(device):
    if isinstance(device, dict):
        for label, key in (
            ("CPU %", "cpu_percent"),
            ("Logical CPUs", "cpu_count"),
            ("RAM used (bytes)", "ram_used_bytes"),
            ("RAM total (bytes)", "ram_total_bytes"),
            ("Device", "device"),
            ("GPU %", "utilization_percent"),
            ("Telemetry", "detail"),
        ):
            yield label, device.get(key)


async def run(args, client):
    data = await collect(client, {"device": "/training/telemetry"})
    emit(data, args.json, [*summary(data), *resources(data.get("device"))])
    return 0

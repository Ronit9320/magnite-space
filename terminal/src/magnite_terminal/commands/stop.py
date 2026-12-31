from ..cli import attached_command
from ..output import Failure, emit


def register(subparsers):
    attached_command(subparsers, "stop", "Stop an idle terminal service", run, read_only=False)


async def run(args, client):
    if client.mode != "serve":
        raise Failure(5, "desktop_owner", "Close Magnite Desktop to stop its backend.")
    await client.request("POST", "/_terminal/stop")
    emit({"status": "stopping"}, args.json, [("Service", "stopping")])
    return 0

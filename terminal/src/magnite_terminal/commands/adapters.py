from pathlib import Path

from ..adapters import Adapters
from ..cli import attached_command, confirm, require_removal
from ..output import emit


def register(groups):
    actions = groups.add_parser("adapters", help="Manage local adapters").add_subparsers(
        dest="action", required=True
    )
    for name in ("list", "info", "activate", "clear", "import", "export", "remove"):
        parser = attached_command(
            actions, name, name.capitalize() + " adapters", run, read_only=name in ("list", "info")
        )
        if name in ("info", "activate", "remove", "export"):
            parser.add_argument("id")
        if name == "activate":
            parser.add_argument("--model")
            parser.add_argument("--switch", action="store_true")
        elif name == "import":
            parser.add_argument("path", type=Path)
        elif name == "export":
            parser.add_argument("--out", type=Path, required=True)
        elif name == "remove":
            parser.add_argument("--yes", action="store_true")


async def run(args, client):
    ops = Adapters(client)
    if args.action == "list":
        data = await ops.list()
        emit(data, args.json, ((m["id"], f"{m['name']}  {m['status']}") for m in data))
        return 0
    if args.action == "info":
        data = await ops.info(args.id)
    elif args.action == "clear":
        data = await ops.clear()
    elif args.action == "import":
        data = await ops.import_zip(args.path)
    elif args.action == "remove":
        require_removal(args, "adapter")
        data = await ops.remove(args.id)
    elif args.action == "activate":
        data = await ops.activate(
            args.id, args.model, switch=args.switch, confirm=lambda msg: confirm(args, msg)
        )
    else:
        data = {"id": args.id, "path": str(await ops.export(args.id, args.out))}
    data = client.display(data)
    emit(data, args.json, data.items())
    return 0

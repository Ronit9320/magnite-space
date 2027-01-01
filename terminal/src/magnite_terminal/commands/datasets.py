from ..cli import attached_command, require_removal
from ..datasets import Datasets
from ..output import emit

COLUMNS = ("prompt", "response", "system", "text", "messages")


def register(groups):
    group = groups.add_parser("datasets", help="Inspect and register training data")
    actions = group.add_subparsers(dest="action", required=True)
    attached_command(actions, "list", "Show registered datasets", run)
    attached_command(actions, "info", "Show metadata and sample rows", run).add_argument("id")
    remove = attached_command(actions, "remove", "Remove a registered dataset", run, read_only=False)
    remove.add_argument("id")
    remove.add_argument("--yes", action="store_true")
    for action, description in (
        ("inspect", "Preview a local file"),
        ("import", "Inspect and register a local file"),
    ):
        parser = attached_command(actions, action, description, run, read_only=action == "inspect")
        parser.add_argument("path")
        for key in COLUMNS:
            parser.add_argument(f"--{key}-column", dest=key, metavar="NAME")


def mapping(args):
    columns = {k: getattr(args, k) for k in COLUMNS if getattr(args, k) is not None}
    if not columns:
        return None
    kind = "text" if "text" in columns else "messages" if "messages" in columns else "prompt_response"
    return {"kind": kind, **columns}


def lines(action, data):
    if action == "list":
        for item in data:
            yield (
                item["id"],
                f"{item['name']}  {item['rows']} rows" + (" (missing)" if item.get("missing") else ""),
            )
        if not data:
            yield "Datasets", "empty"
        return
    for key in ("id", "name", "status", "format", "source", "size_kb", "created_at", "missing", "skipped"):
        if key in data:
            yield key, data[key]
    if action == "inspect":
        yield "Columns", ", ".join(data["columns"])
        samples = data["samples"]
    else:
        if "rows" in data:
            yield "Rows", data["rows"]
        preview = data.get("preview", {})
        samples = preview.get("rows", [])
        for warning in preview.get("warnings", []):
            yield "Warning", warning
    for index, sample in enumerate(samples, 1):
        yield f"Sample {index}", sample.get("text", "")
        for message in sample.get("messages", []):
            yield message["role"], message["content"]


async def run(args, client):
    datasets = Datasets(client)
    if args.action == "list":
        data = await datasets.list()
    elif args.action == "info":
        data = await datasets.info(args.id)
    elif args.action == "inspect":
        data = await datasets.inspect(args.path, mapping(args))
    elif args.action == "import":
        data = await datasets.ingest(args.path, mapping(args))
    else:
        require_removal(args, "dataset")
        data = await datasets.remove(args.id)
    emit(data, args.json, lines(args.action, data))
    return 0

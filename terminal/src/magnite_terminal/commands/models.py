from ..cli import attached_command, confirm, require_removal
from ..models import Models
from ..output import emit


def register(groups):
    group = groups.add_parser("models", help="Manage Library models and downloads")
    actions = group.add_subparsers(dest="action", required=True)

    def command(name, help_text, read=False):
        return attached_command(actions, name, help_text, run, read_only=read)

    command("list", "Show Library models", True)
    command("import", "Register a local GGUF").add_argument("path")
    pull = command("pull", "Start a Hugging Face download")
    pull.add_argument("ref")
    pull.add_argument("--file", help="Repository-relative GGUF variant")
    pull.add_argument("--replace", action="store_true", help="Allow replacing cached variants")
    command("progress", "Show pull status", True).add_argument("id")
    command("cancel", "Request download cancellation").add_argument("id")
    remove = command("remove", "Remove a Library model")
    remove.add_argument("id")
    remove.add_argument("--yes", action="store_true")
    load = command("load", "Load a registered model")
    load.add_argument("ref")
    load.add_argument("--engine", choices=("llamacpp", "torch", "vllm", "ollama"))
    load.add_argument("--switch", action="store_true", help="Allow changing the shared selection")
    command("unload", "Unload the shared inference engine")


def lines(action, data):
    if action == "list":
        for m in data:
            state = "missing" if m.get("missing") else "adapter" if m.get("adapter_only") else m["status"]
            yield m["id"], f"{m['name']}  {m['ref']}  {m.get('size_mb', 0):g} MB  {state}"
        if not data:
            yield "Library", "empty"
    elif action in ("load", "unload"):
        yield "Loaded model", data.get("loaded_model") or "none"
        yield "Engine", (data.get("engine") or {}).get("name") or "none"
        yield "Adapter", data.get("active_adapter_id") or "none"
    else:
        for key in (
            "id",
            "name",
            "ref",
            "status",
            "progress",
            "bytes_done",
            "bytes_total",
            "message",
            "error_kind",
            "error",
        ):
            if data.get(key) is not None:
                yield key, data[key]
        if action in ("pull", "cancel") and data["status"] in ("queued", "running"):
            yield "Check progress", f"magnite models progress {data['id']}"


async def run(args, client):
    models = Models(client)
    action = args.action

    def ask(message):
        return confirm(args, message)

    if action == "list":
        data = await models.list()
    elif action == "import":
        data = await models.import_gguf(args.path)
    elif action == "pull":
        data = await models.pull(args.ref, args.file, replace=args.replace, confirm=ask)
    elif action == "remove":
        require_removal(args, "model (managed weights will be deleted)")
        data = await models.remove(args.id)
    elif action == "load":
        data = await models.load(args.ref, args.engine, switch=args.switch, confirm=ask)
    elif action == "unload":
        data = await models.unload()
    elif action == "cancel":
        data = await models.cancel(args.id)
    else:
        data = await models.progress(args.id)
    data = client.display(data)
    emit(data, args.json, lines(action, data))
    return 0

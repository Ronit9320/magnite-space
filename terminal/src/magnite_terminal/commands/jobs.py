import sys

from ..cli import attached_command
from ..jobs import Jobs
from ..output import Failure, emit


def register(groups):
    actions = groups.add_parser("jobs", help="Monitor training").add_subparsers(dest="action", required=True)
    for action in ("list", "status", "watch", "cancel"):
        parser = attached_command(
            actions,
            action,
            action.capitalize() + " training jobs",
            run,
            read_only=action in ("list", "status"),
        )
        if action != "list":
            parser.add_argument("id")
        if action == "watch":
            parser.add_argument("--jsonl", action="store_true")


def lines(data):
    for key in (
        "id",
        "name",
        "status",
        "base_model",
        "dataset_id",
        "current_step",
        "total_steps",
        "loss",
        "message",
        "error",
        "adapter_id",
    ):
        if key in data:
            yield key, data[key]
    if data.get("history"):
        yield "Latest metrics", data["history"][-1]


async def run(args, client):
    jobs = Jobs(client)
    if args.action == "watch":
        if args.json:
            raise Failure(2, "usage", "Use --jsonl for watch events.")
        async for job in jobs.watch(args.id):
            data = job.model_dump()
            emit(data, args.jsonl, lines(data))
            sys.stdout.flush()
        if job.status != "done":
            raise Failure(1, "job_" + job.status, data.get("error") or f"Training {job.status}.")
        return 0
    if args.action == "list":
        data = await jobs.list()
        emit(data, args.json, ((j["id"], f"{j['status']}  {j.get('name', '')}") for j in data))
    else:
        job = await jobs.status(args.id) if args.action == "status" else await jobs.cancel(args.id)
        data = job.model_dump()
        emit(data, args.json, lines(data))
    return 0

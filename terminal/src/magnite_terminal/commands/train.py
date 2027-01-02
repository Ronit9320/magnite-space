from pathlib import Path

from ..cli import attached_command
from ..experiment import read_experiment
from ..jobs import Jobs
from ..output import Failure, emit


def register(groups):
    parser = attached_command(groups, "train", "Estimate or submit an experiment", run, read_only=False)
    parser.add_argument("--config", required=True, type=Path)
    parser.add_argument("--dry-run", action="store_true")


async def run(args, client):
    try:
        cfg = read_experiment(args.config.expanduser())
    except (OSError, ValueError):
        raise Failure(
            2, "invalid_config", "Cannot read a valid version 1 experiment. Check the file and options."
        ) from None
    jobs = Jobs(client)
    data = await jobs.estimate(cfg) if args.dry_run else (await jobs.start(cfg)).model_dump()
    emit(data, args.json, ((k, v) for k, v in data.items() if k not in ("config", "history", "warnings")))
    return 0

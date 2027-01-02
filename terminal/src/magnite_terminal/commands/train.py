from pathlib import Path

from pydantic import ValidationError

from ..cli import attached_command
from ..experiment import Experiment, Options, read_experiment
from ..jobs import Jobs
from ..output import Failure, emit


def register(groups):
    parser = attached_command(groups, "train", "Estimate or submit an experiment", run, read_only=False)
    parser.set_defaults(prepare=prepare)
    parser.add_argument("--config", required=True, type=Path)
    parser.add_argument("--dry-run", action="store_true")


def prepare(args):
    try:
        args.experiment = read_experiment(args.config.expanduser())
    except ValidationError as exc:
        issue = exc.errors(include_input=False, include_url=False)[0]
        # Only echo schema keys. User strings may contain secrets.
        keys = Experiment.model_fields.keys() | Options.model_fields.keys()
        field = ".".join(k for k in issue["loc"] if k in keys) or "experiment"
        raise Failure(2, "invalid_config", f"Invalid {field}: {issue['msg']}") from None
    except (OSError, ValueError):
        raise Failure(
            2, "invalid_config", "Cannot read a valid version 1 experiment. Check the file and options."
        ) from None


async def run(args, client):
    cfg = args.experiment
    jobs = Jobs(client)
    data = await jobs.estimate(cfg) if args.dry_run else (await jobs.start(cfg)).model_dump()
    emit(data, args.json, ((k, v) for k, v in data.items() if k not in ("config", "history", "warnings")))
    return 0

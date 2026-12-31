from importlib.metadata import version

from ..output import emit


def register(subparsers):
    parser = subparsers.add_parser("version", help="Show the installed terminal version")
    parser.add_argument("--json", action="store_true")
    parser.set_defaults(handler=run)


def run(args):
    installed = version("magnite-terminal")
    emit({"version": installed}, args.json, [("Magnite Terminal", installed)])
    return 0

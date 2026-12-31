from importlib.metadata import version


def register(subparsers):
    parser = subparsers.add_parser("version", help="Show the installed terminal version")
    parser.set_defaults(handler=run)


def run(args):
    print("Magnite Terminal", version("magnite-terminal"))
    return 0

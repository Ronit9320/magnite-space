def register(subparsers):
    parser = subparsers.add_parser("serve", help="Start a foreground backend")
    parser.add_argument("--home", metavar="DIR")
    parser.set_defaults(handler=run)


def run(args):
    from ..service import launch

    launch(args.home)

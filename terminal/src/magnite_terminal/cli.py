"""First-party command registration and dispatch."""
import argparse
import importlib
import pkgutil
import sys

from . import commands

RESERVED = ("servers", "connect", "tools", "mcp", "knowledge")


class Groups(argparse._SubParsersAction):
    def add_parser(self, name, **kwargs):
        for key in (name, *kwargs.get("aliases", ())):
            if key in self.choices:
                raise argparse.ArgumentError(self, f"duplicate command: {key}")
        return super().add_parser(name, **kwargs)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="magnite", description="Magnite Space terminal")
    groups = parser.add_subparsers(dest="command", action=Groups)
    try:
        for name in sorted(m.name for m in pkgutil.iter_modules(commands.__path__)):
            if not name.startswith("_"):
                importlib.import_module(f"{commands.__name__}.{name}").register(groups)
        for name in RESERVED:
            if name not in groups.choices:
                placeholder = groups.add_parser(name, help="unavailable in this build", add_help=False)
                placeholder.add_argument("arguments", nargs=argparse.REMAINDER)
                placeholder.set_defaults(unavailable=True)
        args = parser.parse_args(argv)
        if not args.command:
            parser.print_help()
            return 0
        if getattr(args, "unavailable", False):
            parser.error(f"{args.command} is unavailable in this build")
        return args.handler(args)
    except argparse.ArgumentError as exc:
        parser.print_usage(sys.stderr)
        print(exc, file=sys.stderr)
        return 2
    except SystemExit as exc:
        return int(exc.code or 0)
    except KeyboardInterrupt:
        return 130

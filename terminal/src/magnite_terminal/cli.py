"""First-party command registration and dispatch."""

import argparse
import asyncio
import importlib
import pkgutil
import sys

from . import commands
from .output import Failure, report

RESERVED = ("servers", "connect", "tools", "mcp", "knowledge")


class Groups(argparse._SubParsersAction):
    def add_parser(self, name, **kwargs):
        for key in (name, *kwargs.get("aliases", ())):
            if key in self.choices:
                raise argparse.ArgumentError(self, f"duplicate command: {key}")
        return super().add_parser(name, **kwargs)


class Parser(argparse.ArgumentParser):
    def error(self, message):
        raise Failure(2, "usage", message)


def attached_command(groups, name, help_text, handler, *, read_only=True):
    parser = groups.add_parser(name, help=help_text)
    parser.add_argument("--home", metavar="DIR")
    parser.add_argument("--json", action="store_true")
    parser.set_defaults(handler=handler, read_only=read_only)
    return parser


def confirm(args, message):
    from .output import safe_text

    if args.json or not sys.stdin.isatty() or not sys.stderr.isatty():
        return False
    print(safe_text(message) + " [y/N] ", file=sys.stderr, end="", flush=True)
    return sys.stdin.readline().strip().lower() in ("y", "yes")


def require_removal(args, description):
    if not args.yes and not confirm(args, f"Remove {description} {args.id}?"):
        raise Failure(2, "confirmation_required", f"Confirm removal of {args.id} with --yes.")


def main(argv: list[str] | None = None) -> int:
    argv = sys.argv[1:] if argv is None else argv
    parser = Parser(prog="magnite", description="Magnite Space terminal")
    groups = parser.add_subparsers(dest="command", action=Groups)
    args = None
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
        if hasattr(args, "read_only"):
            from .client import attached

            return asyncio.run(attached(args))
        return args.handler(args)
    except Failure as exc:
        if getattr(args, "command", None) == "doctor":
            from .commands.doctor import local_checks

            exc.local = local_checks()
            exc.args = (f"{exc} Backend hardware and ML state unknown.",)
        return report(exc, "--json" in argv)
    except argparse.ArgumentError as exc:
        parser.print_usage(sys.stderr)
        print(exc, file=sys.stderr)
        return 2
    except SystemExit as exc:
        return int(exc.code or 0)
    except KeyboardInterrupt:
        return 130


def host_file(value):
    from pathlib import Path

    try:
        path = Path(value).expanduser().resolve(strict=True)
        if path.is_file():
            return path
    except PermissionError:
        raise Failure(5, "permission", "Cannot access the requested file.") from None
    except (OSError, RuntimeError, ValueError):
        pass
    raise Failure(3, "not_found", f"Expected an existing file: {value}")

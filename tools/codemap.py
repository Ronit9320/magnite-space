#!/usr/bin/env python3
"""Generate docs/development/CODEMAP.md and check the desktop <-> backend route contract.

The Qt client calls the backend with path strings ("/inference/load", "/models/" + id, ...)
spread across panels; FastAPI declares the same paths in backend/src/backend/routes/. Nothing
else links the two, so this script does:

  * finds every backend path the C++ sources build (a string chain starting with a literal
    "/<router prefix>..." or a known path helper such as blueprintPath(id)),
  * matches each against the FastAPI route table (every router module, whatever the feature
    profile says),
  * writes CODEMAP.md: route -> handler -> C++ callers, C++ file -> routes, backend module ->
    tests. No line numbers, so ordinary edits don't make the map stale.

Usage (from the repository root):
    PYTHONPATH=backend/src .venv/bin/python tools/codemap.py           # rewrite CODEMAP.md
    PYTHONPATH=backend/src .venv/bin/python tools/codemap.py --check   # fail on drift or stale map

backend/tests/test_codemap.py runs the check in the offline test suite (and so in CI).
"""
from __future__ import annotations

import argparse
import importlib
import pkgutil
import re
import sys
from collections import defaultdict
from dataclasses import dataclass, field
from pathlib import Path, PurePosixPath

ROOT = Path(__file__).resolve().parent.parent
APP_SRC = ROOT / "app" / "src"
BACKEND_SRC = ROOT / "backend" / "src"
BACKEND_TESTS = ROOT / "backend" / "tests"
CODEMAP = ROOT / "docs" / "development" / "CODEMAP.md"

# C++ helpers that return a backend path; the argument becomes a path parameter.
PATH_HELPERS = {
    "blueprintPath": "/blueprints/{}",
    "runPath": "/blueprints/runs/{}",
}
# Paths served by middleware (backend/maintenance.py) instead of a router.
MIDDLEWARE_ROUTES = {("POST", "/_terminal/stop"), ("POST", "/updates/quiesce"), ("POST", "/updates/resume")}
# Client call -> HTTP method, when it can be read off the call site.
CALL_METHODS = {
    "get": "GET", "streamGet": "GET", "download": "GET",
    "post": "POST", "streamPost": "POST", "submitRun": "POST",
    "put": "PUT", "remove": "DELETE",
}
PARAM = "{}"


# ---------------------------------------------------------------- backend side

@dataclass
class Route:
    method: str
    path: str
    handler: str        # module.function
    module: str         # backend.routes.x
    regex: re.Pattern
    callers: set[str] = field(default_factory=set)


def backend_routes() -> list[Route]:
    sys.path.insert(0, str(BACKEND_SRC))
    from fastapi import APIRouter
    from fastapi.routing import APIRoute
    import backend.routes as package

    routes: dict[tuple[str, str], Route] = {}
    for info in pkgutil.iter_modules(package.__path__):
        module = importlib.import_module(f"backend.routes.{info.name}")
        for value in vars(module).values():
            if not isinstance(value, APIRouter):
                continue
            for route in value.routes:
                if not isinstance(route, APIRoute):
                    continue
                endpoint = route.endpoint
                for method in sorted(route.methods - {"HEAD"}):
                    routes.setdefault((method, route.path), Route(
                        method, route.path, f"{endpoint.__module__}.{endpoint.__name__}",
                        module.__name__, route.path_regex))
    for method, path in MIDDLEWARE_ROUTES:
        routes[(method, path)] = Route(method, path, "backend.maintenance.UpdateGate",
                                       "backend.maintenance", re.compile(f"^{re.escape(path)}$"))
    return sorted(routes.values(), key=lambda r: (r.path, r.method))


# ---------------------------------------------------------------- C++ side

@dataclass
class Call:
    file: str
    line: int
    method: str | None
    template: str       # "/models/pull/{}/cancel"
    optional_tail: bool  # chain ended in a non-literal that may be a query string


_STRING = r'"(?:[^"\\]|\\.)*"'
_LITERAL_START = re.compile(r'(?:QStringLiteral\(|QString\()?\s*' + _STRING)


def _strip_comments(text: str) -> str:
    """Blank out comments, keeping offsets and string literals intact."""
    out, i, n = list(text), 0, len(text)
    while i < n:
        c = text[i]
        if c == '"':
            i += 1
            while i < n and text[i] != '"':
                i += 2 if text[i] == "\\" else 1
            i += 1
        elif text.startswith("//", i):
            while i < n and text[i] != "\n":
                out[i] = " "; i += 1
        elif text.startswith("/*", i):
            while i < n and not text.startswith("*/", i):
                if text[i] != "\n": out[i] = " "
                i += 1
            out[i:i + 2] = "  "; i += 2
        else:
            i += 1
    return "".join(out)


def _expression(text: str, start: int) -> str:
    """The expression starting at `start`, up to a top-level , ; or unmatched )."""
    depth, i, n = 0, start, len(text)
    while i < n:
        c = text[i]
        if c == '"':
            i += 1
            while i < n and text[i] != '"':
                i += 2 if text[i] == "\\" else 1
        elif c in "([{":
            depth += 1
        elif c in ")]}":
            if depth == 0: break
            depth -= 1
        elif c in ",;" and depth == 0:
            break
        i += 1
    return text[start:i]


def _split_plus(expr: str) -> list[str]:
    parts, depth, cur, i = [], 0, [], 0
    while i < len(expr):
        c = expr[i]
        if c == '"':
            j = i + 1
            while j < len(expr) and expr[j] != '"':
                j += 2 if expr[j] == "\\" else 1
            cur.append(expr[i:j + 1]); i = j + 1; continue
        if c in "([{": depth += 1
        if c in ")]}": depth -= 1
        if c == "+" and depth == 0:
            parts.append("".join(cur).strip()); cur = []
        else:
            cur.append(c)
        i += 1
    parts.append("".join(cur).strip())
    return [p for p in parts if p]


def _term(term: str) -> tuple[str, bool]:
    """Render one `+` term as template text; the bool says whether it is a literal."""
    helper = re.match(r"(\w+)\s*\(", term)
    if helper and helper.group(1) in PATH_HELPERS:
        return PATH_HELPERS[helper.group(1)], True
    literal = re.match(r"(?:QStringLiteral|QString)?\s*\(?\s*(" + _STRING + r")", term)
    if literal:
        text = literal.group(1)[1:-1]
        return re.sub(r"%\d", PARAM, text), True
    return PARAM, False


def _template(expr: str) -> tuple[str, bool] | None:
    text, ends_open = "", False
    for term in _split_plus(expr):
        piece, literal = _term(term)
        text += piece
        ends_open = not literal
        if "?" in text:                      # query string: not part of the route
            return text.split("?", 1)[0], False
    text = re.sub(r"(\{\})+", PARAM, text)
    return text, ends_open


def _method_before(text: str, start: int) -> str | None:
    before = text[max(0, start - 60):start]
    verb = re.search(r'"(GET|POST|PUT|DELETE|PATCH)"\s*,\s*$', before)
    if verb:
        return verb.group(1)
    call = re.search(r"\b(\w+)\(\s*$", before)
    if call:
        return CALL_METHODS.get(call.group(1))
    return None


def cpp_calls(prefixes: set[str]) -> list[Call]:
    helper_names = "|".join(PATH_HELPERS)
    start_re = re.compile(
        r'(?:QStringLiteral\(|QString\()?"/(?P<seg>[a-z][a-z_-]*)[/?"]' + r"|\b(?:" + helper_names + r")\(")
    calls = []
    for path in sorted(APP_SRC.rglob("*")):
        if path.suffix not in {".cpp", ".h"}:
            continue
        text = _strip_comments(path.read_text(encoding="utf-8", errors="replace"))
        for match in start_re.finditer(text):
            if match.group("seg") is not None and match.group("seg") not in prefixes:
                continue
            # Inside a longer chain (e.g. the "/approvals" after runPath(id) +)? Skip; the chain's
            # head produced it.
            if re.search(r"\+\s*$", text[max(0, match.start() - 20):match.start()]):
                continue
            # Helper definitions themselves, including their bodies.
            line_start = text.rfind("\n", 0, match.start()) + 1
            if re.match(r"\s*QString\s+(?:" + helper_names + r")\s*\(", text[line_start:match.start() + 40]):
                continue
            parsed = _template(_expression(text, match.start()))
            if parsed is None:
                continue
            template, open_tail = parsed
            # Fixture servers dispatch on prefixes: path.startsWith("/models/").
            if re.search(r"startsWith\(\s*$", text[max(0, match.start() - 20):match.start()]):
                template, open_tail = template + PARAM if template.endswith("/") else template, True
            calls.append(Call(path.relative_to(ROOT).as_posix(), text.count("\n", 0, match.start()) + 1,
                              _method_before(text, match.start()), template, open_tail))
    return calls


# ---------------------------------------------------------------- matching

def _sample(template: str) -> str:
    return template.replace(PARAM, "x")


def match(call: Call, routes: list[Route]) -> list[Route]:
    candidates = [_sample(call.template)]
    if call.optional_tail and call.template.endswith(PARAM):
        candidates.append(_sample(call.template[:-len(PARAM)]))
    found = []
    for route in routes:
        if call.method and route.method != call.method:
            continue
        if any(route.regex.match(c) for c in candidates):
            found.append(route)
    return found


def analyse():
    routes = backend_routes()
    prefixes = {r.path.strip("/").split("/")[0] for r in routes}
    calls = cpp_calls(prefixes)
    problems = []
    for call in calls:
        hits = match(call, routes)
        if not hits:
            method = call.method or "any method"
            problems.append(f"{call.file}:{call.line}: {method} {call.template} matches no backend route")
        for route in hits:
            route.callers.add(call.file)
    return routes, calls, problems


# ---------------------------------------------------------------- tests index

def tests_by_module() -> dict[str, set[str]]:
    index: dict[str, set[str]] = defaultdict(set)
    pattern = re.compile(r"^\s*(?:from\s+(backend(?:\.\w+)*)\s+import\s+([\w, ()]+)|import\s+(backend(?:\.\w+)+))",
                         re.M)
    for test in sorted(BACKEND_TESTS.glob("*.py")):
        text = test.read_text(encoding="utf-8", errors="replace")
        for m in pattern.finditer(text):
            module = m.group(1) or m.group(3)
            names = [n.strip(" ()") for n in (m.group(2) or "").split(",")]
            # "from backend.rag import store" names the submodule backend.rag.store.
            for name in names:
                if name and (BACKEND_SRC / (module.replace(".", "/") + f"/{name}.py")).exists():
                    index[f"{module}.{name}"].add(test.name)
            index[module].add(test.name)
    return index


def backend_modules() -> list[str]:
    modules = []
    for path in sorted((BACKEND_SRC / "backend").rglob("*.py")):
        rel = path.relative_to(BACKEND_SRC).with_suffix("")
        parts = list(rel.parts)
        if parts[-1] == "__init__":
            parts = parts[:-1]
        modules.append(".".join(parts))
    return modules


# ---------------------------------------------------------------- render

def render(routes: list[Route], calls: list[Call]) -> str:
    out = [
        "# Code map",
        "",
        "<!-- Generated by tools/codemap.py. Do not edit by hand: run",
        "     `PYTHONPATH=backend/src .venv/bin/python tools/codemap.py` and commit the result. -->",
        "",
        "Where the desktop client and the backend meet, and which tests cover each backend module.",
        "Area guides live in the nested `AGENTS.md` files (`app/`, `backend/`, and the larger",
        "subsystems); this file is the cross-language index they cannot derive by grep.",
        "",
        "## Backend routes and their desktop callers",
        "",
        "Callers are C++ files that build the path; `testing/` files are self-tests and ui-checks.",
        "A route without callers is used only by tests, the Pi bridge or other backend code.",
        "",
    ]
    by_module: dict[str, list[Route]] = defaultdict(list)
    for route in routes:
        by_module[route.module].append(route)
    for module in sorted(by_module):
        source = module.replace(".", "/") + ".py"
        out += [f"### `{module}`", "", f"Source: `backend/src/{source}`", "",
                "| Method | Path | Handler | Desktop callers |", "| --- | --- | --- | --- |"]
        for route in by_module[module]:
            callers = ", ".join(f"`{PurePosixPath(c).relative_to('app/src')}`" for c in sorted(route.callers)) or "—"
            out.append(f"| {route.method} | `{route.path}` | `{route.handler.rsplit('.', 1)[-1]}` | {callers} |")
        out.append("")

    out += ["## Desktop files and the routes they call", "",
            "| C++ file | Routes |", "| --- | --- |"]
    per_file: dict[str, set[str]] = defaultdict(set)
    for route in routes:
        for caller in route.callers:
            per_file[caller].add(f"{route.method} {route.path}")
    for file in sorted(per_file):
        listed = "<br>".join(f"`{r}`" for r in sorted(per_file[file], key=lambda r: r.split(" ", 1)[::-1]))
        out.append(f"| `{PurePosixPath(file).relative_to('app/src')}` | {listed} |")
    out.append("")

    tests = tests_by_module()
    out += ["## Backend modules and the tests that import them", "",
            "Imports only: a module can also be exercised indirectly (for example through",
            "`backend.server` and the HTTP routes). Desktop behaviour is covered by the `--selftest`",
            "and ui-check suites in `app/src/testing/`.", "",
            "| Module | Tests |", "| --- | --- |"]
    for module in backend_modules():
        covered = sorted(tests.get(module, ()))
        out.append(f"| `{module}` | {', '.join(f'`{t}`' for t in covered) or '—'} |")
    out.append("")
    return "\n".join(out)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--check", action="store_true",
                        help="report route drift and a stale CODEMAP.md instead of writing it")
    args = parser.parse_args(argv)

    routes, calls, problems = analyse()
    text = render(routes, calls)
    for problem in problems:
        print(f"route drift: {problem}", file=sys.stderr)
    if args.check:
        stale = not CODEMAP.exists() or CODEMAP.read_text(encoding="utf-8") != text
        if stale:
            print(f"{CODEMAP.relative_to(ROOT)} is out of date: run tools/codemap.py", file=sys.stderr)
        return 1 if problems or stale else 0
    CODEMAP.write_text(text, encoding="utf-8")
    print(f"wrote {CODEMAP.relative_to(ROOT)}: {len(routes)} routes, {len(calls)} desktop call sites")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())

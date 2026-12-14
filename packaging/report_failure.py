"""Expose bounded native failure details as public Actions annotations.

GitHub cuts each annotation at 4096 characters and keeps at most 10 error
annotations per step, so failures are sent in several chunks: first every
failing check by name, then each first traceback, then the log's last lines.
"""
from pathlib import Path
import re
import sys

CHUNK = 3900          # below GitHub's 4096-character annotation limit
MAX_ANNOTATIONS = 9   # GitHub keeps 10 error annotations per step
FAILURE = re.compile(r"(FAIL:|FAIL \(|^ERROR:|\] FAIL\b|Traceback \(most recent call last\)|AssertionError|CalledProcessError)")
# Indented detail lines that UI checks print right after a failure ("[docs-check]   scroll=...").
DETAIL = re.compile(r"^\[[\w-]+\]   \S")


def escaped(value):
    return value.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")


def chunks(text):
    while text:
        yield text[:CHUNK]
        text = text[CHUNK:]


def first_tracebacks(lines, limit=6):
    """unittest prints each failure as a ===== header, a traceback and a ----- footer."""
    blocks, block = [], None
    for line in lines:
        if line.startswith("=" * 20):
            if block:
                blocks.append(block)
            block = []
        elif block is not None:
            block.append(line)
            if len(block) > 40:
                blocks.append(block)
                block = None
    if block:
        blocks.append(block)
    return ["\n".join(b[:40]) for b in blocks[:limit]]


def report(log):
    lines = log.read_text(errors="replace").splitlines()
    names = list(dict.fromkeys(line.rstrip() for line in lines if FAILURE.search(line) or DETAIL.match(line)))
    parts = []
    if names:
        parts.extend(f"failing checks ({len(names)}):\n" + c for c in chunks("\n".join(names)))
    parts.extend(first_tracebacks(lines))
    parts.append("last lines:\n" + "\n".join(lines[-40:])[-CHUNK:])
    return [p for p in parts if p.strip()]


def main(roots):
    logs = []
    for root in roots:
        path = Path(root)
        if path.is_file():
            logs.append(path)
        elif path.is_dir():
            logs.extend(path.rglob("*.log"))
    # Logs that name a failure come first (newest first), then the newest others: a step can
    # write several logs, and the failing one is not always the last one written.
    def failed(log):
        return any(FAILURE.search(line) for line in log.read_text(errors="replace").splitlines())

    logs = sorted(logs, key=lambda p: (failed(p), p.stat().st_mtime), reverse=True)[:8]
    reports = [(log, report(log)) for log in logs]
    # Every failing log's list of failing checks before any traceback or tail.
    ordered = [(log, parts[0]) for log, parts in reports if parts and parts[0].startswith("failing checks")]
    ordered += [(log, part) for log, parts in reports for part in parts if (log, part) not in ordered]
    for log, part in ordered[:MAX_ANNOTATIONS]:
        print(f"::error title={escaped(log.name)}::{escaped(part)}")


if __name__ == "__main__":
    main(sys.argv[1:])

"""Turn a Blueprint value into the text a Write a file step saves."""

from __future__ import annotations

import csv
import io
import json


def _cell(value) -> str:
    if value is None:
        return ""
    return value if isinstance(value, str) else json.dumps(value, ensure_ascii=False)


def _rows(value, what: str) -> list[dict]:
    if not isinstance(value, list) or not all(isinstance(row, dict) for row in value):
        raise ValueError(f"{what} needs an array of objects")
    return value


def _header(rows: list[dict]) -> list[str]:
    header = {}
    for row in rows:
        header.update(dict.fromkeys(row))
    return list(header)


def format_content(value, format: str) -> str:
    """text: strings as they are, other values as JSON. json: indented JSON.
    csv: an array of objects, header = every key in first-seen order, nested values as JSON.
    markdown: strings as they are, an array of objects as a table, anything else as fenced JSON."""
    if format == "json":
        return json.dumps(value, indent=2, ensure_ascii=False)
    if format == "csv":
        rows = _rows(value, "CSV")
        header = _header(rows)
        buffer = io.StringIO()
        writer = csv.writer(buffer, lineterminator="\r\n")
        writer.writerow(header)
        for row in rows:
            writer.writerow([_cell(row.get(key)) for key in header])
        return buffer.getvalue()
    if format == "markdown":
        if isinstance(value, str):
            return value
        if isinstance(value, list) and value and all(isinstance(row, dict) for row in value):
            header = _header(value)

            def line(cells):
                return "| " + " | ".join(cell.replace("|", "\\|").replace("\n", " ") for cell in cells) + " |"
            lines = [line(header), "| " + " | ".join("---" for _ in header) + " |"]
            lines += [line([_cell(row.get(key)) for key in header]) for row in value]
            return "\n".join(lines)
        return "```json\n" + json.dumps(value, indent=2, ensure_ascii=False) + "\n```"
    return _cell(value)

"""Run command templates: split into words when checked, then filled one word at a time.

No shell ever runs. The first word names the program and may not take a value; every `{field}` is
filled inside its own word after splitting, so a value is always part of exactly one argument and
can never add a command, a pipe, a redirection or another argument.
"""

from __future__ import annotations

import json
import shlex

from backend.blueprints.graph import _TEMPLATE_FIELD, template_fields

MAX_ARGUMENTS = 32


def command_words(template: str) -> list[str]:
    """The template's words (POSIX quoting), or ValueError saying what to fix."""
    if not template.strip():
        raise ValueError("Enter the command to run, such as scripts/notify.sh {path}")
    try:
        words = shlex.split(template, comments=False, posix=True)
    except ValueError as exc:
        raise ValueError("The command has an unmatched quote or a trailing backslash") from exc
    if not words:
        raise ValueError("Enter the command to run, such as scripts/notify.sh {path}")
    if template_fields(words[0]) or "{" in words[0] or "}" in words[0]:
        raise ValueError("The program (the first word) must be fixed text; put {fields} in its arguments")
    if len(words) - 1 > MAX_ARGUMENTS:
        raise ValueError(f"A command takes at most {MAX_ARGUMENTS} arguments after the program")
    for word in words:
        if any(ord(ch) < 32 or ord(ch) == 127 for ch in word):
            raise ValueError("Write the command on one line")
    return words


def command_fields(template: str) -> set[str]:
    return set().union(*(template_fields(word) for word in command_words(template)))


def _text(value) -> str:
    return value if isinstance(value, str) else json.dumps(value, ensure_ascii=False)


def fill_command(template: str, values: dict) -> tuple[str, list[str]]:
    """The program and its arguments, each `{field}` replaced inside its own word."""
    def fill(word: str) -> str:
        def one(match):
            name = match.group(1)
            return match.group(0)[0] if name is None else _text(values[name])
        return _TEMPLATE_FIELD.sub(one, word)

    words = command_words(template)
    return words[0], [fill(word) for word in words[1:]]


def field_of_bad_value(template: str, values: dict) -> str | None:
    """The first field whose value cannot be one argument (a newline or other control character)."""
    for name in sorted(command_fields(template)):
        text = _text(values[name])
        if any(ord(ch) < 32 or ord(ch) == 127 for ch in text):
            return name
    return None

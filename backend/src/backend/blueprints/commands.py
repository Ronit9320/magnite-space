"""Run command templates: split into words when checked, then filled one word at a time.

No shell ever runs. The first word names the program and may not take a value; every `{field}` is
filled inside its own word after splitting, so a value is always part of exactly one argument and
can never add a command, a pipe, a redirection or another argument. What the program does with its
arguments is its own: programs known to run arguments as code (shells, interpreters, env, xargs, ssh…)
are refused when an argument takes a value, and a person approves the exact arguments before any run.
"""

from __future__ import annotations

import json
import os
import re
import shlex

from backend.blueprints.graph import _TEMPLATE_FIELD, template_fields

MAX_ARGUMENTS = 32
_WHITESPACE = " \t\r\n"
# Programs that run their arguments as code. With a {field} in an argument, a value would become code,
# so these are refused; run a script file instead and pass it the value.
_INTERPRETERS = re.compile(
    r"^(sh|bash|zsh|dash|ksh|mksh|fish|csh|tcsh|ash|busybox|cmd|command|powershell|pwsh|"
    r"python[0-9.]*w?|py|pypy[0-9.]*|node|nodejs|deno|bun|perl[0-9.]*|ruby[0-9.]*|php[0-9.]*|lua[0-9.]*|"
    r"tclsh[0-9.]*|wish[0-9.]*|osascript|wscript|cscript|mshta|rundll32|env|xargs|sudo|doas|su|nohup|"
    r"timeout|nice|ionice|time|eval|exec|ssh|awk|gawk|mawk|nawk|sed|find|git)$", re.IGNORECASE)


def _program_name(word: str) -> str:
    name = word.replace("\\", "/").rsplit("/", 1)[-1]
    return re.sub(r"\.(exe|com|cmd|bat)$", "", name, flags=re.IGNORECASE)


def command_words(template: str) -> list[str]:
    """The template's words (POSIX quoting), or ValueError saying what to fix."""
    if not template.strip(_WHITESPACE):
        raise ValueError("Enter the command to run, such as scripts/notify.sh {path}")
    if os.name == "nt" and "\\" in template:
        raise ValueError("Write paths in the command with forward slashes, such as C:/Tools/app.exe")
    try:
        words = shlex.split(template, comments=False, posix=True)
    except ValueError as exc:
        raise ValueError("The command has an unmatched quote or a trailing backslash") from exc
    if not words:
        raise ValueError("Enter the command to run, such as scripts/notify.sh {path}")
    if not words[0].strip(_WHITESPACE):
        raise ValueError("Start the command with the program to run")
    if template_fields(words[0]) or "{" in words[0] or "}" in words[0]:
        raise ValueError("The program (the first word) must be fixed text; put {fields} in its arguments")
    if _INTERPRETERS.match(_program_name(words[0])) and any(template_fields(word) for word in words[1:]):
        raise ValueError(f"'{_program_name(words[0])}' runs its arguments as code or commands, so a value could "
                         "become one. Put the steps in a script file and pass it the {fields}")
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

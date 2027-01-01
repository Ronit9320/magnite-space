"""Render only sanitized values, including in the JSON error channel."""

import json
import math
import re
import sys


class Failure(Exception):
    def __init__(self, status, code, message):
        super().__init__(message)
        self.status = status
        self.code = code
        self.local = None


def safe_text(value: str) -> str:
    text = re.sub(r"[\x00-\x08\x0b-\x1f\x7f-\x9f]", "", value)
    return re.sub(r"(?i)\bBearer\s+\S+|\bhf_[a-z0-9_-]+", "[redacted]", text)


def sanitize(value, *tokens):
    if isinstance(value, str):
        value = safe_text(value)
        for token in tokens:
            value = value.replace(token, "[redacted]")
        return value
    if isinstance(value, float) and not math.isfinite(value):
        raise ValueError
    if isinstance(value, dict):
        return {
            sanitize(k, *tokens): sanitize(v, *tokens)
            for k, v in value.items()
            if not re.search(r"(?i)token|authorization|password|secret|api[_-]?key", k)
        }
    if isinstance(value, list):
        return [sanitize(v, *tokens) for v in value]
    return value


def emit(data, as_json, lines):
    if as_json:
        print(json.dumps({"version": 1, "data": data}, allow_nan=False))
    else:
        for label, value in lines:
            print(safe_text(f"{label:<22} {value if value is not None else 'unknown'}"))


def report(error, as_json):
    detail = {"code": error.code, "message": safe_text(str(error))}
    if error.local:
        detail["local"] = error.local
    if as_json:
        print(json.dumps({"version": 1, "error": detail}), file=sys.stderr)
    else:
        for key, value in (error.local or {}).items():
            print(safe_text(f"{key}: {value}"), file=sys.stderr)
        print(detail["message"], file=sys.stderr)
    return error.status

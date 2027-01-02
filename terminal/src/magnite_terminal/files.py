from pathlib import Path

from .output import Failure


def host_file(value):
    try:
        path = Path(value).expanduser().resolve(strict=True)
        if path.is_file():
            return path
    except PermissionError:
        raise Failure(5, "permission", "Cannot access the requested file.") from None
    except (OSError, RuntimeError, ValueError):
        pass
    raise Failure(3, "not_found", f"Expected an existing file: {value}")

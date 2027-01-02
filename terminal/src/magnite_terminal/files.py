import os
import tempfile
from contextlib import contextmanager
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


@contextmanager
def exclusive_output(path: Path):
    """Publish a complete private sibling without a check/replace race."""
    if os.path.lexists(path):
        raise FileExistsError(str(path))
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as stream:
        temp = Path(stream.name)
    try:
        yield temp
        os.link(temp, path)
    finally:
        temp.unlink(missing_ok=True)

"""Canonical application release identity; consumed by CMake and packaging too."""
import re

RELEASE_VERSION = "v0.3-preview"
# The GitHub release title for this version.
RELEASE_NAME = "magnite-spacev0.3"
UPDATE_SEQUENCE = 3
DATA_SCHEMA = 2
# Where installed apps look for updates. They accept only release files under this exact name, so a
# renamed GitHub repository must be renamed here too, and builds made before that cannot update.
RELEASE_REPOSITORY = "Ronit9320/magnite-space"

# Python distribution metadata requires PEP 440; derive its spelling rather
# than maintaining another independent application version.
_match = re.fullmatch(r"v(\d+\.\d+(?:\.\d+)?)-preview(?:\.(\d+))?", RELEASE_VERSION)
if _match is None:
    raise ValueError("Expected a vMAJOR.MINOR[.PATCH]-preview[.N] release")
PACKAGE_VERSION = _match[1] + "rc" + (_match[2] or "0")

"""The Hugging Face account the backend downloads as.

The desktop keeps a token the user saved in the system password store and passes it in
HF_TOKEN at launch, with APP_FLAG set so it is known to be the app's. The Hub client reads
HF_TOKEN on every request, so signing in or out here takes effect at once, for searches
and download workers alike, with no restart. The token is never written to disk, logged
or returned by any route.

Precedence follows the Hub client: a token set in the environment by the user (not the
app) wins and cannot be changed here; otherwise the app's token; otherwise the file an
`hf auth login` wrote.
"""
from __future__ import annotations

import os
from pathlib import Path

APP_FLAG = "MAGNITE_HF_TOKEN_FROM_APP"
TOKEN_VARIABLES = ("HF_TOKEN", "HUGGING_FACE_HUB_TOKEN")
MAX_TOKEN_LENGTH = 512


class HubAccountError(Exception):
    def __init__(self, status: int, detail: str) -> None:
        super().__init__(detail)
        self.status = status
        self.detail = detail


def _token_file() -> Path:
    from huggingface_hub import constants
    return Path(constants.HF_TOKEN_PATH)


def _whoami(token: str | None = None) -> dict:
    from huggingface_hub import HfApi
    return HfApi().whoami(token=token)


def token_source() -> str | None:
    """'app', 'environment' or 'cli' (the hf CLI's token file); None when anonymous."""
    if any(os.environ.get(name, "").strip() for name in TOKEN_VARIABLES):
        app_owned = os.environ.get(APP_FLAG) == "1" and os.environ.get("HF_TOKEN", "").strip()
        return "app" if app_owned else "environment"
    try:
        if _token_file().read_text(encoding="utf-8").strip():
            return "cli"
    except (OSError, UnicodeDecodeError):
        pass
    return None


def _rejected(exc: BaseException) -> bool:
    status = getattr(getattr(exc, "response", None), "status_code", None)
    return status in (401, 403)


def _result(status: str, source: str | None, info: dict | None = None, detail: str | None = None) -> dict:
    info = info or {}
    role = ((info.get("auth") or {}).get("accessToken") or {}).get("role")
    return {"status": status, "source": source, "name": info.get("name") or None,
            "role": role or None, "detail": detail}


def account() -> dict:
    """Who the backend downloads as. Calls the Hub only when there is a token."""
    source = token_source()
    if source is None:
        return _result("signed_out", None)
    try:
        return _result("signed_in", source, _whoami())
    except Exception as exc:  # noqa: BLE001 -- any failure is reported, never raised
        if _rejected(exc):
            return _result("invalid", source, detail="Hugging Face no longer accepts this token. "
                                                     "It may have been revoked or expired.")
        return _result("unverified", source, detail="Could not reach Hugging Face to check the account.")


def sign_in(token: str) -> dict:
    """Check the token with the Hub, then use it for every later request."""
    token = (token or "").strip()
    if not token or len(token) > MAX_TOKEN_LENGTH or any(c.isspace() for c in token):
        raise HubAccountError(400, "Paste a Hugging Face access token.")
    if token_source() == "environment":
        raise HubAccountError(409, "HF_TOKEN is set in Magnite Space's environment and takes precedence. "
                                   "Unset it to sign in here.")
    try:
        info = _whoami(token)
    except Exception as exc:  # noqa: BLE001
        if _rejected(exc):
            raise HubAccountError(400, "Hugging Face rejected this token. Check that it was copied in full "
                                       "and has not been revoked.") from None
        raise HubAccountError(503, "Could not reach Hugging Face to check the token. "
                                   "Try again when you are online.") from None
    os.environ["HF_TOKEN"] = token
    os.environ[APP_FLAG] = "1"
    return _result("signed_in", "app", info)


def sign_out() -> dict:
    """Forget the app's token. A token from the environment is not the app's to remove."""
    source = token_source()
    if source == "environment":
        raise HubAccountError(409, "HF_TOKEN is set in Magnite Space's environment. Unset it there to sign out.")
    if source == "app":
        os.environ.pop("HF_TOKEN", None)
        os.environ.pop(APP_FLAG, None)
    return account()


def scrub(env: dict[str, str]) -> dict[str, str]:
    """A copy of env without Hub credentials, for processes that must not act as the user."""
    return {key: value for key, value in env.items() if key not in (*TOKEN_VARIABLES, APP_FLAG)}

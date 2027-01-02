"""One connection context per authenticated owner. Only read commands may rediscover."""

import asyncio
from urllib.parse import quote

import httpx

from .output import Failure, sanitize
from .service import GUIDANCE, discover, home_path


def segment(value: str) -> str:
    if value in ("", ".", "..") or "/" in value or "\\" in value:
        raise Failure(2, "usage", "Expected one resource ID.")
    return quote(value, safe="")


def response_data(response, *tokens, exact=False):
    status = response.status_code
    if status == 204:
        return None
    if response.is_redirect:
        raise Failure(4, "redirect", "Refused a redirect from the local service.")
    if status in (401, 403):
        raise Failure(
            5, "permission", "Access denied. Check the data folder and restart the owner if necessary."
        )
    if status == 409 and "X-Magnite-Runtime" in response.headers:
        raise Failure(1, "runtime_required", "Required runtime unavailable. Run magnite doctor.")
    try:
        raw = response.json()
        data = sanitize(raw, *tokens)
    except (ValueError, RecursionError):
        if response.is_success:
            raise Failure(1, "invalid_response", "Invalid backend response.") from None
        data = None
    if response.is_success:
        # Matching and echoing model identities requires the original strings.
        # Only the operations layer opts in. Errors always use the redacted copy.
        return raw if exact else data
    code, name = {404: (3, "not_found"), 409: (6, "busy"), 422: (2, "usage"), 400: (2, "usage")}.get(
        status, (1, "operation")
    )
    if status == 409 and isinstance(data, dict) and data.get("code") == "model_changed":
        name = "model_changed"
    detail = data.get("detail") if isinstance(data, dict) else None
    raise Failure(code, name, detail if isinstance(detail, str) else f"Backend returned HTTP {status}.")


class Client:
    def __init__(self, home):
        self.home = home_path(home)
        self._tokens = []

    async def __aenter__(self):
        self._record = discover(self.home)
        self.mode = self._record["mode"]
        self._tokens.append(self._record["token"])
        self.version = sanitize(self._record["version"], *self._tokens)
        self._http = httpx.AsyncClient(
            trust_env=False, follow_redirects=False, timeout=httpx.Timeout(12, connect=2)
        )
        try:
            self.status = await self.request("GET", "/inference/status")
            if not isinstance(self.status, dict) or self.status.get("backend_available") is not True:
                raise Failure(4, "disconnected", GUIDANCE)
            return self
        except BaseException as exc:
            await self._http.aclose()
            if isinstance(exc, Failure) and exc.status != 5 and exc.code != "rotated":
                raise Failure(4, "disconnected", GUIDANCE) from None
            raise

    async def __aexit__(self, *args):
        await self._http.aclose()

    def _check(self):
        if discover(self.home) != self._record:
            raise Failure(4, "rotated", "Backend owner changed. Run the command again.")

    def display(self, value):
        return sanitize(value, *self._tokens)

    async def request(
        self, method: str, path: str, *, body: dict | None = None, exact=False, expected_status=None
    ) -> object:
        if not path.startswith("/") or path.startswith("//") or "\\" in path or "#" in path:
            raise Failure(2, "usage", "Expected a local API path.")
        self._check()
        token = self._record["token"]
        read = method == "GET"
        long_request = path in (
            "/inference/load",
            "/inference/unload",
            "/datasets/ingest",
            "/datasets/inspect",
        )
        timeout = 900 if long_request else 4 if path == "/inference/status" else 15
        try:
            response = await asyncio.wait_for(
                self._http.request(
                    method,
                    self._record["url"] + path,
                    json=body,
                    timeout=httpx.Timeout(timeout, connect=2),
                    headers={"Authorization": "Bearer " + token},
                ),
                timeout=timeout,
            )
        except (asyncio.TimeoutError, httpx.HTTPError):
            if read:
                self._check()
                raise Failure(4, "transport", GUIDANCE) from None
            raise Failure(
                4, "unknown_outcome", "Request outcome unknown. Check status before retrying."
            ) from None
        if read:
            self._check()
        if expected_status and response.is_success and response.status_code != expected_status:
            raise Failure(4, "unknown_outcome", "Unexpected receipt status.")
        return response_data(response, *self._tokens, exact=exact)


async def attached(args):
    client = Client(args.home)
    for attempt in range(2):
        try:
            async with client:
                return await args.handler(args, client)
        except Failure as exc:
            if exc.code != "rotated" or attempt or not args.read_only:
                raise

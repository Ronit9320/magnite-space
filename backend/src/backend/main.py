import argparse
import faulthandler
import os
from pathlib import Path
import secrets
import signal
import socket
import sys
import threading
import time

import uvicorn

from backend import endpoint, local_access
from backend._version import RELEASE_VERSION
from backend.gpu import llama_libs
from backend.inference.engines.streaming import abort_all_streams
from backend.paths import app_home
from backend.routes.blueprints import stop_blueprint_runs
from backend.server import app

_PARENT_POLL_SECONDS = 1.0
_SHUTDOWN_GRACE_SECONDS = 15.0

# Thread stacks of a backend that had to be stopped, or was asked with SIGUSR1, in the
# data directory. Written by faulthandler, which works even when Python code cannot run.
HANG_LOG = "backend-stacks.log"
_hang_log = None


def _open_hang_log(home: str):
    """Open the stack log and dump every thread's stack into it on SIGUSR1."""
    global _hang_log
    _hang_log = open(Path(home) / HANG_LOG, "a", encoding="utf-8")
    if hasattr(signal, "SIGUSR1"):
        faulthandler.register(signal.SIGUSR1, file=_hang_log, all_threads=True)
    return _hang_log


def _record_stacks(reason: str) -> None:
    if _hang_log is None:
        return
    try:
        _hang_log.write(f"\n--- {time.strftime('%Y-%m-%d %H:%M:%S')} {reason}\n")
        _hang_log.flush()
        faulthandler.dump_traceback(file=_hang_log, all_threads=True)
        _hang_log.flush()
    except (OSError, ValueError):
        pass


def _watch_parent(parent: int, interval: float | None = None) -> None:
    """Poll until we are reparented (the desktop app is gone), take uvicorn's graceful
    SIGTERM path, and exit hard if shutdown stalls, so a hung backend cannot hold the
    data-directory lock after the app has closed."""
    interval = _PARENT_POLL_SECONDS if interval is None else interval
    while os.getppid() == parent:
        time.sleep(interval)
    os.kill(os.getpid(), signal.SIGTERM)
    time.sleep(_SHUTDOWN_GRACE_SECONDS)
    _record_stacks(f"the desktop app is gone and the backend did not shut down within "
                   f"{_SHUTDOWN_GRACE_SECONDS:.0f}s; exiting")
    os._exit(1)


def _enable_parent_death_signal() -> None:
    """Never outlive the desktop app, even if it crashed or was force-killed.

    Linux can SIGTERM us the moment the parent dies, but that only asks for a graceful
    shutdown, which a hung event loop never performs. So every POSIX system also runs
    the watcher, whose hard exit is the backstop."""
    if sys.platform == "linux" and os.name == "posix":
        try:
            import ctypes

            _PDEATHSIG_SIGTERM = 15
            PR_SET_PDEATHSIG = 1
            libc = ctypes.CDLL("libc.so.6", use_errno=True)
            if libc.prctl(PR_SET_PDEATHSIG, _PDEATHSIG_SIGTERM) != 0:
                raise OSError(ctypes.get_errno(), "prctl failed")
        except (OSError, AttributeError):
            pass
    if sys.platform in ("linux", "darwin"):
        parent = os.getppid()
        if parent != 1:   # started by init/launchd itself: there is no parent to outlive
            threading.Thread(target=_watch_parent, args=(parent,), name="parent-watch",
                             daemon=True).start()


class MagniteServer(uvicorn.Server):
    """Stop streaming work before Uvicorn waits for responses to drain."""

    on_ready = None
    on_stopped = None

    async def startup(self, sockets=None):
        await super().startup(sockets=sockets)
        if self.started and not self.should_exit and self.on_ready:
            self.on_ready()

    async def shutdown(self, sockets=None):
        try:
            await super().shutdown(sockets=sockets)
        finally:
            # Uvicorn may re-raise SIGTERM before run() returns to the caller.
            if self.on_stopped:
                self.on_stopped()

    def handle_exit(self, sig, frame):
        abort_all_streams()
        stop_blueprint_runs()
        super().handle_exit(sig, frame)

    def request_exit(self) -> None:
        """The authenticated /_desktop/shutdown path (Windows has no SIGTERM for console Python)."""
        abort_all_streams()
        stop_blueprint_runs()
        self.should_exit = True


def main():
    parser = argparse.ArgumentParser(description="Magnite Space Backend")
    parser.add_argument("--port", type=int, default=0, help="Port to listen on (0 = random)")
    parser.add_argument(
        "--home",
        default=None,
        help="Data directory for the registry (default: ~/.magnite)",
    )
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--desktop", action="store_true", help="Run under the desktop launcher")
    modes.add_argument("--serve", action="store_true", help="Run an authenticated foreground service")
    args = parser.parse_args()
    mode = "serve" if args.serve else "desktop" if args.desktop else "standalone"

    if args.home:
        os.environ["MAGNITE_HOME"] = os.path.abspath(args.home)

    if args.serve:
        os.environ.pop(local_access.TOKEN_ENV, None)
        token = secrets.token_urlsafe(32)
    else:
        _enable_parent_death_signal()
        if args.desktop and not os.environ.get(local_access.TOKEN_ENV):
            parser.error("--desktop requires a launch credential")
        token = local_access.take_token()

    home = Path(app_home()).absolute()
    advertise = mode != "standalone"
    if advertise:
        try:
            endpoint.check_home(home)
        except OSError:
            if mode != "desktop":
                raise
            # Keep a rejected link rejected even if its resolved target is safe.
            advertise = False
            print("[magnite] terminal discovery disabled: cannot verify a private data folder.",
                  file=sys.stderr)
        home = home.resolve()
        os.environ["MAGNITE_HOME"] = str(home)
    try:
        data_lock = local_access.acquire_data_dir_lock(str(home))
    except local_access.DataDirInUse as exc:
        print(f"[magnite] {exc}", file=sys.stderr)
        sys.exit(local_access.EXIT_DATA_DIR_IN_USE)

    try:
        _open_hang_log(app_home())
    except OSError:
        pass   # diagnostics only

    llama_libs.select()   # before anything imports llama_cpp: its libraries are fixed from then on
    with data_lock, socket.socket(socket.AF_INET, socket.SOCK_STREAM) as listener:
        listener.bind(("127.0.0.1", args.port))
        url = f"http://127.0.0.1:{listener.getsockname()[1]}"
        published = None

        def ready():
            nonlocal published
            if advertise:
                try:
                    published = endpoint.publish(home, {
                        "url": url, "pid": os.getpid(), "token": token,
                        "version": RELEASE_VERSION, "mode": mode,
                    })
                except OSError:
                    if mode != "desktop":
                        raise
                    print("[magnite] terminal discovery disabled: cannot publish a private endpoint.",
                          file=sys.stderr)
            print(f"Magnite Space backend starting on {url}", file=sys.stderr)

        def cleanup():
            nonlocal published
            if published:
                endpoint.cleanup(published, os.getpid(), token)
                published = None

        def request_shutdown():
            server.request_exit()

        network_app = local_access.LocalAccessMiddleware(app, token, shutdown=request_shutdown, mode=mode)
        server = MagniteServer(uvicorn.Config(network_app, access_log=False, proxy_headers=False))
        server.on_ready = ready
        server.on_stopped = cleanup
        try:
            server.run(sockets=[listener])
            if not server.started:
                sys.exit(1)
        finally:
            cleanup()


if __name__ == "__main__":
    main()

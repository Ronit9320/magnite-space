"""Run a command and stop it when our standard input closes.

The backend holds the other end of that pipe, so a vLLM server never outlives it, even when the
backend is killed and cannot clean up. (Linux's parent-death signal is no use here: it fires when the
thread that started the server ends.) Run by path; it imports nothing from the backend.
"""
import os
import signal
import subprocess
import sys
import threading

GRACE_SECONDS = 10


def main(command: list) -> int:
    posix = os.name != "nt"
    child = subprocess.Popen(command, stdin=subprocess.DEVNULL, start_new_session=posix)

    def send(kind) -> None:
        try:
            # vLLM starts worker processes of its own; they share its process group.
            os.killpg(child.pid, kind) if posix else child.kill()
        except (ProcessLookupError, PermissionError):
            pass

    def stop() -> None:
        send(signal.SIGTERM)
        try:
            child.wait(GRACE_SECONDS)
        except subprocess.TimeoutExpired:
            pass
        send(signal.SIGKILL if posix else None)

    def watch() -> None:
        # Ends when the backend closes the pipe or is gone. Read without sys.stdin: Python aborts (a crash
        # report on macOS) if it exits while another thread is inside a buffered read.
        try:
            while os.read(0, 4096):
                pass
        except OSError:
            pass
        stop()

    signal.signal(signal.SIGTERM, lambda *_: threading.Thread(target=stop, daemon=True).start())
    signal.signal(signal.SIGINT, signal.SIG_IGN)
    threading.Thread(target=watch, daemon=True).start()
    code = child.wait()
    send(signal.SIGKILL if posix else None)  # Workers left behind by a crash.
    return code


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

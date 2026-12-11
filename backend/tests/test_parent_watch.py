"""The backend never outlives the desktop app (ISSUE-001).

macOS has no PR_SET_PDEATHSIG, and on Linux the signal only asks for a graceful
shutdown, which a hung backend never completes (it then held the data-directory lock
forever, so the next launch failed). A watcher thread on every POSIX system notices
the parent is gone, asks for shutdown, and exits hard after a grace period, leaving
every thread's stack in a log first.
"""
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

from backend import main


class ParentWatchTests(unittest.TestCase):
    def test_signals_self_once_reparented(self):
        ppids = iter([4242, 4242, 1])
        with patch.object(main.os, "getppid", side_effect=lambda: next(ppids)), \
                patch.object(main.os, "kill") as kill, patch.object(main.time, "sleep"), \
                patch.object(main.os, "_exit") as hard_exit:
            main._watch_parent(4242, interval=0)
        kill.assert_called_once_with(os.getpid(), signal.SIGTERM)
        hard_exit.assert_called_once()

    def test_every_posix_system_starts_the_watcher_when_it_has_a_real_parent(self):
        for platform in ("darwin", "linux"):
            for ppid, expected in ((4242, 1), (1, 0)):
                with patch.object(main.sys, "platform", platform), \
                        patch.object(main.os, "getppid", return_value=ppid), \
                        patch.object(main.threading, "Thread") as thread:
                    main._enable_parent_death_signal()
                self.assertEqual(thread.call_count, expected, f"{platform} ppid={ppid}")

    def test_a_forced_exit_leaves_every_thread_stack_in_the_log(self):
        with tempfile.TemporaryDirectory() as home:
            log = main._open_hang_log(home)
            ppids = iter([4242, 1])
            try:
                with patch.object(main.os, "getppid", side_effect=lambda: next(ppids)), \
                        patch.object(main.os, "kill"), patch.object(main.time, "sleep"), \
                        patch.object(main.os, "_exit"):
                    main._watch_parent(4242, interval=0)
            finally:
                log.close()  # Windows cannot delete the folder while the log is open
            text = (Path(home) / main.HANG_LOG).read_text()
        self.assertIn("did not shut down", text)
        self.assertIn("test_a_forced_exit_leaves_every_thread_stack_in_the_log", text)

    @unittest.skipUnless(os.name == "posix", "POSIX process groups and signals")
    def test_a_hung_backend_still_exits_when_its_parent_is_killed(self):
        # The child ignores SIGTERM, as a backend whose event loop is stuck does in effect.
        home = tempfile.mkdtemp()
        self.addCleanup(lambda: [p.unlink() for p in Path(home).iterdir()] and os.rmdir(home))
        child = ("import signal, time; from backend import main; "
                 "main._PARENT_POLL_SECONDS = 0.1; main._SHUTDOWN_GRACE_SECONDS = 0.5; "
                 "signal.signal(signal.SIGTERM, lambda *a: None); "
                 f"main._open_hang_log({home!r}); "
                 "main._enable_parent_death_signal(); print('ready', flush=True); time.sleep(60)")
        parent = ("import subprocess, sys, time; "
                  f"p = subprocess.Popen([sys.executable, '-c', {child!r}], stdout=subprocess.PIPE, text=True); "
                  "p.stdout.readline(); print(p.pid, flush=True); time.sleep(60)")
        proc = subprocess.Popen([sys.executable, "-c", parent], stdout=subprocess.PIPE, text=True,
                                env=dict(os.environ))
        try:
            child_pid = int(proc.stdout.readline())
            os.kill(proc.pid, signal.SIGKILL)
            proc.wait(5)
            deadline = time.monotonic() + 8
            while time.monotonic() < deadline:
                try:
                    os.kill(child_pid, 0)
                except ProcessLookupError:
                    break
                time.sleep(0.1)
            else:
                os.kill(child_pid, signal.SIGKILL)
                self.fail("a backend that ignores SIGTERM survived its parent's SIGKILL")
            self.assertIn("did not shut down", (Path(home) / main.HANG_LOG).read_text())
        finally:
            if proc.poll() is None:
                proc.kill()
            proc.wait(5)
            proc.stdout.close()


if __name__ == "__main__":
    unittest.main()

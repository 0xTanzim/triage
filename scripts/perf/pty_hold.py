#!/usr/bin/env python3
"""Hold a triage (or any TUI) binary under a PTY for a fixed duration."""
from __future__ import annotations

import argparse
import os
import pty
import select
import struct
import time


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("bin")
    parser.add_argument("args", nargs="*")
    parser.add_argument("--seconds", type=float, default=float(os.environ.get("TRIAGE_PERF_HOLD_S", "30")))
    parser.add_argument("--rows", type=int, default=int(os.environ.get("TRIAGE_PERF_ROWS", "54")))
    parser.add_argument("--cols", type=int, default=int(os.environ.get("TRIAGE_PERF_COLS", "180")))
    ns = parser.parse_args()

    pid, fd = pty.fork()
    if pid == 0:
        os.environ.setdefault("TERM", "xterm-256color")
        try:
            import fcntl
            import termios

            fcntl.ioctl(
                0,
                termios.TIOCSWINSZ,
                struct.pack("HHHH", ns.rows, ns.cols, 0, 0),
            )
        except OSError:
            pass
        os.execv(ns.bin, [ns.bin, *ns.args])

    deadline = time.time() + ns.seconds
    try:
        while time.time() < deadline:
            ready, _, _ = select.select([fd], [], [], 0.5)
            if not ready:
                continue
            try:
                os.read(fd, 65536)
            except OSError:
                break
    finally:
        # Prefer a clean dump path for LD_PRELOAD samplers (SIGUSR1), then TERM.
        for sig in (10, 15, 9):  # SIGUSR1, SIGTERM, SIGKILL
            try:
                os.kill(pid, sig)
            except ProcessLookupError:
                break
            try:
                os.waitpid(pid, os.WNOHANG)
            except ChildProcessError:
                break
            time.sleep(0.2)
        try:
            os.waitpid(pid, 0)
        except ChildProcessError:
            pass
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

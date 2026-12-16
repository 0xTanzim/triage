#!/usr/bin/env python3
"""Hold a triage (or any TUI) binary under a PTY for a fixed duration."""
from __future__ import annotations

import argparse
import os
import pty
import select
import signal
import struct
import sys
import time


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("bin")
    parser.add_argument("args", nargs="*")
    parser.add_argument(
        "--seconds",
        type=float,
        default=float(os.environ.get("TRIAGE_PERF_HOLD_S", "30")),
    )
    parser.add_argument("--rows", type=int, default=int(os.environ.get("TRIAGE_PERF_ROWS", "54")))
    parser.add_argument("--cols", type=int, default=int(os.environ.get("TRIAGE_PERF_COLS", "180")))
    parser.add_argument(
        "--timing-csv",
        default="",
        help="Append read_time_epoch_s,chunk_bytes to this CSV (tick cadence)",
    )
    parser.add_argument("--keys", default="", help="Literal key bytes to send to the child")
    parser.add_argument(
        "--keys-at",
        type=float,
        default=5.0,
        help="Send --keys this many seconds after start",
    )
    parser.add_argument(
        "--pid-file",
        default="",
        help="Write the child (target) PID here so profilers can attach to it",
    )
    parser.add_argument(
        "--notify-usr1",
        action="store_true",
        help="Send SIGUSR1 before SIGTERM (opt-in for uprof dump)",
    )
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
        try:
            os.execv(ns.bin, [ns.bin, *ns.args])
        except OSError as exc:
            print(f"pty_hold: execv failed: {exc}", file=sys.stderr)
            os._exit(127)

    if ns.pid_file:
        with open(ns.pid_file, "w", encoding="utf-8") as fh:
            fh.write(f"{pid}\n")

    timing = None
    if ns.timing_csv:
        existing = os.path.exists(ns.timing_csv) and os.path.getsize(ns.timing_csv) > 0
        timing = open(ns.timing_csv, "a", encoding="utf-8")
        if not existing:
            timing.write("t_epoch_s,chunk_bytes\n")
    deadline = time.time() + ns.seconds
    started = time.time()
    keys_sent = not ns.keys
    child_status: int | None = None
    try:
        while time.time() < deadline:
            if not keys_sent and time.time() - started >= ns.keys_at:
                try:
                    os.write(fd, ns.keys.encode())
                    keys_sent = True
                except OSError:
                    keys_sent = True
            ready, _, _ = select.select([fd], [], [], 0.05)
            if ready:
                try:
                    chunk = os.read(fd, 65536)
                except OSError:
                    break
                if timing is not None and chunk:
                    timing.write(f"{time.time():.6f},{len(chunk)}\n")
                    timing.flush()
            try:
                wpid, status = os.waitpid(pid, os.WNOHANG)
            except ChildProcessError:
                child_status = 0
                break
            if wpid == pid:
                child_status = status
                break
    finally:
        if timing is not None:
            timing.close()
        if child_status is None:
            if ns.notify_usr1:
                try:
                    os.kill(pid, signal.SIGUSR1)
                    time.sleep(0.3)
                except ProcessLookupError:
                    pass
            for sig in (signal.SIGTERM, signal.SIGKILL):
                try:
                    os.kill(pid, sig)
                except ProcessLookupError:
                    break
                time.sleep(0.25)
                try:
                    wpid, status = os.waitpid(pid, os.WNOHANG)
                except ChildProcessError:
                    child_status = 0
                    break
                if wpid == pid:
                    child_status = status
                    break
            if child_status is None:
                try:
                    _wpid, status = os.waitpid(pid, 0)
                    child_status = status
                except ChildProcessError:
                    child_status = 0

    if child_status is None:
        return 0
    if os.WIFEXITED(child_status):
        code = os.WEXITSTATUS(child_status)
        return 0 if code in (0, 143) else code
    if os.WIFSIGNALED(child_status):
        sig = os.WTERMSIG(child_status)
        if sig in (signal.SIGTERM, signal.SIGKILL, signal.SIGINT):
            return 0
        return 128 + sig
    return 1


if __name__ == "__main__":
    raise SystemExit(main())

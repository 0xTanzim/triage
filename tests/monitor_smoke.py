#!/usr/bin/env python3
"""Drives the real cockpit through a pty and asserts what a user would see.

The pty byte stream is replayed into a small screen model, so assertions are
made against the rendered grid rather than escape fragments. Run:

    python3 tests/monitor_smoke.py build/dev/triage

Exit status 0 means every assertion held.
"""
import fcntl
import os
import pty
import re
import select
import signal
import struct
import subprocess
import sys
import termios
import time
import unicodedata

BINARY = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "build/dev/triage")
failures = []


def check(name, condition, detail=""):
    if condition:
        print(f"ok   {name}")
    else:
        failures.append(name)
        print(f"FAIL {name} {detail}")


def panel_present(session, title):
    return title in session.text()


class Screen:
    """Just enough of a terminal to reconstruct the visible grid."""

    def __init__(self, rows=24, cols=80):
        self.rows, self.cols = rows, cols
        self.grid = [[" "] * cols for _ in range(rows)]
        self.styles = [[None] * cols for _ in range(rows)]
        self.fg = None
        self.bg = None
        self.r = self.c = 0
        self.pending = bytearray()

    def resize(self, rows, cols):
        self.rows, self.cols = rows, cols
        self.grid = [[" "] * cols for _ in range(rows)]
        self.styles = [[None] * cols for _ in range(rows)]
        self.r = self.c = 0
        self.pending.clear()

    def feed(self, data):
        # Escape sequences and UTF-8 characters can be split across reads; keep
        # the tail until the next chunk completes it.
        data = self.pending + data
        self.pending = bytearray()
        i, n = 0, len(data)
        while i < n:
            byte = data[i]
            if byte == 0x1B:
                if i + 1 >= n:
                    self.pending = bytearray(data[i:])
                    return
                if data[i + 1] != ord("["):
                    i += 2
                    continue
                j = i + 2
                while j < n and not 0x40 <= data[j] <= 0x7E:
                    j += 1
                if j >= n:
                    self.pending = bytearray(data[i:])
                    return
                self._csi(bytes(data[i + 2:j]).decode("ascii", "replace"), chr(data[j]))
                i = j + 1
                continue
            char, length = self._utf8(data, i)
            if char is None:
                self.pending = bytearray(data[i:])
                return
            i += length
            self._put(char)

    def _utf8(self, data, i):
        if data[i] < 0x80:
            return chr(data[i]), 1
        for length in (2, 3, 4):
            if i + length > len(data):
                return None, 0
            try:
                return bytes(data[i:i + length]).decode("utf-8"), length
            except UnicodeDecodeError:
                continue
        return "?", 1

    def _put(self, char):
        if char == "\r":
            self.c = 0
            return
        if char == "\n":
            self.r = min(self.r + 1, self.rows - 1)
            return
        width = 2 if unicodedata.east_asian_width(char) in ("W", "F") else 1
        if self.r < self.rows and self.c < self.cols:
            self.grid[self.r][self.c] = char
            self.styles[self.r][self.c] = (self.fg, self.bg)
            for k in range(1, width):
                if self.c + k < self.cols:
                    self.grid[self.r][self.c + k] = ""
                    self.styles[self.r][self.c + k] = (self.fg, self.bg)
        self.c += width

    def _csi(self, params, final):
        numbers = []
        if params:
            for part in params.lstrip("?").split(";"):
                numbers.append(int(part) if part.isdigit() else 0)

        def arg(index, default=1):
            return numbers[index] if index < len(numbers) and numbers[index] else default

        if final == "m":
            if not params or params == "0":
                self.fg = None
                self.bg = None
            else:
                parts = params.split(";")
                i = 0
                while i < len(parts):
                    if parts[i] in ("38", "48") and i + 1 < len(parts):
                        mode = parts[i + 1]
                        if mode == "2" and i + 4 < len(parts):
                            rgb = tuple(int(parts[i + 2 + k]) for k in range(3))
                            if parts[i] == "38":
                                self.fg = rgb
                            else:
                                self.bg = rgb
                            i += 5
                            continue
                        if mode == "5" and i + 2 < len(parts):
                            indexed = ("idx", int(parts[i + 2]))
                            if parts[i] == "38":
                                self.fg = indexed
                            else:
                                self.bg = indexed
                            i += 3
                            continue
                    i += 1
        elif final == "H":
            self.r = max(0, min(self.rows - 1, arg(0) - 1))
            self.c = max(0, min(self.cols - 1, arg(1) - 1))
        elif final == "J":
            mode = numbers[0] if numbers else 0
            if mode in (2, 3):
                self.grid = [[" "] * self.cols for _ in range(self.rows)]
            elif mode == 0:
                for c in range(self.c, self.cols):
                    self.grid[self.r][c] = " "
                for r in range(self.r + 1, self.rows):
                    self.grid[r] = [" "] * self.cols
        elif final == "K":
            for c in range(self.c, self.cols):
                self.grid[self.r][c] = " "

    def text(self):
        return "\n".join("".join(row) for row in self.grid)

    def invisible_cells(self):
        """Cells where visible text carries fg == bg, i.e. unreadable."""
        out = []
        for r, row in enumerate(self.grid):
            for c, char in enumerate(row):
                if not char or char == " ":
                    continue
                style = self.styles[r][c]
                if style and style[0] is not None and style[0] == style[1]:
                    out.append((r, c, char, style))
        return out


class Session:
    def __init__(self, args, env=None, rows=54, cols=180, answer_mouse=False):
        self.answer_mouse = answer_mouse
        self.mouse_answered = False
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            if env:
                os.environ.update(env)
            os.execv(BINARY, [BINARY] + args)
        self.buffer = bytearray()
        self.screen = Screen(rows, cols)
        self.resize(rows, cols)

    def read_for(self, seconds):
        end = time.time() + seconds
        while time.time() < end:
            ready, _, _ = select.select([self.fd], [], [], 0.05)
            if ready:
                try:
                    data = os.read(self.fd, 65536)
                except OSError:
                    return
                if not data:
                    return
                if self.answer_mouse and not self.mouse_answered:
                    if b"\x1b[?1006$p" in bytes(self.buffer) + data:
                        os.write(self.fd, b"\x1b[?1006;1$y")
                        self.mouse_answered = True
                self.buffer.extend(data)
                self.screen.feed(data)

    def send(self, text):
        os.write(self.fd, text.encode())

    def resize(self, rows, cols):
        fcntl.ioctl(self.fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
        os.kill(self.pid, signal.SIGWINCH)
        self.screen.resize(rows, cols)

    def text(self):
        return self.screen.text()

    def wait(self, timeout=5.0):
        end = time.time() + timeout
        while time.time() < end:
            pid, status = os.waitpid(self.pid, os.WNOHANG)
            if pid != 0:
                return os.waitstatus_to_exitcode(status)
            self.read_for(0.05)
        return None


def non_ascii(text):
    return sorted({ch for ch in text if ord(ch) >= 128})


def main():
    truecolor = {"TERM": "xterm-256color", "COLORTERM": "truecolor"}

    # --- startup, overview, colour surface -----------------------------------
    session = Session(["--rate", "250ms", "--no-mouse"], truecolor)
    session.read_for(2.2)
    raw = bytes(session.buffer)
    text = session.text()
    check("monitor enters the alternate screen", b"\x1b[?1049h" in raw)
    check("monitor hides the cursor", b"\x1b[?25l" in raw)
    check("monitor frames are synchronized (DEC 2026)",
          b"\x1b[?2026h" in raw and b"\x1b[?2026l" in raw)
    check("topbar names the product", "triage" in text)
    check("overview shows the CPU panel", panel_present(session, "CPU"))
    check("overview shows the memory panel", panel_present(session, "MEMORY"))
    check("overview shows storage", panel_present(session, "STORAGE"))
    check("overview shows network", panel_present(session, "NETWORK"))
    check("overview shows workloads", panel_present(session, "WORKLOADS"))
    check("overview shows the PID table header", "PID" in text and "PROCESS / APP" in text)
    check("footer names all four workspaces",
          all(label in text for label in ("Overview", "Workloads", "Hardware", "I/O & Net")))
    check("topbar carries a wall clock", ":" in text.splitlines()[0])
    check("no visible cell is painted fg == bg", not session.screen.invisible_cells())
    check("the cockpit paints its own canvas", b"\x1b[48;2;" in raw)

    # --- workspaces ----------------------------------------------------------
    session.send("2")
    session.read_for(0.6)
    text = session.text()
    check("workspace 2 is the full workload table",
          "WORKLOADS" in text and "MEMORY" not in text and "STORAGE" not in text)
    check("workspace 2 marks itself active", "[2] Workloads" in text)
    check("workloads shows the lens tab bar",
          "WORKLOADS" in text and "Apps" in text and "Containers" in text and
          "Ports" in text and "Tree" in text and "lens Apps" not in text)
    check("focused workloads shows the lens brackets", "[\u25c0 Apps" in text)

    # Lens navigation: ] cycles Apps -> Containers -> Ports -> Tree -> Apps.
    session.send("]]")
    session.read_for(0.5)
    text = session.text()
    check("] selects the containers lens",
          "CONTAINER" in text and "PROCESS / APP" not in text)
    session.send("]")
    session.read_for(0.5)
    text = session.text()
    check("] selects the ports lens",
          "PORT" in text and "BIND" in text and "APP / PROJECT" in text)
    session.send("]")
    session.read_for(0.5)
    text = session.text()
    check("] selects the tree lens", "PROCESS / APP" in text)
    session.send("]")
    session.read_for(0.5)
    session.send("H")
    session.read_for(0.5)
    check("Shift+H cycles the lens back to Tree", "PROCESS / APP" in session.text())
    session.send("L")
    session.read_for(0.5)
    check("Shift+L returns to Apps", "CONTAINER" not in session.text())

    # Apps expansion is exercised deterministically in test_cockpit.cpp (the
    # selected row on a live host is whatever the user last navigated to).

    session.send("3")
    session.read_for(0.6)
    text = session.text()
    check("workspace 3 is hardware", "FULL SENSOR MATRIX" in text)
    check("workspace 3 keeps the sensor status readable",
          "STATUS" in text or "no sensors reported by this host" in text or "sensors " in text)
    check("workspace 3 shows the CPU card", "CPU" in text)
    session.send("4")
    session.read_for(0.6)
    text = session.text()
    check("workspace 4 is I/O and network",
          "STORAGE" in text and "PORTS & NET" in text)
    check("workspace 4 shows the port lens strip",
          "Dev" in text and "Exposed" in text and "All" in text and "Ifaces" in text)
    check("workspace 4 names socket ownership",
          "BIND" in text and "APP / PROJECT" in text and "OWNER / PARENT" in text)
    check("workspace 4 shows devices and live I/O",
          "DEVICE" in text and "IOPS" in text and "LAT" in text and "TEMP" in text)
    check("workspace 4 accounts for active disk I/O",
          "ACTIVE DISK I/O" in text)
    check("unreadable FDs render a dot, not -/limit", "-/1024" not in text)
    # Lens chords inside [4] stay local: ] reaches Ifaces and back to Dev
    # without leaving the I/O workspace or moving the selection row.
    session.send("\t")
    session.read_for(0.4)
    session.send("]]]]")
    session.read_for(0.5)
    text = session.text()
    check("] cycles the [4] port lenses to Ifaces",
          "IFACE" in text and "RX/s" in text and "TX/s" in text)
    session.send("]")
    session.read_for(0.5)
    check("] wraps the [4] lens back to Dev", "PORTS & NET" in session.text())
    session.send("1")
    session.read_for(0.5)

    # --- filtering -----------------------------------------------------------
    session.send("/")
    session.read_for(0.5)
    text = session.text()
    check("filter prompt names what it filters",
          "filter the active workspace" in text and "Enter apply" in text)
    session.send("zzzz")
    session.read_for(0.3)
    check("filter prompt echoes the query", "zzzz" in session.text())
    session.send("\r")
    session.read_for(0.6)
    text = session.text()
    check("an empty result is stated, not left blank",
          'no workloads match "zzzz"' in text or "no processes match" in text)
    session.send("\x1b")
    session.read_for(0.6)
    check("Esc clears the accepted filter", "zzzz" not in session.text())

    # --- sorting -------------------------------------------------------------
    session.send("2")
    session.read_for(0.4)
    check("default sort marks the CPU column", "CPU%\u25bc" in session.text())
    session.send("s")
    session.read_for(0.5)
    check("s sorts by memory", "MEM\u25bc" in session.text())
    session.send("s")
    session.read_for(0.5)
    check("s continues to the PID column", "PID\u25b2" in session.text())
    session.send("s")
    session.read_for(0.5)
    check("s continues to the name column", "PROCESS / APP\u25b2" in session.text())

    # --- overlays ------------------------------------------------------------
    session.send("?")
    session.read_for(0.6)
    text = session.text()
    check("help replaces the panels", "UNIFIED KEYMAP" in text and "WORKLOADS" not in text)
    check("help lists navigation", "NAVIGATION (ALL PANELS)" in text)
    check("help lists the safe signal binding", "x then t/s/K" in text and "SIGTERM" in text)
    check("help explains the Esc chain", "step back: modal, drawer" in text)
    check("help is not clipped at 180", "q or Ctrl+C" in text and "quit when no modal" in text)
    session.send("\x1b")
    session.read_for(0.5)
    check("Esc restores the panels", "WORKLOADS" in session.text())

    session.send(":")
    session.read_for(0.5)
    text = session.text()
    check("command palette opens", "COMMAND PALETTE" in text)
    check("palette lists commands", "Cycle theme" in text and "Toggle baseline diff" in text)
    session.send("baseline")
    session.read_for(0.3)
    check("palette filters its commands", "baseline" in session.text().lower())
    session.send("\r")
    session.read_for(0.6)
    text = session.text()
    check("palette runs the baseline command", "DIFF" in text and "Baseline locked" in text)
    session.send("b")
    session.read_for(0.5)
    check("baseline clears", "DIFF" not in session.text().splitlines()[0])

    session.send("e")
    session.read_for(0.6)
    text = session.text()
    check("explain drawer names its evidence", "EXPLAIN" in text and "EVIDENCE" in text)
    session.send("\x1b")
    session.read_for(0.4)
    session.send("i")
    session.read_for(0.6)
    check("inspect drawer opens", "INSPECT" in session.text())
    session.send("\x1b")
    session.read_for(0.4)

    session.send("x")
    session.read_for(0.5)
    text = session.text()
    check("signal confirmation names the target and every action",
          "SAFE PROCESS SIGNAL" in text and "SIGTERM" in text and "SIGKILL" in text and
          "[Esc] cancel" in text)
    session.send("\x1b")
    session.read_for(0.4)
    check("Esc cancels the signal", "SAFE PROCESS SIGNAL" not in session.text())

    session.send("p")
    session.read_for(0.6)
    text = session.text()
    check("replay is visible", "REPLAY -0.00s" in text and "[/] scrub" in text)
    session.send("[")
    session.read_for(0.5)
    age = re.search(r"REPLAY -([0-9.]+)s", session.text())
    check("replay scrubs back to an older real-time sample",
          age is not None and float(age.group(1)) > 0.0,
          session.text())
    session.send("p")
    session.read_for(0.4)
    check("replay returns to live", "REPLAY" not in session.text())
    session.send(" ")
    session.read_for(0.4)
    check("pause is visible", "PAUSED" in session.text())
    session.send(" ")
    session.read_for(0.4)

    # --- focus, zoom, themes -------------------------------------------------
    session.send("z")
    session.read_for(0.5)
    text = session.text()
    check("zoom spans one panel", "ZOOM [Esc]" in text and "WORKLOADS" in text)
    check("zoom hides the other panels", "MEMORY" not in text and "STORAGE" not in text)
    session.send("\x1b")
    session.read_for(0.5)
    check("Esc restores the panels",
          "ZOOM [Esc]" not in session.text() and "WORKLOADS" in session.text())

    session.send("t")
    session.read_for(0.5)
    check("theme key reports the new theme", "Theme: light" in session.text())
    session.send("t")
    session.read_for(0.5)
    check("theme cycles to TTY-16", "Theme: tty-16" in session.text())
    session.send("t")
    session.read_for(0.5)
    check("theme cycles back to dark", "Theme: dark" in session.text())

    # --- mouse (only when the terminal emulator answered the probe) ----------
    mouse_session = Session(["--rate", "250ms"], truecolor, answer_mouse=True)
    mouse_session.read_for(1.8)
    if b"\x1b[?1006h" in bytes(mouse_session.buffer) or b"\x1b[?1000h" in bytes(
            mouse_session.buffer):
        lines = mouse_session.text().splitlines()
        header = next((i for i, line in enumerate(lines)
                       if "PROCESS / APP" in line and "MEM" in line), None)
        check("mouse-enabled header exists", header is not None)
        if header is not None:
            column = lines[header].index("MEM")
            mouse_session.send(f"\x1b[<0;{column + 1};{header + 1}M")
            mouse_session.read_for(0.6)
            check("clicking the MEM header sorts by memory",
                  "MEM\u25bc" in mouse_session.text() or "MEM\u25b2" in mouse_session.text())
    else:
        print("skip mouse checks (terminal did not answer the DECRPM probe)")
    mouse_session.send("q")
    mouse_session.wait(timeout=3.0)

    # --- responsive breakpoints ---------------------------------------------
    session.send("1")
    session.read_for(0.5)
    session.resize(30, 100)
    session.read_for(0.8)
    text = session.text()
    check("100x30 keeps workloads and the footer",
          "WORKLOADS" in text and "Overview" in text)
    session.resize(24, 80)
    session.read_for(0.8)
    check("80x24 keeps workloads", "WORKLOADS" in session.text())
    session.resize(15, 60)
    session.read_for(0.8)
    text = session.text()
    check("60x15 collapses to the workload table",
          "WORKLOADS" in text and "MEMORY" not in text)
    session.resize(10, 50)
    session.read_for(0.8)
    check("the minimum size still renders", "WORKLOADS" in session.text())
    check("the lens strip survives the minimum width",
          "Apps" in session.text() and "Tree" in session.text())
    session.resize(8, 40)
    session.read_for(0.8)
    text = session.text()
    check("below the minimum the app states the minimum",
          "needs at least 50x10" in text and "40x8" in text)
    session.resize(54, 180)
    session.read_for(0.8)
    check("growing restores the full overview", "MEMORY" in session.text())

    session.send("q")
    status = session.wait()
    tail = bytes(session.buffer)
    check("q exits with status 0", status == 0, f"got {status}")
    check("quit restores the cursor", b"\x1b[?25h" in tail)
    check("quit leaves the alternate screen", b"\x1b[?1049l" in tail)

    # --- signals restore the terminal ---------------------------------------
    for sig, name in ((signal.SIGINT, "SIGINT"), (signal.SIGTERM, "SIGTERM"),
                      (signal.SIGHUP, "SIGHUP")):
        signalled = Session(["--rate", "250ms", "--no-mouse"], truecolor)
        signalled.read_for(1.2)
        os.kill(signalled.pid, sig)
        status = signalled.wait()
        tail = bytes(signalled.buffer)
        check(f"{name} exits", status is not None, f"got {status}")
        check(f"{name} restores the cursor", b"\x1b[?25h" in tail)
        check(f"{name} leaves the alternate screen", b"\x1b[?1049l" in tail)

    # --- ASCII fallback ------------------------------------------------------
    ascii_session = Session(["--rate", "250ms", "--no-mouse", "--ascii"], truecolor)
    ascii_session.read_for(1.6)
    check("--ascii draws no non-ASCII glyphs", not non_ascii(ascii_session.text()),
          ", ".join(non_ascii(ascii_session.text())))
    check("--ascii still shows the cockpit", "WORKLOADS" in ascii_session.text())
    ascii_session.send("?")
    ascii_session.read_for(0.6)
    check("--ascii help replaces the panels",
          "UNIFIED KEYMAP" in ascii_session.text() and "WORKLOADS" not in ascii_session.text())
    ascii_session.send("\x1b")
    ascii_session.read_for(0.4)
    ascii_session.send("q")
    check("ascii session exits cleanly", ascii_session.wait() == 0)

    # --- CLI -----------------------------------------------------------------
    not_tty = subprocess.run([BINARY], capture_output=True, text=True, timeout=30,
                             check=False)
    check("no tty is a loud usage error", not_tty.returncode == 2 and
          "needs a terminal" in not_tty.stderr)
    help_run = subprocess.run([BINARY, "--help"], capture_output=True, text=True,
                              timeout=30, check=False)
    check("--help exits 0 and names the keys",
          help_run.returncode == 0 and "Usage:" in help_run.stdout and
          "workspaces" in help_run.stdout)
    version = subprocess.run([BINARY, "--version"], capture_output=True, text=True,
                             timeout=30, check=False)
    check("--version names triage and C++26",
          version.returncode == 0 and "triage 1.0.0" in version.stdout and
          "standard: C++26" in version.stdout)
    bad_interval = subprocess.run([BINARY, "--rate", "5x"], capture_output=True,
                                  text=True, timeout=30, check=False)
    check("an invalid interval is a usage error",
          bad_interval.returncode == 2 and "invalid interval" in bad_interval.stderr)
    bad_option = subprocess.run([BINARY, "--nope"], capture_output=True, text=True,
                                timeout=30, check=False)
    check("an unknown option is a usage error",
          bad_option.returncode == 2 and "unknown option" in bad_option.stderr)

    # --- startup fault injection (debug builds only) -------------------------
    failing = Session(["--rate", "250ms", "--no-mouse"],
                      {**truecolor, "TRIAGE_TEST_FAIL_AFTER_INIT": "1"})
    failing.read_for(1.2)
    status = failing.wait(timeout=0.5)
    if status is None:
        print("skip startup-failure checks (binary has no fault injection)")
        os.kill(failing.pid, signal.SIGTERM)
        failing.wait()
    else:
        tail = bytes(failing.buffer)
        check("startup failure exits 1", status == 1, f"got {status}")
        check("startup failure restores the cursor", b"\x1b[?25h" in tail)
        check("startup failure leaves the alternate screen", b"\x1b[?1049l" in tail)

    print()
    if failures:
        print(f"{len(failures)} failure(s): {', '.join(failures)}")
        return 1
    print("all cockpit checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())

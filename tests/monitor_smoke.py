#!/usr/bin/env python3
"""Drives the real dashboard through a pty and asserts observable behaviour.

The pty byte stream is replayed into a small screen model, so assertions are
made against what a user would actually see rather than against escape-code
fragments. Run: python3 tests/monitor_smoke.py <path-to-vitals>
Exit status 0 means every assertion held.
"""
import fcntl
import json
import os
import pty
import re
import select
import signal
import struct
import subprocess
import sys
import termios
import tempfile
import time
import unicodedata

BINARY = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "build/dev/vitals")
failures = []


def host_reports_gpus():
    """What this host's GPU section actually reports, from `vitals info`.

    The dashboard can only show adapters the sampler sees, so the pty assertions
    for the GPU card are conditional on the product's own one-shot report
    instead of a duplicated /sys walk in Python.
    """
    try:
        out = subprocess.run([BINARY, "info", "--only", "gpu"], capture_output=True,
                             text=True, timeout=30, check=False).stdout
    except (OSError, subprocess.SubprocessError):
        return None
    adapters = []
    for line in out.splitlines():
        if not line.strip().startswith("gpu "):
            continue
        body = " ".join(line.strip()[len("gpu "):].split())
        if body.startswith("\u2014") or body.startswith("- "):
            continue  # the section is down or absent, not a silent card
        adapters.append(body)
    return adapters


def host_environment_speaks():
    """True when this host reports a container/VM/WSL marker or a cgroup limit.

    `bare metal` is the detail string the collector writes when it found
    nothing worth saying, so it means the monitor must render no strip.
    """
    try:
        out = subprocess.run([BINARY, "info", "--only", "environment"], capture_output=True,
                             text=True, timeout=30, check=False).stdout
    except (OSError, subprocess.SubprocessError):
        return None
    for line in out.splitlines():
        if not line.strip().startswith("env "):
            continue
        body = " ".join(line.strip()[len("env "):].split())
        if body.startswith("\u2014") or body.startswith("- "):
            return False
        return "bare metal" not in body
    return None


def host_absent_sections():
    """Reasons `vitals info --plain --explain` reports for absent sections.

    The overlay must name exactly those reasons for this host, so the pty
    assertion derives them from the product's own one-shot report instead of
    duplicating a /sys walk in Python.
    """
    try:
        out = subprocess.run([BINARY, "info", "--plain", "--explain"], capture_output=True,
                             text=True, timeout=30, check=False).stdout
    except (OSError, subprocess.SubprocessError):
        return []
    return [m.group(1).strip() for line in out.splitlines()
            if (m := re.match(r"^\w+\s+-\s+\[([^:]+): (.+)\]", line.strip()))]


def hidden_names(text):
    """The panel names the footer reports as hidden, or an empty set."""
    match = re.search(r"\[\+\d+ hidden: ([a-z ]+)\]", text)
    return set(match.group(1).split()) if match else set()

# Tokens only the data panels print: process badge and headings, memory gauges.
# The overlays talk about sections in lowercase, so the uppercase headings and
# the size units are unambiguous witnesses of panel content showing through.
PANEL_TOKENS = ("procs", "GiB", "PID", "USER", "MEMORY", "PROCESSES")


def overlay_interior(session):
    """The rows and columns an overlay must own: its border excluded."""
    lines = session.text().splitlines()
    if len(lines) < 4:
        return ""
    return "\n".join(row[1:-1] for row in lines[2:-2])


def check_overlay_clears(session, label):
    interior = overlay_interior(session)
    leaked = [token for token in PANEL_TOKENS if token in interior]
    check(f"{label} clears the panels", not leaked, "leaked " + ", ".join(leaked))


def panel_interior(session, title):
    """The content rows of the box whose border carries `title`, or []."""
    lines = session.text().splitlines()
    start = None
    for i, line in enumerate(lines):
        if title in line and ("\u250c" in line or line.lstrip().startswith("+")):
            start = i
            break
    if start is None:
        return []
    rows = []
    for line in lines[start + 1:]:
        if "\u2514" in line or line.lstrip().startswith("+"):
            break
        rows.append(line)
    return rows


def core_coverage(session):
    """(cN labels, glyph count, summary tier) visible in the CPU panel.

    The summary tier also carries a sparkline in its header row, and sparkline
    cells are the same block glyphs a heat strip uses — so the tier itself has
    to be detected, or the sparkline would masquerade as core representation.
    """
    rows = panel_interior(session, "CPU")
    labels = {int(m.group(1)) for row in rows for m in re.finditer(r"c(\d+)", row)}
    summary = any("shown" in row for row in rows)
    glyphs = sum(1 for row in rows for ch in row if ch in "\u2581\u2582\u2583\u2584\u2585\u2586\u2587\u2588")
    return labels, glyphs, summary


def check_core_representation(session, width, cpu_count, label):
    """Every core visible at `width` columns, or a summary only when unavoidable."""
    labels, glyphs, summary = core_coverage(session)
    if labels:
        check(f"{label} shows every core as a cell",
              all(i in labels for i in range(cpu_count)),
              "missing " + ", ".join(f"c{i}" for i in range(cpu_count) if i not in labels))
        return
    if not summary and glyphs >= cpu_count:
        check(f"{label} shows every core as a heat glyph", True)
        return
    # At 80 columns a strip of `cpu_count` cores needs ceil(count / 76) rows. A
    # host with more cores than that cannot expect a strip in the narrow
    # layout; every other host must not fall back to the summary while it fits.
    strip_rows = (cpu_count + 75) // 76
    if strip_rows > 2:
        check(f"{label} counts the cores it cannot draw", summary)
        return
    check(f"{label} represents every core", False,
          f"summary tier instead ({glyphs} glyphs, shown={summary}) where the strip fits")


def check_gpu_card(text, adapters):
    """Asserts the GPU card against what `vitals info` reports for this host.

    With only PCI ids readable the card and the info line agree exactly; when a
    model name is known the card leads with it, so the vendor token is what is
    comparable from the outside.
    """
    for body in adapters:
        if "model unavailable" in body:
            prefix = body.split(" \u00b7 ")[0]
            check(f"gpu card lists {prefix}", prefix in text)
        else:
            vendor = body.split()[0]
            check(f"gpu card lists vendor {vendor}", vendor in text)
    expected = f"{len(adapters)} adapters" if len(adapters) > 1 else "1 adapter"
    check(f"gpu card counts {expected}", expected in text)


def check(name, condition, detail=""):
    if condition:
        print(f"ok   {name}")
    else:
        failures.append(name)
        print(f"FAIL {name} {detail}")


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
                return None, 0  # incomplete, wait for the next chunk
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
            # SGR: track the truecolor foreground/background so invisible-text
            # regressions (fg == bg, once the canvas was painted in the body
            # text colour) can be caught by assertion instead of by eye.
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
    def __init__(self, args, env=None, rows=40, cols=120):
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


def main():
    try:
        with open("/proc/stat", encoding="ascii") as proc_stat:
            cpu_count = sum(
                1 for line in proc_stat if line.startswith("cpu") and line[3:4].isdigit())
    except OSError:
        cpu_count = 0
    # Truecolor capabilities so the colour assertions below actually exercise
    # the SGR stream; without them the app emits no colours at all.
    session = Session(["monitor", "--interval", "250ms", "--no-mouse"],
                      {"TERM": "xterm-256color", "COLORTERM": "truecolor"})
    session.read_for(2.0)
    raw = bytes(session.buffer)
    text = session.text()
    check("dashboard renders CPU panel", "CPU" in text)
    check("dashboard renders memory panel", "MEMORY" in text)
    check("dashboard renders disk panel", "DISK" in text)
    check("dashboard renders network panel", "NETWORK" in text)
    check("dashboard renders process table", "PROCESSES" in text)
    check("dashboard shows a PID column", "PID" in text)
    check("dashboard shows load in the header", "load " in text)
    check("dashboard shows uptime in the header", "up " in text)
    check("header shows the active interval", "250ms" in text)
    check("dashboard paints its canvas", b"\x1b[48;2;" in raw)
    check("no cell is painted with fg equal to bg", not session.screen.invisible_cells())
    check("dashboard enters the alternate screen", b"\x1b[?1049h" in raw)
    check("dashboard hides the cursor", b"\x1b[?25l" in raw)

    # Context cards are host-conditional: the monitor may only show what the
    # sampler reports, so the expected surface is derived from `vitals info`.
    # At 80x24 the cards are the first sacrifice, so they are either visible or
    # named in the footer — never silently missing.
    host_gpus = host_reports_gpus()
    host_env = host_environment_speaks()
    if host_gpus:
        check("gpu card is visible or named as hidden at 80x24",
              "GPU" in text or "gpu" in hidden_names(text))
    else:
        check("gpu-less host shows no gpu surface",
              "GPU" not in text and "gpu" not in hidden_names(text))
    if host_env:
        check("environment strip is visible or named as hidden at 80x24",
              "ENVIRONMENT" in text or "environment" in hidden_names(text))
    else:
        check("bare-metal host shows no environment surface",
              "ENVIRONMENT" not in text and "environment" not in hidden_names(text))

    session.send("p")
    session.read_for(0.6)
    text = session.text()
    check("pause is visible", "[PAUSED" in text)
    check("pause shows when the values were taken", "PAUSED @" in text)
    session.send("p")
    session.read_for(0.4)

    session.send("/zzzz\r")
    session.read_for(0.8)
    check("filter shows a no-match state", "no match for 'zzzz'" in session.text())

    session.send("/")
    session.read_for(0.3)
    session.send("\x7f\x7f\x7f\x7f\r")  # erase and accept: full list returns
    session.read_for(0.6)
    check("clearing the filter restores the list",
          "no match" not in session.text() and "PROCESSES" in session.text())

    # Filter mode must be visible and escapable: the prompt names the mode,
    # echoes the text, and shows the keys that leave it.
    session.send("/zz")
    session.read_for(0.5)
    text = session.text()
    check("filter prompt shows while typing", "filter: zz_" in text)
    session.send("q")
    session.read_for(0.5)
    text = session.text()
    check("q types into the filter", "filter: zzq_" in text)
    check("q inside the filter does not quit", "PROCESSES" in text)
    session.send("\x1b")
    session.read_for(0.6)
    text = session.text()
    check("esc leaves filter mode and restores the list",
          "filter: " not in text and "no match" not in text and "PROCESSES" in text)

    session.send("/zz\r")
    session.read_for(0.6)
    text = session.text()
    check("accepted filter is named on the panel", "filter: zz" in text)
    session.send("/")
    session.read_for(0.3)
    session.send("\x7f\x7f\r")  # erase the reopened text and accept: cleared
    session.read_for(0.6)
    text = session.text()
    check("clearing the filter removes the badge",
          "filter:" not in text and "PROCESSES" in text)

    session.send("s")
    session.read_for(0.4)
    # The sort mark is an arrow in a UTF-8 terminal and ^/v in ASCII mode.
    text = session.text()
    check("sort moves to the memory column",
          "MEMv" in text or "MEM\u25bc" in text)
    session.send("r")
    session.read_for(0.4)
    text = session.text()
    check("reverse flips the sort glyph",
          "MEM^" in text or "MEM\u25b2" in text)

    session.send("?")
    session.read_for(0.6)
    text = session.text()
    check("help lists every binding",
          "KEYS" in text and "filter processes" in text and "close this help" in text)
    check("help lists the core detail entry", "inspect every core" in text)
    check("help hides the data panels", "MEMORY" not in text)
    check_overlay_clears(session, "help")
    session.resize(24, 100)
    session.read_for(0.8)
    check("help survives a resize", "KEYS" in session.text())
    check_overlay_clears(session, "help at 100x24")
    session.resize(40, 120)
    session.read_for(0.8)
    session.send("dddddd")  # page to the end of the binding table
    session.read_for(0.6)
    check("help reaches the detail bindings", "close the core detail" in session.text())
    session.send("q")
    session.read_for(0.5)
    check("closing help restores the dashboard", "MEMORY" in session.text())

    session.send("t")
    session.read_for(0.6)
    check("theme toggle is visible", "[light]" in session.text())
    session.send("t")
    session.read_for(0.6)
    check("theme toggle reaches high contrast", "[HC]" in session.text())
    session.send("t")
    session.read_for(0.3)

    # Panel zoom: z spans the focused panel across the interior, the footer
    # names the restore gesture, the number keys move the zoom, and Esc
    # restores every panel. Zoom is not a mode, so theme/sort keys still work.
    session.send("z")
    session.read_for(0.6)
    text = session.text()
    check("zoom spans the focused panel alone",
          "CPU" in text and "MEMORY" not in text and "PROCESSES" not in text)
    check("zoomed footer names the restore key", "z restore all panels" in text)
    check("zoomed footer names no hidden panels", "hidden" not in text)
    session.send("2")
    session.read_for(0.6)
    text = session.text()
    check("number key moves the zoom", "MEMORY" in text and "CPU" not in text)
    check("zoom survives a focus move", "z restore all panels" in text)
    session.send("t")
    session.read_for(0.5)
    check("theme still works while zoomed", "[light]" in session.text())
    session.send("t")
    session.read_for(0.5)
    session.send("\x1b")
    session.read_for(0.6)
    text = session.text()
    check("esc restores every panel",
          "MEMORY" in text and "PROCESSES" in text and "z restore" not in text)
    session.send("t")  # the theme cycled into high contrast while zoomed
    session.read_for(0.3)

    # Explain overlay: e states what the sampler actually managed to read for
    # the snapshot on screen — current/absent per section with the reason and
    # source, tier ages, the sampling window.
    session.send("e")
    session.read_for(0.6)
    text = session.text()
    check("explain overlay replaces the panels",
          "EXPLAIN" in text and "MEMORY" not in text and "PROCESSES" not in text)
    check("explain overlay keeps the header and footer",
          "load " in text and "focus:" in text)
    check_overlay_clears(session, "explain")
    check("explain names the sampling window", "sampling window" in text)
    check("explain names a current section", "current" in text)
    absent_reasons = host_absent_sections()
    if absent_reasons:
        check("explain names this host's absent sections with their reasons",
              all(reason in text for reason in absent_reasons) and "absent" in text,
              "missing " + ", ".join(r for r in absent_reasons if r not in text))
    else:
        check("explain lists the non-focusable sections too",
              "gpu" in text and "environment" in text)
    session.send("\x1b")
    session.read_for(0.5)
    text = session.text()
    check("esc closes the explain overlay",
          "EXPLAIN" not in text and "MEMORY" in text)

    # Paused, the overlay explains the frozen snapshot; the footer keeps the
    # paused-at timestamp visible while it is open.
    session.send("p")
    session.read_for(0.4)
    session.send("e")
    session.read_for(0.6)
    text = session.text()
    check("paused explain keeps the frozen timestamp visible", "[PAUSED @" in text)
    check("paused explain names the frozen sections", "current" in text)
    session.send("\x1b")
    session.read_for(0.4)
    session.send("p")
    session.read_for(0.3)

    session.send("5")
    session.read_for(0.5)
    check("number key focuses the process panel", "focus:processes" in session.text())
    session.send("1")
    session.read_for(0.3)

    session.send("\x1b[<0;5;3M")  # left click inside the CPU panel
    session.read_for(0.5)
    check("mouse click focuses a panel", "focus:cpu" in session.text())

    # Find the process heading row on screen rather than assuming the layout.
    lines = session.text().splitlines()
    heading = next(i for i, line in enumerate(lines) if "PID" in line and "USER" in line)
    user_column = lines[heading].index("USER")
    session.send(f"\x1b[<0;{user_column + 1};{heading + 1}M")
    session.read_for(0.5)
    text = session.text()
    check("clicking a column header sorts by it",
          "USER^" in text or "USER\u25b2" in text)

    # Per-core detail: Enter acts on the focused CPU panel, scrolling reaches
    # the end, the modal ignores the mouse, and q closes without quitting.
    session.send("1")
    session.read_for(0.3)
    session.send("\r")
    session.read_for(0.7)
    text = session.text()
    check("Enter opens the per-core detail view", "CORES" in text and "Esc back" in text)
    check("detail replaces the data panels", "MEMORY" not in text)
    check_overlay_clears(session, "core detail")
    if cpu_count > 0:
        check("detail lists the first core", "c0" in text)
        session.send("G")
        session.read_for(0.5)
        text = session.text()
        check("detail reaches the last core", f"of {cpu_count}" in text)
    session.send("\x1b[<0;5;9M")  # click where the memory panel used to be
    session.read_for(0.4)
    text = session.text()
    check("detail is modal to the mouse", "CORES" in text and "focus:cpu" in text)
    session.send("q")
    session.read_for(0.6)
    text = session.text()
    check("q closes the detail without quitting",
          "MEMORY" in text and "CORES" not in text)

    # A large terminal must show every core the CPU reports, not the first
    # handful; 8 threads is the smallest common many-core layout.
    session.resize(48, 240)
    session.read_for(1.0)
    text = session.text()
    check("big terminal shows every core",
          all(f"c{i}" in text for i in range(8)),
          "missing " + ", ".join(f"c{i}" for i in range(8) if f"c{i}" not in text))
    check("wide layout keeps the process table", "PROCESSES" in text)
    check("wide terminal stays readable", not session.screen.invisible_cells())
    # The wide layout has room for the context cards; what they say must match
    # the host, and a silent environment stays silent on bare metal.
    if host_gpus:
        check("gpu card is visible in the wide layout", " GPU " in text)
        check_gpu_card(text, host_gpus)
    else:
        check("gpu-less host shows no gpu card in the wide layout", " GPU " not in text)
    if host_env:
        check("environment card is visible in the wide layout", "ENVIRONMENT" in text)
    else:
        check("bare-metal host shows no environment card in the wide layout",
              "ENVIRONMENT" not in text)
    if "SENSORS" in text:
        sensor_rows = panel_interior(session, "SENSORS")
        blank = [row for row in sensor_rows if not row[1:-1].strip()]
        check("sensor card has no blank interior row", not blank,
              f"{len(blank)} blank row(s)")
    else:
        print("skip sensor card row check (host exposes no sensors)")
    session.resize(40, 120)
    session.read_for(0.6)

    # The audit's P1: at 80x24 the CPU used to fall to the summary tier while
    # the heat strip fit. Every core the kernel reports must be visible as a
    # numeric cell or a strip glyph, never merely counted.
    session.resize(24, 80)
    session.read_for(0.8)
    if cpu_count > 0:
        check_core_representation(session, 80, cpu_count, "80x24")
    # The exact height the audit caught: at 80x20 the old sacrifice order spent
    # the CPU rows before compacting disk and network, leaving "0/8 shown".
    session.resize(20, 80)
    session.read_for(0.8)
    if cpu_count > 0:
        check_core_representation(session, 80, cpu_count, "80x20")
    session.resize(40, 120)
    session.read_for(0.6)

    session.buffer.clear()
    session.resize(14, 60)
    session.read_for(0.8)
    text = session.text()
    check("short terminal summarises disk and network", " DISK " in text and " NET " in text)
    check("short terminal keeps the process table", "PROCESSES" in text)
    check("short terminal stays within its width",
          all(len(line) <= 60 for line in text.splitlines()))

    session.resize(8, 50)
    session.read_for(0.8)
    check("below-minimum size shows a message", "too small" in session.text())

    session.resize(40, 120)
    session.read_for(0.6)
    check("restores the full layout after growing", "MEMORY" in session.text())

    session.send("q")
    status = session.wait()
    check("q exits with status 0", status == 0, f"got {status}")

    for sig, name in ((signal.SIGINT, "SIGINT"), (signal.SIGTERM, "SIGTERM"),
                      (signal.SIGHUP, "SIGHUP")):
        session = Session(["monitor", "--interval", "250ms", "--no-mouse"])
        session.read_for(1.2)
        os.kill(session.pid, sig)
        status = session.wait()
        tail = bytes(session.buffer)
        check(f"{name} exits", status is not None, f"got {status}")
        check(f"{name} restores the cursor", b"\x1b[?25h" in tail)
        check(f"{name} leaves the alternate screen", b"\x1b[?1049l" in tail)

    # Glyph fallback: a non-UTF-8 locale selects the ASCII glyph set, and the
    # overlay replacement holds there too — no panel text through the box.
    ascii_session = Session(["monitor", "--interval", "250ms", "--no-mouse"],
                            {"TERM": "xterm-256color", "COLORTERM": "truecolor",
                             "LC_ALL": "C", "LANG": "C", "LC_CTYPE": "C"})
    ascii_session.read_for(1.5)
    ascii_text = ascii_session.text()
    check("ascii session draws no unicode glyphs",
          all(ord(ch) < 128 for ch in ascii_text))
    ascii_session.send("?")
    ascii_session.read_for(0.7)
    ascii_text = ascii_session.text()
    check("ascii help replaces the panels",
          "KEYS" in ascii_text and "MEMORY" not in ascii_text)
    check_overlay_clears(ascii_session, "ascii help")
    ascii_session.send("q")
    ascii_session.read_for(0.4)
    ascii_session.send("q")
    check("ascii session exits cleanly", ascii_session.wait() == 0)

    # Panel selection: --only narrows the dashboard to the named panels using
    # the info vocabulary; the header and footer stay.
    narrowed = Session(["monitor", "--only", "cpu,network", "--interval", "250ms",
                        "--no-mouse"])
    narrowed.read_for(1.5)
    text = narrowed.text()
    check("--only keeps the selected panels", "CPU" in text and "NETWORK" in text)
    check("--only drops the unselected panels",
          "MEMORY" not in text and " DISK " not in text and "PROCESSES" not in text)
    check("--only keeps the header and footer", "load " in text and "focus:" in text)
    check("--only names no hidden panels", "hidden" not in text)
    narrowed.send("q")
    check("--only session exits cleanly", narrowed.wait() == 0)

    # A config file drives theme and interval; a flag would win over it, but
    # this run passes none, so what the file says is what the header shows.
    with tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False) as conf:
        conf.write("theme = light\ninterval = 1s\n")
        conf_path = conf.name
    try:
        configured = Session(["monitor", "--config", conf_path, "--no-mouse"])
        configured.read_for(1.5)
        text = configured.text()
        check("config theme applies", "[light]" in text)
        check("config interval applies", "1s" in text)
        check("config run paints no canvas", not configured.screen.invisible_cells())
        configured.send("q")
        check("config session exits cleanly", configured.wait() == 0)
    finally:
        os.unlink(conf_path)

    # A broken config must be a loud usage error naming the file and line,
    # never a silently-defaulted run.
    with tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False) as bad_conf:
        bad_conf.write("theme = light\ninterval = 5x\n")
        bad_path = bad_conf.name
    try:
        broken = subprocess.run([BINARY, "monitor", "--config", bad_path],
                                capture_output=True, text=True, timeout=30, check=False)
        check("invalid config is a usage error", broken.returncode == 2,
              f"got {broken.returncode}")
        check("invalid config names the file, line and problem",
              bad_path in broken.stderr and "2: " in broken.stderr and
              "invalid interval" in broken.stderr)
    finally:
        os.unlink(bad_path)
    check("count without batch is a usage error",
          subprocess.run([BINARY, "monitor", "--count", "1"], capture_output=True,
                         check=False).returncode == 2)
    system_only = subprocess.run([BINARY, "monitor", "--only", "system"], capture_output=True,
                                 text=True, timeout=30, check=False)
    check("--only system explains the header",
          system_only.returncode == 2 and "header is always shown" in system_only.stderr)

    # Batch mode: the monitor's no-terminal face. One divider per sample, the
    # info line shapes under it, no escapes, quiet stderr, and a bounded run.
    batch = subprocess.run([BINARY, "monitor", "--batch", "--count", "2",
                            "--interval", "250ms"],
                           capture_output=True, text=True, timeout=30, check=False)
    check("batch exits 0 without a terminal", batch.returncode == 0,
          f"got {batch.returncode}")
    check("batch writes one divider per sample", batch.stdout.count("--- ") == 2)
    check("batch prints no escape sequences", "\x1b" not in batch.stdout)
    check("batch keeps stderr quiet on success", batch.stderr == "")
    body = batch.stdout.split(" ---\n", 1)[1] if " ---\n" in batch.stdout else ""
    check("batch sample carries the info line shapes",
          body.startswith("host ") and "cpu" in body and "mem" in body)
    batch_json = subprocess.run([BINARY, "monitor", "--batch", "--json", "--count", "3",
                                 "--interval", "250ms"],
                                capture_output=True, text=True, timeout=30, check=False)
    json_lines = [line for line in batch_json.stdout.splitlines() if line.strip()]
    check("batch json writes one document per sample", len(json_lines) == 3,
          f"got {len(json_lines)} lines")
    try:
        documents = [json.loads(line) for line in json_lines]
        check("batch json documents parse and carry sampled_at",
              all("sampled_at" in document for document in documents))
        check("batch json writes no escapes", "\x1b" not in batch_json.stdout)
    except json.JSONDecodeError:
        check("batch json documents parse", False)

    # Fault injection is compiled into debug builds only. On a release binary
    # the variable is ignored, so the probe stays alive and the three checks are
    # skipped rather than reported as failures.
    failing = Session(["monitor", "--interval", "250ms", "--no-mouse"],
                      {"VITALS_TEST_FAIL_AFTER_INIT": "1"})
    failing.read_for(1.0)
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
    print("all dashboard checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())

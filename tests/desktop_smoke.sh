#!/usr/bin/env bash
# Real-desktop smoke test through agent-desktop (AT-SPI).
#
# It launches `vitals monitor` in a real terminal window, verifies that the
# window appears and the process survives, then terminates it and verifies the
# window is gone. Text-level rendering is verified by tests/monitor_smoke.py;
# this script proves the app starts, runs and exits inside a real desktop
# terminal rather than a pty.
#
# Skips with exit 0 and a clear message when there is no graphical session, no
# agent-desktop, or no supported terminal.
set -euo pipefail

BIN="${1:-build/release/vitals}"
BIN="$(cd "$(dirname "$BIN")" && pwd)/$(basename "$BIN")"
TITLE="vitals-desktop-smoke"
TERMINAL="${VITALS_TERMINAL:-ptyxis}"

skip() { echo "SKIP: $*"; exit 0; }
fail() { echo "FAIL: $*"; exit 1; }

command -v agent-desktop >/dev/null || skip "agent-desktop is not installed"
[ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ] || skip "no graphical session"
[ -x "$BIN" ] || fail "binary not found: $BIN"
command -v "$TERMINAL" >/dev/null || skip "terminal '$TERMINAL' is not installed"
command -v jq >/dev/null || skip "jq is not installed"

agent-desktop status >/dev/null 2>&1 || skip "agent-desktop cannot reach the accessibility bus"

pid=""
cleanup() {
  if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
    kill -TERM "$pid" 2>/dev/null || true
  fi
}
trap cleanup EXIT

# Remember matching processes so only the instance this script starts is
# signalled later, never one the user is already running.
before="$(pgrep -f -- "$BIN monitor" 2>/dev/null || true)"

"$TERMINAL" --new-window --title "$TITLE" -- bash -lc "exec '$BIN' monitor --interval 1s" \
  >/dev/null 2>&1 &

# Wait for the window to appear (AT-SPI announces it after the app maps it).
window=""
for _ in $(seq 1 20); do
  sleep 0.5
  window="$(agent-desktop list-windows 2>/dev/null |
    jq -r --arg t "$TITLE" '.data[]? | select(.title == $t) | .id' | head -1)"
  [ -n "$window" ] && break
done
[ -n "$window" ] || fail "the terminal window never appeared"

# The window maps before the login shell has exec'd the app, so the new pid can
# appear a moment after the window does. Poll instead of racing a single check.
pid=""
for _ in $(seq 1 20); do
  pid="$(comm -13 <(printf '%s\n' "$before" | sort -u) \
    <(pgrep -f -- "$BIN monitor" 2>/dev/null | sort -u) | head -1 || true)"
  [ -n "$pid" ] && break
  sleep 0.5
done
[ -n "$pid" ] || fail "the monitor process is not running"

sleep 3
kill -0 "$pid" 2>/dev/null || fail "the monitor exited unexpectedly"
echo "ok   vitals runs in a real terminal window"

kill -TERM "$pid"
for _ in $(seq 1 20); do
  kill -0 "$pid" 2>/dev/null || break
  sleep 0.25
done
kill -0 "$pid" 2>/dev/null && fail "the monitor did not exit on SIGTERM"
echo "ok   vitals exits cleanly on SIGTERM"
pid=""

for _ in $(seq 1 20); do
  sleep 0.25
  remaining="$(agent-desktop list-windows 2>/dev/null |
    jq -r --arg t "$TITLE" '.data[]? | select(.title == $t) | .id' | head -1)"
  [ -z "$remaining" ] && break
done
[ -z "${remaining:-}" ] || fail "the terminal window was left behind"
echo "ok   the terminal window closes with the app"

echo "all desktop checks passed"

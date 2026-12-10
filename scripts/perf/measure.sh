#!/usr/bin/env bash
# Dual A/B + single-process measurement harness for triage release binaries.
#
# Examples:
#   ./scripts/perf/measure.sh stat --bin build/release/triage --seconds 10
#   ./scripts/perf/measure.sh ab --bin-a build/old/triage --bin-b build/release/triage --seconds 20
#   ./scripts/perf/measure.sh strace --bin build/release/triage --seconds 10 --skip 4
#   ./scripts/perf/measure.sh heap --bin build/release/triage --seconds 15
#   ./scripts/perf/measure.sh uprof --bin build/release/triage --seconds 20
#   ./scripts/perf/measure.sh smaps --pid 12345
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT_DIR="${TRIAGE_PERF_OUT:-$ROOT/build/perf}"
PTY_HOLD="$ROOT/scripts/perf/pty_hold.py"

usage() {
  sed -n '2,12p' "$0"
  exit 2
}

need() {
  command -v "$1" >/dev/null 2>&1 || {
    echo "missing tool: $1 (run scripts/perf/doctor.sh)" >&2
    exit 1
  }
}

hold() {
  local bin=$1
  local seconds=$2
  shift 2
  need python3
  python3 "$PTY_HOLD" --seconds "$seconds" "$bin" "$@"
}

resolve_child() {
  local bin_base=$1
  local parent=$2
  local pid=""
  pid="$(pgrep -n -P "$parent" 2>/dev/null || true)"
  if [ -z "$pid" ]; then
    pid="$(pgrep -n -f "$bin_base" 2>/dev/null || true)"
  fi
  printf '%s' "$pid"
}

mkdir -p "$OUT_DIR"

cmd_stat() {
  local bin="" seconds=10
  while [ $# -gt 0 ]; do
    case "$1" in
      --bin) bin=$2; shift 2 ;;
      --seconds) seconds=$2; shift 2 ;;
      *) usage ;;
    esac
  done
  [ -n "$bin" ] || usage
  need perf
  local stamp out child target
  stamp="$(date -u +%Y%m%dT%H%M%SZ)"
  out="$OUT_DIR/perf-stat-$stamp.txt"
  echo "writing $out"
  hold "$bin" "$((seconds + 3))" &
  child=$!
  sleep 1
  target="$(resolve_child "$(basename "$bin")" "$child")"
  if [ -z "${target:-}" ]; then
    echo "could not find child pid" >&2
    kill "$child" 2>/dev/null || true
    exit 1
  fi
  # Hardware PMU counters are often unavailable in cloud VMs; always collect
  # task-clock + softstats, and best-effort the rest.
  {
    echo "# pid=$target seconds=$seconds"
    grep -E '^(Name|Pid|voluntary_ctxt_switches|nonvoluntary_ctxt_switches|VmRSS)' "/proc/$target/status" || true
    echo "# /proc/$target/schedstat (run_time wait_time timeslices)"
    cat "/proc/$target/schedstat" 2>/dev/null || true
    echo
    perf stat -p "$target" \
      -e task-clock:u,cycles:u,instructions:u,branches:u,branch-misses:u,cache-references:u,cache-misses:u,L1-dcache-load-misses:u,minor-faults:u,context-switches:u \
      -- sleep "$seconds" 2>&1 || true
  } | tee "$out"
  kill "$child" 2>/dev/null || true
  wait "$child" 2>/dev/null || true
}

cmd_ab() {
  local a="" b="" seconds=20
  while [ $# -gt 0 ]; do
    case "$1" in
      --bin-a) a=$2; shift 2 ;;
      --bin-b) b=$2; shift 2 ;;
      --seconds) seconds=$2; shift 2 ;;
      *) usage ;;
    esac
  done
  [ -n "$a" ] && [ -n "$b" ] || usage
  need perf
  local stamp out_a out_b pa pb pida pidb sa sb
  stamp="$(date -u +%Y%m%dT%H%M%SZ)"
  out_a="$OUT_DIR/ab-a-$stamp.txt"
  out_b="$OUT_DIR/ab-b-$stamp.txt"
  hold "$a" "$((seconds + 5))" &
  pa=$!
  hold "$b" "$((seconds + 5))" &
  pb=$!
  sleep 2
  pida="$(resolve_child "$(basename "$a")" "$pa")"
  pidb="$(resolve_child "$(basename "$b")" "$pb")"
  if [ -z "${pida:-}" ] || [ -z "${pidb:-}" ]; then
    echo "failed to resolve A/B pids (a=$pida b=$pidb)" >&2
    kill "$pa" "$pb" 2>/dev/null || true
    exit 1
  fi
  echo "simultaneous A/B: A=$pida ($(basename "$a")) B=$pidb ($(basename "$b")) for ${seconds}s"
  perf stat -p "$pida" -e task-clock:u,cycles:u,instructions:u,branches:u,branch-misses:u,cache-references:u,cache-misses:u,L1-dcache-load-misses:u,minor-faults:u -- sleep "$seconds" 2>"$out_a" &
  sa=$!
  perf stat -p "$pidb" -e task-clock:u,cycles:u,instructions:u,branches:u,branch-misses:u,cache-references:u,cache-misses:u,L1-dcache-load-misses:u,minor-faults:u -- sleep "$seconds" 2>"$out_b" &
  sb=$!
  wait "$sa" "$sb" || true
  kill "$pa" "$pb" 2>/dev/null || true
  wait "$pa" "$pb" 2>/dev/null || true
  echo "===== A $(basename "$a") ====="; cat "$out_a"
  echo "===== B $(basename "$b") ====="; cat "$out_b"
}

cmd_strace() {
  local bin="" seconds=10 skip=4
  while [ $# -gt 0 ]; do
    case "$1" in
      --bin) bin=$2; shift 2 ;;
      --seconds) seconds=$2; shift 2 ;;
      --skip) skip=$2; shift 2 ;;
      *) usage ;;
    esac
  done
  [ -n "$bin" ] || usage
  need strace
  local stamp out child target
  stamp="$(date -u +%Y%m%dT%H%M%SZ)"
  out="$OUT_DIR/strace-$stamp.txt"
  hold "$bin" "$((seconds + skip + 2))" &
  child=$!
  sleep "$skip"
  target="$(resolve_child "$(basename "$bin")" "$child")"
  [ -n "${target:-}" ] || { echo "no pid" >&2; kill "$child" 2>/dev/null || true; exit 1; }
  timeout "$seconds" strace -f -c -p "$target" 2>"$out" || true
  kill "$child" 2>/dev/null || true
  wait "$child" 2>/dev/null || true
  cat "$out"
}

cmd_heap() {
  local bin="" seconds=15
  while [ $# -gt 0 ]; do
    case "$1" in
      --bin) bin=$2; shift 2 ;;
      --seconds) seconds=$2; shift 2 ;;
      *) usage ;;
    esac
  done
  [ -n "$bin" ] || usage
  need heaptrack
  local stamp out wrap
  stamp="$(date -u +%Y%m%dT%H%M%SZ)"
  out="$OUT_DIR/heaptrack-$stamp"
  mkdir -p "$out"
  wrap="$out/wrap.sh"
  # Record the triage child, not the python PTY holder.
  cat >"$wrap" <<EOF
#!/bin/sh
exec $(printf '%q' "$bin") "\$@"
EOF
  chmod +x "$wrap"
  (
    cd "$out"
    heaptrack --record-only -- python3 "$PTY_HOLD" --seconds "$seconds" "$wrap"
  )
  echo "heaptrack data under $out"
}

cmd_uprof() {
  local bin="" seconds=20
  while [ $# -gt 0 ]; do
    case "$1" in
      --bin) bin=$2; shift 2 ;;
      --seconds) seconds=$2; shift 2 ;;
      *) usage ;;
    esac
  done
  [ -n "$bin" ] || usage
  local so="$ROOT/build/perf/uprof.so" stamp out wrap
  mkdir -p "$(dirname "$so")"
  need cc
  cc -O2 -shared -fPIC -o "$so" "$ROOT/scripts/perf/uprof.c" -ldl -lpthread
  stamp="$(date -u +%Y%m%dT%H%M%SZ)"
  out="$OUT_DIR/uprof-$stamp.txt"
  wrap="$OUT_DIR/uprof-wrap-$stamp.sh"
  # Wrapper keeps LD_PRELOAD off the python PTY holder and writes samples to a file
  # (PTY drain would otherwise swallow stderr).
  cat >"$wrap" <<EOF
#!/bin/sh
export LD_PRELOAD=$(printf '%q' "$so")
export UPROF_OUT=$(printf '%q' "$out")
export UPROF_WARMUP_S=2
export UPROF_HZ=10000
exec $(printf '%q' "$bin") "\$@"
EOF
  chmod +x "$wrap"
  python3 "$PTY_HOLD" --seconds "$seconds" "$wrap" || true
  if [ -f "$out" ]; then
    cat "$out"
  else
    echo "uprof produced no output at $out" >&2
    exit 1
  fi
}

cmd_smaps() {
  local pid=""
  while [ $# -gt 0 ]; do
    case "$1" in
      --pid) pid=$2; shift 2 ;;
      *) usage ;;
    esac
  done
  [ -n "$pid" ] || usage
  local stamp out
  stamp="$(date -u +%Y%m%dT%H%M%SZ)"
  out="$OUT_DIR/smaps-$pid-$stamp.txt"
  {
    echo "# /proc/$pid/status"
    grep -E '^(Name|Pid|PPid|Threads|VmRSS|VmHWM|RssAnon|RssFile|voluntary|nonvoluntary)' "/proc/$pid/status" || true
    echo
    echo "# top smaps rollup (kB)"
    if command -v smem >/dev/null 2>&1; then
      smem -p -c "pid rss uss pss command" -P "^$pid$" || true
    fi
    awk '
      /^[0-9a-f].*-/ { map=$0 }
      /^Rss:/ { rss[map]+=$2 }
      END {
        for (k in rss) printf "%10d kB  %s\n", rss[k], k
      }
    ' "/proc/$pid/smaps" 2>/dev/null | sort -nr | head -30
  } | tee "$out"
}

[ $# -ge 1 ] || usage
cmd=$1
shift
case "$cmd" in
  stat) cmd_stat "$@" ;;
  ab) cmd_ab "$@" ;;
  strace) cmd_strace "$@" ;;
  heap) cmd_heap "$@" ;;
  uprof) cmd_uprof "$@" ;;
  smaps) cmd_smaps "$@" ;;
  *) usage ;;
esac

#!/usr/bin/env bash
# Verify the professional performance-engineering toolkit is ready for
# agentic CPU / heap / BPF / stress / sanitizer work on triage.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PASS=0
WARN=0
FAIL=0

ok()   { printf '  [OK]   %s\n' "$*"; PASS=$((PASS + 1)); }
warn() { printf '  [WARN] %s\n' "$*"; WARN=$((WARN + 1)); }
bad()  { printf '  [FAIL] %s\n' "$*"; FAIL=$((FAIL + 1)); }

have() { command -v "$1" >/dev/null 2>&1; }

section() { printf '\n== %s ==\n' "$1"; }

gcc_major() {
  local v
  v="$(g++ -dumpfullversion 2>/dev/null || g++ -dumpversion 2>/dev/null || true)"
  printf '%s' "${v%%.*}"
}

clang_major() {
  local v
  v="$(clang++ -dumpversion 2>/dev/null || true)"
  printf '%s' "${v%%.*}"
}

section "Compilers (C++26 floor)"
if have g++; then
  major="$(gcc_major)"
  if [ -n "$major" ] && [ "$major" -ge 16 ] 2>/dev/null; then
    ok "g++ $(g++ -dumpfullversion 2>/dev/null || g++ -dumpversion) (GCC 16+)"
  else
    bad "g++ 16+ missing (have major=${major:-unknown}; need GCC 16 for product / sanitizer parity)"
  fi
else
  bad "g++ missing"
fi
if have clang++; then
  cmajor="$(clang_major)"
  if [ -n "$cmajor" ] && [ "$cmajor" -ge 20 ] 2>/dev/null; then
    ok "clang++ $(clang++ --version | head -1)"
  else
    warn "clang++ 20+ missing (have major=${cmajor:-unknown}; sanitizer presets prefer Clang 20+)"
  fi
else
  warn "clang++ missing (sanitizer presets prefer Clang)"
fi
if have cmake; then
  ver="$(cmake --version | head -1 | awk '{print $3}')"
  major="${ver%%.*}"; rest="${ver#*.}"; minor="${rest%%.*}"
  if [ "$major" -gt 3 ] || { [ "$major" -eq 3 ] && [ "$minor" -ge 30 ]; }; then
    ok "cmake $ver"
  else
    bad "cmake $ver (< 3.30)"
  fi
else
  bad "cmake missing"
fi
have ninja && ok "ninja" || bad "ninja missing"

section "CPU / PMU profiling"
if have perf; then
  if perf version >/dev/null 2>&1; then
    ok "perf $(perf version 2>/dev/null | head -1)"
  else
    bad "perf wrapper present but backend missing — install linux-tools / link /usr/local/bin/perf"
  fi
else
  bad "perf missing"
fi
paranoid="$(cat /proc/sys/kernel/perf_event_paranoid 2>/dev/null || echo '?')"
case "$paranoid" in
  -1|0|1) ok "kernel.perf_event_paranoid=$paranoid (userspace PMU usable)" ;;
  2) warn "kernel.perf_event_paranoid=2 — prefer perf stat :u + scripts/perf/uprof.so for flat PC samples" ;;
  *) warn "kernel.perf_event_paranoid=$paranoid" ;;
esac
have flamegraph.pl && ok "flamegraph.pl" || warn "flamegraph.pl missing"
have stackcollapse-perf.pl && ok "stackcollapse-perf.pl" || warn "stackcollapse-perf.pl missing"
have speedscope && ok "speedscope" || warn "speedscope missing (optional interactive flamegraphs)"

section "Syscall / static layout"
have strace && ok "strace" || bad "strace missing"
have ltrace && ok "ltrace" || warn "ltrace missing"
have pahole && ok "pahole (cache-line / struct layout)" || warn "pahole missing"
have eu-readelf && ok "eu-readelf" || warn "elfutils missing"
have eu-addr2line && ok "eu-addr2line (uprof PC symbolization)" || warn "eu-addr2line missing"
have nm && ok "nm" || bad "nm missing"
have objdump && ok "objdump" || bad "objdump missing"
have dot && ok "graphviz dot" || warn "graphviz missing"

section "Heap / allocation tracking"
have heaptrack && ok "heaptrack" || bad "heaptrack missing"
have valgrind && ok "valgrind (massif/callgrind/cachegrind/helgrind)" || bad "valgrind missing"

section "BPF tracing"
if have bpftrace; then
  ok "bpftrace $(bpftrace --version 2>/dev/null | head -1)"
else
  bad "bpftrace missing"
fi
have opensnoop-bpfcc || have opensnoop && ok "bcc tools (opensnoop)" || warn "bcc tools missing"
if [ -r /sys/kernel/tracing/available_filter_functions ] || sudo -n true 2>/dev/null; then
  ok "tracefs/bpf access path available (may need sudo for some probes)"
else
  warn "tracefs may require sudo for bpftrace/bcc"
fi

section "Stress / timing / process accounting"
have stress-ng && ok "stress-ng" || bad "stress-ng missing"
have hyperfine && ok "hyperfine" || bad "hyperfine missing"
have pidstat && ok "pidstat" || warn "sysstat/pidstat missing"
have numactl && ok "numactl" || warn "numactl missing"
have smem && ok "smem" || warn "smem missing"

section "Dual guard (sanitizers + static analysis)"
have clang++ && ok "Clang sanitizer presets (clang-asan/ubsan/tsan)" || warn "Clang missing for dual sanitizer gate"
if [ -e /opt/gcc-16/lib64/libasan.so ] || ldconfig -p 2>/dev/null | grep -q 'libasan\.so'; then
  ok "ASan runtime present"
else
  warn "ASan runtime not found on linker path"
fi
have clang-tidy-20 || have clang-tidy && ok "clang-tidy" || warn "clang-tidy missing"
have cppcheck && ok "cppcheck" || warn "cppcheck missing"

section "Repo helpers"
if [ -f "$ROOT/scripts/perf/uprof.c" ]; then
  ok "uprof.c (SIGPROF flat-PC sampler)"
else
  bad "uprof.c missing"
fi
if [ -x "$ROOT/scripts/perf/measure.sh" ]; then
  ok "measure.sh (dual A/B harness)"
else
  warn "measure.sh not executable yet"
fi
if [ -x "$ROOT/scripts/perf/pty_hold.py" ]; then
  ok "pty_hold.py"
else
  warn "pty_hold.py not executable yet"
fi

section "Summary"
printf '  pass=%s warn=%s fail=%s\n' "$PASS" "$WARN" "$FAIL"
if [ "$FAIL" -gt 0 ]; then
  exit 1
fi
exit 0

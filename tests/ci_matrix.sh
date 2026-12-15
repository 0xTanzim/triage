#!/bin/sh
# The verification matrix: the same stages CI runs, runnable with one command.
#
#   tests/ci_matrix.sh all          # everything, in order (the default)
#   tests/ci_matrix.sh strict       # one stage
#   tests/ci_matrix.sh heap         # heaptrack recording regression check
#
# Every stage records PASS, SKIP(<reason>) or FAIL. `all` prints a summary
# table and exits non-zero only when a stage FAILED; a SKIP is an honest
# "this machine cannot run it", never a silent pass.
#
# Environment honoured:
#   TRIAGE_SANITIZER_LIB_DIR  sanitizer runtime dir when not installed (see
#                             docs/verification.md); without it the sanitizer
#                             stage probes and skips loudly.
set -u

cd "$(dirname "$0")/.." || exit 1

RESULTS=$(mktemp)
trap 'rm -f "$RESULTS"' EXIT
FAILURES=0

record() {  # record <stage> <PASS|SKIP|FAIL> [detail]
  printf '%s %s %s\n' "$1" "$2" "${3:-}" >> "$RESULTS"
}

note() { printf '%s\n' "$*"; }

# ---------------------------------------------------------------- stages ---

stage_gate() {
  note "== gate: C++26 anti-pattern gate + clang-tidy"
  python3 scripts/cpp26_anti_pattern_gate.py --json >/dev/null || return 1
  if command -v clang-tidy >/dev/null 2>&1 && [ -f build/dev/compile_commands.json ]; then
    clang-tidy -p build/dev src/*/*.cpp src/*/*/*.cpp >/dev/null 2>&1 || return 1
  fi
}

stage_strict() {
  note "== strict: warnings are errors + full suite"
  cmake --preset strict >/dev/null || return 1
  cmake --build --preset strict >/dev/null || return 1
  ctest --test-dir build/strict --output-on-failure
}

stage_fallbacks() {
  note "== fallbacks: every optional C++ feature disabled"
  cmake --preset fallbacks >/dev/null || return 1
  cmake --build --preset fallbacks >/dev/null || return 1
  ctest --test-dir build/fallbacks --output-on-failure
}

stage_smoke() {
  note "== smoke: release CLI contract + pty cockpit smokes"
  cmake --preset strict >/dev/null || return 1
  cmake --build --preset strict >/dev/null || return 1
  cmake --preset release >/dev/null || return 1
  cmake --build --preset release >/dev/null || return 1
  ./build/release/triage --version | grep -q "standard: C++26" || return 1
  # Without a terminal the full-screen monitor must refuse, not emit escapes.
  if ./build/release/triage </dev/null >/dev/null 2>&1; then
    note "monitor accepted a non-terminal stdout"
    return 1
  fi
  python3 tests/monitor_smoke.py build/strict/triage || return 1
  python3 tests/monitor_smoke.py build/release/triage || return 1
}

sanitizer_dir() {
  if [ -n "${TRIAGE_SANITIZER_LIB_DIR:-}" ]; then
    printf '%s' "$TRIAGE_SANITIZER_LIB_DIR"
  fi
}

# Links a trivial program with the sanitizer runtime; a missing runtime is the
# documented skip condition, not a failure. The sanitizer dir supplies both the
# link path (-L) and the load path (LD_LIBRARY_PATH), exactly as the CMake
# presets and docs/verification.md use it.
probe_sanitizer() {
  kind=$1
  case "$kind" in
    asan)  flag=address   ;;
    ubsan) flag=undefined ;;
    tsan)  flag=thread    ;;
    *) return 1 ;;
  esac
  probe_dir=$(mktemp -d)
  # The probe source must end in .cpp: GCC treats an extensionless file as a
  # linker script, which would make every probe fail for the wrong reason.
  printf 'int main() { return 0; }\n' > "$probe_dir/probe.cpp"
  flags="-fsanitize=$flag"
  dir="$(sanitizer_dir)"
  if [ -n "$dir" ]; then
    flags="$flags -L$dir"
    case ":${LD_LIBRARY_PATH:-}:" in
      *":$dir:"*) ;;
      *) LD_LIBRARY_PATH="$dir${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
         export LD_LIBRARY_PATH ;;
    esac
  fi
  if "${CXX:-c++}" $flags "$probe_dir/probe.cpp" -o "$probe_dir/probe.bin" 2>/dev/null &&
     "$probe_dir/probe.bin" 2>/dev/null; then
    rm -rf "$probe_dir"
    return 0
  fi
  rm -rf "$probe_dir"
  return 1
}

run_sanitizer() {
  kind=$1
  if ! probe_sanitizer "$kind"; then
    record "sanitizer/$kind" SKIP "runtime probe failed (set TRIAGE_SANITIZER_LIB_DIR per docs/verification.md)"
    return 0
  fi
  note "== sanitizer/$kind: build + suite"
  cmake --preset "$kind" >/dev/null || return 1
  cmake --build --preset "$kind" >/dev/null || return 1
  "./build/$kind/triage_tests"
}

stage_sanitizers() {
  attempted=0
  for kind in asan ubsan tsan; do
    if probe_sanitizer "$kind"; then
      attempted=$((attempted + 1))
      if run_sanitizer "$kind"; then
        record "sanitizer/$kind" PASS
      else
        record "sanitizer/$kind" FAIL
        return 1
      fi
    elif command -v clang++ >/dev/null 2>&1; then
      clang_preset="clang-$kind"
      note "== sanitizer/$clang_preset: build + suite (Clang runtime)"
      if cmake --preset "$clang_preset" >/dev/null &&
         cmake --build --preset "$clang_preset" >/dev/null &&
         "./build/$clang_preset/triage_tests"; then
        attempted=$((attempted + 1))
        record "sanitizer/$clang_preset" PASS
      else
        record "sanitizer/$clang_preset" FAIL
        return 1
      fi
    else
      record "sanitizer/$kind" SKIP "runtime probe failed (set TRIAGE_SANITIZER_LIB_DIR per docs/verification.md)"
    fi
  done
  [ "$attempted" -gt 0 ] || return 2
}

stage_heap() {
  note "== heap: heaptrack recording regression (measure.sh heap)"
  if ! command -v heaptrack >/dev/null 2>&1 || ! command -v heaptrack_print >/dev/null 2>&1; then
    note "SKIP: heaptrack/heaptrack_print unreachable"
    return 2
  fi
  cmake --preset release >/dev/null || return 1
  cmake --build --preset release >/dev/null || return 1
  attempt=0
  while [ "$attempt" -lt 2 ]; do
    attempt=$((attempt + 1))
    ./scripts/perf/measure.sh heap --bin build/release/triage --seconds 6 >/dev/null 2>&1 || return 1
    latest=$(ls -td build/perf/heaptrack-* 2>/dev/null | head -n 1)
    rec=$(ls -t "$latest"/heaptrack.triage.*.zst 2>/dev/null | head -n 1)
    if [ -n "$rec" ] && [ -s "$rec" ]; then
      break
    fi
    rec=""
  done
  [ -n "$rec" ] || return 1
  heaptrack_print "$rec" 2>/dev/null | grep -q "calls to allocation functions: [1-9]" || return 1
}

stage_containers() {
  note "== containers: musl static build + tests inside Alpine edge"
  if ! docker info >/dev/null 2>&1; then
    note "SKIP: docker unreachable"
    return 2
  fi
  ./tests/musl_static_smoke.sh
}

# ---------------------------------------------------------------- runner ---

run_stage() {
  case "$1" in
    gate)       stage_gate;       ;;
    strict)     stage_strict;     ;;
    fallbacks)  stage_fallbacks;  ;;
    smoke)      stage_smoke;      ;;
    sanitizers) stage_sanitizers; ;;
    heap)       stage_heap;       ;;
    containers) stage_containers; ;;
    *) note "unknown stage: $1 (use strict|fallbacks|smoke|sanitizers|heap|containers|all)"; return 3 ;;
  esac
}

finish() {  # finish <stage> <exit-code>
  case "$2" in
    0) record "$1" PASS ;;
    2) record "$1" SKIP "details above" ;;
    *) record "$1" FAIL ;;
  esac
}

summary() {
  note
  note "---- verification matrix ----"
  while read -r stage verdict detail; do
    printf '%-16s %-5s %s\n' "$stage" "$verdict" "$detail"
    [ "$verdict" = FAIL ] && FAILURES=$((FAILURES + 1))
  done < "$RESULTS"
  note "-----------------------------"
  [ "$FAILURES" -eq 0 ]
}

if [ $# -eq 0 ] || [ "$1" = "all" ]; then
  for stage in gate strict fallbacks smoke sanitizers heap containers; do
    run_stage "$stage"
    finish "$stage" $?
  done
  summary
else
  for stage in "$@"; do
    run_stage "$stage"
    finish "$stage" $?
  done
  summary
fi

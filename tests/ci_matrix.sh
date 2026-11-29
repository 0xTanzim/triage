#!/bin/sh
# The verification matrix: the same stages CI runs, runnable with one command.
#
#   tests/ci_matrix.sh all          # everything, in order (the default)
#   tests/ci_matrix.sh strict       # one stage
#
# Every stage records PASS, SKIP(<reason>) or FAIL. `all` prints a summary
# table and exits non-zero only when a stage FAILED; a SKIP is an honest
# "this machine cannot run it", never a silent pass.
#
# Environment honoured:
#   VITALS_SANITIZER_LIB_DIR  sanitizer runtime dir when not installed (see
#                             docs/verification.md); without it the sanitizer
#                             stage probes and skips loudly.
#   VT_FUZZ_ITERS             fuzz iterations inside the suites (default low).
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
  note "== smoke: release CLI contract + pty dashboard smokes"
  cmake --preset strict >/dev/null || return 1
  cmake --build --preset strict >/dev/null || return 1
  cmake --preset release >/dev/null || return 1
  cmake --build --preset release >/dev/null || return 1
  ./build/release/vitals --version >/dev/null || return 1
  ./build/release/vitals info --json > "$RESULTS.info.json" || return 1
  python3 -c 'import json,sys; json.load(open(sys.argv[1]))' "$RESULTS.info.json" || return 1
  rm -f "$RESULTS.info.json"
  # monitor on a non-terminal stdin must refuse with an actionable message.
  if ./build/release/vitals monitor < /dev/null >/dev/null 2>&1; then
    note "monitor accepted a non-terminal stdin"
    return 1
  fi
  # Batch mode is the monitor's no-terminal face: bounded runs verify the
  # divider-per-sample contract, the JSON-lines contract and the usage errors
  # without needing a pty.
  batch=$(mktemp)
  ./build/release/vitals monitor --batch --count 2 --interval 250ms > "$batch" || {
    rm -f "$batch"; return 1; }
  [ "$(grep -c '^--- ' "$batch")" = 2 ] || { rm -f "$batch"; return 1; }
  if grep -q "$(printf '\033')" "$batch"; then
    note "batch output contains an escape sequence"
    rm -f "$batch"; return 1
  fi
  ./build/release/vitals monitor --batch --json --count 3 --interval 250ms > "$batch" || {
    rm -f "$batch"; return 1; }
  [ "$(wc -l < "$batch")" = 3 ] || { rm -f "$batch"; return 1; }
  python3 -c '
import json, sys
lines = [l for l in open(sys.argv[1]).read().splitlines() if l.strip()]
docs = [json.loads(l) for l in lines]
assert len(docs) == 3, f"{len(docs)} documents"
assert all("sampled_at" in d for d in docs)
' "$batch" || { rm -f "$batch"; return 1; }
  rm -f "$batch"
  if ./build/release/vitals monitor --count 2 </dev/null >/dev/null 2>&1; then
    note "monitor accepted --count without --batch"
    return 1
  fi
  python3 tests/monitor_smoke.py build/strict/vitals || return 1
  python3 tests/monitor_smoke.py build/release/vitals || return 1
}

# Links a trivial program with the sanitizer runtime; a missing runtime is the
# documented skip condition, not a failure. VITALS_SANITIZER_LIB_DIR supplies
# both the link path (-L) and the load path (LD_LIBRARY_PATH), exactly as the
# CMake presets and docs/verification.md use it.
probe_sanitizer() {
  kind=$1
  # The stage names match the CMake presets; GCC's -fsanitize= spells them
  # differently.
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
  if [ -n "${VITALS_SANITIZER_LIB_DIR:-}" ]; then
    flags="$flags -L$VITALS_SANITIZER_LIB_DIR"
    case ":${LD_LIBRARY_PATH:-}:" in
      *":$VITALS_SANITIZER_LIB_DIR:"*) ;;
      *) LD_LIBRARY_PATH="$VITALS_SANITIZER_LIB_DIR${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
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
    record "sanitizer/$kind" SKIP "runtime probe failed (set VITALS_SANITIZER_LIB_DIR per docs/verification.md)"
    return 0
  fi
  note "== sanitizer/$kind: build + suite"
  cmake --preset "$kind" >/dev/null || return 1
  cmake --build --preset "$kind" >/dev/null || return 1
  "./build/$kind/vitals_tests"
}

stage_sanitizers() {
  # The stage as a whole is SKIP only when every runtime is missing (exit 2);
  # each sanitizer reports its own row so one missing library stays visible.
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
    else
      record "sanitizer/$kind" SKIP "runtime probe failed (set VITALS_SANITIZER_LIB_DIR per docs/verification.md)"
    fi
  done
  [ "$attempted" -gt 0 ] || return 2
}

stage_containers() {
  note "== containers: musl static build + tests inside Alpine"
  if ! docker info >/dev/null 2>&1; then
    note "SKIP: docker unreachable"
    return 2
  fi
  ./tests/musl_static_smoke.sh
}

# ---------------------------------------------------------------- runner ---

run_stage() {
  case "$1" in
    strict)     stage_strict;     ;;
    fallbacks)  stage_fallbacks;  ;;
    smoke)      stage_smoke;      ;;
    sanitizers) stage_sanitizers; ;;
    containers) stage_containers; ;;
    *) note "unknown stage: $1 (use strict|fallbacks|smoke|sanitizers|containers|all)"; return 3 ;;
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
  for stage in strict fallbacks smoke sanitizers containers; do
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

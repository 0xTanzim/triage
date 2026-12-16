#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT_DIR="${TRIAGE_PERF_OUT:-$ROOT/build/perf}"
PTY_HOLD="$ROOT/scripts/perf/pty_hold.py"

usage() {
  cat >&2 <<'EOF'
usage: measure.sh <mode> [options]
modes:
  stat   --bin B --seconds N [--skip S]     perf stat window (skip = warm-up)
  ab     --bin-a A --bin-b B --seconds N    simultaneous dual perf stat
  strace --bin B --seconds N [--skip S]     strace -c attach, post-warm-up
  heap   --bin B --seconds N                heaptrack recording
  uprof  --bin B --seconds N                SIGPROF flat-PC sampler (uprof.c)
  smaps  --pid P                            status + smaps_rollup + top regions
  rss    --bin B --seconds N [--interval S] RSS/PSS trend CSV (status+smaps_rollup)
  record --bin B --seconds N [--skip S] [--event E] [--period P]
                                            perf record window + flat symbol report
common: TRIAGE_DISABLE_NVML=1 to disable NVML (state it in reports)
output: ${TRIAGE_PERF_OUT:-build/perf}/
EOF
  exit 2
}

need() {
  command -v "$1" >/dev/null 2>&1 || {
    echo "missing tool: $1 (run scripts/perf/doctor.sh)" >&2
    exit 1
  }
}

abspath() {
  local p=$1
  if [ -z "$p" ]; then
    printf ''
    return
  fi
  case "$p" in
    /*) printf '%s' "$p" ;;
    *) printf '%s' "$(cd "$(dirname "$p")" && pwd)/$(basename "$p")" ;;
  esac
}

find_descendent_by_exe() {
  local root=$1 want_base=$2
  local queue=("$root") i=0
  while [ "$i" -lt "${#queue[@]}" ]; do
    local cur=${queue[$i]}
    i=$((i + 1))
    local exe=""
    exe="$(readlink -f "/proc/$cur/exe" 2>/dev/null || true)"
    if [ -n "$exe" ] && [ "$(basename "$exe")" = "$want_base" ]; then
      printf '%s' "$cur"
      return 0
    fi
    local kids=""
    kids="$(pgrep -P "$cur" 2>/dev/null || true)"
    if [ -n "$kids" ]; then
      local -a new_kids=()
      read -ra new_kids <<< "$kids"
      queue+=("${new_kids[@]}")
    fi
  done
  return 1
}

start_hold() {
  local bin=$1 seconds=$2 pid_file=$3
  shift 3
  need python3
  local timing=()
  if [ -n "${TRIAGE_PERF_TIMING_CSV:-}" ]; then
    timing=(--timing-csv "$TRIAGE_PERF_TIMING_CSV")
  fi
  if [ -n "${TRIAGE_PERF_KEYS:-}" ]; then
    timing+=(--keys "$TRIAGE_PERF_KEYS" --keys-at "${TRIAGE_PERF_KEYS_AT:-5}")
  fi
  python3 "$PTY_HOLD" --seconds "$seconds" --pid-file "$pid_file" "${timing[@]}" "$@" "$bin" &
  HOLD_PID=$!
}

wait_target_pid() {
  local pid_file=$1 bin_base=$2 holder=$3
  local direct="" target=""
  local tries=0
  while [ "$tries" -lt 50 ]; do
    if [ -s "$pid_file" ]; then
      direct="$(tr -d '[:space:]' <"$pid_file")"
      if [ -n "$direct" ] && [ -d "/proc/$direct" ]; then
        target="$(find_descendent_by_exe "$direct" "$bin_base" || true)"
        if [ -z "$target" ] && [ "$(basename "$(readlink -f "/proc/$direct/exe" 2>/dev/null || echo)")" = "$bin_base" ]; then
          target=$direct
        fi
        if [ -n "$target" ]; then
          printf '%s' "$target"
          return 0
        fi
      fi
    fi
    sleep 0.1
    tries=$((tries + 1))
  done
  echo "could not resolve target pid for $bin_base (holder=$holder pid_file=$pid_file)" >&2
  return 1
}

mkdir -p "$OUT_DIR"
OUT_DIR="$(cd "$OUT_DIR" && pwd)"

cmd_stat() {
  local bin="" seconds=10 skip=0
  while [ $# -gt 0 ]; do
    case "$1" in
      --bin) bin=$2; shift 2 ;;
      --seconds) seconds=$2; shift 2 ;;
      --skip) skip=$2; shift 2 ;;
      *) usage ;;
    esac
  done
  [ -n "$bin" ] || usage
  bin="$(abspath "$bin")"
  need perf
  local stamp out holder pid_file target
  stamp="$(date -u +%Y%m%dT%H%M%SZ)"
  out="$OUT_DIR/perf-stat-$stamp.txt"
  pid_file="$OUT_DIR/perf-stat-$stamp.pid"
  echo "writing $out"
  start_hold "$bin" "$((seconds + skip + 3))" "$pid_file"
  holder=$HOLD_PID
  target="$(wait_target_pid "$pid_file" "$(basename "$bin")" "$holder")" || {
    kill "$holder" 2>/dev/null || true
    exit 1
  }
  if [ "$skip" -gt 0 ]; then
    echo "warm-up skip: ${skip}s before window"
    sleep "$skip"
  fi
  {
    echo "# pid=$target seconds=$seconds skip=$skip exe=$(readlink -f "/proc/$target/exe" 2>/dev/null || true)"
    grep -E '^(Name|Pid|voluntary_ctxt_switches|nonvoluntary_ctxt_switches|VmRSS)' "/proc/$target/status" || true
    echo "# /proc/$target/schedstat (run_time wait_time timeslices)"
    cat "/proc/$target/schedstat" 2>/dev/null || true
    echo
    perf stat -p "$target" \
      -e task-clock:u,cycles:u,instructions:u,branches:u,branch-misses:u,L1-dcache-load-misses:u,minor-faults:u,context-switches \
      -- sleep "$seconds" 2>&1 || true
  } | tee "$out"
  kill "$holder" 2>/dev/null || true
  wait "$holder" 2>/dev/null || true
  rm -f "$pid_file"
}

cmd_record() {
  local bin="" seconds=30 skip=5 event="cycles:u" period=50000
  while [ $# -gt 0 ]; do
    case "$1" in
      --bin) bin=$2; shift 2 ;;
      --seconds) seconds=$2; shift 2 ;;
      --skip) skip=$2; shift 2 ;;
      --event) event=$2; shift 2 ;;
      --period) period=$2; shift 2 ;;
      *) usage ;;
    esac
  done
  [ -n "$bin" ] || usage
  bin="$(abspath "$bin")"
  need perf
  local stamp out holder pid_file target
  stamp="$(date -u +%Y%m%dT%H%M%SZ)"
  out="$OUT_DIR/record-$stamp"
  mkdir -p "$out"
  pid_file="$out/holder.pid"
  start_hold "$bin" "$((seconds + skip + 3))" "$pid_file"
  holder=$HOLD_PID
  target="$(wait_target_pid "$pid_file" "$(basename "$bin")" "$holder")" || {
    kill "$holder" 2>/dev/null || true
    exit 1
  }
  if [ "$skip" -gt 0 ]; then
    echo "warm-up skip: ${skip}s before window"
    sleep "$skip"
  fi
  echo "recording pid=$target event=$event period=$period for ${seconds}s -> $out"
  perf record -o "$out/perf.data" -e "$event" -c "$period" -p "$target" -- sleep "$seconds" \
    >"$out/record.log" 2>&1 || true
  kill "$holder" 2>/dev/null || true
  wait "$holder" 2>/dev/null || true
  rm -f "$pid_file"
  perf report -i "$out/perf.data" --stdio --no-children --percent-limit 0.2 -s symbol \
    >"$out/report.txt" 2>&1 || true
  echo "report: $out/report.txt"
  grep -E "^ +[0-9]" "$out/report.txt" | head -40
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
  a="$(abspath "$a")"
  b="$(abspath "$b")"
  need perf
  local stamp out_a out_b pa pb pida pidb sa sb fa fb
  stamp="$(date -u +%Y%m%dT%H%M%SZ)"
  out_a="$OUT_DIR/ab-a-$stamp.txt"
  out_b="$OUT_DIR/ab-b-$stamp.txt"
  fa="$OUT_DIR/ab-a-$stamp.pid"
  fb="$OUT_DIR/ab-b-$stamp.pid"
  start_hold "$a" "$((seconds + 5))" "$fa"
  pa=$HOLD_PID
  start_hold "$b" "$((seconds + 5))" "$fb"
  pb=$HOLD_PID
  pida="$(wait_target_pid "$fa" "$(basename "$a")" "$pa")" || {
    kill "$pa" "$pb" 2>/dev/null || true
    exit 1
  }
  pidb="$(wait_target_pid "$fb" "$(basename "$b")" "$pb")" || {
    kill "$pa" "$pb" 2>/dev/null || true
    exit 1
  }
  echo "simultaneous A/B: A=$pida ($(basename "$a")) B=$pidb ($(basename "$b")) for ${seconds}s"
  perf stat -p "$pida" -e task-clock:u,cycles:u,instructions:u,branches:u,branch-misses:u,L1-dcache-load-misses:u,minor-faults:u -- sleep "$seconds" 2>"$out_a" &
  sa=$!
  perf stat -p "$pidb" -e task-clock:u,cycles:u,instructions:u,branches:u,branch-misses:u,L1-dcache-load-misses:u,minor-faults:u -- sleep "$seconds" 2>"$out_b" &
  sb=$!
  wait "$sa" "$sb" || true
  kill "$pa" "$pb" 2>/dev/null || true
  wait "$pa" "$pb" 2>/dev/null || true
  rm -f "$fa" "$fb"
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
  bin="$(abspath "$bin")"
  need strace
  local stamp out holder pid_file target
  stamp="$(date -u +%Y%m%dT%H%M%SZ)"
  out="$OUT_DIR/strace-$stamp.txt"
  pid_file="$OUT_DIR/strace-$stamp.pid"
  start_hold "$bin" "$((seconds + skip + 2))" "$pid_file"
  holder=$HOLD_PID
  sleep "$skip"
  target="$(wait_target_pid "$pid_file" "$(basename "$bin")" "$holder")" || {
    kill "$holder" 2>/dev/null || true
    exit 1
  }
  timeout "$seconds" strace -f -c -p "$target" 2>"$out" || true
  kill "$holder" 2>/dev/null || true
  wait "$holder" 2>/dev/null || true
  rm -f "$pid_file"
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
  bin="$(abspath "$bin")"
  need heaptrack
  local stamp out wrap
  stamp="$(date -u +%Y%m%dT%H%M%SZ)"
  out="$OUT_DIR/heaptrack-$stamp"
  mkdir -p "$out"
  out="$(cd "$out" && pwd)"
  wrap="$out/wrap.sh"
  app_exe="$(readlink -f "$bin" || printf '%s' "$bin")"
  cat >"$wrap" <<EOF
#!/usr/bin/env bash
cd $(printf '%q' "$out")
heaptrack --record-only -- $(printf '%q' "$bin") "\$@" 0<&0 &
HT=\$!
APP_EXE=$(printf '%q' "$app_exe")
APP_BASE=$(printf '%q' "$(basename "$bin")")
stop_app() {
  tries=0
  while [ "\$tries" -lt 20 ]; do
    for c in \$(pgrep -P "\$HT" 2>/dev/null); do
      exe=\$(readlink "/proc/\$c/exe" 2>/dev/null || true)
      if [ "\$exe" = "\$APP_EXE" ] || [ "\${exe##*/}" = "\$APP_BASE" ]; then
        kill -TERM "\$c" 2>/dev/null
        return 0
      fi
    done
    tries=\$((tries + 1))
    sleep 0.1
  done
  kill -TERM "\$HT" 2>/dev/null || true
}
trap 'stop_app; wait "\$HT" 2>/dev/null; exit 0' TERM INT
wait "\$HT"
EOF
  chmod +x "$wrap"
  python3 "$PTY_HOLD" --seconds "$seconds" "$wrap"
  echo "heaptrack data under $out"
  ls -1 "$out"/heaptrack.* 2>/dev/null || true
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
  bin="$(abspath "$bin")"
  local so="$ROOT/build/perf/uprof.so" stamp out wrap
  mkdir -p "$(dirname "$so")"
  need cc
  cc -O2 -shared -fPIC -o "$so" "$ROOT/scripts/perf/uprof.c" -ldl -lpthread
  stamp="$(date -u +%Y%m%dT%H%M%SZ)"
  out="$OUT_DIR/uprof-$stamp.txt"
  wrap="$OUT_DIR/uprof-wrap-$stamp.sh"
  cat >"$wrap" <<EOF
#!/bin/sh
export LD_PRELOAD=$(printf '%q' "$so")
export UPROF_OUT=$(printf '%q' "$out")
export UPROF_WARMUP_S=2
export UPROF_HZ=10000
exec $(printf '%q' "$bin") "\$@"
EOF
  chmod +x "$wrap"
  python3 "$PTY_HOLD" --seconds "$seconds" --notify-usr1 "$wrap" || true
  if [ -f "$out" ]; then
    cat "$out"
    if command -v eu-addr2line >/dev/null 2>&1; then
      local top="$out.top"
      awk '
        /^[[:space:]]*[0-9]+[[:space:]]+0x/ {
          hits=$1; pc=$2; off=$3;
          gsub(/^\+/,"",off);
          obj="??"
          # last "(path)" is the mapped object (mawk-safe; no gawk match array)
          n = split($0, parts, "(")
          if (n > 1) {
            tail = parts[n]
            sub(/\).*/, "", tail)
            if (tail != "") obj = tail
          }
          print hits, pc, off, obj
        }
      ' "$out" | sort -nr -k1,1 | awk 'NR<=20 {print}' >"$top" || true
      echo
      echo "# hottest PCs (hits runtime_pc file_off object) via eu-addr2line"
      while read -r hits pc off obj; do
        [ -n "${off:-}" ] || continue
        local elf="$bin"
        if [ -n "${obj:-}" ] && [ "$obj" != "??" ] && [ -r "$obj" ]; then
          elf="$obj"
        fi
        printf '%s  %s  %s  %s  ' "$hits" "$pc" "$off" "$elf"
        eu-addr2line -f -C -e "$elf" "$off" 2>/dev/null | tr '\n' ' ' || true
        printf '\n'
      done <"$top"
    fi
  else
    echo "uprof produced no output at $out" >&2
    exit 1
  fi
}

cmd_rss() {
  local bin="" seconds=120 interval=5
  while [ $# -gt 0 ]; do
    case "$1" in
      --bin) bin=$2; shift 2 ;;
      --seconds) seconds=$2; shift 2 ;;
      --interval) interval=$2; shift 2 ;;
      *) usage ;;
    esac
  done
  [ -n "$bin" ] || usage
  bin="$(abspath "$bin")"
  local stamp out holder pid_file target
  stamp="$(date -u +%Y%m%dT%H%M%SZ)"
  out="$OUT_DIR/rss-$stamp.csv"
  pid_file="$OUT_DIR/rss-$stamp.pid"
  echo "writing $out (every ${interval}s for ${seconds}s)"
  start_hold "$bin" "$((seconds + 3))" "$pid_file"
  holder=$HOLD_PID
  target="$(wait_target_pid "$pid_file" "$(basename "$bin")" "$holder")" || {
    kill "$holder" 2>/dev/null || true
    exit 1
  }
  echo "t_sec,VmRSS_kB,VmHWM_kB,RssAnon_kB,RssFile_kB,Pss_kB,Private_Dirty_kB,Shared_Clean_kB,voluntary,nonvoluntary" >"$out"
  local t=0
  while [ "$t" -le "$seconds" ]; do
    if [ -d "/proc/$target" ]; then
      local vmrss vmhwm anon file pss privdirty sharedc volg nvolg
      vmrss="$(awk '$1=="VmRSS:"{print $2}' "/proc/$target/status" 2>/dev/null || true)"
      vmhwm="$(awk '$1=="VmHWM:"{print $2}' "/proc/$target/status" 2>/dev/null || true)"
      anon="$(awk '$1=="RssAnon:"{print $2}' "/proc/$target/status" 2>/dev/null || true)"
      file="$(awk '$1=="RssFile:"{print $2}' "/proc/$target/status" 2>/dev/null || true)"
      volg="$(awk '$1=="voluntary_ctxt_switches:"{print $2}' "/proc/$target/status" 2>/dev/null || true)"
      nvolg="$(awk '$1=="nonvoluntary_ctxt_switches:"{print $2}' "/proc/$target/status" 2>/dev/null || true)"
      pss="$(awk '$1=="Pss:"{print $2}' "/proc/$target/smaps_rollup" 2>/dev/null || true)"
      privdirty="$(awk '$1=="Private_Dirty:"{print $2}' "/proc/$target/smaps_rollup" 2>/dev/null || true)"
      sharedc="$(awk '$1=="Shared_Clean:"{print $2}' "/proc/$target/smaps_rollup" 2>/dev/null || true)"
      echo "$t,${vmrss:-},${vmhwm:-},${anon:-},${file:-},${pss:-},${privdirty:-},${sharedc:-},${volg:-},${nvolg:-}" >>"$out"
    fi
    t=$((t + interval))
    [ "$t" -gt "$seconds" ] || sleep "$interval"
  done
  kill "$holder" 2>/dev/null || true
  wait "$holder" 2>/dev/null || true
  rm -f "$pid_file"
  echo "summary (first/last/min/max per column):"
  awk -F, 'NR>1 { for (i=2;i<=6;i++) { if (!(i in mn) || $i<mn[i]) mn[i]=$i; if (!(i in mx) || $i>mx[i]) mx[i]=$i; last[i]=$i; if (NR==2) first[i]=$i } }
    END { split("VmRSS,VmHWM,RssAnon,RssFile,Pss", names, ",");
      for (i=2;i<=6;i++) printf "  %-10s first=%s last=%s min=%s max=%s\n", names[i-1], first[i], last[i], mn[i], mx[i] }' "$out"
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
    if [ -r "/proc/$pid/smaps_rollup" ]; then
      echo "# /proc/$pid/smaps_rollup"
      cat "/proc/$pid/smaps_rollup" || true
      echo
    fi
    echo "# smem row for pid=$pid"
    if command -v smem >/dev/null 2>&1; then
      smem -c "pid rss uss pss command" | awk -v p="$pid" 'NR==1 || $1==p {print}' || true
    fi
    echo
    echo "# top smaps RSS regions (kB)"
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
  rss) cmd_rss "$@" ;;
  record) cmd_record "$@" ;;
  smaps) cmd_smaps "$@" ;;
  *) usage ;;
esac

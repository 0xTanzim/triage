# 05 — Profiling Methodology

How every measurement in this lab is produced, compared, and accepted.
Normative basis: `ENGINEERING_STANDARD.md` §13.1–13.9 (cited as §13.x).
Existing harness: `scripts/perf/measure.sh` (stat / dual-A-B / heap modes,
output under `build/perf/`), `scripts/perf/pty_hold.py` (pty workload
driver), `scripts/perf/doctor.sh` (fail-closed toolchain check),
`tests/ci_matrix.sh heap` stage (heaptrack regression gate).

## 1. Question before tool

State the metric that can answer the question *before* measuring (§13.7).
triage is a 1 Hz telemetry loop: the sampler thread ticks every
`--rate` (250 ms–10 s, default 1000 ms), the main thread renders frames
on change. The user-visible costs are therefore:

- **per-tick sampler cost** (CPU time, syscalls, allocations per snapshot)
- **per-frame render cost** (CPU + bytes written to the tty)
- **steady RSS / retained heap** (long-running monitor must not leak)
- **tail behaviour** (slow tick under load, resize storms, sink stalls)

A microbenchmark win that does not move per-tick or per-frame cost is
supporting evidence only (§13.9), never acceptance proof.

## 2. Bottleneck → evidence mapping (§13.2)

| Suspected class | Required evidence here | Ritual to avoid |
|---|---|---|
| CPU-bound tick/render | `perf stat` (cycles, instructions, IPC, branch-misses), `perf record` + `report`/`annotate` hotspots, utilization | Frequency recording unless scaling can bias the comparison (§13.2) |
| Allocation-bound | `heaptrack` (rate + stacks), `heaptrack_print` totals; retention via `/proc/<pid>/smaps` rollup over time | Heap snapshots unrelated to a retention question |
| Memory-capacity | RSS/VmHWM trend over ≥60 s, `pmap -x` on demand | Peak-only snapshots |
| Syscall/I/O-bound | `strace -c` summary, syscall counts/tick from `collect_*` paths | `ltrace` on hot paths (distorts) |
| Contention | Sampler↔main handoff is lock-light by design (§13.8: verify, don't assume); evidence = `perf` sched events / context-switch counts in stat output | ThreadSanitizer runs presented as performance evidence (correctness only) |
| Cache-bound | `perf stat` cache-references/misses, L1-dcache-load-misses; `perf c2c` only if PMU passthrough proves usable on this hypervisor (see `08`) | Cache counters on EC2 without validating they are not distorted (§13.8.3) |

## 3. Measurement protocol (§13.7, lab binding)

1. **Fixed conditions:** commit hash, preset (`release` for perf claims —
   `-O3 -flto=auto`), compiler/tool versions (`doctor.sh` output),
   workload script + pty size (180×54 unless stated), `--rate 1000ms`,
   `TRIAGE_DISABLE_NVML` recorded either way.
2. **Warm-up separation:** discard the first tick-burst (cache/FD/NVML
   init). Steady-state window starts after ≥3 ticks.
3. **Repetitions:** ≥5 runs for A/B comparisons; interleave A/B order
   (dual mode of `measure.sh` runs both binaries simultaneously —
   preferred on this shared host). Report **median + spread** (min/max
   or IQR), never best-run-only. Retain raw outputs under `build/perf/`.
4. **Outliers:** exclude only with a documented cause (e.g. co-tenant
   steal spike visible in `/proc/stat`); never delete inconvenient runs.
5. **Overhead honesty:** `perf`/`heaptrack` perturb the target. State
   tool + mode with every number; heaptrack numbers are allocation
   *profiles*, not wall-clock truths — pair with `perf stat` timing.
6. **Environment recording:** hostname class (EC2), vCPU count,
   `perf_event_paranoid`, load average before/after. CPU frequency only
   when scaling/variance could bias (§13.2) — on this host, stolen-CPU
   time (`/proc/stat` steal) is the more relevant variance signal.
7. **Equivalence:** every optimized build must pass the full unit suite
   (`./build/dev/triage_tests`, 326 cases) and the pty smoke
   (`tests/monitor_smoke.py`) before its numbers are admissible (§13.9).

## 4. Acceptance rule (§13.9)

An optimization is accepted only when **all** hold:

- the win exceeds observed run-to-run noise (medians separated beyond
  spread) on the *representative* workload, end-to-end (per-tick or
  per-frame), with an Amdahl sanity check: local win × local share ≥
  claimed benefit;
- no regression in memory retention, tail tick latency, correctness
  (suite + smoke), or startup cost beyond noise;
- one variable changed per experiment (`git` commit per experiment,
  following repo convention);
- raw data + method preserved so the result is reproducible.

"Unmeasurable on this host" is a valid, recorded outcome — never a
licence to invent data (§13.2).

## 5. Lab-specific caveats

- **EC2 virtualization:** PMU events may be filtered or synthetic;
  validate any counter against a known micro-workload before trusting
  it (see `08`). Shared L3 and co-tenants add
  variance — hence simultaneous dual-A/B measurement.
- **Single sampler thread:** parallel-speedup reasoning does not apply
  to the tick path; cost reduction = less work per tick, fewer syscalls,
  fewer allocations — not more threads (and the 9-layer DAG + guardrails
  constrain where such changes may live).
- **Release binary is the perf subject;** dev/strict binaries differ
  (assertions, `-O0`) and their numbers are never extrapolated.

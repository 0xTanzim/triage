# 08 — Installation Report (Phase 1)

Executed 2026-12-15 under user-approved hybrid scope (recommended bundle
+ sudo items). Single-writer apt transaction by lead; verification by
three read-only subagents (Wave 2A CPU, 2B memory, 2C tracing).
Research basis: Phase-0 toolchain audit (trimmed; verdicts summarized
below). **No product source,
build config, or existing tool was changed** — suite still
326 passed, `doctor.sh` still 34 pass / 0 warn / 0 fail after installs.

## Installed (apt, Ubuntu 26.04 resolute, `--no-install-recommends`)

| Package | Version | Provides | Verification |
|---|---|---|---|
| `llvm-21` | 1:21.1.8-6ubuntu1 | `llvm-mca-21` | smoke run below |
| `llvm-21-tools` | 1:21.1.8-6ubuntu1 | FileCheck/lit/yaml-bench etc. | `llvm-mca` is **not** in `-tools` (audit inference corrected: it ships in `llvm-21`, proven by `dpkg -c`) |
| `libmimalloc-dev` (+`libmimalloc3`) | 3.2.8+ds-2 | headers + `libmimalloc.so.3` | LD_PRELOAD smoke PASS (2B) |
| `hwloc`, `libhwloc-dev` | 2.13.0-2 | `hwloc-calc`, `lstopo[-no-graphics]`, `hwloc-info` | topology agrees with `/sys` (2A) |
| `libbenchmark-dev` | 1.9.1-1build1 | headers, `.so`, `benchmark_main.a` | compile smoke PASS; **distro lib is DEBUG build** (2B caveat) |
| `python3-drgn` | 0.0.33-1build1 | drgn 0.0.33 | kernel-less PASS; live needs symbols+sudo (2C) |
| symlink ⚠ sudo | — | `/usr/local/bin/stackcollapse-bpftrace.pl` → `/opt/FlameGraph/…` | folded-output smoke PASS (2C) |

Explicitly **not** installed: VTune, Intel PCM, PerfSpect, AMD uProf,
MLC (hypervisor-incompatible — PMU section below), SystemTap (duplicates
bpftrace/BCC privilege surface), bloaty/Inferno/hotspot (no apt
candidate), sysprof (GUI stack), lldb-21 (gdb present; optional later).
`scripts/perf/install_toolkit.sh` was **not** run (audit finding: it would
downgrade Clang 21→20/CMake 4.2.3→3.31.6, build binutils from source,
run `sysctl -w`, and `npm install -g` — all conflicts on this host).

## Verification results (Wave 2, MEASURED, no-sudo)

### CPU / PMU (2A) — PASS with two FAIL-as-metric events

Own-process probe matrix (`perf stat -e <ev> -- true` + busy-workload
discriminator, 3.76 B cycles): `cycles:u`, `instructions:u`,
`branches:u`, `branch-misses:u`, `L1-dcache-load-misses:u`,
`minor-faults:u` all count truthfully. **`cache-references:u` /
`cache-misses:u` read 0 under load — FAIL as metrics on this guest**
(plain forms also 0; strengthens `07` §3.3). `context-switches:u` /
`cpu-migrations:u` read 0 only in `:u` form (plain forms count: 203/4)
— use plain events or `/proc` deltas. `perf record -e cycles:u`
own-process attach works (44 samples/5 s — idle monitor needs ≥60 s
windows and mandatory sample-count reporting).
`llvm-mca-21 -mcpu=graniterapids` is the honest estimator model (LLVM
host detection + kernel PMU name agree); estimator output only, never
mixed with measured cycles. hwloc trap recorded: logical PU ≠ Linux
cpu id (PU:1↔cpu2) — Phase 2 affinity code must map explicitly.

### Memory / allocators (2B) — PASS

mimalloc LD_PRELOAD smoke under triage: live in `/proc/<pid>/maps`,
zero warnings, clean exit, RSS same order as glibc baseline (no
superiority claim from one run — Phase 3 interleaved A/B owns that).
jemalloc 5.3.0 + `jeprof` present; tcmalloc 2.18.1 present (both
preload legs not yet exercised — Phase 3 must smoke each leg first).
heaptrack/heaptrack_print 1.5.0 confirmed. Google Benchmark builds and
runs; DEBUG-build library warning limits quantitative credibility.

### Tracing (2C) — DEGRADED without sudo, as predicted

bpftrace 0.25.0: version/help pass; `--info` and BEGIN probe fail on
`CAP_DAC_READ_SEARCH`/tracefs permission before any output. trace-cmd
3.3.3: event listing permission-denied. BCC: 132 `-bpfcc` tools present,
help works, execution not attempted. drgn: kernel-less import/helpers
PASS; live kernel additionally blocked by **missing debugging symbols**
for `7.0.0-1021-aws` (sudo alone insufficient — needs debuginfod/debug
package decision). stackcollapse-bpftrace.pl: PASS on raw bpftrace
output format (pre-folded input yields empty by design).

## Phase 2 prerequisites (hard requirements before trusting output)

1. **Fix `measure.sh` event lists** (`measure.sh:121,162`): remove
   `cache-references:u,cache-misses:u` (silently 0 here) and change
   `context-switches:u` → plain `context-switches`. Until then any
   cache/switch number from the harness is an artifact. Raw LLC event
   forms (`cpu/event=…/`) remain unprobed — probe before any LLC claim;
   Cachegrind is the hypervisor-independent fallback.
2. **Sudo budget decision** for tracing: `sudo bpftrace`, `sudo
   trace-cmd record`, `sudo *-bpfcc`, drgn symbol availability.
   None executed in Phase 1; each needs explicit approval.
3. **Allocator legs:** smoke jemalloc/tcmalloc preloads individually
   before the Phase 3 matrix; treat Google Benchmark absolute numbers
   as unusable until a non-DEBUG build exists.

## Phase 2 addendum (2026-12-15)

The sudo tracing probes deferred above were executed in Phase 2 under
explicit user approval (bounded `timeout` ≤20 s one-shots, exact
commands and state-change affirmations recorded in `07` §6.5):
bpftrace and trace-cmd PASS with sudo; BCC FAIL (7.0-header compile);
drgn live FAIL (missing debuginfo). `perf_event_paranoid` remained 1;
no sysctl/governor changes. Phase 5 security review: CLEAR with one
INFO documentation finding (SEC-LAB-001), dispositioned in `07` §6.5.

## Rollback

All Phase 1 changes are additive apt packages + one symlink:
`apt remove llvm-21 llvm-21-tools libmimalloc-dev hwloc libhwloc-dev
libbenchmark-dev python3-drgn` (autoremove for deps) and
`rm /usr/local/bin/stackcollapse-bpftrace.pl`. Product artifacts
unchanged; suite/doctor re-verified post-install (326 green, 34/0/0).

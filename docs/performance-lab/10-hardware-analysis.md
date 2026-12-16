# 10 — Hardware Analysis (Phase 4 synthesis)

Model: L1 application/runtime → L2 CPU execution → L3 cache → L4 DRAM/NUMA →
L5 kernel/interface → L6 digital microarchitecture (out of scope, below).
Host: EC2 c8ib.xlarge, Xeon 6975P-C, 4 vCPU (2C×SMT2), no cpufreq,
7.6 GiB RAM, single NUMA node (measurement conditions in `07` §0/§6).
Counters admissible on this guest: `08` (PMU truth table).
Phase 4 question: *where would hardware-level optimization plausibly
pay, given measured attribution?* Method: firmer sampling spike +
Amdahl bound before any implementation proposal (§13.8/§13.9).

## Attribution spike (MEASURED, period sampling)

`perf record -e cycles:u -c 50000`, 60 s post-warm-up window,
**n=2,025 samples, 0 lost** (vs n=437 default-period in `07` §6.1).
Self-cost top cluster (trimmed):

| Symbol | % | Samples |
|---|---|---|
| `build_cockpit_into` (main) | 12.10% | 245 |
| `parse_proc_pid_stat` (sampler) | 7.36% | 149 |
| `Frame::fill_rect` (main) | 5.48% | 111 |
| `collect_processes` (sampler) | 3.51% | 71 |
| `__memset_avx512_unaligned_erms` | 1.98% | 40 |
| `parse_u64` (sampler) | 1.73% | 35 |
| `malloc`/`_int_malloc`/`cfree` (combined) | ≈4.3% | 87 |

Render-side cluster ≈23%, sampler parse/collect cluster ≈13%,
allocator/libc ≈6%. No single hotspot exceeds ~12%; the cost is
diffuse across per-tick row building, formatting, parsing, and
memory ops — consistent with Phase 2 `perf record` at coarse grade.

## Amdahl bound (why no Phase 4 implementation is justified)

Steady-state CPU is ~0.26% of one core (`07` §6.1). Halving the
largest component (`build_cockpit_into`, 12%) would save ≈6% of that
≈0.016% of a core — below any defensible acceptance threshold and
below EC2 noise. L2/L3/L4 interventions (SIMD rewrites, layout
redesigns, prefetching) target counters this hypervisor either
filters (`cache-references` = 0, `08`) or hypotheses the diffuse
profile does not support. Per §13.9 (local win × local share must
matter end-to-end), **no hardware-level optimization is proposed from
this evidence**. This is a measurement result, not an omission.

## What would change the verdict

- **Many-process hosts — measured (2026-12-16, `07` §6.7).** The
  hybrid does make parse/collect dominant: at 3,195 processes
  `parse_proc_pid_stat` + `collect_processes` ≈ 53% of user space
  (threshold ≥30% met). But the end-to-end test fails the §13.9 bar:
  absolute cost is 24.2M instructions/s ≈ 0.9% of one core, marginal
  cost is cleanly linear (≈7.3k instructions/s per process) and tick
  cadence still holds at 1.03 s p50. Each remaining candidate (parse
  fast path, row-model rebuild) is 2–6% of tick cost ≈ 0.05% of a
  core — below noise significance. The scaling lever that did matter
  in this class was **memory**: the count-only replay ring grew
  unbounded (+580 kB/s at `--history 600`), now capped at 96 MiB
  (`09` E4).
- **Many-socket hosts — measured and fixed (2026-12-16, `07` §6.7
  socket scaling, `09` E5).** The cliff was real but it was a
  quadratic dedupe (capped at 4,096² by the per-process fd sweep), not
  socket-table volume and not E1's `port_counts`. After sort+unique
  dedupes, a shared immutable port table, an index sort, and a
  size-estimate parser reserve, 18k listeners cost 1.19B (ws1) /
  1.64B (ws4) instructions per 20 s — ≈59M/s and ≈82M/s, ~2–3% of one
  core — with cadence holding at p50 998 ms and RSS bounded by the
  E4 budget (ws4 109.6 MB at 35 s by depth trim; shared ws1 24.4 MB).
  Residuals are diffuse parse/build costs; no further surgery clears
  the significance bar.
- Counter availability: raw LLC events (`cpu/event=…/`) unprobed;
  Cachegrind remains the hypervisor-independent cache fallback.

## L6 scope statement

Transistor/RTL/synthesis concerns are out of scope for C++ profiling
(Verilator/EDA discipline). Software reaches hardware only via L1–L5
mechanisms modeled above (L1–L5); this lab claims nothing at circuit level.

## Next priorities (evidence-ordered)

1. Extended RSS trend (≥30 min) to bound slow-leak detection below
   kB/min class (`07` §6.3 caveat) — cheapest open correctness item.
2. Per-workspace cost split for ws2/ws3 (pty-driven workspace
   switching); ws1/ws4 are measured at ambient and at 18k listeners
   (`07` §6.7), including the persistent ambient inversion (ws1
   ≈43.4M vs ws4 ≈29.0M per 20 s — overview breadth, not ports).
   High-FD, churn, thread, and connection floods were audited in
   `07` §6.8 — linear or pruned, no further experiments queued.
   Strict algorithmic audit (complexity matrix, justified O(n log n)
   exceptions) closed in `07` §6.9 / `09` E7. Adversarial reliability
   audit closed discovery-only in `07` §6.10 with prioritized backlog
   §6.11 (ADV-01 shutdown join first); no fixes implemented yet.
3. drgn debuginfo (ddebs pocket) and BCC header compatibility are
   toolchain decisions, not optimizations — tracked in `08`, zero
   budget until approved/updated.

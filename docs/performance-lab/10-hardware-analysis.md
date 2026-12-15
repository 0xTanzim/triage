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

- A workload class where one cluster dominates: many-process hosts
  (nproc scaling makes `parse_proc_pid_stat`/`collect_processes`
  superlinear in tick cost), many-socket hosts (E1 gate in `09`
  becomes measurable), or high-FD processes (FD-refresh bursts).
  Phase 4 becomes actionable when Phase 2-style attribution on such
  a workload shows a ≥30% single-cluster share.
- Counter availability: raw LLC events (`cpu/event=…/`) unprobed;
  Cachegrind remains the hypervisor-independent cache fallback.

## L6 scope statement

Transistor/RTL/synthesis concerns are out of scope for C++ profiling
(Verilator/EDA discipline). Software reaches hardware only via L1–L5
mechanisms modeled above (L1–L5); this lab claims nothing at circuit level.

## Next priorities (evidence-ordered)

1. Extended RSS trend (≥30 min) to bound slow-leak detection below
   kB/min class (`07` §6.3 caveat) — cheapest open correctness item.
2. High-nproc / high-socket synthetic workloads to re-test E1-class
   gates and parse scaling (`07` §4 remaining items).
3. Per-workspace cost split (pty-driven workspace switching) +
   tail tick latency distribution.
4. drgn debuginfo (ddebs pocket) and BCC header compatibility are
   toolchain decisions, not optimizations — tracked in `08`, zero
   budget until approved/updated.

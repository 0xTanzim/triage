# 09 — Memory Optimization Report (Phase 3 experiments)

Both approved experiments concluded **negative on measured evidence**
and no product change was kept. Negative results are lab deliverables,
not failures: they close hypotheses with data (§13.9).

## E2 — Allocator comparison (LD_PRELOAD, lab-only)

Binary: release `06eb4c9a…` (pre-E1), 3 interleaved repeats/leg,
25 s warm-up + 25 s window, instructions primary (full data in
`build/perf/e2-results.tsv`). All four legs smoke-passed.

| Leg | Instr median (spread) | Cycles median | VmRSS-end | RssAnon-end |
|---|---|---|---|---|
| glibc | 54,032,314 (0.66%) | 50,290,422 | 9,000 kB | 2,984 kB |
| mimalloc | 53,160,097 (0.79%) | 50,871,497 | 9,440 kB | 3,260 kB |
| jemalloc | 53,406,522 (0.78%) | 51,840,292 | 9,856 kB | 3,260 kB |
| tcmalloc | 53,109,702 (0.31%) | 49,215,352 | 13,544 kB | 6,840 kB |

Verdict: instruction deltas −1.2…−1.7% (the three preload ranges
overlap each other; none overlaps glibc, jemalloc by only ~30k);
cycles contradict for mimalloc/jemalloc; **every preload
retains more RSS than glibc** (tcmalloc +4.5 MB VmRSS / +3.9 MB
RssAnon fails retention parity outright). No leg meets the swap bar (win *and* retention parity).
**glibc retained; zero-dependency product rule intact; no ADR needed.**
(F5 note: mimalloc measured-leg maps show `[anon:mimalloc]` regions;
the full `libmimalloc.so` path line is captured in the smoke-leg maps
under `build/perf/e2-smoke-*` — future runs should capture full maps
per measured leg.)
Revisit only with a workload where allocation dominates end-to-end
(current tick is syscall/parse-shaped, `07` §6.4).

## E1 — Socket-summary demand-gate (`track_port_counts`) — REVERTED

Hypothesis (from `07` §2.8 suspect #5, refined by source reading):
`port_counts` hash updates run for every non-listening socket row on
every tick, but the map is consumed only in the ports-build path
(`collect_ports.cpp:339`) — dead work on Overview ticks. TCP aggregate
counts (displayed + diagnostics) and listening sockets (port tags)
must stay fresh; only the map updates are gated.

Implementation (reverted): `track_port_counts` threaded through
`parse_proc_net_sockets_summary` → `socket_summary` →
`read_socket_table_summary`; callers pass
`ports_wanted || !baselines.ports`. Suite 327 (new regression case for
untracked mode: TCP counts intact, map empty, listening retained) +
pty smoke green on the experiment build.

A/B (8 interleaved launches, warm-up 30 s + 25 s windows, ABBA):

| | Instructions median [range] | Δ vs old |
|---|---|---|
| OLD (pre-E1 `06eb4c9a…`) | 53,474,310 [53,315,011–53,742,552] | — |
| NEW (E1) | 53,394,494 [53,116,092–53,527,985] | **−0.15%** |

Raw 25 s-window values in run order (instructions / cycles):
OLD₁ 53,315,011/47,962,304 · NEW₁ 53,523,369/50,326,836 ·
NEW₂ 53,527,985/50,055,626 · OLD₂ 53,742,552/50,383,697 ·
OLD₃ 53,410,117/48,915,040 · NEW₃ 53,116,092/49,955,248 ·
NEW₄ 53,265,619/50,185,320 · OLD₄ 53,538,503/49,681,230.
(Cycles medians: OLD 49.30M, NEW 50.12M — adverse, noise-grade.)

Ranges overlap almost completely; cycles median was adverse (+1.7%,
noise-grade). **Win does not exceed noise → rejected per §13.9 and
reverted** (`git checkout`, suite back to 326, release binary identity
restored to `06eb4c9a…`). Interpretation: on this host the socket
count is small, so hash churn is immaterial end-to-end; the gate
remains a valid dead-work removal to re-propose only with a
high-socket-count workload demonstrating measurable effect.

## E3 — Periodic `malloc_trim` (KEPT)

Extended 600 s RSS/PSS trend (`07` §6.5b) found step-wise arena
retention (+388 kB after a 405 s flat plateau; live heap flat across
durations by heaptrack — not a leak). Controlled churn arms showed
auto-return-disabled retention of +752 kB without trim vs +320 kB
with `malloc_trim(0)` every 60 ticks (zero measurable instruction
cost). Kept in `Sampler::work` (Linux-guarded); shipped-config value
is bounded return latency (≤60 ticks), honestly not a large permanent
saving — see `07` §6.5b for full data and n=1/arm limitation.

## E4 — Replay ring byte budget (KEPT)

Hypothesis: `SnapshotRing<Snapshot>` sized by snapshot count only
(`--history`, 1..600). Snapshots carry the process summary, so at high
nproc the count-based ring pins hundreds of MB: measured at 3.2k
processes with `--history 600`, RSS grew 580 kB/s without bound (80 MB
at 110 s; ≈385 MB extrapolated at 600 snapshots — OOM-class on an
8 GB host, 4× faster at `--rate 250ms`). Memory, not CPU, is the first
scaling failure: CPU scales linearly to ≈0.9% of a core at 3.2k
processes and cadence holds at 1.03 s p50 (`07` §6.7).

Implementation: `sampling/footprint.*` estimates a snapshot's retained
bytes (vector capacity × element size + heap strings across
process/port/connection/sensor/GPU payloads); `SnapshotRing::push`
takes a per-snapshot cost, enforces a 96 MiB budget by evicting oldest
first, and returns every eviction for arena-side retire. Replay ages
derive from snapshot timestamps and `from_back()` already clamped, so
a shortened ring only shortens how far back `p` can page.

Verification (3.2k procs, 1 Hz, pty-driven):

| Arm | Result |
|---|---|
| `--history 600`, unbounded | +580 kB/s growth, 80.1 MB at 110 s |
| `--history 600`, budget | flat 63.9–66.4 MB over 100–240 s; accounting saturates at 86 snapshots/95.4 MiB, never >96 MiB in 155 pushes |
| `--history 30`, both builds | 33–35 MB plateau, indistinguishable |
| instructions A/B (2 runs each, 3.2k procs) | 663.7M / 663.9M → 666.6M / 667.1M per 30 s (+0.44%), the estimator scan |

Accounting is conservative by design: shared metrics (the process
summary reused across the 2 s process period) are counted per
snapshot, so retained depth is ≈1.9× smaller than unique bytes would
allow — the correct direction for a safety cap, documented in the CLI
semantics. Tests: ring budget eviction (cap-first and budget-first
paths, oversize single snapshot), estimator upper bounds to catch
double counting; 328 suite on dev/strict, ASan/UBSan/TSan, pty smoke
all green.


## E5 — Socket-scale quadratic dedupe + shared port table (KEPT)

Hypothesis tested at 18,008 listeners in one process (`07` §6.7
socket scaling): the ~165× instruction cliff vs ambient was a
quadratic, not socket-table parsing volume. Evidence chain: count
sweep discontinuous between 1k and 3.9k sockets (0.505B → 5.400B per
20 s) then sublinear — the signature of the 4,096 per-process
socket-inode cap squared; frame-pointer profiles put ≈61% under
`build_process_rows` string compares. Three linear-scan dedupes were
the mechanism: renderer `PortList::add`, sampler detail port-tag
refresh (`collect_processes`), and owner-sweep appends
(`collect_ports`). E1's `port_counts` gate is not implicated
(listening rows never touch `port_counts`) and stays reverted.

Fixes, in measurement order (18k listeners, instructions/20 s):

| Step | ws1 | ws4 | Note |
|---|---|---|---|
| pre-fix | 6.79B | 2.95B | cliff |
| sort+unique dedupe (3 sites) | 1.476B (−78%) | 3.251B | ws4 unchanged: separate driver |
| shared immutable `PortTable` (`Metric<shared_ptr<const PortTable>>`, baselines + snapshots share one table) | 1.259B (−15%) | 2.604B (−20%) | kills the per-tick 18k-row deep copy (was 12% `memmove` on ws1) |
| index sort of rows; size-estimate parser reserve; shared-table footprint cache | 1.188B (−6%) | 1.642B (−38%) | direct struct sort was ~9% on ws4; `std::count` reserve scan was 17% on ws1 and was replaced by `size/128` |

Memory: shared-table ws1 RSS ends at 24.4 MB vs pre-fix 130.8 MB at
35 s (default history); ws4 rebuilds live tables, so the E4 budget
bounds retention at 109.6 MB by trimming depth. Frame cadence holds
(p50 998 ms both workspaces; ws4 p95 1,039 ms). The footprint
estimator still counts the shared table per snapshot (conservative,
same policy as E4) — the cache only avoids recomputing its bytes for
the last-seen table, it does not change accounting.

Residuals are diffuse (parse summary, row construction, hash maps,
malloc) with no remaining quadratic found; further surgery targets
single-digit percentages of a ~2–3%-of-one-core absolute cost.
Verification: 328 tests on dev/strict/fallbacks builds, ASan/UBSan/
TSan 328 each, pty smoke green.

## E6 — Runtime-explosion audit fixes: descendant memoization + fill pid map (KEPT)

Full candidate list and verdicts: `07` §6.8 (20 items). Two further
fixes landed from that audit:

- `descendant_count` (item 4): the per-row subtree walk re-ran for
  every mapped row of the same owner, with a linear `seen` scan —
  a 600-deep chain owning 2,000 listeners cost 6.71B instr/18 s vs
  83M (depth only) + 270M (sockets only). Memoized per build
  (distinct roots only; instrumentation showed 2 misses vs 1,999
  hits per build, 261k compares) plus an inner-loop cap break.
  Combined load: 5.8B → 1.9B instr/16 s; phase timing afterwards:
  ports build ≈12 ms, whole collect ≈27 ms per 2 s cycle.
- `build_port_rows` fill (item 5): per-row linear scan over all
  processes replaced by a per-build pid→sample map. No measurable
  delta at 20k rows × 1.2k processes (inside the 2.20–2.65B/16 s
  run-to-run band) — kept as an asymptotic guard, honestly not a
  measured win.

Everything else audited was linear, pruned, gated, or already
bounded (items 6–20 in `07` §6.8; churn and thread floods measured
clear). Verification: 328 tests dev, pty smoke via suite runs in
E5; strict/sanitizer re-runs recorded with this commit.

## E7 — Strict algorithmic audit (O(n) ceiling): three kept, one reverted

Full matrix: `07` §6.9. Cases, in order:

| Case | Original → optimized (worst-case) | Evidence | Decision |
|---|---|---|---|
| A1 double-sort tag dedupe | 2·O(t log t) → O(t log t) | MEASURED −3.4% @18k ws1 (962.2M→929.8M/16 s, 2 runs/arm) | KEPT |
| A2/A3 set membership (selection + grouping) | O(e·p), O(g·e) → O(p+e), O(g+e) avg | PROVEN + micro-bench 3.1× (200×3,000) | KEPT |
| A4 cgroup cache index | O(p·d) compares → O(p) avg beyond 128 distinct | MEASURED micro-bench 39× @d=2,000 | KEPT |
| A5 port-row radix sort | O(r log r) → O(r) key order | MEASURED A/B @20k rows: inside variance, no gain | REVERTED |

Justified ceiling exceptions (display sort for navigation semantics,
ordered grouping, pid-index sorts, tiny bounded sorts) are recorded
in `07` §6.9 with reasons — not silently accepted. Hash-indexed
worst cases (flooding) are likewise documented residuals; inputs are
kernel-generated. Verification: 328 tests dev/strict/ASan/UBSan/TSan
plus pty smoke and musl-container build re-run with this batch.

## Standing conclusions

- Steady marginal churn ≈287 allocs / 53 temporaries / 363 kB per tick
  (`07` §6.2) is dominated by per-process `/proc` parsing and render
  formatting shape — not allocator choice and not socket-map churn.
- RSS plateaus after warm-up (`07` §6.3): retention/fragmentation is
  not a live problem at minute scale; slower drift remains bounded
  only by longer trends (extend the §6.3 sampler when needed).
- High-nproc scaling is linear and cadence-clean; high-socket scaling
  had one real quadratic (E5 dedupes), now fixed, with residuals
  diffuse. A 20-candidate explosion audit (`07` §6.8, E6) found one
  more product-term blowup (deep tree × mapped rows) and otherwise
  linear/pruned/gated paths. Remaining justified targets need firmer
  attribution (`10` §Phase 4) or a genuinely new workload class.

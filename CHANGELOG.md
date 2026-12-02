# Changelog

All notable changes to `triage` are recorded in this file.

## [1.0.0] - 2026-12-02

Initial public release of `triage` on Linux `x86_64`, written in C++26 with zero third-party dependencies.

### Highlights
- **Diagnostic-first cockpit (`4` workspaces):**
  - `[1] Overview`: per-core CPU split/grid/heatmap, GPU adapters, memory/swap/cache, deduplicated storage mounts, network interfaces, workloads, and thermal rollup.
  - `[2] Workloads`: full process table with Apps, Services, Containers, Ports, and aggregate-CPU Tree lenses.
  - `[3] Hardware`: full `hwmon`/thermal/fan/power matrix, CPU policy, and multi-adapter GPU detail (NVIDIA NVML + Intel/AMD DRM).
  - `[4] I/O & Net`: storage block-device tree with active disk I/O culprits alongside the listening-ports workbench (`Dev`, `Exposed`, `All`, `Conns`, `Ifaces`).
- **Rule-based health engine and inspection:**
  - Deterministic verdicts (`MEMORY THRASHING`, `DISK I/O STALL`, `THERMAL THROTTLING`, `NOMINAL`, `UNKNOWN`) with named non-kernel culprits and Explain (`e`) evidence drawer.
  - Time-travel snapshot replay (`p`, `[` / `]`, default 30 snapshots, configurable `1..600` via `--history`) and baseline diff (`b`).
  - `Metric<T>` availability tracking across all telemetry sources so missing or permission-gated values never render as zero.
- **Safety and privacy boundaries:**
  - Read-only everywhere except operator-confirmed process signalling (`x` -> `t`/`s`/`K`) and Smart Free port teardown in `src/app/signal.cpp`, pinned with `pidfd_open` + `(pid, starttime)` verification.
  - Hard ban on `/proc/*/environ` across the codebase, verified by `tests/test_guardrails.cpp`.
- **Systems efficiency at `1000 ms` cadence:**
  - Single `"triage:sampler"` background thread with `Sampler::retire()` snapshot recycling, persistent `pread()` descriptors for fixed `/proc` and `/sys` seqfiles, socket-aware FD sweeps, and 16-byte cache-aligned `Cell` frame buffers (`4.12M–4.22M` instructions/sec in release builds).
- **Verification:**
  - 294 registered unit, fuzz, and guardrail tests across `dev`, `strict` (`-Werror`), `fallbacks`, and Clang `ASan`/`UBSan`/`TSan`, plus 100 PTY screen-model checks in `tests/monitor_smoke.py` (97 on release).

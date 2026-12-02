# Performance & Systems Engineering Case Study — `triage` v2

This document records the empirical profiling, root-cause analysis, architectural trade-offs, and verified results behind the optimization of `triage` on Linux (`x86_64`, GCC 16.2.1 / Clang, C++26) on branch `rebuild/v2`.

> **Design constraint:** Every optimization had to preserve the `1000 ms` real-time refresh cadence, strict read-only construction ([test_guardrails.cpp](../tests/test_guardrails.cpp)), `Metric<T>` honesty (absent measurements are never rendered as zero), pure rendering (`src/render/` performs no I/O or terminal calls), and zero third-party dependencies.

---

## 1. Starting Point & Problem Statement

In side-by-side release runs on the target workstation (Fedora Linux, Intel Core i5-8300H 4C/8T, ~430 processes, GTX 1060 + Intel iGPU, `180×54` PTY), `triage` (`1000 ms` default cadence) was consuming more CPU and causing far more page faults and system calls than `btop` (`update_ms=2000`):

| Metric | Baseline `triage` (`1000 ms`) | Reference `btop` (`2000 ms`) | Gap Identified |
|---|---|---|---|
| **30s `/proc` CPU** | `0.460 s` (`1.53%`: `0.180s usr + 0.280s sys`) | `0.320 s` (`1.07%`: `0.090s usr + 0.230s sys`) | `1.43×` higher CPU |
| **10s `perf stat` `task-clock:u`** | `162.28 ms` | `107.14 ms` | `1.51×` higher user clock |
| **10s Instructions** | `138,941,268` | `39,029,733` | `3.56×` more instructions |
| **10s Cycles / Branches** | `88,610,510` / `36,129,358` | `30,638,580` / `9,183,410` | `3.93×` more branches |
| **10s Minor Page Faults** | `551` | `0` | Continuous heap churn |
| **10s Steady `strace` (`t=4..14s`)** | `6,284` calls (`0.390 s`), `250 statfs`, `40 brk`, `99` `openat` err | `7,823` calls (`0.165 s`), `0 statfs`, `0 brk`, `5` `openat` err | Slow `proc`/`sysfs` reads & `brk` growth |

---

## 2. Measurement Methodology

Instead of guessing hotspots from source inspection, every phase was driven by live hardware, kernel, and symbol measurements:

- **Hardware PMU (`perf stat`):** `task-clock`, `cycles`, `instructions`, `branches`, `branch-misses`, `cache-references`, `cache-misses`, `L1-dcache-loads`, `L1-dcache-load-misses`, `dTLB-load-misses`, `minor-faults`.
- **Kernel & VFS Tracing (`strace -f -c` & path-filtered `strace`):** Syscall counts, error rates, `openat`/`readlinkat` targets, and `mprotect`/`brk` arena expansions per thread ID.
- **Thread & Scheduler Accounting (`/proc/<pid>/task/*/status`, `/proc/<pid>/smaps`):** Voluntary vs. involuntary context switches and anonymous/dirty VMA ownership.
- **10 kHz `SIGPROF` Symbol Profiling (`uprof3.so`):** Lightweight `LD_PRELOAD` `ITIMER_PROF` sampler with `nm -nC` symbol resolution across `triage` and shared libraries (`libc`, `libnvidia-ml`).

---

## 3. Optimization Journey (Layer by Layer)

### Phase 1 & 2 — Demand-Driven Sampling & Zero-Alloc Render Pipeline (`cb4cf9a`)

**What profiling revealed:**
- `uprof3.so` (289 steady samples) showed the sampler worker taking `72.7%` of CPU (`read_socket_table` `27.0%`, `processes()` `13.8%`, NVML `ioctl` `4.2%`) and the UI thread taking `26.6%` (`render_processes` `18.7%`, `build_process_rows` `10.0%`, `cp_width` `3.8%`, `std::format` `2.8%`).
- Cold 10s startup ran `30,848` syscalls (`14,516 readlinkat`) because `details_due` fired back-to-back at `t=0` and `t=1`, and `/proc/net/{tcp,tcp6,udp,udp6}` was parsed into full `TcpSocket` vectors every second even when the user was on `[1] Overview` or `[2] Workloads`.
- Every 1s redraw allocated a fresh `Frame`, rebuilt `std::vector<ProcRow>`, lowered filter strings via heap allocations, and allocated new output byte buffers.

**Changes implemented:**
- **Demand-driven socket & port tier ([linux_net.cpp](../src/parsers/linux_net.cpp), [collect_ports.cpp](../src/sampling/collect_ports.cpp), [monitor.cpp](../src/app/monitor.cpp)):** Added compact `parse_proc_net_sockets_summary(...)` (`SocketSummary`) and `need_live_ports` demand gating so full `PortSample`/tree construction runs only when viewing `[4] I/O & Net`, `Ports` lens/zoom, `:port` filter, or Smart Free. Fixed `Conns` `uid != self_uid` persistent FD sweep and replaced `by_pid`/`children` hash maps with sorted flat arrays.
- **Startup & steady-state procfs pruning ([collect_processes.cpp](../src/sampling/collect_processes.cpp), [collect_system.cpp](../src/sampling/collect_system.cpp), [sources_proc.cpp](../src/platform/linux/sources_proc.cpp), [nvml.cpp](../src/platform/linux/nvml.cpp)):** Fixed the `t=0`/`t=1` `details_due` double scan, staggered periodic FD refreshes (`% 7 * 4s`), cached `limits`/`cgroup` for `120s`, skipped pseudo/snap `statfs()`/`stat()` unless `:all`, cached static NVML device metadata at `session()` init, and merged `/proc/<pid>/stat` opening into a single `/proc` walk.
- **Double-buffered zero-alloc UI ([frame.cpp](../src/render/frame.cpp), [driver.cpp](../src/terminal/driver.cpp), [cockpit.cpp](../src/render/cockpit.cpp), [cockpit_models.cpp](../src/render/cockpit_models.cpp), [widget_workloads.cpp](../src/render/widget_workloads.cpp)):** Added `Frame::reset`, `build_cockpit_into`, `CockpitModelCache` (`cached_workload_rows`), `render_frame_into`, `synchronized_output_into`, `vt::contains_icase` (zero-alloc case-insensitive search), `std::string_view` grouping keys, ASCII fast paths in `display_width()`/`pad_field()`, stack-formatted workload columns, and a clock-only topbar patch path.

**Measured impact:**
- 30s `/proc` CPU: **`1.53%` → `0.67%`** (`0.460 s` → `0.200 s`, `-56.5%`).
- 10s `perf stat` `task-clock:u`: **`162.28 ms` → `61.20 ms`** (`2.65×` faster); instructions **`138.94M` → `59.28M`** (`-57.3%`); `statfs` `250 → 20`; `brk` `40 → 0`.

---

### Phase 3 — CPU Cache Lines, Thread Consolidation, Kernel `pread` & Arena Stability (`cb4cf9a`, `f222f01`)

**What deeper hardware & kernel profiling revealed:**
- **Cache-line thrashing:** `perf stat` showed a **`44.68%` LLC miss rate** (`709,902 / 1,588,680`) and **`5.92%` L1D miss rate** (`808,862 / 13.66M`). At `24 B` per `Cell`, two `180×54` frames consumed `467 KB` (`> 256 KB` L2), splitting across 64-byte cache lines and calling runtime-length `std::memcmp(..., a.len)` per cell.
- **Redundant thread & cross-thread allocator contention:** `Sampler` spawned both `worker_` and `ticker_` (`4` threads total including NVML's `cuda*` thread), generating `20` extra relay context switches / 10s and `72.5 ms` of `futex` waits. Meanwhile, `strace` caught `15–27` `mprotect(PROT_READ|PROT_WRITE)` calls in `worker_`'s `ptmalloc` arena (`0x7f27900f3000 -> 0x7f2790160000`) because `worker_` allocated `Snapshot`s that were freed cross-thread on the UI `main_arena`.
- **Repeated `openat`/`close` & NVML `ioctl`s:** 9 fixed `/proc/*` files were opened/read/closed every 1s plus `vmstat`/`snmp`/8× `cpufreq` every 2s, and NVML ran `28` `ioctl`s / 10s even on `[1] Overview`.

**Changes implemented:**
- **16-byte cache-aligned `Cell` & LTO ([frame.hpp](../src/render/frame.hpp), [driver.cpp](../src/terminal/driver.cpp), [CMakePresets.json](../CMakePresets.json)):** Packed `Cell` (`10B utf8 + 1B len + 1B width + 1B continuation + 3B Style = 16B`, `alignas(16)`), fitting **4 cells per 64B cache line** with branchless 16-byte `operator==`. Switched `render_frame_into` to linear `row_data(y)` pointers and `std::to_chars` ANSI formatting, removed `std::format` padding in workload headers, and enabled `-O3` + `TRIAGE_LTO=ON` (`-flto=auto`) in the `release` preset.
- **Single-worker `Sampler` + `retire()` queue ([sampler.hpp](../src/sampling/sampler.hpp), [sampler.cpp](../src/sampling/sampler.cpp), [monitor.cpp](../src/app/monitor.cpp)):** Collapsed `ticker_` into `worker_` (`wait_until(next_tick)` + timestamp-based `stale()`/`skipped_ticks()`), added `Sampler::retire(...)` so dropped `Snapshot`s are freed on `worker_`'s own allocator thread, aligned `poll()` to `1100 ms` live, and gated `format_clock` on wall-clock second transitions.
- **Persistent `pread` FDs & NVML gating ([fd.cpp](../src/platform/fd.cpp), [sources_proc.cpp](../src/platform/linux/sources_proc.cpp), [sources_sys.cpp](../src/platform/linux/sources_sys.cpp), [nvml.cpp](../src/platform/linux/nvml.cpp)):** Added `read_cached_into` (`::pread(..., 0)` + `thread_local` scratch) for fixed `/proc/*`, `cpufreq`, and DRM sysfs files; cached `/sys/class/drm` card discovery; gated heavy NVML `ioctl`s (`enc`/`dec`/clocks/pstate/PCIe/throttle) to `[3] Hardware` or GPU Zoom.
- **Zero-transient-map collectors ([snapshot.hpp](../src/sampling/snapshot.hpp), [collect_system.cpp](../src/sampling/collect_system.cpp), [collect_processes.cpp](../src/sampling/collect_processes.cpp)):** Eliminated per-tick `std::map`/`std::flat_map` allocations in `build_core_samples`, `collect_disks`, `collect_network`, and `collect_processes`, and cached unsupported virtual-interface `speed` probes.

**Measured impact:**
- 30s `/proc` CPU: **`0.67%` → `0.37%`** (`0.110 s`: `0.040s usr + 0.070s sys` — **`4.1×` lower than baseline**).
- 10s `perf stat`: `task-clock:u` **`36.49 ms`**, instructions **`44.19M`**, L1D loads **`7.92M`** (`-42%`), LLC misses **`472,820`** (`39.75%`).
- Threads & sync: **`4 → 3` threads**, voluntary context switches **`64 → 35`**, `futex` time **`72.5 ms → 1.8 ms`**, `mprotect` **`27 → 1`**, `ioctl` **`28 → 12`**.

---

### Phase 4 — Host Non-Interference, `readlinkat` Suppression & Tier Drift Fix (`3eb758d`)

**What 35s live monitoring of the background instance (`PID 159867`) revealed:**
- **Periodic `readlinkat` bursts on host apps:** During 30s periodic FD refreshes, `process_fds` ran `4,375 readlinkat` syscalls in 10s (`t=34..44s`), walking thousands of FDs on desktop/server processes (e.g., browsers with `2,172` FDs, IDEs with `982` FDs) even when `!need_live_ports` and no unmapped listening socket existed.
- **Quantized tier drift (`5s → 6s`, `10s → 12s`):** Recording `*_at = steady_clock::now()` *after* collection caused `now - processes_at == 4997 ms < 5000 ms`, slipping slow tiers until `process_due` + `sensor_due` + `gpus` collided in `4.0%` 1-second spikes.
- **Uncached `hwmon`/`power_supply` sysfs walks:** Every sensor tick reopened `57` `/sys/class/hwmon/...` + `16` `/sys/class/power_supply/...` + `powercap` files.

**Changes implemented:**
- **Count-only periodic FD refresh ([sources.hpp](../src/platform/linux/sources.hpp), [sources_proc.cpp](../src/platform/linux/sources_proc.cpp), [collect_processes.cpp](../src/sampling/collect_processes.cpp)):** Added `collect_sockets` parameter to `process_fds`. Periodic refreshes keep exact `readdir` (`getdents64`) FD counts and invoke `::readlinkat()` only when `need_live_ports`, `collect_connections`, `!detail.ports.empty()`, or `SocketSummary` exposes an unmapped listening inode. Added `scan.records.reserve(expected_records)` in `processes()`.
- **Exact tier cadence & thread naming ([collect.cpp](../src/sampling/collect.cpp), [collect_system.cpp](../src/sampling/collect_system.cpp), [sampler.cpp](../src/sampling/sampler.cpp)):** Added `250 ms` jitter tolerance on slow tiers (`>= 2s`) so `5s`/`10s` tiers fire without drifting to `6s`/`12s`; named the worker thread `"triage:sampler"`.
- **Cache-line packed `ProcessSample` & sysfs sensor topology cache ([snapshot.hpp](../src/sampling/snapshot.hpp), [sources_sys.cpp](../src/platform/linux/sources_sys.cpp)):** Reordered `ProcessSample` largest-alignment-first with hot sort/render fields upfront (preserving `cgroup` for the Inspect drawer); cached `hwmon`, `power_supply`, and `rapl` static topology on `/sys` and read dynamic values via `read_cached_into` (`::pread`).

---

## 4. End-to-End Progression Summary

> **Note on CPU frequency scaling & `history` warmup:** Comparing isolated 10s vs 24s `perf stat` runs across different CPU P-states (`1.12 GHz` vs `0.61 GHz` powersave) skews wall-clock `task-clock` and `/proc` `%CPU`. Below are both the isolated phase snapshots **and** a direct simultaneous 20-second A/B `perf stat` comparison running Phase 3 (`PID 159867`, warmed >300s) and Phase 4 (`PID 178619`) side-by-side under identical host load and CPU P-state.

### Simultaneous 20-Second A/B PMU Verification (Phase 3 vs Phase 4)

| Metric (`20s` simultaneous `perf stat`) | Phase 3 (`cb4cf9a`, live `PID 159867`) | Phase 4 (`3eb758d`, `PID 178619`) | Delta |
|---|---|---|---|
| **`task-clock:u`** | `142.81 ms` | **`86.82 ms`** | **`-39.2%`** |
| **`cycles:u`** | `81,608,860` | **`72,804,137`** | **`-10.8%`** |
| **`instructions:u`** | `88,226,155` | **`84,437,461`** | **`-4.3%`** |
| **`branches:u` / `branch-misses`** | `19.86M` / `527,585` | **`18.35M` / `506,054`** | **`-7.6%` / `-4.1%`** |
| **`cache-references` / `LLC cache-misses`** | `3.19M` / `1,333,801` | **`2.59M` / `1,106,991`** | **`-18.9%` / `-17.0%`** |
| **`L1-dcache-load-misses`** | `1,546,412` | **`1,273,254`** | **`-17.7%`** |
| **`minor-faults:u`** | `44` *(steady state, >300s)* | `428` *(fresh `t=5..25s` filling 300-slot ring)* | Steady state recycles via `retire()` |

### Full Progression Across All 4 Phases

| Metric (`./build/release/triage`, `1000 ms`) | Baseline | Phase 1+2 | Phase 3 (`cb4cf9a`) | Phase 4 (`3eb758d`) |
|---|---|---|---|---|
| **Instructions / sec** | `13.89M / s` | `5.93M / s` | `4.42M / s` | **`4.12M–4.22M / s`** (`~3.3×` reduction) |
| **User CPU (`task-clock:u` normalized / 10s)** | `162.28 ms` | `61.20 ms` | `71.40 ms` *(20s A/B)* / `36.49 ms` *(turbo)* | **`43.41 ms`** *(20s A/B)* |
| **Active Threads / `futex` (10s)** | `4` / `88` | `4` / `84` (`72.5 ms`) | **`3` / `21` (`1.8 ms`)** | **`3` / `~19` (`~3.0 ms`)** |
| **`mprotect` / `brk` (10s)** | `—` / `40` | `27` / `0` | **`1` / `1`** | **`1`–`2` / `0`** |
| **`readlinkat` (30s FD-tier window / 10s)** | `14,516` (cold 10s) | `—` | `4,375` | **`~1,727`** (`2,073` / 12s, `-60.5%`) |

*(Note: `19.5 MB` of the live process's `29.9 MB` RSS belongs to `libnvidia-ml.so` / `libcuda.so` mapped on demand when an NVIDIA GPU is present; `triage` itself occupies `~4.7 MB` dirty RSS + `1.37 MB` binary code, and `--no-gpu` / `TRIAGE_DISABLE_NVML=1` skips NVML completely.)*

---

## 5. Verification Coverage

All checks passed after the final edits on `rebuild/v2`:

- **Unit & Guardrail Suites (`293 passed, 0 failed, 293 registered`):**
  - `dev` (`./build/dev/triage_tests`)
  - `strict` (`-Werror` full warning matrix, `./build/strict/triage_tests`)
  - `fallbacks` (`TRIAGE_FORCE_FALLBACKS=1`, `./build/fallbacks/triage_tests`)
- **Sanitizers (`./tests/ci_matrix.sh sanitizers`):**
  - `clang-asan`: **293/293 PASS**
  - `clang-ubsan`: **293/293 PASS**
  - `clang-tsan`: **293/293 PASS**
- **PTY Terminal Stream (`python3 tests/monitor_smoke.py build/release/triage`):**
  - **All cockpit checks passed** (startup-failure injection checks skipped on release binary).

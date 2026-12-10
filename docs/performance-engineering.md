# Performance Engineering: Cutting `triage` v2 CPU and Cache Footprint

> **Toolkit:** agents should bootstrap and measure with
> [perf-toolkit.md](perf-toolkit.md) (`scripts/perf/install_toolkit.sh`,
> `doctor.sh`, `measure.sh`). This document is the case study and methodology.

On an idle Linux desktop (~430 live processes, Fedora 44, Core i5-8300H 4C/8T, GTX 1060 + Intel iGPU), early `triage v2` burned `1.53%` CPU (`0.460 s` over 30 s) and `138.9M` retired instructions in 10 seconds at `1000 ms` cadence. Reference `btop` (polling at `2000 ms`) used `1.07%` CPU (`0.320 s`) and `39.0M` instructions in the same 10 seconds, with zero minor page faults.

Why was a zero-dependency C++26 monitor executing three and a half times as many instructions per second as `btop`? Guessing from source code would have pointed at the terminal or procfs loops. Running hardware counters, `strace`, and a `SIGPROF` sampler pointed somewhere else entirely.

All numbers here come from `build/release/triage` (`180x54` PTY, default `1000 ms` tick) unless noted. Two constraints stayed fixed through every pass: keep the `1000 ms` default rate so short spikes still show up, and keep missing metrics explicitly absent (`Metric<T>`) instead of substituting zero.

## 1. What the baseline traces showed

| Metric (release, `1000 ms` unless noted) | Baseline `triage` | Reference `btop` (`2000 ms`) |
|---|---|---|
| 30s `/proc` CPU time | `0.460 s` (`1.53%`, peak 1s spike `6.0%`) | `0.320 s` (`1.07%`) |
| 10s `perf stat` `task-clock:u` | `162.28 ms` | `107.14 ms` |
| 10s instructions retired | `138,941,268` (`13.89M/s`) | `39,029,733` (`3.90M/s`) |
| 10s cycles / branches | `88,610,510` / `36,129,358` | `30,638,580` / `9,183,410` |
| 10s minor page faults | `551` | `0` |
| 10s steady `strace` (`t=4..14s`) | `6,284` calls (`0.390 s`), `250 statfs`, `40 brk`, `99` `openat` err | `7,823` calls (`0.165 s`), `0 statfs`, `0 brk`, `5` `openat` err |
| Cold 10s startup `strace` | `30,848` calls (`14,516 readlinkat`) | `—` |

Notice `btop` was not making fewer syscalls (`7,823` vs `6,284`), yet it finished in a quarter of the user instructions and zero minor faults. Because `kernel.perf_event_paranoid=2` blocks kernel-space `perf record` here, we injected a small `LD_PRELOAD` `ITIMER_PROF` sampler (`uprof3.so`, 10 kHz after a 4 s warmup) and mapped addresses against `nm -nC ./build/release/triage`.

Out of `289` samples in 20 seconds:
- **72.7% sat inside the sampler worker.** `read_socket_table -> read_file_into -> read_all_into` alone took **27.0%** of total CPU. Every single tick, even while sitting on `[1] Overview` or `[2] Workloads`, `triage` parsed `/proc/net/{tcp,tcp6,udp,udp6}`, allocated `TcpSocket` strings for active connections, and walked `/proc/<pid>/fd` for every process matching uid criteria.
- **26.6% sat on the UI thread.** `render_processes` took `18.7%` (`build_process_rows` `10.0%`, `cp_width` `3.8%`, `std::format` `2.8%`, `render_frame` `2.4%`). Every tick allocated a fresh `Frame` (`~233 KB`), `render_bytes`, and `sync_bytes`, rebuilt the sorted row vector, and lowered strings via heap copies for filter checks.
- **Cold-start double scan.** At `t=0`, `details_due` fired but left `baselines.process_details_at` unset whenever `port_of_inode` was clean, so `t=1` walked every `/proc/<pid>/fd` directory a second time (`14,516 readlinkat` syscalls in the first 10 seconds).

## 2. Final architecture after all four passes

```mermaid
flowchart LR
  Kernel["/proc & /sys seqfiles + pid/fd"] -->|"pread() offset 0 + socket-aware fd scan"| Sampler["triage:sampler (single jthread)"]
  Sampler -->|"immutable shared_ptr<Snapshot>"| UI["UI main thread (signalfd + eventfd poll)"]
  UI -->|"CockpitModelCache + 16B Cell Frame"| TTY["row-strided ANSI diff -> PTY"]
  UI -.->|"Sampler::retire(old)"| Sampler
```

The sections below trace what changed in each phase and what the counters proved (and disproved).

## 3. Phase 1 & 2: Demand-driven sockets and zero-alloc rendering

The largest quick win was stopping work the operator could not see (`cb4cf9a` includes the combined tree, after incremental parser/sampler slices).

On the data plane, [linux_net.cpp](../src/parsers/linux_net.cpp) and [collect_ports.cpp](../src/sampling/collect_ports.cpp) gained a lightweight path, `parse_proc_net_sockets_summary`, filling `SocketSummary` with stack-formatted IPv4/IPv6 buffers via `std::to_chars`. Unless the user is on `[4] I/O & Net`, zoomed into Ports, using a `:port` filter, or opening Smart Free (`need_live_ports`), `collect_ports` skips constructing `PortSample` vectors and trees. Moving onto `[4]` flips `Sampler::set_demand(...)` and wakes `worker_` immediately (`wake_now`), so the port table fills without waiting for the slow tier.

We also anchored `process_details_at` on `t=0`, staggered periodic `30s` `/proc/<pid>/fd` refreshes across `(pid % 7) * 4s`, cached `limits`/`cgroup` reads for `120s`, skipped `statfs()`/`stat()` calls on pseudo/loop/snap mounts unless `:all` (`show_hidden_mounts`) is toggled, and merged per-process stat reads into one `/proc` directory `openat` pass with stack scratch buffers.

On the UI thread ([cockpit.cpp](../src/render/cockpit.cpp), [cockpit_models.cpp](../src/render/cockpit_models.cpp), [text.cpp](../src/domain/text.cpp)):
- Added `Frame::reset`, `build_cockpit_into`, `render_frame_into`, and `synchronized_output_into` so buffers reuse existing capacity every tick.
- Replaced heap-allocating `contains_lowered()` calls with `vt::contains_icase()`, replaced `std::unordered_map<std::string, ...>` grouping keys with `std::string_view`, added an ASCII `< 0x80` fast path in `display_width` and `pad_field`, and gated the `hidden_ports` loop to port views.

User CPU in `30s` `/proc` accounting dropped from `1.53%` (`0.460 s`) to **`0.67%`** (`0.200 s`). Over `10s`, `perf stat` user clock fell from `162.28 ms` to `61.20 ms` (`2.65x`), instructions fell from `138.94M` to `59.28M`, `statfs` dropped from `250` to `20`, `brk` dropped from `40` to `0`, and `uprof3` samples dropped from `289` to `91`.

## 4. Phase 3: Cache lines, single worker thread, `pread`, and allocator arenas

Even at `0.67%`, hardware PMU counters looked wrong: `44.68%` LLC cache miss rate (`709,902 / 1,588,680` references) and `5.92%` L1D miss rate (`808,862 / 13.66M`). Digging into memory layout, threads, and syscalls surfaced four concrete problems:

1. **`24-byte` `Cell` straddled 64-byte cache lines.** Two `180x54` frames took `467 KB`, blowing out both per-core L1D (`32 KB`) and L2 (`256 KB`). `Cell::operator==` called runtime-length `std::memcmp(..., a.len)`, and `render_frame_into` called `frame.at(x, y)` twice per cell plus `std::format_to`. We packed `Cell` in [frame.hpp](../src/render/frame.hpp) down to `16` bytes exact (`alignas(16)`, 10 zero-padded `utf8` bytes + `len`, `width`, `continuation`, `Style`), putting 4 cells cleanly in every 64-byte line (`467 KB -> 311 KB`). With zero-padded tail bytes, `operator==` compiles down to a branchless 16-byte register compare. We also added `Frame::row_data(y)`, rewrote ANSI emission with `std::to_chars`, and turned on `-O3 -DNDEBUG` with `-flto=auto` in [CMakePresets.json](../CMakePresets.json).
2. **Thread relay between `ticker_` and `worker_`.** `Sampler` used two background threads just to pass a wakeup flag (`64` voluntary context switches and `72.5 ms` of `futex` wait per 10s). Collapsing `ticker_` into `worker_` via `request_cv.wait_until(next_tick)` removed a thread, an `8 MB` stack, and a third of the context switches ([sampler.cpp](../src/sampling/sampler.cpp)).
3. **Cross-thread glibc arena churn.** `worker_` allocated `Snapshot` objects on a non-main `ptmalloc` arena, then the UI thread destroyed expired snapshots on `main_arena`, triggering `27` `mprotect` calls in 10s while the worker arena grew monotonically (`0x7f27900f3000 -> 0x7f2790160000`). Adding `Sampler::retire(std::shared_ptr<const Snapshot>)` hands aged snapshots back to `worker_` so allocation and `free` stay on the same arena.
4. **Opening and closing the same `/proc` and `/sys` files every second.** Adding `read_cached_into` ([fd.cpp](../src/platform/fd.cpp)) keeps persistent file descriptors for fixed seqfiles (`/proc/stat`, `meminfo`, `vmstat`, `net/snmp`, `pressure/*`, `cpufreq/scaling_cur_freq`, DRM attributes) and reads from offset `0` with `::pread` into reusable scratch strings. Heavy NVML queries (`enc_util`, `dec_util`, clocks, pstate, PCIe link info, throttle reasons) moved behind `collect_gpu_processes` ([nvml.cpp](../src/platform/linux/nvml.cpp)). Transient `std::map` / `std::flat_map` allocations in the CPU, disk, net, and process collectors became linear merges and scratch vectors.

After `cb4cf9a`: `30s` `/proc` CPU dropped to **`0.37%`** (`0.110 s`), voluntary context switches dropped from `64` to `35`, `futex` wait time dropped from `72.5 ms` to `1.8 ms`, `mprotect` dropped from `27` to `1`, `ioctl` dropped from `28` to `12`, L1D loads fell `42%` (`13.66M -> 7.92M`), and LLC misses fell `33.4%` (`709,902 -> 472,820`).

## 5. Phase 4: Host non-interference, `readlinkat` suppression, and tier drift

Because `triage` is meant to sit open beside active builds, editors, and browsers, we kept a Phase 3 binary (`PID 159867`) running in the background and inspected longer windows (`35s+`) plus `/proc/159867/smaps`.

Three subtle behaviors stood out:

1. **`4,375 readlinkat` syscalls in 10s (`t=34..44s`) hitting multi-FD user apps.** Whenever the `30s` FD refresh touched browsers or IDEs (`msedge` with `2,172` open FDs, `antigravity` with `982`), `process_fds` called `::readlinkat()` on thousands of anonymous pipes, `memfd`s, and eventfds, touching kernel dentry/fdtable paths on busy applications even when zero unmapped listening sockets existed. In [sources_proc.cpp](../src/platform/linux/sources_proc.cpp) (`3eb758d`), periodic `30s` refreshes now pass `collect_sockets = false` and count FDs via `readdir` alone unless live ports or GPU fdinfo are active, an existing port owner needs re-checking, or `SocketSummary` flags a newly opened unmapped listening inode. That cut `readlinkat` counts in the `30s` refresh window by **60.5%** (`4,375 -> ~1,727` per 10s; `2,073` over 12s).
2. **Quantized tier drift (`5s -> 6s`, `10s -> 12s`).** Recording `*_at` timestamps *after* `collect()` finished (~`2–3 ms` past `next_tick`) made `now - processes_at == 4997 ms < 5000 ms` on the fifth tick, pushing slow tiers back until process, sensor, and GPU sweeps collided in a `4.0%` 1-second spike. A `250 ms` slack window in `tier_period` ([collect.cpp](../src/sampling/collect.cpp#L296-L298)) locked the `5s` sweeps to exact 5-second boundaries (`t=3, 8, 13, 18, 23s`).
3. **73 uncached `/sys` opens per sensor tick and `smaps` attribution.** Static `hwmon`, `power_supply`, and RAPL channel discovery moved to a one-time `/sys` topology scan ([sources_sys.cpp](../src/platform/linux/sources_sys.cpp)), keeping sensor reads on `read_cached_into`. Meanwhile, `/proc/159867/smaps` explained why `triage` showed `29,884 kB` RSS: **`19.5 MB`** came from `libnvidia-ml.so` and `libcuda.so` (`13.5 MB` anonymous driver scratch + `6.0 MB` shared objects), while `triage` itself held **`~4.7 MB`** dirty RSS plus its binary (`~1.71 MiB`). It also confirmed `ProcessSample::cgroup` could not be deleted (Inspect renders it in [overlays.cpp](../src/render/overlays.cpp#L381)), so we kept it while grouping hot numeric sort keys (`cpu_percent`, `io_bps`, `rss`, `fds`, `pid`) at the front of `ProcessSample`.

## 6. Simultaneous A/B check (why Phase 4 looked slower at first, then beat Phase 3 by 39.2%)

One isolated Phase 4 `24s` run initially printed `0.58%` CPU (`t=5..29s`) against an earlier isolated Phase 3 run that printed `0.37%`. That comparison turned out to be bogus for two reasons:
- **CPU P-states differed:** the Phase 3 run executed at `1.12 GHz`, whereas the isolated Phase 4 run executed while the notebook CPU sat in `0.61 GHz` powersave (`task-clock:u` counts wall time spent active, not clock-normalized work). Even then, Phase 4 instructions/sec (`4.12M/s`) were already lower than Phase 3 (`4.42M/s`).
- **Warmup ring filling:** the fresh Phase 4 process was populating its 30-snapshot replay ring during the first 30 seconds (`428` minor faults), while Phase 3 had been alive >300 seconds (`44` minor faults).

Running **Phase 3 (`PID 159867`, `cb4cf9a`)** and **Phase 4 (`PID 178619`, `3eb758d`)** **at the exact same time** for 20 seconds under `perf stat` removed CPU frequency bias:

| `20s` simultaneous `perf stat` metric | Phase 3 (`cb4cf9a`) | Phase 4 (`3eb758d`) | Delta |
|---|---|---|---|
| `task-clock:u` | `142.81 ms` | **`86.82 ms`** | **`-39.2%`** |
| `cycles:u` | `81,608,860` | **`72,804,137`** | **`-10.8%`** |
| `instructions:u` | `88,226,155` | **`84,437,461`** | **`-4.3%`** |
| `branches:u` / `branch-misses` | `19.86M` / `527,585` | **`18.35M` / `506,054`** | **`-7.6%` / `-4.1%`** |
| `cache-references` / `LLC misses` | `3.19M` / `1,333,801` | **`2.59M` / `1,106,991`** | **`-18.9%` / `-17.0%`** |
| `L1-dcache-load-misses` | `1,546,412` | **`1,273,254`** | **`-17.7%`** |
| `minor-faults:u` | `44` *(>300s steady state)* | `428` *(`t=5..25s`, filling 30-snapshot ring)* | Reuses after 30s |

Across all four phases (`1000 ms` release binary):

| Metric | Baseline | Phase 1+2 | Phase 3 (`cb4cf9a`) | Phase 4 (`3eb758d`) |
|---|---|---|---|---|
| Instructions / sec | `13.89M/s` | `5.93M/s` | `4.42M/s` | **`4.12M–4.22M/s`** (`~3.3x` lower) |
| User clock / 10s (`perf stat`) | `162.28 ms` | `61.20 ms` | `71.40 ms` *(20s A/B)* / `36.49 ms` *(turbo)* | **`43.41 ms`** *(20s A/B)* |
| Active threads / `futex` (10s) | `4` / `88` | `4` / `84` (`72.5 ms`) | **`3` / `21` (`1.8 ms`)** | **`3` / `~19` (`~3.0 ms`)** |
| `mprotect` / `brk` (10s) | `—` / `40` | `27` / `0` | **`1` / `1`** | **`1–2` / `0`** |
| `readlinkat` (30s FD window / 10s) | `14,516` *(cold 10s)* | `—` | `4,375` | **`~1,727`** (`2,073` / 12s, `-60.5%`) |

All unit, guardrail, sanitizer (`clang-asan`, `clang-ubsan`, `clang-tsan`), `strict` (`-Werror`), and PTY checks in [docs/verification.md](verification.md) were re-run after `3eb758d`.

# ADR-0005: Single-worker demand-driven sampling, `pread` descriptor caching, and 16-byte `Cell` layout

- **Status:** accepted (2026-12-02; verified across commits `cb4cf9a` and `3eb758d`)
- **Decides:** how `Sampler` schedules work and retires old snapshots, how fixed `/proc` and `/sys` files are read, how expensive socket/FD sweeps adapt to the active view, and how the terminal `Frame` lays out cells in memory.

## Context

Early `triage v2` hit the PRD's 1000 ms live cadence reliably, but PMU counters (`perf stat`) and `strace` showed it burning 1.53% CPU and `13.89M` instructions per second on an idle 430-process host. Most of that cost had nothing to do with monitoring active workloads:
- `Sampler` ran *two* background threads (`ticker_` waking `worker_` via `condition_variable` plus `done_cv`), paying extra context switches and `futex` waits.
- The UI thread dropped expired `shared_ptr<const Snapshot>` instances on `main_arena` while `worker_` allocated new snapshots on glibc's secondary thread arena, triggering `27` `mprotect` / arena transitions every 10s.
- Fixed `/proc` seqfiles (`stat`, `meminfo`, `vmstat`, `net/snmp`, `pressure/*`) and sysfs topology (`cpufreq`, `hwmon`, `power_supply`) were reopened and closed thousands of times per minute.
- Full `/proc/net/{tcp,tcp6,udp,udp6}` socket tables and `/proc/<pid>/fd` `readlinkat` sweeps ran on every tick even when the user never left `[1] Overview` or `[2] Workloads`.
- `Frame` used 24-byte `Cell` structs (two `180×54` buffers = `467 KB`), exceeding per-core L1D/L2 caches and causing a `44.68%` LLC miss rate during frame diffs.

## Decision

### 1. Collapse `ticker_` into a single `"triage:sampler"` `std::jthread` with a `retire()` queue

`Sampler` uses one background thread (`worker_`) timed via `request_cv.wait_until(next_tick)` and wakes the UI over an `EFD_NONBLOCK` `eventfd`. Staleness is measured from `collect_started_at` against `options.deadline` instead of relying on a separate ticker thread. When `monitor.cpp` evicts old snapshots from the `history` deque (30 snapshots by default, up to 600 via `--history`), it passes them to `Sampler::retire()`, so `worker_` frees snapshots on the same thread arena that allocates them.

### 2. Demand-driven `/proc/net` and socket-aware `process_fds`

`Monitor` pushes UI visibility flags into `Sampler::set_demand(collect_connections, collect_gpu_processes, disable_gpu, need_live_ports, show_hidden_mounts)`:
- When port tables and Smart Free are inactive, `parse_proc_net_sockets_summary` extracts only aggregate TCP/UDP listener counts and flags (`SocketSummary`) in `O(#listening)` without constructing `PortSample` trees.
- Periodic 30s `/proc/<pid>/fd` sweeps count open descriptors with `readdir` alone (`collect_sockets = false`) unless live ports or GPU fdinfo need mapping, an existing port owner must be refreshed, or `SocketSummary` flags a new unmapped listening inode.
- Transitioning onto `[4] I/O & Net` or opening a port modal sets `wake_now` and notifies `request_cv`, filling the full table on the next millisecond rather than waiting for the slow tier.
- Slow tiers use a `250 ms` slack window (`tier_period(p) = p - 250ms` for `p >= 2s`) so a 2–3 ms `collect()` duration never pushes a 5 s or 10 s tier to the next tick (`5s -> 6s` drift).

### 3. Persistent `::pread` descriptor cache and sysfs topology caching

`read_cached_into` (`src/platform/fd.cpp`) keeps a bounded `thread_local` table of open descriptors for stable pseudo-files (`MAX` cached seqfiles) and reads from offset `0` with `::pread` into reusable scratch strings. On `/sys`, `sources_sys.cpp` discovers static `hwmon`, `power_supply`, and RAPL channel metadata once on initialization and reads sensor values through cached `pread` paths.

### 4. 16-byte cache-aligned `Cell` (`alignas(16)`) and row-strided `Frame` diffing

`Cell` (`src/render/frame.hpp`) packs `std::array<char, 10> utf8` (zero-padded unused bytes), `len`, `width`, `continuation`, and `Style` into 16 bytes with `alignas(16)`. Four cells fit cleanly in one 64-byte L1 cache line without splits, shrinking double-buffered `180×54` frames from `467 KB` to `311 KB`. Zero-padding the unused bytes lets `Cell::operator==` execute `std::memcmp(&a, &b, sizeof(Cell)) == 0`, while `render_frame_into` walks contiguous `Frame::row_data(y)` slices with `std::to_chars` instead of `std::format` per cell.

## Alternatives considered

- **Slowing the default tick rate to `2000 ms` (like `btop`):** Cuts CPU in half on paper, but misses 1-second scheduling and disk-stall bursts. Keeping `1000 ms` default and cutting per-tick work instead preserves responsiveness.
- **Worker thread pool for parallel `/proc` scans:** Adds lock contention, thread stacks (`~8 MB` virtual each), and unpredictable interference with foreground workstation tasks. Single-threaded demand-gated sampling already dropped CPU to `0.37%–0.58%` (`43–44 ms` per 10s user CPU in simultaneous A/B `perf stat`).
- **Keeping `timerfd` + `ticker` thread:** Cleaner separation in text, wasteful in practice: eliminating `ticker_` cut voluntary context switches from `64` to `35` per 10s and `futex` time from `72.5 ms` to `1.8 ms`.

## Consequences

- `triage` uses 2 steady threads (`main` UI + `"triage:sampler"`, plus vendor driver threads only when NVML loads).
- Any new pseudo-file passed to `read_cached_into` must support repeated `pread(..., 0)` without side effects (true for `/proc` single-shot seqfiles and sysfs attributes, *not* true for FIFO/pipe or multi-read streaming files).
- `Cell` caps stored UTF-8 grapheme bytes at 10 bytes (sufficient for single terminal graphemes in this cockpit; wider sequences would truncate safely rather than heap-allocate).
- Verified in `build/release` (`-O3 -flto=auto`) via simultaneous 20s `perf stat` A/B runs (`cb4cf9a` vs `3eb758d`): user `task-clock:u` dropped `142.81 ms -> 86.82 ms` (`-39.2%`), LLC misses dropped `-17.0%`, L1D load misses dropped `-17.7%`, and periodic `readlinkat` bursts dropped `-60.5%`.

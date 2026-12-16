# 07 — Baseline measurements (Phase 0 discovery)

Date: 2026-12-15. Scope: discovery + bounded measurement only. No installs,
no sudo, no sysctl changes, no source edits. Profiling budget used: 26 s of
the ≤30 s allowance (2×10 s `perf stat` + 1×6 s `heaptrack`).

Evidence labels used throughout (ENGINEERING_STANDARD.md §1.6/§11.6, §13/§13.7):

- **MEASURED** — produced by a run executed in this session on this host;
  raw artifacts under `build/perf/` (gitignored).
- **CITED** — copied from repo docs/commits; the original host/method is named.
- **INFERRED** — reasoned from source + CITED/MEASURED evidence, not reproduced.
- **Source-confirmed** — verified by reading the current source at `HEAD ff7e596`.

Standards applied: ENGINEERING_STANDARD.md §13.1–13.4 (workload, profile-first,
runtime costs), §13.7 (benchmark protocol: fixed conditions, warm-up separated,
repetitions retained individually, spread reported, outliers never deleted),
§13.8 (attribute inclusive vs exclusive, wall vs CPU, gaps stated honestly).

## 0. Host and binary identity (MEASURED)

| Item | Value |
|---|---|
| Host | EC2 shared instance, 4 vCPU, Intel Xeon 6975P (`/proc/cpuinfo`), Linux `7.0.0-1021-aws` x86_64 |
| Memory | 7,774 MiB total (4,095 MiB swap) |
| Load at measurement | ~191 processes in `/proc`; loadavg `0.19 / 0.44 / 1.11` (1/5/15 min) |
| `kernel.perf_event_paranoid` | `1` (userspace PMU usable for own process) |
| Tooling | `scripts/perf/doctor.sh`: 34 pass / 0 warn / 0 fail; `perf` 7.0.14, heaptrack, strace, eu-addr2line present |
| Binary | `build/release/triage`, 2,002,112 bytes, sha256 `06eb4c9a776f6993b6423331463b8a9c1b0b2edd74ac75777836dbfe6557bf3b` |
| `--version` | `triage 1.0.0`, `standard: C++26 (__cplusplus=202400)`, GCC 16.0.1 trunk |

Binary size matches `docs/verification.md:52` exactly (`2,002,112 bytes`),
so the measured binary is consistent with the documented release build
(`-O3 -flto=auto`, unstripped). Workload for §3: release binary under
`scripts/perf/pty_hold.py` defaults (180×54 PTY, `pty_hold.py:24-25`), default
1000 ms cadence, default `[1] Overview` workspace, with
`TRIAGE_DISABLE_NVML=1` set (deviation from the Fedora runs, where NVML was
present; this EC2 host has no NVIDIA GPU, so the Fedora NVML RSS attribution
is not reproducible here — see §1).

---

## 1. Existing-evidence inventory

Every performance claim in `docs/performance-engineering.md` and
`docs/verification.md`, plus the capabilities of `scripts/perf/measure.sh`
and the `heap` stage of `tests/ci_matrix.sh`. "Reproducible HERE" means the
*method* can be re-run on this EC2 host (no sudo/installs); it does not mean
the Fedora *value* will recur.

### 1.1 `docs/performance-engineering.md` claims (all CITED)

Original host for all rows below unless noted: Fedora 44, Core i5-8300H 4C/8T,
GTX 1060 + Intel iGPU, ~430 live processes, `180x54` PTY, 1000 ms cadence,
`build/release/triage` (`performance-engineering.md:7,11`).

| # | Claim | Original method | Reproducible HERE? |
|---|---|---|---|
| C1 | Baseline v2: 1.53% CPU (`0.460 s`/30 s), 138.9M insns/10 s (`performance-engineering.md:7,17-23`) | `/proc` CPU time 30 s; `perf stat` 10 s; `strace -c`; `btop` @2000 ms as comparator | Method yes (`measure.sh stat`, §3). Baseline *binary* no longer exists (pre-Phase-1 tree); value is historical only |
| C2 | Baseline minor faults 551/10 s vs btop 0 (`:21`) | `perf stat` `minor-faults:u` | Yes — re-measured §3 (includes startup; see caveat) |
| C3 | `uprof3` flat-PC profile: 72.7% sampler worker, `read_socket_table` 27.0%, UI thread 26.6%, `render_processes` 18.7% (`:27-30`) | LD_PRELOAD ITIMER_PROF sampler, 10 kHz, `nm -nC` mapping (perf record blocked at paranoid=2 there) | Yes in principle: `measure.sh uprof` (here paranoid=1, so `perf record -g` may also work). Not run in Phase 0 (budget); Phase 2 item |
| C4 | Cold-start double scan: 14,516 `readlinkat` in first 10 s (`:30`) | `strace` cold 10 s | Method yes via `measure.sh strace`; needs ptrace attach to a non-descendant on Ubuntu (`perf-toolkit.md:64-66` advises root) — **not run** under Phase 0 no-sudo constraint |
| C5 | Phase 1+2 result: 0.67% CPU, user clock 162.28→61.20 ms/10 s, insns 138.94M→59.28M, `statfs` 250→20, `brk` 40→0 (`:56`) | Same `/proc` + `perf stat` + `strace` suite | Method yes; Phase-1+2 binary (`cb4cf9a` interim tree) not present — historical delta only |
| C6 | Phase 3 cache pathology: 44.68% LLC miss rate, 5.92% L1D miss rate (`:60`) | Hardware PMU on bare-metal i5-8300H | **No** — on this hypervisor `cache-references`/`cache-misses` read `0` (§3); LLC miss rate is unmeasurable here |
| C7 | `Cell` 24 B→16 B, two 180×54 frames 467 KB→311 KB (`:62`) | Source layout + `static_assert` | **Yes, source-confirmed** (§2.4) and arithmetic-verified |
| C8 | Two background threads→one: ctx switches 64→35, futex wait 72.5→1.8 ms/10 s (`:63,67`) | `perf stat` + `strace` futex timing; thread count in `/proc/<pid>/status` | Partially: thread collapse source-confirmed (§2.1); futex timing needs strace (see C4). `context-switches:u` reads 0 here (§3) |
| C9 | Retire-queue fixes glibc arena churn: `mprotect` 27→1/10 s (`:64,67`) | `strace` + `/proc/<pid>/smaps` arena ranges | Method yes (strace caveat C4; smaps yes). Source-confirmed `Sampler::retire` (§2.1) |
| C10 | Persistent `pread` FDs remove per-tick open/close (`:65`) | `strace` openat counts before/after | Source-confirmed `read_cached_into` (`src/platform/fd.cpp:113-150`, §2.3). Count delta not re-measured |
| C11 | Phase 3 totals: 0.37% CPU, L1D loads −42%, LLC misses −33.4% (`:67`) | 30 s `/proc`, `perf stat` | CPU method yes; cache-miss deltas **no** (C6) |
| C12 | Phase 4: `readlinkat` 4,375→~1,727 per 10 s (−60.5%) via `collect_sockets=false` on periodic refresh (`:75`) | `strace` windowed at t=34..44 s of a long-lived process | Method only with strace (C4 caveat). Source-confirmed gate: `src/platform/linux/sources_proc.cpp:356-365`, `src/sampling/collect_processes.cpp:424-428` |
| C13 | Tier drift fix: 250 ms slack locks 5 s tiers (`:76`) | Observed 4.0% 1 s spikes; timestamps recorded after collect | Source-confirmed: `tier_due` (`src/sampling/collect_internal.hpp:36`), due-logic `src/sampling/collect.cpp:296-308` |
| C14 | RSS attribution: ~29,884 kB total = 19.5 MB `libnvidia-ml`/`libcuda` + ~4.7 MB triage dirty + ~1.71 MiB binary (`:77`) | `/proc/159867/smaps` on the NVIDIA workstation | **No** for the NVIDIA part (no GPU here; NVML disabled in §3). Triage-self RSS reproducible via `measure.sh smaps` — Phase 2 |
| C15 | Simultaneous A/B Phase 3 vs 4 (−39.2% task-clock, −4.3% insns, −17.0% LLC misses, 20 s) (`:85-95`) | Two PIDs alive simultaneously under `perf stat` (removes P-state bias) | Method yes (`measure.sh ab`), but needs two binaries; only the current release binary exists here. LLC part no (C6) |
| C16 | Final: 4.12M–4.22M insns/s (~3.3× below baseline), 3 threads (`:99-105`) | Summary of C1–C15 | Insns/s method yes (§3: 2.24–2.28M/s here, different host/workload — not comparable as a regression); thread count source-confirmed |

### 1.2 `docs/verification.md` performance rows (CITED)

Original host: Fedora 44 workstation, 2026-12-02; partial re-verification
2026-12-15 on Ubuntu 26.04 x86_64 (`verification.md:3-21`).

| # | Claim | Original method | Reproducible HERE? |
|---|---|---|---|
| V1 | Steady-state 0.37%–0.58% CPU; 86.82 ms `task-clock:u`, 84.44M insns/20 s A/B (`verification.md:120-122`) | Simultaneous `perf stat` (same as C15) | Method yes; value host/process-count dependent (§3) |
| V2 | Memory: ~4.7 MiB dirty + ~1.91 MiB binary; NVML adds ~19.5 MiB (~29.9 MiB RSS); `TRIAGE_DISABLE_NVML=1` keeps RSS <15 MiB (`:123-127`) | `/proc/<pid>/smaps` | Self-RSS yes (`measure.sh smaps`); NVML part no (C14) |
| V3 | NVML loaded once, never unloaded; FD counts flat (`:128-130`, defect #1 `:188-191`) | Long-run FD observation | Source behavior (`dlopen` once, `AGENTS.md:97-100`); FD-count method yes, not exercised in Phase 0 |
| V4 | Release binary 2,002,112 B (`:52`) | Build artifact size | **Yes — matches exactly** (§0) |
| V5 | Performance numbers depend on host load/P-states; ~430-process workstation (`:251-254`) | Author caveat | Confirmed in effect by §3 spread (task-clock 1.9× between repeats) |

Non-perf rows re-verified 2026-12-15 in `verification.md:7-17` (dev/strict/
fallbacks 326 tests, GCC sanitizers, pty smoke) are CITED, not re-run in
Phase 0 (discovery-only scope). Sanitizer/pty results are correctness gates
for Phase 2 perf changes, not baselines.

### 1.3 `scripts/perf/measure.sh` capabilities (Source-confirmed)

Header options at `measure.sh:8-11`; all modes drive `pty_hold.py`
(180×54 default, `pty_hold.py:24-25`) and write to `build/perf/`
(`measure.sh:5`).

| Mode | What it does (source) | Events / output | HERE status |
|---|---|---|---|
| `stat` (`:91-127`) | Hold binary, `perf stat -p <pid> -- sleep N`, snapshots `/proc/<pid>/status` + `schedstat` before window | `task-clock,cycles,instructions,branches,branch-misses,cache-references,cache-misses,L1-dcache-load-misses,minor-faults,context-switches` all `:u` (`:121`) | **Ran** (§3). Caveats: no warm-up skip (attaches <1 s after start, so window includes cold start); `cache-references/misses` and `context-switches:u` return 0 on this hypervisor |
| `ab` (`:129-172`) | Two binaries held simultaneously, concurrent `perf stat` | Same event set minus context-switches (`:162-164`) | Method available; needs a second binary (Phase 2 A/B sanity check possible with same binary twice) |
| `strace` (`:174-203`) | `strace -f -c -p <pid>` after `--skip` warm-up seconds | Syscall count/time summary | Not run: `perf-toolkit.md:64-66` says Ubuntu ptrace_scope=1 may require root for non-descendant attach; Phase 0 forbids sudo. Phase 2 must test own-descendant viability first |
| `heap` (`:205-253`) | `heaptrack --record-only` wrapping the binary *inside* the PTY (not the Python holder), SIGTERM supervisor match by exe (`:227-248`) | `build/perf/heaptrack-<stamp>/heaptrack.triage.*.zst` | **Ran** 6 s (§3); `heaptrack_print` output contains ≥1 line matching the CI grep (below) |
| `uprof` (`:255-319`) | Builds `uprof.so` from `scripts/perf/uprof.c` with `cc -O2 -shared -fPIC`, LD_PRELOAD ITIMER_PROF 10 kHz, `eu-addr2line` hottest-20 symbolization | Flat PC hits + file offsets (PIE-bias handled) | Available (cc present); not run (budget). Note: symbolization quality needs the `-g` `rel-sym` build per `perf-toolkit.md:38-47`; the stock release binary is unstripped but LTO-optimized |
| `smaps` (`:321-356`) | `/proc/<pid>/smaps_rollup` + optional `smem` + top-30 RSS regions by mapping | Live-PID attribution | Available; not run (no long-lived PID in Phase 0; §3 attach snapshot only) |

`doctor.sh` (34 checks) passed fully on this host, including `perf`,
`heaptrack`, `strace`, `eu-addr2line`, `bpftrace`, sanitizers
(§0). The toolkit doc warns cloud VMs may expose no PMU
(`perf-toolkit.md:97-101`) — partially true here: core counters work,
cache-reference and context-switch events do not (§3).

### 1.4 CI heap stage (`tests/ci_matrix.sh:131-152`, Source-confirmed)

`stage_heap` requires `heaptrack` + `heaptrack_print` (else SKIP/2), rebuilds
release, runs `measure.sh heap --seconds 6` (up to 2 attempts), requires a
non-empty `heaptrack.triage.*.zst`, and passes iff
`heaptrack_print "$rec" | grep -q "calls to allocation functions: [1-9]"`
(`ci_matrix.sh:151`). This is a *recording-exists-and-parses* regression gate,
not an allocation-budget assertion — it proves the heap path works, it does
not bound allocations/tick (§4). Phase 0 exercised the equivalent command
successfully (§3.2); the full `ci_matrix.sh heap` stage (which rebuilds)
was not run.

---

## 2. Current architecture hot-path map (Source-confirmed @ `ff7e596`)

### 2.1 Sampler thread and snapshot handoff

- Exactly one background `std::jthread` named `triage:sampler`
  (`src/sampling/sampler.cpp:119-121,139`); the old `ticker_` relay thread is
  gone (C8). Loop: `request_cv.wait_until(next_tick)` (`sampler.cpp:149-153`),
  collect unlocked (`:159-174`), publish `make_shared<const Snapshot>` (`:190`),
  bump `completed`, write 1 byte to eventfd (`:193-197`).
- Retire queue: each tick the worker swaps out `retired` and clears it on the
  worker thread (`sampler.cpp:162-166`); UI returns old snapshots via
  `Sampler::retire()` (`:207-211`) so alloc/free stay on one glibc arena (C9).
- Demand flags are atomics (`sampler.cpp:32-38`), set from the UI thread by
  `set_demand()` (`:86-104`), which wakes the worker immediately on a
  false→true transition (`wake_now`, `:98-103`). Demand matrix (UI side):
  live ports on workspace 4 / Ports lens / zoom / `:port` filter / Smart Free;
  per-process IO off only on workspace 3 (Sensors) unless Disk zoom/Inspect;
  GPU processes on workspace 3 / GPU zoom (`src/app/monitor.cpp:181-190`).
- Cadence derivation: `make_sampler_options` (`sampler.cpp:43-54`) — deadline
  `min(3×interval, 2000 ms)`; process tier `clamp(2×interval, 2 s, 8 s)` ⇒
  **2 s at the default 1000 ms**; sensor tier `clamp(10×interval, 10 s, 60 s)`
  ⇒ **10 s**.

### 2.2 Collect orchestration and tiers

`collect()` (`src/sampling/collect.cpp:266-365`) runs every tick (1 s):

| Stage | Call site | Cadence / gate | Cost shape (INFERRED from source) |
|---|---|---|---|
| System/hostname | `collect.cpp:310` → `collect_system` (`collect_system.cpp:249`) | Every tick | Small fixed reads; hostname cached in Baselines |
| CPU | `:311` → `collect_cpu` (`collect_system.cpp:262`) | Every tick | `/proc/stat` parse (cached FD, below) + per-core rate math |
| Memory | `:312` → `collect_memory` (`:403`) | Every tick; vmstat sub-tier 2 s (`:426`) | `/proc/meminfo` parse; `std::map` grouping avoided by linear merges (C10) |
| Disks | `:313` → `collect_disks` (`:463`) | Every tick; usage sub-tier 2 s (`:490`) | `statfs` per non-hidden mount (`:138-140`), remote-probe path `:74-90`; `std::format` uevent path per block device when usage due (`:528`) — small N |
| Network | `:314` → `collect_network` (`:610`) | Every tick; identity sub-tier 5 s (`:620`) | `/proc/net/dev` parse; MAC `std::format` ×6 fields per iface at 5 s (`:651`) — small N |
| Socket summary | `:316-317` | When `process_due \|\| port_due` (**every 2 s even on Overview**) | Parses `/proc/net/{tcp,tcp6,udp,udp6}` via lightweight summary path (`src/parsers/linux_net.cpp:277`, stack `to_chars` buffers, CITED C5/`:48`). Fixed floor cost regardless of workspace — INFERRED suspect #5 |
| Processes | `:321` → `collect_processes` (`collect_processes.cpp:208`) | `process_due` = 2 s (`collect.cpp:297-299`); else cached copy returned (`collect_processes.cpp:212-219`) | The scaling cost: see §2.3 |
| Ports | `:322` → `collect_ports` (`collect_ports.cpp:39`) | Live path only when `need_live_ports \|\| collect_connections`; otherwise early-return cached (`:87-93`) **but** socket summary was already read above | Live path builds `unordered_map`s (`:95,168,246,405,449`), sorts (`:191,193,378,485`), `std::format` parent/uid strings (`:285,335`). Dormant on Overview after first build |
| Sensors | `:323` → `collect_sensors` (`collect.cpp:47`) | `sensor_due` 10 s; else cached (`:49-56`) | hwmon/power_supply/RAPL reads via cached FDs; one-time `/sys` topology discovery (CITED C-phase-4; `sources_sys.cpp` not line-audited here) |
| GPU | `:327` → `collect_gpus` (`collect.cpp:146`) | 4750 ms period (`:154-155`); cached otherwise | Heavy NVML queries only when `collect_gpu_processes` (`:162,189`); that branch builds `unordered_set/map` + per-pid fdinfo reads (`:179-245`). Dormant-demand on Overview still calls `gpus(false)` every ~4.75 s |
| Pressure/environment | `:325,328-338` | Pressure every tick (3 cached reads, `sources_proc.cpp:193-230`); environment 30 s | Small fixed |

Tier-drift guard: `tier_due(period, at, now)` with 250 ms slack
(`collect_internal.hpp:36`, `collect.cpp:296-308` CITED C13) prevents
5 s/10 s tiers slipping to 6 s/12 s and colliding into spikes.

### 2.3 Process collection (the O(nproc) core)

Per `process_due` tick (2 s), `collect_processes`
(`collect_processes.cpp:208-628`):

1. **Full `/proc` scan** — `linux_sources::processes()`
   (`src/platform/linux/sources_proc.cpp:126-179`): `open("/proc")` +
   `readdir` + per-pid `openat`/`read`/`close` of `<pid>/stat` (`:162-168`),
   one `parse_proc_pid_stat` (`src/parsers/linux_proc.cpp:24`) per process.
   `expected_records` reservation persists across ticks (`sources_proc.cpp:127,129,177`).
2. **Per-record work** (`collect_processes.cpp:346-415`): arena hash insert
   of ticks (`:349`), previous-tick lookup (`:352`), `make_process_sample`
   (`:353`), UID from arena cache or `process_uid` fstatat (`:360-365`,
   `sources_proc.cpp:181-191`), username from `Baselines::users`
   `unordered_map` (`:366`, `snapshot.hpp:302`), `process_details[key]`
   `unordered_map<std::uint64_t, ProcessDetail>` operator[] (`:371`,
   `snapshot.hpp:346`).
3. **Per-process IO** — `process_io()` openat+read of `/proc/<pid>/io`
   (`sources_proc.cpp:258-299`) for every non-kernel process **when
   `collect_io`** (`collect_processes.cpp:377-414`). Demand-gated off on the
   Sensors workspace (git `7722d19`, CITED "skips 1,700 opens/tick" on the
   Fedora host). On Overview this is paid every 2 s.
4. **FD refresh (staggered 30 s)** — `fd_due` per detail (`:416-422`):
   `next_fd_refresh_at = now + 30 s + (pid%7)*4 s` on first sight
   (`:460-463`), so ~1/7 of processes refresh their FD dir per 2 s tick in
   steady state. `process_fds()` (`sources_proc.cpp:335-385`) does
   `readdir` always; `readlinkat` per FD **only if** `collect_sockets ||
   collect_drm` (`:356-367`) — the Phase-4 suppression (C12). Sockets are
   collected on first sight, when ports/connections demanded, when the
   detail already has ports, or when an unmapped listening inode appeared
   (`collect_processes.cpp:424-426,270-292`).
5. **Limits/cgroup (120 s)** — `process_limits`/`process_cgroup` openat reads
   (`sources_proc.cpp:315-333`) gated at `:465-470` (visible in source);
   cgroup/container/service strings are interned via
   `Baselines::string_pool` (`snapshot.hpp:435-445`, git `d5e604d`).
6. **Publication** — `make_shared<const ProcessSummary>` (`:616`); arena
   double-buffer swap `scratch`/`scratch_prev` (`:627`).

Allocation sites in this path (Source-confirmed): `std::vector<ProcessSample>`
reserve = scan size (`:330-331`; each `ProcessSample` carries `name`/`user`/
`ports`/`stop_command` strings, `snapshot.hpp:160-167`); `":" +
std::to_string(port)` heap string per matched socket inode at FD-refresh
(`collect_processes.cpp:438`); `std::string` copies in name/user bookkeeping
(`:374-375`, only on change). The heaptrack run (§3.2) independently shows
this stack dominating allocation calls.

### 2.4 Render frame build and emission

- **Cell = 16 B, verified**: `alignas(16)`, 10-byte `utf8` array + `len` +
  `width` + `continuation` + `Style` (`src/render/frame.hpp:27-34`),
  `static_assert(sizeof(Cell) == 16)` (`frame.hpp:59`). Equality is a
  branchless 16-byte `memcmp` over zero-padded cells (`frame.hpp:55-57` —
  padding zeros come from `utf8 = {}` in `set_char`/`set_sv`, `:39-47`).
  Arithmetic check of C7: 180×54×16 B×2 frames = 311,040 B ≈ 311 KB ✓;
  at 24 B it was 466,560 B ≈ 467 KB ✓.
- **Buffers are reused, not reallocated per tick** (Source-confirmed):
  `current_frame`/`previous_frame` persist (`monitor.cpp:159-160`);
  `Frame::reset` only resizes on dimension change then `fill()`s
  (`frame.cpp:16-24,36-40` — a full `std::fill` of 9,720 cells/tick);
  `render_bytes`/`sync_bytes` persist (`monitor.cpp:162-163`) and
  `render_frame_into`/`synchronized_output_into` `clear()` + reserve-by-capacity
  (`driver.cpp:113-125`).
- **Model cache**: `cached_workload_rows` (`cockpit_models.cpp:785-817`)
  returns cached `ProcRow`s when snapshot pointer/timestamp + all view state
  match; rebuild (`build_process_rows` `:332`, sorts `:263,319,493,600,647,669,708,752`)
  happens once per new snapshot otherwise. Topbar-only patch path avoids a
  full rebuild when `!full_redraw` (`monitor.cpp:465-468`).
- **Diff emission**: `render_frame_into` (`driver.cpp:121-168`) walks rows via
  `row_data(y)` (`frame.hpp:71-76`), skips equal cells (16 B compare),
  coalesces changed runs, appends CUP + style + `cell.text_view()`.
  Per-cell work is O(1) small copies; the O(w·h) scan is the floor.
- **Remaining heap/format sites in widgets** (Source-confirmed, candidates):
  `render_processes` (≈36 temporary allocations/tick in §3.2 — MEASURED on
  EC2), `clip_text` temporary strings via `Pen::add`, and per-row
  `std::format` calls in `widget_workloads.cpp:168-199,424-450` and
  `cockpit_models.cpp:252,361`. Numeric fields mostly use `std::to_chars`
  stack buffers (`cockpit_models.cpp:65,83,92`; git `e73062e`).
- `Frame::put_text` has a single-pass ASCII fast path (`frame.cpp:59-78`;
  git `95750ea`) falling back to UTF-8 decode + `cp_width` (`:79-123`).

### 2.5 Parsers and platform IO (cost shape)

- Parsers are pure `std::string_view` functions, no IO
  (`src/parsers/linux_system.cpp:63,119`, `linux_proc.cpp:24`,
  `linux_net.cpp:277`). Recent history made them fixed-span /
  allocation-light: zero-alloc `/proc/stat` + cgroup parsing (`33bfdc7`),
  fixed-span net_dev/snmp/route/io (`1f0a588`), diskstats/pressure without
  token vectors (`b6ce1cd`), meminfo/vmstat likewise (`3965b5a`), single
  `LineRange` scanner replacing 12 loops (`62bca33`).
- Fixed seqfiles use persistent FDs: `read_cached_into`
  (`src/platform/fd.cpp:113-150`) keeps a `thread_local` map (cap 128,
  `:125-126`) of `UniqueFd`s and re-reads at offset 0 via `pread`
  (`read_fd_at_zero_into`, `:53-71`) into caller scratch strings.
  `parse_cached` (`sources_proc.cpp:79-86`) layers this over
  `/proc/stat`, `meminfo`, `loadavg`, `uptime`, `vmstat`, `net/snmp`,
  `pressure/*` (`:89-235`). Per-pid files are **not** cached (openat each
  time, §2.3) — by necessity (pids churn).
- Non-cached `read_file` open/read/close remains for low-cadence files:
  `cpuinfo` (`sources_proc.cpp:95`), `mountinfo` (`:113`), `net/route`
  (`:244`), `resolv.conf` (`:251`). Their cadences are tier-gated (60 s
  policy, 30 s environment-class), so INFERRED minor.

### 2.6 Arena usage (Source-confirmed)

- `BumpArena` (`src/sampling/arena.hpp:13-98`): 64 KiB initial blocks
  (`:61`), bump allocation with alignment ≤64 (`:15-35`), `reset()` zeroes
  `used` per block but retains capacity (`:48-51`). Two arenas ping-pong as
  `scratch`/`scratch_prev` (`snapshot.hpp:306-307`); per-tick tables allocate
  from `scratch` (`collect_processes.cpp:248,277,332-337`) and swap at tick
  end (`:627`), so a tick's arena storage survives until the next tick's
  collect finishes (double-buffer lifetime).
- `ArenaHashMap<K,V>` (`arena.hpp:100-185`): open-addressing linear probe
  (`:131-166`), Fibonacci hashing `(key * 0x9e3779b97f4a7c15) >> shift`
  (`:176-179`, git `852f42c` CITED "2.6× faster, shorter probes" — not
  re-measured here). Persistent instances: `process_ticks`, `process_uids`
  (`snapshot.hpp:300-304`); per-tick instances `ticks_now`, `uids_now`,
  `seen_details` (`collect_processes.cpp:332-337`).
- Escape hatch: everything not in the arena still hits glibc —
  `ProcessSample` strings/vectors, `unordered_map` details/users/pool,
  `make_shared<Snapshot>` per tick, `make_shared<ProcessSummary>` per
  process tick. The arena removes the per-tick *scratch table* churn, not
  the snapshot payload churn (see §3.2 peak consumers).

### 2.7 Perf work already landed (git log, CITED messages + Source-confirmed where noted)

| Commit | Change | Status |
|---|---|---|
| `cb4cf9a` | Phase 3: 16 B Cell, single sampler thread, `pread` FD cache, retire queue, `-O3 -flto` | Source-confirmed (§2.1, §2.4, §2.5); numbers C6/C8/C11 |
| `3eb758d` | Phase 4: periodic `readlinkat` suppression, tier-drift slack, ProcessSample repack, hwmon topology cache | Source-confirmed gates (§2.2, §2.3); numbers C12/C13 |
| `4552b18`, `3906743` | Bump arena + arena hash maps for per-tick scratch | Source-confirmed (§2.6) |
| `852f42c` | Fibonacci hashing for ArenaHashMap ("2.6× faster") | Source-confirmed hash (`arena.hpp:176-179`); factor CITED only |
| `7722d19` | Demand-gate per-process IO reads (Sensors view skips ~1,700 opens/tick on Fedora host) | Source-confirmed (`monitor.cpp:185-186`, `collect_processes.cpp:377`) |
| `1e1c4b8`, `e5c2b66`, `ec3d95a` | Sort group indices not ProcRows; group members as slices; port lists as arena string_views | CITED (messages); slice/index style visible `cockpit_models.cpp:493-550` |
| `a2f8d75`, `e73062e`, `c4e7671`* | Padded fields without materializing strings; per-row numerics via `to_chars`; workload rows built once per tick | `to_chars` Source-confirmed (§2.4); `c4e7671` is the once-per-tick build (model cache §2.4 is stronger) |
| `d5e604d` | Intern cgroup/container/service strings across snapshots | Source-confirmed (`snapshot.hpp:437-445`) |
| `95750ea` | Single-pass ASCII fast path in `Frame::put_text` | Source-confirmed (`frame.cpp:59-78`) |
| `33bfdc7`, `1f0a588`, `b6ce1cd`, `3965b5a`, `62bca33` | Zero-allocation / fixed-span parsers; single LineRange scanner | CITED (messages); parser shape §2.5 |
| `29ebecf` | Dedupe socket-row parsing; unify tier-due guards | CITED; shared summary §2.2 |
| `dd36747` | CI heap stage: `measure.sh heap` must yield parseable recording | Source-confirmed (§1.4) |

\* `c4e7671` per `git log` ("Build workload rows once per tick, not twice").

### 2.8 Top-5 cost suspects (INFERRED ranking; Phase 2 to confirm by measurement)

Ranked by source complexity × cadence × §3.2 allocation evidence. These are
hypotheses, not measured attributions — no per-stage timing exists today (§4).

1. **Per-process `/proc/<pid>/stat` scan + parse every 2 s** —
   `sources_proc.cpp:126-179` + `linux_proc.cpp:24`, driven from
   `collect_processes.cpp:221`. Scales linearly with process count; heaptrack's
   top allocation stack (§3.2). On a 430-process desktop this is ~430
   openat/read/close + parses per process tick.
2. **Per-process `/proc/<pid>/io` reads when IO demanded** —
   `collect_processes.cpp:382` → `sources_proc.cpp:258-299`. Same O(nproc)
   shape as #1, paid on Overview/Workloads every process tick; the Sensors
   gate (`7722d19`) proves the cost is material where it was removed.
3. **Render row model rebuild + per-row formatting each tick** —
   `cockpit_models.cpp:332,785-817` (rebuild on every new snapshot; cache
   only helps redraws without a new snapshot), sorts, `widget_workloads.cpp`
   `std::format` sites, `clip_text` temporaries. MEASURED heap evidence:
   216 temporary allocations from `render_processes` in 6 s (§3.2).
4. **Staggered FD-refresh bursts** — `collect_processes.cpp:416-463` +
   `sources_proc.cpp:335-385`. Steady state spreads ~1/7 of processes per
   tick, but a refresh against a multi-thousand-FD process (browser/IDE)
   still pays full `readdir` (+`readlinkat` when sockets demanded) in one
   tick — tail-latency suspect, not average-cost suspect (CITED C12 history).
5. **Socket-summary floor cost on non-port workspaces** —
   `collect.cpp:316-317` reads all four `/proc/net/*` tables every process
   tick even when `collect_ports` will early-return (`collect_ports.cpp:87-93`).
   Fixed cost independent of nproc; the lightweight summary parser
   (`linux_net.cpp:277`) already minimized it, so this ranks last.

---

## 3. New bounded baseline on THIS host (MEASURED)

Protocol (§13.7): same binary/hash (§0), same PTY size, default workspace,
NVML disabled, 10 s windows, **two repeats retained individually** (no
best-run selection). Known protocol weakness, stated honestly: `measure.sh
stat` attaches `<1 s` after launch with no warm-up skip, so each window
includes cold start (first-tick full FD scan, snapshot-ring fill). Results
below are therefore *cold-start-inclusive*, not steady-state. CPU frequency
on this shared hypervisor is not observable/controllable; task-clock spread
between repeats is the visible symptom.

### 3.1 `perf stat` — 2 × 10 s (`build/perf/perf-stat-20261215T115835Z.txt`, `…115847Z.txt`)

| Counter (10 s, `:u`) | Run 1 | Run 2 | Derived |
|---|---|---|---|
| `task-clock:u` | 36.60 ms | 19.10 ms | 0.37% / 0.19% of one core. **1.9× spread between repeats — EC2 neighbour noise dominates this counter.** Do not quote either as "the" CPU% |
| `instructions:u` | 22,842,346 | 22,360,389 | 2.284M/s / 2.236M/s; median (n=2) 22.60M/10 s. **Only 2.1% spread** — most repeatable counter here |
| `cycles:u` | 21,109,952 | 21,490,333 | IPC 1.08 / 1.06 (derived). cycles/s ≈2.1M/s is a guest-visible rate, **not** a GHz clock reading on this hypervisor; do not convert to frequency |
| `branches:u` / `branch-misses:u` | 4,923,893 / 107,676 | 4,810,201 / 109,168 | Miss rate 2.19% / 2.27% (derived) |
| `L1-dcache-load-misses:u` | 65,530 | 76,621 | 6.6k–7.7k/s. No denominator: miss *rate* uncomputable here (refs=0) |
| `cache-references:u` / `cache-misses:u` | 0 / 0 | 0 / 0 | **Unavailable on this hypervisor.** Fedora LLC-miss claims (C6/C11/C15) cannot be reproduced or refuted here |
| `context-switches:u` | 0 | 0 | **Event unusable under `:u` here.** Pre-window `/proc/<pid>/status` snapshot showed `voluntary_ctxt_switches: 6`, `nonvoluntary: 0` at attach in both runs — a point sample, not a window delta; no rate can be derived |
| `minor-faults:u` | 208 | 206 | Includes startup + ring fill (see protocol caveat). CITED Fedora steady-state was 44/20 s after >300 s uptime (C15) — not comparable to this cold window |
| `VmRSS` at attach | 6,976 kB | 6,984 kB | Early-life RSS, NVML disabled. Not a steady-state smaps attribution (no `smaps` taken; §4) |
| `/proc/<pid>/schedstat` at attach | run 2,433,053 ns, 6 slices | run 2,320,511 ns, 6 slices | Consistent with task-clock order of magnitude pre-window |

**Comparison discipline:** the CITED Fedora Phase-4 figure is
4.12M–4.22M insns/s (C16/V1) on a ~430-process workstation; this host shows
2.24–2.28M insns/s with ~191 processes. The ratio is explained by workload
size (process scan scales with nproc, §2.8#1) and host differences, and must
**not** be read as a regression or an improvement. The honest Phase-0
headline is the *repeatability picture*: instructions/cycles/branches are
stable to ~2% across repeats; task-clock (wall-sensitive) varies 1.9×.
Phase 2 comparisons on this host should therefore privilege instruction
counts and use simultaneous A/B (`measure.sh ab`) for any CPU-time claim.

### 3.2 `heaptrack` — 6 s, cold-start-inclusive (single run; `build/perf/heaptrack-20261215T115902Z/`)

Optional in Phase 0; run once because it was cheap. Heaptrack interposes on
allocators, so counts are indicative, not production-exact, and timing is
perturbed. Headlines from `heaptrack_print`:

- **Most calls:** `std::string` ctor clone — **741 calls** in 6 s, 3.24K peak.
  Top resolved stack: `parse_proc_pid_stat` ← `linux_sources::processes()` ←
  `collect_processes` — **236 calls**. Next stacks: `process_cgroup` path
  (65 calls). This independently corroborates suspect #1 (§2.8).
- **Peak consumers:** `collect_processes` — **323.98K peak over 98 calls**;
  `collect()` (Snapshot construction) — **287.28K over 4 calls**. The arena
  blocks themselves do not appear as heap consumers (they are large rare
  allocations, consistent with §2.6), but snapshot payload churn does.
- **Temporary allocations:** `render_processes` — **216 temporary allocations
  (100%)** in 6 s via `build_cockpit_into` ← `run_monitor`; `clip_text`
  (35) ← `Pen::add` ← `render_processes`. Corroborates suspect #3. Per-tick
  division is **not** asserted: redraws in 6 s include startup frames, so
  an exact allocs/tick figure requires a warm-up-skipped steady window (§4).
- CI-gate compatibility: output contains a line matching
  `calls to allocation functions: [1-9]` (§1.4) — the `ci_matrix.sh heap`
  parse gate would pass on this recording shape.

### 3.3 What was NOT measured (explicit gaps, not invented numbers)

- No steady-state (post-30 s ring-fill) window; no `smaps` attribution run;
  no `strace` syscall breakdown (sudo constraint, §1.3); no `uprof`/`perf
  record` attribution; no per-workspace comparison (Overview only);
  no resize/filter/full-redraw costs; no LLC/cache-miss rates (counters
  read 0); no context-switch *rate* (event reads 0; only attach snapshots).

---

## 4. Baseline gaps — what Phase 2 must measure

Ordered by decision value. Each item names the missing evidence, why current
data cannot answer it, and the cheapest adequate method.

1. **Per-stage collect cost breakdown (per tick, by tier).**
   `collect()` calls 9 stages (`collect.cpp:310-327`) with no timing
   instrumentation anywhere. Neither CITED Fedora profiles (pre-Phase-1
   code, C3) nor §3 aggregate counters can attribute current cost to
   `collect_processes` vs `collect_ports` vs sensors/GPU. Phase 2:
   `perf record -g` (paranoid=1 here) or `measure.sh uprof` on a `-g`
   build, ≥60 s steady window, per-workspace. If counters prove blind,
   propose minimal timing instrumentation as a Phase-2 source change
   (needs approval; out of Phase 0 scope).
2. **Steady-state CPU% and instructions/s (warm-up separated, §13.7).**
   §3 windows are cold-start-inclusive and `task-clock` spread 1.9×.
   Phase 2: attach after ≥30 s uptime (ring filled, FD stagger steady),
   ≥3 repeats, report median+spread per counter, interleave A/B runs
   (`measure.sh ab`) for any before/after claim. Prefer instructions as
   primary metric on this host (§3.1).
3. **Allocations per tick in steady state.**
   §3.2 is a 6 s cold window with heaptrack perturbation. Phase 2:
   ≥60 s heaptrack with warm-up excluded (record-only start after settle,
   or subtract startup segment), report allocs/tick distributions split by
   sampler vs UI thread, and arena block growth (`BumpArena::capacity()`,
   `arena.hpp:53-57` — currently unobserved at runtime).
4. **Render cost split per tick: model-build vs fill vs diff vs emit.**
   Suspect #3 rests on allocation counts, not time. Phase 2: profile
   attribution (`build_process_rows` vs `Frame::fill` vs
   `render_frame_into`), plus model-cache hit rate instrumentation or
   inference from redraw causes (snapshot tick vs input vs resize).
   Include a filter-active and a resize/full-redraw case — all excluded
   from §3.
5. **Cache behaviour on a host that exposes it.**
   LLC/L1 *rates* are unmeasurable here (`cache-references:u` = 0, §3.1).
   The Fedora cache narrative (C6/C11) currently has no EC2-checkable
   counterpart. Phase 2: either accept L1-miss counts only (with the
   missing denominator stated), or run the cache-miss experiments on
   bare metal. Do not fabricate miss rates from this VM.
6. **Syscall counts per tick on this host (openat/readlinkat/statfs/brk/mprotect).**
   Blocked in Phase 0 by the no-sudo constraint and Ubuntu ptrace_scope
   (`perf-toolkit.md:64-66`). Phase 2 first step: test whether
   `measure.sh strace` works own-descendant (pty_hold child) without root;
   if not, use `bpftrace` userspace-safe probes or accept the gap
   explicitly. This is the only way to re-check C4/C5/C9/C12-class claims.
7. **Context-switch and futex behaviour.**
   `context-switches:u` reads 0 here (§3.1). Phase 2: delta
   `/proc/<pid>/status` voluntary/nonvoluntary + `schedstat` slices over a
   defined window (the attach-snapshot method in `measure.sh stat` is
   insufficient — record before/after values).
8. **Per-workspace and demand-matrix costs.**
   §3 measured Overview only. Ports-live (workspace 4), Sensors
   (IO-gated, GPU-processes on), and Workloads paths have materially
   different collect/render mixes (§2.1 demand matrix, §2.8#5). Phase 2:
   one `perf stat` + heaptrack set per workspace, same protocol, so the
   demand gates' savings are *measured* rather than CITED from commit
   messages (`7722d19`).
9. **Tick tail latency / overrun behaviour.**
   Sampler already counts `completed`/`skipped` ticks and deadline stalls
   (`sampler.cpp:179-192,225-240`) but nothing surfaces collect-duration
   percentiles; CITED Fedora history had 1 s spikes from tier collisions
   (C13). Phase 2: collect-duration histogram per tier (instrumentation or
   external sampling), worst-case tick under FD-refresh bursts (#4 §2.8).
10. **Scaling vs process count.**
    §3's ~191-process host cannot validate behaviour at 430 (Fedora) or
    1,000+ processes. Phase 2: synthetic process load (spawn N sleepers)
    or quota'd namespace, measure insns/tick vs N to confirm the linear
    model in §2.8#1/#2 and find knees (arena growth, hash probe lengths).

## 5. Risks and noise notes for Phase 2

- **EC2 neighbours:** `task-clock` varied 1.9× across back-to-back identical
  10 s runs (§3.1) while instructions varied 2.1%. Any Phase-2 CPU-time
  claim from sequential (non-simultaneous) runs on this host is noise-grade.
  Simultaneous A/B is mandatory for comparisons; instructions primary.
- **Counter blindness:** cache-references/misses and `context-switches:u`
  silently read 0 — a Phase-2 run that "shows 0 cache misses" would be a
  measurement artifact, not a result. L1-dcache-load-misses is present but
  denominator-less.
- **Cold-start contamination:** `measure.sh stat` has no warm-up skip;
  first-tick full FD scan + 30 s ring fill inflate faults, RSS growth, and
  early-tick costs. Steady-state claims need the §4.2 protocol.
- **NVML asymmetry:** Fedora numbers carry ~19.5 MiB NVIDIA RSS and its
  query costs (C14/V2); this host has neither. RSS/CPU comparisons across
  hosts must state NVML on/off (`TRIAGE_DISABLE_NVML=1` was set in §3).
- **Heaptrack perturbation:** §3.2 counts come from an interposing tracer;
  use for *where/how many* questions, never for timing, and re-baseline in
  Phase 2 with warm-up excluded.
- **CITED deltas are not regression baselines:** Phase 1–4 factors
  (C5/C11/C15) were measured on pre-refactor binaries that no longer exist
  in-tree. Phase 2 must re-derive its own A/B baselines from `HEAD` builds
  (e.g. `measure.sh ab` old-vs-new release builds) rather than comparing
  against Fedora absolutes.

## 6. Phase 2 steady-state baseline (MEASURED, 2026-12-15)

Conditions: commit `6621032`, release binary (2,002,112 B, sha256
`06eb4c9a…`), PTY 180×54, Overview, 1000 ms cadence,
`TRIAGE_DISABLE_NVML=1`, `05` protocol (warm-up ≥30 s). Caveat: the three
Phase-2 agents ran concurrently on this 4-vCPU host; per-process counters
(instructions, allocations, syscalls, RSS) are unaffected in kind, but
wall-clock/task-clock carry a concurrent-activity asterisk — instructions
remain primary. Raw artifacts under `build/perf/phase2{ a,b}-*` (gitignored).

### 6.1 CPU (30 s windows ×2 after 35 s warm-up; `perf record` 60 s)

| Counter | Mean | Spread |
|---|---|---|
| instructions | 69.58M (2.32M/s) | 0.71% |
| cycles | 63.96M | 0.17% |
| task-clock | 77.5 ms (0.26% of 1 core) | 4.10% |
| branches / branch-misses | 15.00M / 332k (2.22%) | ≤0.93% |
| L1-dcache-load-misses | 216,918 (7,230/s, no denominator) | 0.04% |
| minor-faults | 395 (declining across windows) | 38.5% |
| context-switches (plain) | 62.5 (≈2.1/s; `/proc` voluntary = 1.00/s exactly) | 1.6% |

IPC ≈1.09. Steal ≈ +2 ticks over ~155 s (negligible). `perf record
cycles:u`: n=437 samples, 0 lost — coarse clusters only (±1.4 pp at
p≈10%): render (`build_cockpit_into` 9.8%, `Frame::fill_rect` 8.6%) and
parse (`parse_proc_pid_stat` most samples, 46) dominate; ordering within
≤3 samples is noise. Consistent with §2.8 suspects #1/#3 at hypothesis grade.

### 6.2 Heap (heaptrack 80 s, cold-start-inclusive; marginal-rate estimator)

No time filter exists in `heaptrack_print` — rates below subtract the
§3.2 6 s cold run (same startup burst assumed; INFERRED):
**≈287 alloc calls, 53 temporaries, 363 kB gross per 1 s tick.**
Peak heap 2.57 MB (live-set maximum, not a rate). Top stack remains
`parse_proc_pid_stat ← processes ← collect_processes` (marginal
31.5/s ≈ 63 per 2 s process-tick — suspect #1 confirmed at steady rate).
Render temporaries 2,511/80 s are 100% of `render_processes` allocations
(marginal ≈31/tick — suspect #3, half the cold-window rate). String
ctor/assign dominate call sites. Leaked-at-exit identical at 6 s and 80 s.

### 6.3 RSS (180 s plain run, 5 s samples, n=37) — PLATEAU, no leak evidence

VmRSS 6,944 kB → 9,352 kB peak at ~75 s → flat 55 s → **step-down 328 kB
at ~132 s** → dead flat 9,024 kB to 180 s. All growth is RssAnon during
warm-up (ring fill); RssFile constant 6,036 kB. Post-75 s slope ≈ 0 with
a downward step — incompatible with monotonic leak retention. Caveat:
180 s bounds detection to kB/min-class drift; slower leaks need longer
trends (extend this sampler). End smaps_rollup: Rss 9,024 kB, Pss
5,535 kB, Anonymous 2,988 kB, Private_Dirty 2,988 kB, Swap 0.

### 6.4 Syscalls (47 s launch-under-strace `-c -f`, cold-inclusive)

Attach to a running instance denied (`ptrace_scope=1`); fallback used —
rates are 47 s averages incl. cold start, stated bias. 23,857 calls:
`poll` 59% of time (1/s, the idle main loop, expected); `read` 150/s,
`openat` 145/s, `close` 141/s (≈580/s combined — the per-pid `/proc`
open/read/close shape, ×2 per 2 s process-tick); `pread64` 25/s
(cached-FD path working); `getdents64` 4.2/s; `readlinkat` 13/s
(staggered FD refresh); `write` ≈2/s (frame emission). `brk` 5 total —
arena/retire discipline holding.

### 6.5 Tracing with sudo (user-approved one-shots, ≤20 s each)

`bpftrace` PASS (BTF/CO-RE loads and runs); `trace-cmd` PASS
(record/report proven — always filter `-F <pid>`, unfiltered capture
includes host processes); **BCC FAIL** — 0.35 cannot compile against
7.0 kernel headers (`fs.h` static_assert; not a privilege issue, zero
Phase-3 budget, use bpftrace equivalents); **drgn FAIL live** — missing
kernel debuginfo (needs official ddebs pocket + matching dbgsym;
sudo alone insufficient). These supersede the no-sudo DEGRADED rows
for bpftrace/trace-cmd in `08`.

Exact elevated commands executed (Phase 2C; every `sudo` wrapped in
`timeout` ≤20 s; outputs only under `/tmp/opencode/phase2c/`, cleaned
afterward — scratch verified empty in Phase 5 review):

```sh
sudo timeout 15 bpftrace --info 2>&1 | head -30
sudo timeout 10 bpftrace -e 'BEGIN { printf("probe-ok\n"); exit(); }'
sudo timeout 15 trace-cmd list -F > /tmp/opencode/phase2c/trace-cmd-list.txt 2>&1
sudo timeout 15 trace-cmd record -e sched:sched_process_exec \
  -o /tmp/opencode/phase2c/trace.dat sleep 2
sudo timeout 10 trace-cmd report -i /tmp/opencode/phase2c/trace.dat 2>&1 | head -30
sudo timeout 10 rm -f /tmp/opencode/phase2c/trace.dat
sudo timeout 20 /usr/sbin/profile-bpfcc 5
sudo timeout 20 /usr/sbin/runqlat-bpfcc 1 3
sudo timeout 15 drgn -k -e "print('probe-ok')"
sudo timeout 15 python3 -c "import drgn; prog = drgn.program_from_kernel(); prog['init_task']"
```

State-change affirmation: **no `sysctl`, governor, power, or SELinux
changes were made at any point in Phase 2**;
`/proc/sys/kernel/perf_event_paranoid` remained 1 throughout
(independently re-verified in Phase 5). The `trace-cmd record` above
was unfiltered (captured unrelated host processes in its 2 s window —
hence the `-F` requirement for future runs); the resulting `trace.dat`
(2,269,514 B) was deleted after reporting.

### 6.5b Extended retention investigation (600 s ambient + churn arms)

New `measure.sh rss` mode (commit `ee99b2b`: VmRSS/VmHWM/RssAnon/Pss/
Private_Dirty/Shared_Clean CSV) extended the 180 s window to 600 s.
Shape: warm-up to 8,808 kB by ~75 s, **dead-flat plateau for 405 s**,
then +388 kB of steps after ~480 s ending 9,196 kB — not a linear
leak (slope ≈0 for 405 s, then discrete steps; `smaps` early-vs-late
shows the entire delta in one anonymous heap region, 1,956→2,144 kB
at t≈540 s, every other mapping identical). `process_details` pruning
per tick (collect_processes.cpp:629-635) rules out cache accumulation.

Discriminating churn protocol (180 socket-holder processes over 60 s
starting t+120 s; 300 s runs; same burst script all arms):

| Arm | Plateau | Churn peak | End (t=300) | Retained | Post-churn down-steps |
|---|---|---|---|---|---|
| OLD, trim_threshold=64MiB (auto-return off) | 8,832 | 9,580 | 9,584 | **+752 kB** | none |
| NEW trim, auto-return off | 8,796 | 9,608 | 9,116 | +320 kB | −600 @180 s, −160 @240 s |
| OLD, default tunable (shipped) | 8,712 | 9,404 | 9,044 | +332 kB | −360 @240 s |

Heaptrack 240 s corroborates non-leak: live peak heap 2.41 MB (vs
2.57 MB @80 s — flat across durations), leaked identical 1.05 K,
282 allocs/s. Conclusion: RSS steps are **glibc arena high-water
retention** (freed pages held by the arena), not live-data growth.
Periodic `malloc_trim(0)` every 60 sampler ticks (commit next)
returns retained pages even with auto-return disabled (−57% retained
step, down-steps at trim cadence) at zero measurable instruction cost
(52.97M/53.23M per 25 s vs 53.39M band). Under default settings glibc
returns the top eventually on its own; trim bounds return latency to
≤60 ticks. Limitations: n=1/arm, single host; shipped-config end-state
benefit is latency-bounding rather than a large permanent saving.

### 6.7 Scaling measurements: nproc, cadence, replay memory (MEASURED, 2026-12-16)

Synthetic load: `/tmp/opencode/loadgen N socks` spawns N sleeping
children (≈1 MiB RSS each); `ps -e` totals include ≈193 ambient
processes. `perf stat` windows are 30 s after a 20 s skip; pty runs use
`pty_hold.py --timing-csv`; attribution uses
`perf record -e cycles:u -c 50000` (user space only — kernel time is
outside this profile). Raw artifacts in `build/perf/`.

**nproc scaling (`instructions:u` per 30 s):**

| total procs | instructions/30 s | instr/s | cycles:u/30 s |
|---|---|---|---|
| 193 | 66.2M | 2.21M | 58.8M |
| ~1,195 | 284.7M | 9.49M | — |
| ~3,195 | 725.8M | 24.2M | 381M |

Marginal cost is linear: ≈218k and ≈221k instructions per 30 s per
added process for the two intervals (≈7.3k/s), i.e. ≈14.6k user
instructions per process per 2 s process scan. At 3.2k processes
steady state is ≈0.9% of one 2.7 GHz core.

**Attribution at N=3,000** (40 s window, 10 s skip; user-space
shares): `parse_proc_pid_stat` 19.4%, `collect_processes` 17.9%,
kernel-unknown 7.9%, `parse_u64` 5.0%, `__syscall_cancel` 4.2%,
`build_process_rows` 5.75%, `ProcRow` ctor 3.5%, `memcmp` 3.3%,
`parse_proc_pid_io` 2.4%, vector destructor 2.0%, `readdir64` 1.4%,
`process_io` 1.35%, `build_cockpit_into` 0.78%. The parse/collect
cluster ≈53% crosses the `10` "what would change the verdict" 30%
threshold, while the render cluster collapses relative to the
193-process baseline — the predicted high-nproc shape.

**Cadence at 3.2k processes** (pty timing CSV, 50 s, 69 writes):
full-frame gaps p50 1,031.9 ms / p95 1,038.2 / p99 1,085.0 / max
1,085.0; patch-write gaps p50 967.1 ms; 1 of 69 writes >8 KB (patch
payloads p50 ≈1.1 KB). No gap approaches the 2 s deadline; the
193-process baseline p50 is 1,001.3 ms. The 1 Hz cadence holds.

**Replay memory.** The history ring retains one `Snapshot` per publish
(1/s), and each snapshot carries the process summary: 3,196 × 360 B ≈
1.10 MiB at this scale, allocated fresh every process period (2 s) and
shared by the two snapshots in between (collector reuse).

| Arm (`--history 600`, 3.2k procs) | RSS trajectory | End state |
|---|---|---|
| pre-fix (count-only ring) | +580 kB/s steady | 80.1 MB at 110 s, climbing; ≈385 MB extrapolated at 600 snapshots |
| byte budget 96 MiB | plateau from ≈100 s | 63.9–66.4 MB over 100–240 s; retained accounting saturates at 86 snapshots = 95.4 MiB, never >96 MiB in 155 pushes |

`--history 30` (default) at 3.2k procs plateaus at 33–35 MB on both
builds — the budget does not bind; it binds at default depth only when
accounted cost exceeds ≈3.2 MiB/snapshot (≈9k processes). The
estimator is deliberately conservative: it counts a metric's bytes
once per snapshot even when consecutive snapshots share it, so
accounted ≈1.11 MiB/snapshot versus ≈0.58 MiB/snapshot unique at
3.2k procs (≈1.9×). Cost of the accountant: +2.9M instructions/30 s
at 3.2k procs (+0.44%; A/B control 663.7M/663.9M vs budget
666.6M/667.1M, two runs each), ≈0.03% at 200 processes.

**Socket scaling — 18,008 listeners in one process (MEASURED,
2026-12-16; `loadgen 1 18000`, 8 ambient listeners included).** The
first 20 s arms jumped from ambient 65M (ws1) / 45M (ws4) instructions
per 30 s to ≈10.7B (ws1) / ≈5.2B (ws4) — a ~165× cliff, far beyond
any nproc effect. A count sweep showed the signature of a capped
quadratic: 1,008 sockets 0.505B, 3,908 sockets 5.400B, 6,008 sockets
6.045B, 17,125 sockets 7.159B instructions per 20 s (discontinuity
between 1k and 3.9k, sublinear above). Frame-pointer `perf record`
attributed ≈61% to `build_process_rows` string compares
(`ensure_selection → cached_workload_rows`). Root cause: linear-scan
dedupes — the renderer's `PortList::add` scanned the group's
accumulated port tags per insertion, and the sampler did the same in
`collect_processes` (detail port tags) and `collect_ports` (owner
sweep appends). With the 4,096 socket-inode cap per process, one app
group carries 4,096 tags ⇒ ≈8.4M compares per rebuild at 1 Hz.

Fixes (sort + `unique` at all three sites; see `09` E5) and the
follow-on shared-table change measured, per 20 s at 18k listeners:

| build | ws1 instr/20 s | ws4 instr/20 s |
|---|---|---|
| pre-fix | 6.785B / 6.795B | 2.946B |
| dedupe fixes | 1.476B / 1.476B (−78%) | 3.251B (≈unchanged) |
| + shared `PortTable` | 1.259B / 1.259B (−15% vs dedupe) | 2.604B (−20%) |
| + index sort, size-estimate reserve, footprint cache | 1.188B / 1.188B (−6%) | 1.642B (−38% vs shared) |

End-to-end vs pre-fix: ws1 −82% (5.7×), ws4 −44%. Residual profiles
are diffuse and inherent: ws4 `PortSample` construction +
`collect_ports` + malloc/hash ≈10% each with the socket summary parse
at 7.7%; ws1 summary parse 22.6% (`split_ws_fixed`/`parse_u64` per
row). No remaining quadratic found; absolute cost is now ≈59M/s (ws1)
and ≈82M/s (ws4) — ~2–3% of one core at an absurd 18k listeners in a
single process. Two process notes: (1) the parser `reserve` first
used `std::count` over the table text and itself cost 17% on ws1 —
replaced by a `size/128` estimate; (2) sorting 392-byte `PortSample`
rows directly cost ~9% on ws4 — rows now sort by index and permute
once.

**RSS and cadence at 18k listeners** (default `--history 30`, 35 s
`measure.sh rss` + pty timing): pre-fix ws1 grew to 130.8 MB RSS
(copied tables retained by the ring); shared-table ws1 ends at
24.4 MB (HWM 29.3 MB) because the unrebuilt table is retained once.
Ws4 rebuilds the live table every second, so the ring retains ~12
distinct tables: 109.6 MB at 35 s — bounded by the 96 MiB accounted
budget plus live/baseline copies, i.e. the budget trims depth instead
of exploding. Frame gaps hold: shared ws1 p50 998 ms / p95 1,003 ms /
max 1,007 ms; ws4 p50 998 ms / p95 1,039 ms / max 1,102 ms.

**Ambient ws1/ws4 inversion persists** under interleaving in both
orders (shared build, 20 s windows): ws1 43.32M / 43.56M vs ws4
29.10M / 28.90M instructions. It is not measurement noise. Socket
parsing is absent from both ambient top-10 profiles (top symbols are
`parse_proc_pid_stat`, `Frame::reset`, `footprint_bytes`,
`build_process_rows`), so at 8 listeners the gap is overview breadth,
not ports work.

### 6.8 Runtime-explosion audit — 20 candidates (MEASURED, 2026-12-16)

Systematic hunt for E5-class blowups beyond the socket cliff: static
audit of every nested loop / linear-scan / bulk-copy site in
sampling+render+input, then a synthetic overload per candidate class
(chainload deep-tree × listeners, loadgen many-owners, connflood,
fdflood+latebind, churn, threads, long-cmdline). Verdicts:

| # | Candidate | Verdict |
|---|---|---|
| 1 | Renderer `PortList` dedupe scan | CONFIRMED O(k²) — fixed (E5) |
| 2 | Sampler detail port-tag dedupe scan | CONFIRMED O(k²) — fixed (E5) |
| 3 | Owner-sweep inode append `find` | CONFIRMED O(k²) — fixed (E5) |
| 4 | `descendant_count` re-walk per mapped row × deep tree | CONFIRMED product explosion: depth-only 83M, sockets-only 270M, combined 6.71B instr/18 s → fixed by per-build memoization (5.8B→1.9B/16 s combined; residual inherent, collect wall ≈27 ms/2 s) |
| 5 | `build_port_rows` `fill_process` scan O(rows×nproc) | LATENT — fixed with per-build pid map; no measurable delta at 20k rows×1.2k procs (2.61B vs 2.20–2.65B/16 s variance) |
| 6 | Long cmdline copied per port row | CLEAR — `process_cmdline` truncates to 1,024 chars; 100 KB argv × 4,000 listeners costs the plain 4k-socket rate (448M/16 s) |
| 7 | Owner sweep scans every process's fds | LATENT bounded — ≤1 sweep per inode batch per 10 s retry; measured burst ≈200k readlinks ≈ +22M instr once (~60 ms sampler stall, UI unaffected) |
| 8 | `process_fds` readlink-per-fd on detail refresh | LINEAR in Σfds per 30 s stagger; first-detail wave measured once (+22M instr). Latent |
| 9 | Socket-summary parse regardless of demand | LINEAR in rows (≈13M/s residue at 18k listeners, ws1). Counts-only mode judged invasive/not justified |
| 10 | `port_counts` hash updates per active row | LINEAR; keys bounded by port space (≤131k). Clear |
| 11 | Connections merge/sort (Conns lens) | LINEAR measured: 12k conns (~16k tcp rows) 520M/16 s, RSS 11 MB, cadence p50 999 ms. Clear |
| 12 | Churn → `process_details`/`process_ticks` growth | CLEAR — pruned/swapped per scan; 256,799 churned processes in 38 s, RSS 7.5→12.0 MB (ring warmup only) |
| 13 | Thread floods | CLEAR — no `/task` reads in collect path; 2,000-thread process costs ambient-identical (34.4M/16 s) |
| 14 | `ensure_selection` expanded/locked nested loops | LATENT trivial — O(apps×nproc) per snapshot, bounded by user interaction |
| 15 | Filter matching over tags/cmdline | LATENT user-triggered — O(total tags + rows×≤1 KB cmdline) per rebuild while a filter is active |
| 16 | Disk `statfs` per mount | CLEAR — mounts cached 30 s, usage period 2 s; linear in mounts |
| 17 | Netdev/sysfs per-interface reads | CLEAR — linear in ifaces per tick |
| 18 | Sensor/hwmon enumeration | CLEAR — 10 s gated, linear in devices |
| 19 | GPU/NVML enumeration | CLEAR — demand-gated (ws3/zoom only) |
| 20 | Replay-ring retention growth | FIXED (E4, 96 MiB); re-verified at socket scale in §6.7 |

Also checked and clear: footprint recomputation (shared-table cache,
E5), `users` map (bounded by distinct uids), `socket_owner_misses`
(pruned to current listeners per build), frame reset O(w×h) (bounded
by terminal size), grouped-row port badge scans (inherent O(tags)).

### 6.9 Strict algorithmic audit — complexity matrix (MEASURED, 2026-12-16)

Re-audit under the O(n) ceiling policy: every sort/search/copy site in
the hot paths classified by input dimension (p=procs, s=sockets,
r=rows, t=tags, d=distinct cgroups, g=groups, e=expanded+locked),
worst-case first. Hash-indexed operations are average-case O(1) —
worst-case hash degradation is stated, not hidden.

| Case | Location | Original worst-case | Evidence | Disposition |
|---|---|---|---|---|
| A1 tag dedupe ×2 sorts | `cockpit_models.cpp` PortList, `collect_processes.cpp` detail.ports | 2·O(t log t) time, O(t) space | MEASURED ws1@18k: 962.2M→929.8M instr/16 s (−3.4%) | KEPT single-sort (numeric+text tie-break, unique) — still O(t log t), comparison-dedupe lower bound; bounded-domain bitset (65,536 slots/group) rejected on space |
| A2 selection membership | `fsm.cpp` ensure_selection | O(e·p) compares, worst when apps absent | MATHEMATICALLY PROVEN + micro-bench 3.1× (200 apps×3,000 procs, present-case) | KEPT set-indexed O(p+e) avg |
| A3 grouping expanded lookup | `cockpit_models.cpp` group loop | O(g·e) per snapshot | SOURCE-CONFIRMED (same bench logic) | KEPT set-indexed O(g+e) avg |
| A4 cgroup cache linear find | `collect_processes.cpp` CgroupCache | O(p·d) string compares per scan | MEASURED micro-bench: 601M compares, 1166 ms→30 ms (39×) at d=2,000 | KEPT hybrid (linear ≤128, hash index beyond; positions survive arena growth) |
| A5 port-row radix sort | `collect_ports.cpp` order | O(r log r) comparisons | MEASURED A/B @20k rows: radix 2.40–2.58B vs control 2.19–2.63B instr/16 s — inside variance | REVERTED (no gain; scatter+scratch overhead) |

Justified O(n log n) exceptions (ceiling cannot be met without
semantic change; recorded, not hidden):

- **Display row sort** (`row_less`): full order required — keyboard
  navigation and selection traverse all rows; top-K truncation would
  change observable behaviour. O(p log p) worst, measured linear-rate
  in §6.7 (14.6k instr/proc/scan end-to-end).
- **Grouping stable_sort by key**: ordered grouping is Ω(n log n) for
  comparison methods; hash grouping (avg O(n)) rejected — leader
  tie-breaks by scan order and order-lock stability would need
  re-proof, and adversarial hash worst-case O(n²) trades a bounded
  deterministic sort for an unbounded one.
- **`pid_index`/`child_edges` sorts** (ports build): ordered index for
  binary-searched descendant walks; ≤~1 ms at 793 procs (§6.8 timing).
- **Detail/port tag single sorts** (A1): Ω(t log t) comparison bound.
- Tiny bounded sorts (cores ≤1,024, sensors, GPU procs, panel order):
  n bounded by hardware/UI constants.

Residual worst-case risks (accepted, documented): hash-flooding
degradation of average-O(1) maps (`port_counts` ≤131k keys, listening/
owner maps, ArenaHashMap with load-factor throw) — inputs are
kernel-generated (pids/inodes/ports), not attacker-crafted strings,
except comm (≤15 B) and cgroup paths; `users` map grows with distinct
uids ever seen (bounded by uid space, the only never-pruned map);
owner-sweep burst (§6.8 #7) one sampler stall per new-listener batch.

### 6.10 Adversarial audit — findings register (DISCOVERY ONLY, 2026-12-16)

Read-only phase: no production code modified. Method: two independent
source hunters (security, lifecycle) + lead-run dynamics + independent
verifier re-read of the six highest claims (all six CONFIRMED, none
refuted). Environment: EC2 c8ib.xlarge, HEAD `5bfdf5d` + audit batch,
dev/release/UBSan/clang-fuzz builds, pty 180×54 unless stated.

**Dynamic experiments (one variable at a time, raw output in
`/tmp/opencode/adv/`):**

| Scenario | Result |
|---|---|
| Run as `nobody` (denied io/fd/cmdline) | PASS — 18/18 frames, max gap 1002 ms, clean exit |
| `RLIMIT_NOFILE` 24 and 10 | PASS — full-span frames; graceful metric absence |
| `RLIMIT_AS` 16 MiB / 18–24 MiB | 16 MiB: clean startup error + terminal restore; ≥18 MiB: full runs |
| Key + resize storm (22 s) | PASS — no crash/hang, clean `q` exit |
| SIGSTOP 12 s → SIGCONT | PASS — one 13 s gap, 1.0 s cadence resumes immediately |
| 370 s sustained ambient | Plateau — RSS 8.0→9.4 MB warmup then flat, fds constant 21, threads 2 |
| Parser fuzz (libFuzzer+ASan/UBSan, 14 parsers, real-procfs seeds + adversarial) | 20,388 runs / 90 s, **zero crashes** |
| ESC-laden comm (`ESC[31mEVIL…`) | BLOCKED — rendered `?[31mEVIL?[0m` |
| C1-control comm (U+0085/U+009B) | BLOCKED — absent from output |
| Bidi comm (U+202E) | **CONFIRMED raw** — `abc<U+202E>XYZ99` emitted verbatim ×5 |
| CSI-u digit overflow vs UBSan build | **CONFIRMED ×3** — `fsm.cpp:603 signed integer overflow` |
| Zombie signal | **CONFIRMED** — toast `Sent SIGTERM to python3 (PID …)` for a zombie |
| 70,003-fd process display | **CONFIRMED** — rendered `65535/200K` |
| Hanging clipboard helper (fake `wl-copy`, 30 s) | **CONFIRMED** — exact 30.0 s UI freeze from the copy keypress |
| Blocked-collector shutdown (LD_PRELOAD 20 s `getpwuid_r`) | **CONFIRMED** — quit at 8 s exited at 20.3 s (control 8.3 s) |
| Fail-first-`/proc`-open shim | **CONFIRMED** — sampler thread never retries cached dir fd |
| `NOFILE=7` + SIGINT | **CONFIRMED** — SIGINT ignored (queued), `q` still quits |

**Confirmed findings (dynamic + independently verified unless noted):**

| ID | Sev | Finding | Location |
|---|---|---|---|
| ADV-01 | High | Shutdown joins sampler unbounded; collect ignores stop token, `TerminalGuard` restores only after join — quit hangs for any stuck syscall, terminal left raw/alt-screen, signals queued unread | `sampler.cpp:63-79,127-138`; `monitor.cpp:139,183,503` |
| ADV-02 | Medium | Clipboard helper `waitpid` unbounded on UI thread (sequential wl-copy→xclip→xsel); hang freezes rendering/input indefinitely | `terminal/driver.cpp:192-222,261`; `monitor.cpp:252` |
| ADV-03 | Low | Signed-int overflow (UB) accumulating CSI `u`/`~` parameters/codepoint/modifier digits | `input/fsm.cpp:583-613` |
| ADV-04 | Low | Bidi/format codepoints (U+202E, U+2066–2069, U+200E/F, U+FEFF) pass both display sanitizers — visual spoofing only, PID checks unaffected | `domain/text.cpp:127`; `render/frame.cpp:84` |
| ADV-05 | Low | `thread_local` /proc dir fd never retries after first-open failure; per-pid detail (io/fds/limits/cgroup/uid) permanently absent on that thread while scan keeps working | `platform/linux/sources_proc.cpp:43-46` |
| ADV-06 | Informational | FD count saturates silently at 65535, rendered as precise value | `sources_proc.cpp:360`; `samples.hpp:143` |
| ADV-07 | Low | Signal to zombie reported as "Sent" (pidfd accepts, no effect); freeze/resume toggle (T/t) decided from possibly stale snapshot state | `input/fsm.cpp:146-157`; `app/monitor.cpp:94` |
| ADV-08 | Low | If `signalfd` creation fails after masking, termination signals queue unread for the whole run (`q` still works) | `app/monitor.cpp:45-74` |

**Source-confirmed only (not dynamically reproduced):** publish-path
`bad_alloc` escapes the collect try/catch → terminate without terminal
restore (`sampler.cpp:179-201`, Medium); intern string-pool never
expunges expired entries and `cgroup_cpu_prev`/`users`/sensor-history
caches are insert-only (`snapshot.hpp:441-451,470`; `collect_processes.cpp:161-176,563`;
`collect.cpp:63-86` — churn-rate growth, Low); Smart Free tree count
shows owner-subtree size while `t` signals the climbed root’s whole
subtree (`fsm_actions.cpp:59-106`, Low); Inspect fetches cmdline/cwd by
bare pid with a zero-starttime render bypass (`monitor.cpp:383-415`;
`overlays.cpp:372-376`, Low); raw pidfd leaks on throw in signal path
(`signal.cpp:84-99`, Low); statfs-probe latch can stick forever
(`collect_system.cpp:74-110`, Low); NVML session alloc failure leaks
handle + retries per tick (`nvml.cpp:112-232`, Low); unbounded
filter/scroll state growth (`fsm.cpp:49,71,82`, Low); thread-local
socket scratch retains flood-peak capacity (`sources.cpp:248,270`,
Informational); unchecked u64→int casts at kernel-boundary sites
(Informational); `Health::failures` int overflow after ~68 years
(Informational).

**Checked and sound:** ESC/C1/NUL/invalid-UTF8 sanitization on all
render paths (dynamic + source); clipboard payload guardrails and
fixed-argv helpers; signal wrong-pid protection (pidfd pinned before
starttime check, refuses 1/2/self/0); Smart Free freed-verdict
freshness; parser numeric strictness and size caps; comm parsing with
hostile bytes; FD RAII on audited paths; per-scan pruning of
process_details/ticks/owner-misses; counter wraps (u64 ticks, saturating
rates); NVML never-unload policy; sampler stop-aware idle wait.

**Limitations / not tested:** fake-procfs mount-namespace tests were
blocked (unprivileged user namespaces denied on this kernel) —
malformed-procfs coverage rests on 20,388 fuzz runs + parser tests;
NVML paths untestable (no GPU/driver on host); publish-alloc
termination not triggered (AS sweep 18–24 MiB all clean); churn-driven
cache growth rates (intern/users) not measured at day scale;
370 s ≠ long-term reliability (≥30 min trend remains priority #1);
tree-count/inspect-race findings not independently re-verified
(verifier scope was the six claims V1–V6 = ADV-01…06 mechanisms).

**Fix phase (same day, commits on the audit branch):** ADV-01 stop-aware
collect + guard-before-join restore (`a8c5df9`; exit still waits out a
single in-flight blocking syscall by design); ADV-02 `posix_spawn` +
3 s reap deadline (`2e08a61`, freeze re-measured at exactly 3.0 s);
ADV-03 saturating CSI scan (`d81b25e`, UBSan retest clean); ADV-04
bidi/format predicate extension (`f9a5370`, screen retest: raw U+202E
0 occurrences); ADV-05 proc-dir retry (`8efcdf0`, shim retest: retry
succeeds); ADV-06 fd count widened (`32b65b7`, display retest
`70003/200K`); ADV-07 zombie refusal + honest tree count (`17bbe52`,
zombie retest: refusal toast, no "Sent"); ADV-08 signalfd-failure clean
startup exit (same commit). Source-confirmed batch: publish-alloc
guard, intern/cgroup/username/sensor cache bounds, input caps,
pidfd RAII, statfs latch reset, NVML init guard, scratch shrink,
cast hardening (`65a2661`, `32355ae`, `ca97cb1`). Residuals: NVML fix
untestable on this GPU-less host (code-reviewed only); day-scale
growth rates still unmeasured; §6.11 items B1–B8 below are thereby
implemented except the long-window trend measurements.

### 6.11 Optimization backlog (handoff — no fixes in this phase)

| Pri | Finding | Recommended design | Regression/benchmark gate |
|---|---|---|---|
| B1 | ADV-01 | Stop-aware collect (token checks between sections/procs/sockets) + restore guard before join as interim | Sampler unit test: blocked collect fn, bounded stop; shim-style shutdown-latency pty check |
| B2 | ADV-02 | `posix_spawn` + bounded wait (poll deadline → kill/reap) | Driver test with sleeping fake helper; UI frame-gap assertion |
| B3 | ADV-03 | Reuse checked `read_int` (`from_chars`) in CSI digit loops | fsm byte-stream tests + UBSan run with crafted sequences |
| B4 | ADV-04 | Extend both control predicates to Cf/bidi ranges (U+00AD, U+200B–200F, U+202A–202E, U+2060–2064, U+2066–2069, U+FEFF) | test_text/test_render sanitize cases incl. U+202E |
| B5 | ADV-05 | Retry `open_proc_dir()` when cached fd < 0 | Fail-first-open integration check (shim or rlimit) |
| B6 | ADV-07/08 + tree/inspect | Reject/warn zombies; live-state toggle label; dialog counts from climbed root; re-verify starttime after Inspect fetch; signalfd-fail → clean startup error | fsm signal-dialog unit tests (synthetic snapshots) |
| B7 | ADV-06 | Widen fd count or explicit saturation marker (`65535+`) | Render test with saturated count |
| B8 | Growth batch | Expunge intern pool + prune `cgroup_cpu_prev` per scan; don't cache username failures; prune sensor histories on topology reprobe; cap filter/scroll mutations; publish-alloc try/catch; latch reset guards; scratch shrink | Per-cache unit tests + 30-min churn RSS trend |

### 6.6 §4 gap closure status

Rate-truth note (Phase 5 independent re-measurement): §6.1's 2.32M/s
was authentic for its own run (raw files match to the digit) but three
later independent 25 s windows (E1 A/B legs, E2 glibc leg, validator
re-run) band at ≈53.4M/25 s ≈ 2.14M/s. Quote the later band as the
current steady-state rate; §6.1 remains the spread/method reference.
Plausible cause: §6.1 ran concurrently with the other Phase-2 agents
and host process-count drift (192 processes at validator run).

Closed: steady CPU/instructions (item 2, via §6.1), steady alloc rates
(item 3, marginal estimator), RSS trend (leak verdict §6.3), syscall
profile (launch-under-strace method), nproc scaling + high-nproc
attribution + tick-cadence distribution at 3.2k processes + replay
memory scaling (§6.7), high-socket scaling + quadratic-dedupe fix +
18k-listener RSS/cadence (§6.7 socket scaling), 20-candidate explosion
audit (§6.8), strict algorithmic audit with complexity matrix (§6.9),
adversarial reliability audit — findings ADV-01…08 confirmed, backlog
§6.11 (§6.10). Still open: precise
per-stage timing, per-workspace costs for ws2/ws3 (ws1/ws4 measured
in §6.7), tail tick latency under pathological load (3.2k processes
and 18k listeners measured clean), raw LLC events, drgn symbols, BCC
headers.

---
*Phase 0 + Phase 2 baseline. Companion context:
`docs/performance-engineering.md` (case study, CITED),
`docs/perf-toolkit.md` (tooling), `docs/verification.md` (gates).
Raw artifacts: `build/perf/` (gitignored).*

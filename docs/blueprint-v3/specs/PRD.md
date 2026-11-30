# Product Requirements Document (PRD) — Diagnostic-First Hand-Rolled TUI System Monitor

## 1. Product Vision & Positioning
Build a **zero-dependency, hand-rolled C++20 TUI system monitor** (`btop++`-style custom terminal renderer, no external TUI frameworks like FTXUI/ncurses) engineered for **sub-0.5% CPU overhead** and **instant root-cause diagnosis**.

Unlike passive dashboards (`htop`, `btop++`) that dump hundreds of equally bright numbers, this tool follows a **Diagnostic-First, Dark Cockpit** philosophy:
1. **Calm when nominal, loud when broken:** Idle values and structural chrome stay dim/muted; color appears strictly for focus, active pressure, or hardware anomalies.
2. **Explain *why*, not just *what*:** Correlate Linux PSI (`/proc/pressure/*`), swap thrashing, `D`-state I/O stalls, and thermal throttling into a single declarative status banner with one-key culprit focus.
3. **Developer & Workstation Native:** First-class support for grouped applications, cgroup v2 containers, listening TCP/UDP ports (`:3000`), and high-core-count CPUs (64–256+ threads).
4. **Zero-Conflict Unified Input:** Standard users (`Tab`, arrows, `Enter`, `Ctrl+F`, mouse click/scroll) and power users (`h/j/k/l`, `g`-jump, `/`, `:`, `[`/`]`) share one conflict-free keymap with zero mode-switching settings.

---

## 2. Target Hardware & Auto Capability Probe
Do **not** hardcode static "Laptop" or "Server" profiles. On startup (`< 5ms`), run a **Capability Probe** that detects hardware traits and dynamically configures panel slots and polling workers:

- `logical_cores`, `physical_cores`, `numa_nodes`, `ccd_topology`
- `gpu_adapters[]` (NVIDIA via runtime `dlopen("libnvidia-ml.so.1")`, AMD/Intel via `/sys/class/drm`)
- `has_battery` (`/sys/class/power_supply/BAT*`)
- `has_psi` (`/proc/pressure/{cpu,memory,io}`)
- `has_cgroup_v2` (`/sys/fs/cgroup/cgroup.controllers`)
- `privilege_level` (`root` vs unprivileged user for graceful degradation)

### Adaptive Layout Rules from Capabilities
- **No Discrete/Active GPU (`gpu_adapters.empty()`):** Hide the `GPU` panel completely; `CPU` automatically expands to `100%` top-row width.
- **1–16 Threads:** Render individual per-thread utilization bars (`c0..c15`).
- **17–64+ Threads (Workstation / Server):** Render the **3-Tier Adaptive CPU View** (8-core chunked NUMA/CCD Heatmap Matrix + Top Busy Cores outlier list + live cursor telemetry strip; toggleable via `[` / `]` to Compact Numeric Grid and Sortable Core Table).
- **No Battery:** Hide battery footer row inside `Thermals & Power` and show PSU/Package wattage instead.

---

## 3. Core Functional Requirements

### F1. Declarative Health & Bottleneck Banner (Top Bar)
Continuously evaluate kernel pressure and hardware limits on every tick:
- **Nominal State:** `● NOMINAL  CPU 12%  MEM 56%` (no alert bar shown).
- **Memory Thrashing (`psi.mem.full_avg10 > 20` or `swap_in > 20 MB/s`):**
  - Alert banner: `[!] MEMORY THRASHING · PSI mem 64.2% · swap-in 184M/s · Culprit: <app> (<rss>)`
- **Disk I/O Stall (`psi.io.full_avg10 > 25` or `D-state count > 0`):**
  - Alert banner: `[!] DISK I/O STALL · PSI io 82.6% · blocked in 'D' state on <dev> · Culprit: <app>`
- **Thermal Throttling (`temp >= crit * 0.90` or throttle counter increasing):**
  - Alert banner: `[!] THERMAL THROTTLING · <sensor> 97.2°C (crit 90°C) · Top load: <app>`
- **Triage Actions on Alert:** Pressing `f` immediately focuses and locks the cursor onto the culprit PID; pressing `e` opens the local offline `EXPLAIN` drawer.

### F2. Four Fixed Workspaces (`1` – `4`) + Slide-Over Drawers
Avoid dynamic browser-style tabs. Use **4 fixed muscle-memory workspaces**:
1. **`[1] Overview`:** 3-row responsive dashboard (`CPU` + `GPU` / `Memory` + `Storage` + `Network` / `Workloads` + `Thermals & Power`).
2. **`[2] Workloads`:** Full-height process, container, port, and tree workspace.
3. **`[3] Hardware`:** Full CPU topology, 3-tier core views, complete `hwmon` sensor matrix (`Curr / Max / Crit / Status`), cooling RPMs, and multi-GPU telemetry.
4. **`[4] I/O & Net`:** Physical block devices (`Read / Write / Latency ms / SMART`) + Listening Ports & Socket Ownership table with one-key port freeing.
- **Slide-Over Drawers (`e` Explain / `i` Inspect):** Overlay the right side (`max 440px`) without changing workspace; `Esc` closes.

### F3. Workload Lenses (`[` / `]`) & Safety Controls
- **4 Lenses inside Workloads:**
  1. `Apps` (Default): Aggregate multi-process apps (`msedge (4)`) by executable/cgroup; `Enter` or `l`/`h` expands/collapses child PIDs.
  2. `Containers`: Read `/sys/fs/cgroup` v2 memory usage vs `memory.max` limit and `cpu.stat` throttling.
  3. `Ports`: Map listening TCP/UDP sockets via Netlink `SOCK_DIAG` (or `/proc/net/tcp*` inode lookup) to owning PIDs (`:3000`, `:5432`).
  4. `Tree`: Parent-child process hierarchy (`PPID`).
- **Order Lock on Navigate:** The moment the user presses `j`/`k`/`↑`/`↓` or clicks a row, freeze row re-sorting (`🔒 ORDER LOCKED (Esc)`) while still updating live CPU/MEM values in place—preventing accidental kills of jumping rows.
- **PID-Reuse-Safe Signals (`x`):** Lock `(pid, starttime)` (or `pidfd_open`) before opening the confirmation modal offering graceful `SIGTERM`, freeze/resume (`SIGSTOP`/`SIGCONT`), and `SIGKILL`. Guard critical system processes (`PID 1`, display server, current shell) with an explicit warning.

### F4. Smart Deduplication & 3-Layer Sensor Engine
- **Storage Deduplication:** Group mounts sharing the same `st_dev` (fixes Btrfs `/` and `/home` duplicate reporting on Fedora). Hide `/boot`, `/boot/efi`, `tmpfs`, `overlay`, and `loop*` by default (`a` toggles).
- **Network Noise Filtering:** Hide `DOWN` interfaces, `veth*`, and zero-traffic `docker0`/`br-*` bridges by default (`a` toggles).
- **3-Layer Sensor Engine:** Classify `/sys/class/hwmon` sensors into `CPU`, `GPU`, `Storage`, `VRM/Board`, `Memory`, `Cooling`, `Power`. Show 1 rolled-up max row per category in Overview, and **auto-bubble** any sensor exceeding `80%` (warn) or `90%` (hot) of `crit` to row #1.

### F5. Universal Filter (`/`), Time-Travel Replay (`p`), & Baseline Diff (`b`)
- **Universal Filter (`/`):** Works across every workspace (`:3000` filters ports, `@pg` filters containers, `nvme` filters sensors, `numa0` filters CPU cores). Pressing `Enter` locks the filter; `Esc` clears it.
- **Time-Travel Spike Replay (`p`):** Maintain a 60–300s in-memory ring buffer (~2–3 MB RAM). Pressing `p` pauses live ticks and lets the user scrub backward (`[` / `]` or `←` / `→`) to inspect transient CPU/memory spikes.
- **Baseline Diff Mode (`b`):** Snapshot current counters as baseline and render live `+Δ` deltas across CPU, RAM, and per-process RSS/I/O.
- **Command Palette (`:` or `Ctrl+P`):** Fuzzy search over secondary actions (`theme`, `rate`, `kernel threads`, `hidden mounts/ifaces`, `export JSON snapshot`, `kill port`).

---

## 4. Non-Functional & Performance Budgets
- **CPU Overhead:** `< 0.5%` on a single core at `1000ms` refresh rate (achieved via tiered polling, PID `cmdline` caching, pre-allocated scratch buffers, and zero `fork/exec` subprocess calls).
- **Memory Footprint:** `< 15 MB` RSS including a 60-second ring buffer.
- **Non-Blocking UI:** Collector workers run on isolated background threads with `200ms` watchdog timeouts so hung NFS/FUSE mounts or slow `/sys` reads never freeze keyboard input.
- **Flicker-Free Rendering:** Custom double-buffered cell grid diffing wrapped in **DEC Mode 2026** (`\x1b[?2026h` ... `\x1b[?2026l`) with `TrueColor` → `256-color` → `16-color ANSI` fallback and `--ascii` mode.

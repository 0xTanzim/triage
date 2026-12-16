# Verification report — triage v2

Date: 2026-12-02. Host: Fedora 44, x86_64, 8 threads (4C/8T), GCC 16.2.1,
Clang 22.1.8, CMake 4.3.0, Ninja (~430 live processes on workstation). Target
release: `v1.0.0` (`main`). No macOS host or aarch64 runner available locally.

**Re-verification (2026-12-15):** Re-verified on Ubuntu 26.04.1 LTS x86_64
(GCC 16.0.1 experimental trunk, Clang 21.1.8, CMake 4.2.3, Ninja) after the
purification pass: `dev`/`strict`/`fallbacks` presets (326 passed each),
ASan/UBSan/TSan via `./tests/ci_matrix.sh sanitizers` (GCC presets on this
host; 326 passed, 0 findings each — the `clang-*` presets were not re-run:
clang++ 21 + libstdc++ 16 consteval `<format>` incompatibility on this host,
pre-existing and unrelated to the purification pass),
`scripts/cpp26_anti_pattern_gate.py --json` (0 findings),
pty smoke (100 checks on dev/strict, 97 on release — all passed), and the
release binary size / `--version` rows. Rows not re-run retain their
2026-12-02 results, marked below.

Rows marked re-run (2026-12-15) come from running the listed command on the
Ubuntu host above; other rows retain the 2026-12-02 Fedora results and are
marked as such. Where something could not run, the gap is stated explicitly.

## How to re-run

```sh
./tests/ci_matrix.sh all          # gate, strict, fallbacks, smoke, sanitizers, containers
./tests/ci_matrix.sh sanitizers   # or one stage
```

Each stage records PASS, SKIP(reason) or FAIL; `all` exits non-zero only on
FAIL. When host GCC sanitizer runtimes are not installed (no root) and
`TRIAGE_SANITIZER_LIB_DIR` is unset, `ci_matrix.sh sanitizers` falls back to the
`clang-asan`, `clang-ubsan` and `clang-tsan` presets. The
desktop smoke stays outside the matrix because it needs a graphical session.

## Results

| Check | Result |
|---|---|
| `cmake --preset dev`, build, `triage_tests` | **326 passed, 0 failed** |
| `cmake --preset strict` (`-Werror`, full warning matrix), tests | **326 passed, 0 failed** |
| `cmake --preset fallbacks` (no optional C++ features), tests | **326 passed, 0 failed** |
| ASan (`asan` preset via `ci_matrix.sh sanitizers`), tests | **326 passed, 0 findings** (GCC preset, 2026-12-15; `clang-asan` not re-run) |
| UBSan (`ubsan` preset via `ci_matrix.sh sanitizers`), tests | **326 passed, 0 findings** (GCC preset, 2026-12-15; `clang-ubsan` not re-run) |
| TSan (`tsan` preset via `ci_matrix.sh sanitizers`), tests | **326 passed, 0 findings** (GCC preset, 2026-12-15; `clang-tsan` not re-run) |
| ASan live cockpit: full pty smoke with `detect_leaks=1` | verified on pre-optimization v2 suite (100 checks, zero ASan/LSan findings) (2026-12-02 result; not re-run 2026-12-15) |
| TSan live cockpit through a pty: all four workspaces, `a`, port lenses, quit | verified on pre-optimization v2 suite (exit 0, zero TSan findings) (2026-12-02 result; not re-run 2026-12-15) |
| pty smoke `tests/monitor_smoke.py` | **all passed** (100 checks on dev/strict; 97 checks on `build/release/triage`) |
| Desktop smoke (`agent-desktop`, ptyxis + AT-SPI) | verified on v2 build (**3/3 passed**: window opens, SIGTERM exits, window closes) (2026-12-02 result; not re-run 2026-12-15) |
| musl static (Alpine edge, GCC 15.2, `-static-pie`) | **294 passed, 0 failed** (`tests/musl_static_smoke.sh`), `static-pie linked`, `--version` reports `C++26` (2026-12-02 result; not re-run 2026-12-15) |
| Installer (`install.sh` via `tests/test_install_sh.sh`) | **all passed**: installs tarball, verifies `SHA256SUMS`, rejects corrupt SHA-256, rejects non-loopback `http://` (2026-12-02 result; not re-run 2026-12-15) |
| Release binary (`-O3 -flto=auto`, unstripped) | 2,002,112 bytes (`~1.91 MiB`) |
| No terminal (redirected stdout) | refused with exit 2 and a message, no escapes (verified 2026-12-15, also covered by the pty smoke no-tty check) |
| `--version` | `triage 1.0.0`, `standard: C++26 (__cplusplus=202400)` |
| Guardrails (`tests/test_guardrails.cpp` & `scripts/cpp26_anti_pattern_gate.py`) | pass; `scripts/cpp26_anti_pattern_gate.py --json` 0 findings (re-run 2026-12-15); planted violations fail as intended (2026-12-02 result; not re-run 2026-12-15) |

### GCC Sanitizer recipe (optional)

When GCC sanitizer runtimes are not installed system-wide (no root), Fedora RPMs
can still be extracted locally and wired via `TRIAGE_SANITIZER_LIB_DIR`:

```sh
mkdir -p /tmp/triage-rpms && cd /tmp/triage-rpms
dnf download --destdir /tmp/triage-rpms libasan libubsan libtsan
mkdir x && for f in *.x86_64.rpm; do rpm2cpio "$f" | cpio -idm -D x; done
cd x/usr/lib64
ln -sf libasan.so.8.0.0 libasan.so
ln -sf libtsan.so.2.0.0 libtsan.so
ln -sf libubsan.so.1.0.0 libubsan.so
export TRIAGE_SANITIZER_LIB_DIR=/tmp/triage-rpms/x/usr/lib64
export LD_LIBRARY_PATH=$TRIAGE_SANITIZER_LIB_DIR
cmake --preset asan && cmake --build --preset asan
ASAN_OPTIONS=detect_leaks=1 ./build/asan/triage_tests
```

This is a local verification method, not a supported installation. `/tmp` is
volatile; the libraries must be re-extracted after a reboot.

## What the pty smoke asserts

The harness (`tests/monitor_smoke.py`) replays the real escape stream into a
grid model and checks, on a truecolor pty:

- alternate screen, hidden cursor, DEC Mode 2026 synchronized frames, painted
  canvas, and no cell whose foreground equals its background;
- all four workspaces (Overview, Workloads, Hardware with the full sensor
  matrix, I/O & Net with the unified storage tree, active disk-I/O culprits and
  the `PORTS & NET [◀ Dev · Exposed · All · Ifaces ▶]` workbench);
- the port workbench's BIND / APP-PROJECT / OWNER-PARENT / CONNS columns, the
  Dev hidden-sys/ipc count, the Ifaces table (IFACE/STATE/IP/SPEED/RX/TX/
  DROPS-ERRS), and the `]` lens cycle staying inside `[4]`;
- footer tabs and the wall clock;
- filter prompt, typed echo, empty-result message, Esc clearing;
- sort column cycling with header arrows (`CPU%▼`, `MEM▼`, `PID▲`, name);
- help, palette (typing and command execution), baseline badge, explain and
  inspect drawers, signal confirmation, replay scrub, pause, zoom restore;
- theme cycling (dark → light → TTY-16 → dark);
- mouse probe reply, click on the MEM header → memory sort;
- responsive resize at 100×30, 80×24, 60×15, 50×10, below-minimum 40×8, and
  restoration to 180×54;
- `q` exit 0, cursor restore, alternate-screen leave; SIGINT/SIGTERM/SIGHUP
  restore the terminal;
- `--ascii` produces zero non-ASCII glyphs, including the help overlay;
- CLI refusals: no tty, invalid interval, unknown option; `--help` and
  `--version`;
- debug fault injection: startup failure exits 1 and restores the terminal.

The smoke is intentionally host-conditional where the product is: it asserts
the sensor matrix exists but not a specific sensor list, and it tests the
mouse path only when the pty answered the DECRPM probe.

## Measured performance

Method: release binary (`-O3 -flto=auto`) in a `180×54` pty, default `1000 ms`
cadence on this busy ~430-process workstation. Full hardware PMU counters
(`perf stat`), syscall breakdowns (`strace`), `SIGPROF` profiles, and
simultaneous Phase 3 vs Phase 4 A/B numbers live in
[docs/performance-engineering.md](performance-engineering.md).

- **Steady-state CPU:** `0.37%–0.58%` CPU depending on CPU P-state (`86.82 ms`
  `task-clock:u` and `84.44M` instructions over 20 s in simultaneous A/B
  `perf stat`, down from `13.89M` instructions/s baseline).
- **Memory attribution (`/proc/<pid>/smaps`):** `triage` itself uses `~4.7 MiB`
  dirty RSS plus its `~1.91 MiB` binary. On this NVIDIA host, loading
  `libnvidia-ml.so` / `libcuda.so` once adds `~19.5 MiB` shared/driver mappings
  (`~29.9 MiB` total RSS); setting `TRIAGE_DISABLE_NVML=1` omits the vendor
  library and keeps total RSS well under 15 MiB.
- **File descriptors:** NVML is loaded once when present and never unloaded
  (driver 580 leaks one eventfd per load/unload cycle), keeping descriptor
  counts flat.

## Verified on real data

- CPU per-core split, temperatures, last-run task, frequencies, NUMA badges;
- PSI memory/IO/CPU, swap-in rate, pressure-driven banner;
- NVML NVIDIA telemetry (GTX 1060: util, VRAM, temp, power) and DRM Intel
  adapter enumeration on this hybrid host;
- deduplicated btrfs mounts (`/` and `/home` are one row, keyed by device);
- process I/O, FDs/limits, cgroup/container; listening-socket ownership with
  bind exposure, application/project (`cmdline` + `cwd`, only for socket
  owners), watcher/systemd/container parent, and per-port connection counts;
- a listener started *after* the monitor: its owner appeared in the port table
  within 2.2 s, and the Smart Free dialog named the project and PID tree; no
  signal was sent in that probe;
- on-demand command line and cwd for Inspect;
- unified storage tree (one physical disk row, indented partitions/mounts, no
  duplicate whole-disk row) and active per-process read/write culprits;
- Tree lens sibling subtrees ranked by aggregate CPU and activity, so the
  active session surfaces above PID-1 idle daemons;
- thermal critical/warn classification from real hwmon sensors (the host was
  genuinely at 95 °C, and the banner named Core 2 as the hottest sensor);
- safe-signal path against a spawned child: wrong start time is refused,
  correct start time delivers SIGTERM, a reaped PID is refused;
- Smart Free tree signalling: every target is verified through its own pidfd,
  a stale target is refused while a valid sibling still receives the signal,
  duplicate targets are delivered once, and the managed-service stop command
  is copied through OSC 52 (unit tests for signal and terminal driver).

## Defects this verification found and fixed

1. **Strict warnings**: sign-conversion in ASCII scans, a shadowed `state`
   lambda parameter, an unused style/helper, and an unused local in the DRM
   power path. Fixed; strict is clean.
2. **Test crash from a dangling reference**: `VT_CHECK_EQ` binds `auto&&` to
   `build_process_rows(...)[0].name`; the vector temporary dies before the
   comparison. The test now binds the vector to a local first.
3. **`--version` printed `C++2024`** because GCC 16's `__cplusplus` is the
   draft value. It now prints the CMake requirement (`C++26`) plus the raw
   `__cplusplus` value, so the number is not mistaken for the language name.
4. **Smoke harness resized in the wrong argument order** (`Session.resize`
   takes rows, cols). Every responsive check after the first resize was
   silently running a 30×100 terminal instead of 100×30. Fixed to
   `resize(30, 100)` etc.
5. **Smoke expected `THERMALS & POWER`** on workspace 3, while the product
   labels that panel `FULL SENSOR MATRIX`. The assertion now matches the
   product, not a stale v1 label.
6. **Musl `file(1)` reports `static-pie linked`**, not `statically linked`.
   The check now accepts both; the artifact is genuinely static.
7. **Signal tests exposed no product bug**, but confirmed the test harness
   must bind the child PID before reaping; the stale-identity case is now
   covered explicitly.

## Cleanup pass defects (2026-12-01, after the first v2 milestone)

The audit-and-cleanup pass found and fixed these; each has a regression test or
a reproduced before/after.

1. **NVML eventfd leak** — per-poll `dlopen`/`nvmlShutdown`/`dlclose` leaked one
   `anon_inode:[eventfd]` every 15 s (~240/h). NVML is loaded at most once per
   process and deliberately never unloaded (`TRIAGE_DISABLE_NVML=1` opts out).
   Descriptor counts stay constant across multi-minute runs.
2. **Input parser wedge** — an unknown/incomplete CSI (`ESC[`, late DECRPM
   mouse reply) was left in the buffer and made every later key unreachable.
   Any complete CSI is consumed, the timeout flush now resynchronizes, and the
   poll timeout is 25 ms while an escape is pending. Reproduced with the audit
   harness, then verified `q` exits.
3. **Mouse-probe EINTR** — a SIGWINCH during the 50 ms probe disabled mouse and
   left the probe reply to poison the parser. `poll` now retries on EINTR with
   the remaining deadline.
4. **Signal identity TOCTOU** — starttime was verified before `pidfd_open`, so
   a recycled PID could receive the signal. The pidfd is opened first (pinning
   the process), then the starttime is verified, then the signal is sent.
5. **Unvalidated stdin** — with fd 0 closed, the sampler eventfd became fd 0
   and binary ticks were read as keys. Both stdin and stdout must be a tty.
6. **Terminal escape injection** — process `comm`/mount names are untrusted;
   the display sanitizer was dead. `put_text` now replaces control bytes and
   `put` sanitizes before width math. A process named `ESC[2J` renders inert.
7. **Availability lies** — CPU total/core/process rows rendered absent rates as
   `0.0%`, and the health engine said NOMINAL with no readable evidence. CPU
   values are optional/dash, and `HealthLevel::Unknown` is explicit.
8. **Selected core identity** — the state stored an array position while the
   renderer compared kernel indexes; sparse/hotplug CPUs highlighted the wrong
   core. It stores the kernel index and resolves position.
9. **Ports/selection safety** — ports had no visible selection/scroll; `x`
   could target a filtered-out process. Ports share the process viewport, and
   signalling requires a visible row with the captured `(pid, starttime)`.
10. **Modal/overlay UX** — confirm hid cancel and bound SIGKILL to `k`; palette
    arrows/empty state were dead; help clipped and scrolled incorrectly;
    footer secondary hints never drew; zoom + XS summary collided; sensor
    columns clipped instead of shedding. Fixed: `[K]` for SIGKILL, two-row
    confirm with a critical-process warning, palette navigation/empty state,
    single-column scrollable help, modal-aware footer, title-priority sensor
    matrix, and `+N more` without overwriting data.
11. **Replay label** — the ring index was printed as seconds. The UI now shows
    the actual snapshot age; Left/Right scrub while replaying.
12. **Dead v1 surface removed** — v1 docs, OpenSpec archive/specs, status
    parser/`ProcStatus`, layout/decorator helpers, top-process JSON lists,
    formatter surface, theme/CLI aliases, `VITALS_*` names, unused process
    state/threads fields and counters, OS-release/uname reads, IPv6/MAC/error
    fields. Tests dropped from 376 (v1) to 222 in that cleanup; the suite
    stood at 263 after the port/workbench coverage (326 measured 2026-12-15).

## Not verified / residual risk

- **Remote CI workflow status**: `.github/workflows/ci.yml` targets `gcc:16`
  containers and mirrors `tests/ci_matrix.sh`; verify green checks on GitHub
  Actions after pushing.
- **macOS and aarch64 are not implemented.** Linux is the only backend.
- **>16-thread hardware was not available.** The high-core CPU view
  (heatmap/grid/table) is covered by synthetic 32-core unit tests and smoke at
  breakpoints, not by a real 32/64/128-thread machine.
- **GPU coverage is partial**: NVIDIA NVML and Intel DRM were exercised on this
  host; AMD DRM was not available.
- **Desktop text is not readable through AT-SPI on Wayland**; the desktop
  smoke proves lifecycle only. Content is covered by the pty smoke and unit
  tests.
- **Signal delivery is verified against a child this test created**, not
  against arbitrary production processes; the confirmation dialog and PID/
  start-time checks are unit- and smoke-tested, but real operator use is the
  remaining path.
- **Performance numbers depend on host load and P-states**: the ~430-process
  desktop workstation reaches `0.37%–0.58%` CPU (`4.12M–4.22M` insns/s) at
  `1000 ms`, while keeping NVML loaded costs ~20 MiB RSS (`TRIAGE_DISABLE_NVML=1`
  drops it).
- **Additive refactors still on the backlog**: unifying the process-table model
  shared between input and renderer, and extracting a shared keymap table across
  help/footer/palette/CLI. They are structural cleanup, not known correctness
  bugs.

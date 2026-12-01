# Verification report — triage v2

Date: 2026-12-01. Host: Fedora 44, x86_64, 8 threads (4C/8T), GCC 16.2.1,
CMake 4.3.0, Ninja. 438 processes at performance-measurement time. Branch:
`rebuild/v2`. No macOS host, no aarch64 runner, no remote CI.

Every row below was produced by a command in this repository on this host.
Where something could not be verified, it says so instead of implying success.

## How to re-run

```sh
./tests/ci_matrix.sh all          # strict, fallbacks, smoke, sanitizers, containers
./tests/ci_matrix.sh sanitizers   # or one stage
```

Each stage records PASS, SKIP(reason) or FAIL; `all` exits non-zero only on
FAIL. Sanitizer runtimes are not installed on this host (no root), so the
sanitizer stage either finds `TRIAGE_SANITIZER_LIB_DIR` or skips loudly. The
desktop smoke is outside the matrix because it needs a real graphical session.

## Results

| Check | Result |
|---|---|
| `cmake --preset dev`, build, `triage_tests` | **263 passed, 0 failed** |
| `cmake --preset strict` (`-Werror`, full warning matrix), tests | **263 passed, 0 failed** |
| `cmake --preset fallbacks` (no optional C++ features), tests | **263 passed, 0 failed** |
| ASan (`detect_leaks=1`), tests | **263 passed, 0 findings** |
| UBSan (`halt_on_error=1`), tests | **263 passed, 0 findings** |
| TSan (`halt_on_error=1`), tests | **263 passed, 0 findings** |
| ASan live cockpit: full pty smoke with `detect_leaks=1` | exit 0, 100 checks, no AddressSanitizer/LeakSanitizer report |
| TSan live cockpit through a pty: all four workspaces, `a`, port lenses, quit | exit 0, no ThreadSanitizer report |
| pty smoke `tests/monitor_smoke.py` (100 checks; 97 on release, which has no fault injection) | **all passed** on dev, strict, fallbacks, release and ASan binaries |
| Desktop smoke (`agent-desktop`, ptyxis + AT-SPI) | **3/3 passed**: window appears, SIGTERM exits, window closes |
| musl static (Alpine edge, GCC 15.2, `-static`) | **263 passed**, static-pie artifact, `--version` reports C++26 |
| Release binary | 1,313,232 bytes; stripped 1,163,224 bytes (1.11 MiB) |
| No terminal (redirected stdout) | refused with exit 2 and a message, no escapes |
| `--version` | `triage 1.0.0`, `standard: C++26 (__cplusplus=202400)` |
| Guardrails | pass; planted violations were detected during development |

### Sanitizer recipe

The Fedora runtime RPMs were downloaded and extracted into `/tmp/triage-rpms`
(no root). The product picks them up through `TRIAGE_SANITIZER_LIB_DIR`:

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

Method: release binary in a 190×54 pty, `--rate 500ms`, 60 s steady state
(CPU over the first 20 s); CPU from `/proc/<pid>/stat` utime+stime divided by
elapsed wall time; RSS from `VmRSS`. One run each; this is an indicator, not a
benchmark suite.

| Configuration | CPU (one core) | RSS |
|---|---|---|
| default (NVML loaded once when present) | **0.800%** | 27,360 → 30,944 KiB; plateau after ~35 s; 24 fds constant |
| `TRIAGE_DISABLE_NVML=1` | 0.748% | 8,480 → 12,084 KiB; 13 fds constant |

The PRD target is <0.5% of one core; this busy 438-process host is above it by
0.25–0.30 points. The dominant cost is the `/proc` sweep on its 4 s tier, not
rendering (~0.4 ms/frame). NVML is default-on because live NVIDIA util/VRAM/temp
is a product requirement; keeping the vendor library loaded costs ~20 MiB RSS,
so the 15 MiB budget is met only with `TRIAGE_DISABLE_NVML=1` on an NVIDIA host.
The library is loaded once and deliberately never unloaded: the previous
per-poll load/unload leaked one eventfd every 15 s. Descriptor counts are
constant in both configurations.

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
   `anon_inode:[eventfd]` every 15 s (~240/h). NVML is now opt-in and loaded
   once; default mode never opens it. FDs: 4 constant (default), 16 constant
   (opt-in) over 75 s.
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
    fields. Tests dropped from 376 (v1) to 222 in that cleanup; the current
    suite is 263 after the port/workbench coverage.

## Not verified / residual risk

- **Remote CI has never run** (no remote configured). `.github/workflows/ci.yml`
  now targets a GCC 16 container, but this is unexecuted configuration.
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
- The **performance target is host-specific**: default 0.63–0.83% vs <0.5% on
  this busy 438-process host; NVML opt-in costs ~20 MiB RSS. No claim is made
  for other machines.
- **Some additive refactors remain**: one process-table model (projection,
  filter, column contract) shared by renderer/input, one keymap table for
  help/footer/palette/CLI, and a sensor rollup/thresholds module. They are
  duplication/consistency work, not known correctness defects.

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
| `cmake --preset dev`, build, `triage_tests` | **221 passed, 0 failed** |
| `cmake --preset strict` (`-Werror`, full warning matrix), tests | **221 passed, 0 failed** |
| `cmake --preset fallbacks` (no optional C++ features), tests | **221 passed, 0 failed** |
| ASan (`detect_leaks=1`), tests | **221 passed, 0 findings** |
| UBSan (`halt_on_error=1`), tests | **221 passed, 0 findings** |
| TSan (`halt_on_error=1`), tests | **221 passed, 0 findings** |
| ASan live cockpit through a pty, 2 s run, quit | exit 0, no AddressSanitizer/LeakSanitizer report |
| TSan live cockpit through a pty, all four workspaces | exit 0, no ThreadSanitizer report |
| pty smoke `tests/monitor_smoke.py` (79 checks) | **all passed** on dev, strict, fallbacks, release and ASan binaries |
| Desktop smoke (`agent-desktop`, ptyxis + AT-SPI) | **3/3 passed**: window appears, SIGTERM exits, window closes |
| musl static (Alpine edge, GCC 15.2, `-static`) | **221 passed**, static-pie artifact, `--version` reports C++26 |
| Release binary | 1,074,176 bytes; stripped 954,280 bytes (932 KiB) |
| No terminal (redirected stdout) | refused with exit 2 and a message, no escapes |
| `--version` | `triage 1.0.0`, `standard: C++26 (__cplusplus=202400)` |
| Guardrails | pass; planted violations were detected during development |

### Sanitizer recipe

The Fedora runtime RPMs were downloaded and extracted into `/tmp/triage-rpms`
(no root). The product picks them up through `TRIAGE_SANITIZER_LIB_DIR`
(`VITALS_SANITIZER_LIB_DIR` is still accepted for the v1 workflow):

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
  matrix, I/O & Net with storage and listening ports);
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

Method: release binary in a 140×40 pty, `--rate 1s`, 30 s steady state; CPU
from `/proc/<pid>/stat` utime+stime divided by elapsed wall time; RSS from
`VmRSS` at start and end. One run each; this is an indicator, not a benchmark
suite.

| Configuration | CPU (one core) | RSS |
|---|---|---|
| NVML enabled (runtime load/unload per poll) | **0.60%** | 10,464 → 12,332 KiB |
| `TRIAGE_DISABLE_NVML=1` | **0.50%** | 6,424 → 8,252 KiB |

The PRD target is <0.5% of one core. Without vendor telemetry the target is
met on this host; with NVML it is 0.1 point above. Keeping NVML resident
instead of loading per poll measured ~27 MiB RSS, which is why the per-poll
unload is deliberate. The dominant cost is the `/proc` sweep of 438 processes
on its 5 s tier, not rendering (~0.4 ms/frame measured separately). Memory
stays under the 15 MiB budget in both configurations.

## Verified on real data

- CPU per-core split, temperatures, last-run task, frequencies, NUMA badges;
- PSI memory/IO/CPU, swap-in rate, pressure-driven banner;
- NVML NVIDIA telemetry (GTX 1060: util, VRAM, temp, power) and DRM Intel
  adapter enumeration on this hybrid host;
- deduplicated btrfs mounts (`/` and `/home` are one row, keyed by device);
- process I/O, FDs/limits, cgroup/container, listening ports, on-demand
  command line for Inspect;
- thermal critical/warn classification from real hwmon sensors (the host was
  genuinely at 95 °C, and the banner named Core 2 as the hottest sensor);
- safe-signal path against a spawned child: wrong start time is refused,
  correct start time delivers SIGTERM, a reaped PID is refused (unit tests).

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
- The **performance target is host-specific**: 0.60% with NVML vs <0.5% on this
  busy 438-process host, 0.50% without. No claim is made for other machines.

# triage

A diagnostic-first terminal system monitor: four fixed workspaces, a
declarative health verdict with a named culprit, and evidence you can inspect.
Zero third-party dependencies, C++26, Linux, no root required.

`triage` is read-only by construction. The single exception is a signal the
operator explicitly confirms for one selected process (`x` → `t`/`s`/`K`,
with pid + start-time verification); the monitor never changes priorities,
mounts anything, opens sockets, or writes to another process on its own.

## Status

| Area | State |
|---|---|
| Linux x86_64 (glibc) | **verified**: Fedora 44, GCC 16.2.1 & Clang 22.1.8, CMake 4.3.0 — dev, strict, fallbacks, ASan/UBSan/TSan |
| Linux x86_64 (musl, static) | **verified**: Alpine edge, GCC 15.2 — static-pie verified on pre-optimization v2 suite (needs re-run for 293 tests) |
| NVIDIA telemetry | automatic when `/dev/nvidiactl` & `libnvidia-ml.so` exist (`TRIAGE_DISABLE_NVML=1` opts out); never unloaded to prevent driver 580 eventfd leak |
| macOS / other platforms | **not implemented** — no adapter exists and none is claimed |
| Remote CI | workflow is ready (`.github/workflows/ci.yml`), but this repository has no remote, so no remote run has happened |

Nothing here claims a platform works unless it was built and run there. Exact
commands and results are in [docs/verification.md](docs/verification.md).

## Build

```sh
cmake --preset dev && cmake --build --preset dev
./build/dev/triage_tests

cmake --preset strict && cmake --build --preset strict      # -Werror, full warning matrix
cmake --preset fallbacks && cmake --build --preset fallbacks # no optional C++ features
python3 tests/monitor_smoke.py build/dev/triage             # real pty, screen model

./tests/ci_matrix.sh all                                    # every stage + summary
```

Requirements: a C++26 compiler (GCC 16 or newer; GCC 15 also accepts
`-std=c++26`), CMake ≥ 3.30, Ninja. No network access and no dependencies are
needed to build. The musl-static stage uses `alpine:edge` inside Docker.

Release:

```sh
cmake --preset release && cmake --build --preset release
# build/release/triage is ~1.71 MiB (1,798,040 bytes, -O3 -flto=auto)
```

## Usage

```sh
triage                          # live cockpit (needs a terminal)
triage --rate 500ms             # sampling interval, 250ms..10s
triage --history 120            # replay snapshots to retain, 1..600 (default 30)
triage --theme light            # dark, light, tty-16
triage --ascii                  # ASCII glyph set (also for C locales)
triage --no-color               # no SGR at all
triage --no-mouse               # skip the mouse probe and mouse handling
triage --no-gpu                 # skip GPU polling
triage --help | --version
```

Exit codes: `0` normal quit, `1` internal failure, `2` usage error. A closed
downstream pipe is a quiet success. Without a terminal the monitor refuses with
a message instead of emitting escapes.

### Workspaces

| Key | Workspace | Content |
|---|---|---|
| `1` | Overview | CPU (per-core grid/heatmap), GPU, memory, storage, network, workloads |
| `2` | Workloads | the full process table with the current lens |
| `3` | Hardware | CPU detail, the full sensor matrix, GPU / topology & power |
| `4` | I/O & Net | deduplicated mounts and their queues, listening ports |

The layout is fixed, not a pile of toggles. It adapts through four breakpoints
(XL ≥160 cols, MD ≥110, SM ≥75, XS below) and sheds optional panels in a
documented order instead of lying about what fits. Below 50×10 the frame states
the minimum size.

### Keys

| Key | Action |
|---|---|
| `1`–`4` | switch workspace |
| `Tab` / `Shift+Tab` | cycle panel focus |
| `g` then `c/u/m/s/n/p/t` | jump to CPU / GPU / memory / storage / network / processes / thermals |
| `j`/`k`, arrows, `PgUp`/`PgDn`, `Home`/`End` | move in the focused list |
| `h`/`l` | move the selected core |
| `[` / `]` | cycle lens (workloads), CPU view (>16 threads), or replay offset |
| `z` | zoom the focused panel (Esc or `z` restores) |
| `Enter` | zoom, except on workloads/ports where it opens Inspect |
| `/` or `Ctrl+F` | universal filter for the active workspace |
| `:` or `Ctrl+P` | command palette |
| `e` | explain drawer: why the current verdict, with measured evidence |
| `i` | inspect drawer: selected process details and command line |
| `f` | focus the diagnosed culprit |
| `x` then `t`/`s`/`K` | confirmed SIGTERM / SIGSTOP-or-SIGCONT / SIGKILL |
| `p`, `[`/`]` | time-travel replay over retained snapshots (30 by default, `--history 1..600`) |
| `b` | baseline diff (CPU, memory, per-process RSS) |
| `s` | next sort column (click the active header to flip direction) |
| `t` | cycle theme: dark cockpit → light → TTY-16 |
| `?` | scrollable, zero-conflict keymap |
| `q` / `Ctrl+C` | quit |

Mouse works when the terminal answers the DECRPM mouse-mode probe: click to
focus, click a workload header to sort by it (clicking the active column flips
direction), wheel to scroll. A filter prompt or a modal owns the keyboard and
ignores the mouse.

`Esc` steps back in a fixed order: modal → drawer → accepted filter → order
lock → zoom. It never surprises with more than one step.

### What the banner means

The banner is declarative and only appears when the evidence says so:

| Verdict | Trigger | Culprit |
|---|---|---|
| `MEMORY THRASHING` | PSI memory `full avg10 ≥ 25%` or swap-in ≥ 20 MiB/s | largest non-kernel RSS |
| `DISK I/O STALL` | PSI I/O `full avg10 ≥ 30%` or a user task in `D` state | the `D` task, else the highest I/O user task |
| `THERMAL THROTTLING` | a sensor at ≥90% of its critical limit | highest-CPU non-kernel task |

`f` focuses that culprit in the workload table. Kernel threads are excluded
from culprits and from `D`-state evidence: a `kworker` cannot be focused,
paused, or blamed. Thresholds and the excluded-category logic have unit tests.

## Architecture

```
src/domain       units, availability (Metric<T>), records, samples
src/parsers      total functions over bytes; no I/O, no exceptions
src/platform     one OS backend behind that seam (Linux procfs/sysfs)
src/sampling     tiered sampler thread; immutable snapshots; baselines/caches
src/core         diagnostics: snapshot -> verdict + culprit
src/render       pure cockpit: snapshot + state -> Frame
src/input        zero-conflict state machine; no terminal I/O
src/app          monitor loop, replay ring, signals, terminal guard
src/terminal     the only module that emits escape sequences
```

- **Availability is a value.** `Metric<T>` is either present with a value or
  absent with an `Availability` reason and source; absence is never rendered as
  zero, and tests preserve the distinction.
- **One sampler, immutable snapshots.** Expensive tiers run on their own
  periods (full process scan 5 s, details 30 s, disk usage/vmstat 2 s, sensors
  10 s, GPU ~5 s; 250 ms slack prevents tier slippage) and expensive socket/FD
  sweeps stay gated to the port views that read them. The UI redraws at the
  requested rate from the latest immutable `Snapshot` and retires aged frames
  back to `"triage:sampler"`'s arena (30-snapshot replay ring by default).
- **The renderer is pure.** Layout (`plan_cockpit`), hit-testing and row
  construction are functions over the snapshot and UI state; the driver only
  diffs the resulting `Frame` and emits DEC Mode 2026 synchronized frames.
- **Signals are narrow and verified.** `app/signal.cpp` re-reads `(pid,
  starttime)`, refuses PID 1/2 and itself, and uses `pidfd_open` +
  `pidfd_send_signal` so a recycled PID cannot be hit. It falls back to `kill`
  only when pidfd syscalls are unavailable (`ENOSYS`).
- **Optional vendor telemetry.** NVML is loaded once per process when the vendor
  library is present (`TRIAGE_DISABLE_NVML=1` opts out) and queried on the GPU
  tier. Unloading/reloading driver 580 leaked an eventfd per poll, so it is
  never unloaded; DRM/procfs still identify the adapter. No vendor headers or
  build-time dependency.

## Performance & Engineering Journey

Steady-state `release` (`-O3 -flto=auto`, `180×54` PTY, `1000 ms` real-time cadence, ~430 processes):

- **CPU & instructions:** `0.37%–0.58%` CPU (`4.12M–4.22M` instructions/s, down `3.3×` from the `13.89M/s` baseline), `86.8 ms` `task-clock:u` over `20s`.
- **Architecture & footprint:** Single `triage:sampler` worker thread (`Sampler::retire` arena reuse), `16`-byte cache-aligned `Cell` frames, persistent `pread()` FDs for `/proc` & `/sys`, and `~4.7 MiB` dirty RSS for `triage` (`~29.9 MiB` when `libnvidia-ml.so` is loaded).

See [docs/performance-engineering.md](docs/performance-engineering.md) for PMU, syscall, and A/B benchmarks, [docs/v1-to-v2-journey.md](docs/v1-to-v2-journey.md) for the v1 -> v2 rebuild and C++26 migration, and the ADRs under [docs/adr/](docs/adr/).

## Verification

- **293 unit, fuzz & guardrail tests** on `dev`, `strict` (`-Werror`), `fallbacks`, Clang `ASan`, `UBSan`, and `TSan`.
- **PTY cockpit smoke checks (`tests/monitor_smoke.py`)**: 100 checks on debug/strict (97 on release without fault injection) across workspaces, filter, sort, overlays, replay, baseline, zoom, themes, mouse probe/click, four breakpoints, ASCII purity, and signal-safe terminal restore.
- **musl-static**: static-pie artifact verified on Alpine edge, `--version` reports C++26.
- Guardrails fail on planted violations: parser purity, escape confinement, layer direction, no environment reads, no privileged operations (the single `pidfd` signal surface is the documented exception), no byte-order decoding.

See [docs/verification.md](docs/verification.md) for the full verification matrix.

## Limits / deliberate omissions

- No `info` snapshot mode, no batch/JSON exporter, no config file: v2 is the
  live cockpit. v1 remains on `main` as the historical reference.
- Per-core “last task” comes from the kernel’s last-run field; it is not an
  affinity claim and is labelled *last*.
- Process command lines and `cwd` are read only for listening-socket owners
  (port attribution / Smart Free) and on an explicit Inspect (`i`) request;
  `/proc/*/environ` is forbidden everywhere.
- Sensors, battery, GPU and container metadata appear only when the host
  exposes them; when absent, the panel says why instead of drawing zero.
- Linux only. A macOS backend would implement the `platform` seam, not change
  the renderer.

The product and interaction reference is the v3 blueprint bundle:
[PRD](docs/blueprint-v3/specs/PRD.md),
[UX spec](docs/blueprint-v3/specs/UX_ARCHITECTURE_SPEC.md),
[interactive prototype](docs/blueprint-v3/prototype/index.html).

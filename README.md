<div align="center">

![triage banner](docs/media/banner.png)

# triage

**Diagnostic-first Linux terminal system monitor in modern C++26, with zero third-party dependencies.**

[![Release](https://img.shields.io/badge/release-v1.0.0-6aa2e8?style=flat-square)](https://github.com/0xTanzim/triage/releases/tag/v1.0.0)
[![C++26](https://img.shields.io/badge/standard-C%2B%2B26-blue?style=flat-square)](docs/adr/0002-language-cpp26-not-rust.md)
[![Platform](https://img.shields.io/badge/platform-Linux%20x86__64-5bb98c?style=flat-square)](docs/verification.md)
[![Dependencies](https://img.shields.io/badge/dependencies-zero-dde4ee?style=flat-square)](CONTRIBUTING.md)
[![CI](https://github.com/0xTanzim/triage/actions/workflows/ci.yml/badge.svg)](https://github.com/0xTanzim/triage/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-e2a94b?style=flat-square)](LICENSE)

<br>

![triage live cockpit demo](docs/media/triage-demo.gif)

</div>

---

Most terminal monitors dump live gauges and leave you hunting for what actually broke. `triage` puts deterministic health verdicts and culprit attribution ahead of raw charts: it watches kernel PSI pressure, swap-in rates, `D`-state tasks, and `hwmon` thermal headroom, identifies the offending process, maps listening dev ports back to their working directories, and refuses to render missing sensors as zero.

## Why `triage`?

- **Verdicts with inspectable evidence:** When the machine degrades, the top banner flags `MEMORY THRASHING`, `DISK I/O STALL`, or `THERMAL THROTTLING`, names the non-kernel culprit, and opens a full evidence trail on `e` (Explain) or `f` (Focus culprit).
- **Availability is a first-class type (`Metric<T>`):** Missing `RAPL` power rails, unprivileged `fd` counts, or unavailable GPU engines remain explicitly absent (`perm denied` or `—`), never silently zeroed out.
- **Developer Ports Workbench & `pidfd` Smart Free:** Inspects listening sockets (`Dev`, `Exposed`, `All`, `Conns`, `Ifaces`), resolves `cmdline` and `cwd` *only* for socket owners and explicit Inspect requests, and pins process signals (`x` -> `t`/`s`/`K`) via `pidfd_open` + `(pid, starttime)` verification to defeat PID reuse. `/proc/*/environ` is banned everywhere.
- **Built from standard library + POSIX only:** Zero external libraries (even for tests). Optional NVIDIA telemetry loads `libnvidia-ml.so` once at runtime when present (`TRIAGE_DISABLE_NVML=1` opts out) without build-time vendor headers.

---

## Visual Tour

| Overview (`[1]`) | Explain Evidence (`e`) |
|---|---|
| ![Overview workspace](docs/media/overview.png) | ![Explain drawer](docs/media/explain.png) |
| **Workloads (`[2]`)** | **Hardware & Full Sensor Matrix (`[3]`)** |
| ![Workloads workspace](docs/media/workloads.png) | ![Hardware workspace](docs/media/hardware.png) |

<details>
<summary><b>[4] I/O &amp; Net — Storage Block Tree, Active Disk Culprits &amp; Ports Workbench</b></summary>
<br>

![I/O and Ports workspace](docs/media/ports.png)

</details>

---

## Quick Start

### Requirements

- Linux (`x86_64` and `aarch64`; kernel interfaces: `/proc`, `/sys`, `termios`, `signalfd`, `eventfd`, `pidfd`)
- A C++26 compiler (`GCC 15+` or `Clang 22+`), `CMake >= 3.30`, `Ninja`
- No root privileges and no external libraries

### Install (`Linux x86_64` / `aarch64`)

Install the latest release binary into `~/.local/bin` with SHA-256 verification:

```sh
curl -fsSL https://0xtanzim.dev/triage/install.sh | sh
# or directly from GitHub:
curl -fsSL https://raw.githubusercontent.com/0xTanzim/triage/main/install.sh | sh
```

The installer detects `x86_64` or `aarch64`, verifies `SHA256SUMS`, defaults to the universal static `musl` binary (zero runtime library dependencies across Linux distributions), and automatically tries the `glibc` build on NVIDIA hosts with compatible `libstdc++` (falling back to `musl` if incompatible, or pass `-- --gnu` / `-- --musl`). Inspect [install.sh](install.sh) or pass `-- --dry-run` before running.

### Build from source

```sh
git clone https://github.com/0xTanzim/triage.git
cd triage

cmake --preset release && cmake --build --preset release
./build/release/triage
```

For development builds and the full 326-test suite:

```sh
cmake --preset dev && cmake --build --preset dev
./build/dev/triage_tests
python3 tests/monitor_smoke.py build/dev/triage
```

### CLI Options

```sh
triage                          # launch live cockpit (requires a TTY)
triage --rate 500ms             # sampling interval: 250ms..10s (default 1000ms)
triage --history 120            # retained replay snapshots: 1..600 (default 30)
triage --theme light            # themes: dark, light, tty-16
triage --ascii                  # ASCII-only glyphs (for C / minimal locales)
triage --no-color               # disable SGR color escapes
triage --no-mouse               # skip mouse probe and mouse input
triage --no-gpu                 # disable GPU polling
triage --help | --version       # pass --json for machine-readable output
```

Exit codes: `0` normal exit, `1` runtime failure, `2` usage/CLI refusal. Running without a TTY refuses cleanly with a message instead of emitting escape sequences.

---

## Workspaces & Keybindings

| Key | Action |
|---|---|
| `1`–`4` | Switch workspace (`Overview`, `Workloads`, `Hardware`, `I/O & Net`) |
| `Tab` / `Shift+Tab` | Cycle panel focus |
| `g` then `c/u/m/s/n/p/t` | Jump directly to CPU / GPU / Memory / Storage / Network / Processes / Thermals |
| `j`/`k`, arrows, `PgUp`/`PgDn` | Scroll rows in the focused panel |
| `h`/`l` | Select individual CPU core |
| `[` / `]` | Cycle workload lenses (`Apps`, `Services`, `Containers`, `Ports`, `Tree`), CPU view, or replay offset |
| `/` or `Ctrl+F` | Filter active workspace |
| `:` or `Ctrl+P` | Command palette |
| `e` / `i` / `f` | Explain verdict / Inspect process / Focus diagnosed culprit |
| `x` then `t` / `s` / `K` | Confirmed `SIGTERM` / `SIGSTOP`-`SIGCONT` / `SIGKILL` (`pidfd`-verified) |
| `p` / `b` / `z` / `t` | Pause & replay / Baseline memory diff / Zoom panel / Cycle theme (`dark` -> `light` -> `tty-16`) |
| `?` / `q` / `Esc` | Help overlay / Quit / Step back (`modal -> drawer -> filter -> order lock -> zoom`) |

Mouse support activates automatically when the terminal replies to the DECRPM probe: click to focus, click workload column headers to sort or flip direction, and scroll with the wheel.

---

## Diagnostic Rules

The verdict banner activates only when real kernel metrics cross documented thresholds:

| Verdict | Trigger | Culprit Selection |
|---|---|---|
| `MEMORY THRASHING` | PSI memory `full avg10 >= 25%` or swap-in `>= 20 MiB/s` | Largest non-kernel RSS |
| `DISK I/O STALL` | PSI I/O `full avg10 >= 30%` or user task in `D` state | Uninterruptible (`D`) task, else highest disk I/O task |
| `THERMAL THROTTLING` | Any exposed sensor `>= 90%` of its critical threshold | Highest-CPU non-kernel task |

Kernel threads (`kworker`, etc.) are never blamed, focused, or targeted by signals.

---

## Performance toolkit (agents / local)

```sh
./scripts/perf/install_toolkit.sh
./scripts/perf/doctor.sh
cmake --preset release && cmake --build --preset release
./scripts/perf/measure.sh stat --bin build/release/triage --seconds 10
```

Full tool map (perf, BPF, heaptrack, dual A/B, sanitizers): [docs/perf-toolkit.md](docs/perf-toolkit.md).

## Performance & Architecture

Measured on a live Fedora 44 workstation (~430 processes, Core i5-8300H 4C/8T, `180x54` PTY, default `1000 ms` cadence, release `-O3 -flto=auto`):

- **CPU & instructions:** `0.37%–0.58%` CPU (`4.12M–4.22M` instructions/sec, down `~3.3x` from the early `13.89M/s` v2 baseline).
- **Architecture:** Single `"triage:sampler"` background thread (`Sampler::retire()` frees expired snapshots on the allocating arena), persistent `::pread()` file descriptors for fixed `/proc` & `/sys` seqfiles, socket-aware FD sweeps, and `16`-byte cache-aligned `Cell` frame buffers (`4` cells per 64B cache line).
- **Footprint:** `~4.7 MiB` dirty RSS for `triage` itself (`~1.91 MiB` release binary). On NVIDIA systems, keeping `libnvidia-ml.so` mapped once prevents NVIDIA driver 580's per-poll eventfd leak and brings total RSS to `~29.9 MiB` (`TRIAGE_DISABLE_NVML=1` keeps total RSS under `15 MiB`). Replay history is byte-budgeted at `96 MiB`: on very large process counts a large `--history` retains fewer snapshots instead of growing memory without bound.

The codebase is organized as a strict 9-layer include DAG verified by automated tests:

```text
0  compat, domain   Feature detection, Metric<T>, Availability, strong units
1  parsers          Total byte-slice parsers over /proc & /sys (zero I/O, zero throws)
2  platform         Linux procfs/sysfs/fd/NVML adapters
3  sampling         "triage:sampler" thread, tiered collection, immutable Snapshot
4  core             Pure Snapshot -> health Diagnosis & culprit rules
5  render           Pure Snapshot + State -> 16B Cell Frame (no clock, no I/O)
6  terminal         Capabilities, TerminalGuard, ANSI diffing (sole escape layer)
7  input            Modal/drawer/filter finite state machine & mouse hit-testing
8  app, cli         signalfd/eventfd poll loop, replay ring, pidfd signals, CLI
```

Deep dives:
- [Performance & Systems Engineering Case Study](docs/performance-engineering.md) — `perf stat`, `strace`, `SIGPROF`, `smaps`, and A/B benchmarks
- [From `v1` to `v2`: Architectural Evolution](docs/v1-to-v2-journey.md) — C++26 modernization and module boundary design
- [Architecture Decision Records (`docs/adr/`)](docs/adr/) — TUI engine, C++26 vs Rust, `pidfd` safety, 9-layer DAG, and memory layout
- [Verification Matrix](docs/verification.md) — 326 unit/fuzz/guardrail tests across `dev`, `strict` (`-Werror`), `fallbacks`, `ASan`/`UBSan`/`TSan`, and 100 PTY screen-model checks (97 on the release binary)

---

## Contributing, Security & License

- Contributions are guarded mechanically by `tests/test_guardrails.cpp` and `./tests/ci_matrix.sh`. Read [CONTRIBUTING.md](CONTRIBUTING.md) before opening a PR.
- Security guarantees and vulnerability reporting live in [SECURITY.md](SECURITY.md).
- Release history lives in [CHANGELOG.md](CHANGELOG.md).

Built by **Tanzim Hossain** ([@0xTanzim](https://github.com/0xTanzim) · [0xtanzim.dev](https://0xtanzim.dev)) · Licensed under the [MIT License](LICENSE).

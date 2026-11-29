# vitals

A cross-platform system information and monitoring tool. One binary, no
third-party dependencies, and a hard rule: **a value is either measured or
reported as unavailable — never faked as zero.**

```
vitals info      # point-in-time report (human, --plain, --json)
vitals monitor   # live read-only dashboard
```

## Status

| Area | State |
|---|---|
| Linux x86_64 (glibc) | **verified**: host (Fedora 44) and Ubuntu 24.04 container |
| Linux musl static | **verified**: Alpine 3.22 container, statically linked, tests pass (`tests/musl_static_smoke.sh`) |
| Linux aarch64 | **blocked**: no arm64 binfmt handler and no root to add one; exact evidence in `docs/verification.md` |
| macOS (arm64/x86_64) | **not implemented** — adapters are a planned next step; no host or runner to verify |
| Continuous integration | workflow runs the verification matrix stages through `tests/ci_matrix.sh`; no remote exists yet, so no remote run — the matrix is verified locally |
| Sanitizers (ASan/UBSan/TSan) | **run and clean** (local runtime libraries, see `docs/verification.md`) |

Nothing in this repository claims a platform works unless it was built and run
there. macOS support is explicitly absent rather than unverified code.

## Build

```sh
./tests/ci_matrix.sh all  # the whole verification matrix in one command
python3 tests/monitor_smoke.py build/dev/vitals   # pty: real escape stream

# or any piece directly:
cmake --preset dev        # Debug + tests
cmake --build --preset dev
./build/dev/vitals_tests  # 376 tests
./build/dev/vitals info
```

The matrix stages — strict, fallbacks, smoke, sanitizers, containers — are the
same stages CI runs (`.github/workflows/ci.yml` calls the same script); a stage
whose toolchain piece is missing skips with a printed reason, never silently.
The desktop smoke needs a real desktop session, so it stays outside the matrix:
`./tests/desktop_smoke.sh build/release/vitals`.

Release:

```sh
cmake --preset release
cmake --build --preset release
strip build/release/vitals   # ~728 KiB stripped
```

Requirements: a C++23 compiler (GCC 16.2 verified), CMake ≥ 3.28, Ninja.
No network access and no dependencies are needed to build.

## Usage

```sh
vitals info                        # readable report, coloured on a TTY
vitals info --plain                # no escape sequences, aligned text
vitals info --json                 # versioned document for scripts
vitals info --only cpu,memory      # section filter, same identifiers in every format
vitals info --explain              # why a value is unavailable, and which source was tried
vitals monitor                     # live dashboard
vitals monitor --interval 500ms    # 250 ms .. 10 s
vitals monitor --theme high-contrast
vitals monitor --only cpu,network  # show only these panels (info identifiers)
vitals monitor --preset net        # a [preset net] block from the config file
vitals monitor --batch --count 60  # no terminal: one plain sample per interval
vitals monitor --batch --json      # one JSON document per line, for pipelines
```

Exit codes: `0` success, `1` internal failure, `2` usage error, `3` no data at
all. A closed output pipe is treated as success and produces no diagnostic.

### Dashboard keys

| Key | Action |
|---|---|
| `q` | quit |
| `p` | pause display (sampling continues) |
| `/` | filter processes by name, user or PID |
| `s` | next sort column (CPU %, memory, PID, user, command, state, threads) |
| `r` | reverse the sort direction |
| `z` | zoom the focused panel across the interior (`z` or Esc restores; `1`–`5` move the zoom) |
| `e` | explain this snapshot's availability: current/absent/down per section with the reason and source, tier ages, and the partial gaps |
| `j` / `k`, `d` / `u`, `g` / `G` | scroll one row, one page, or to the ends of the active list |
| `Enter` | inspect every core when the CPU panel is focused; closes the core detail |
| `1`–`5` | focus a panel |
| `?` | help (scrollable; one row per action, grouped by mode) |
| mouse | click a panel to focus, click a process header to sort by that column, wheel over the process list to scroll (only when the terminal answers the probe) |

The header shows host, OS, load, uptime and the active interval. The process
panel names the age of its value (`447 procs 5s`) because the full `/proc`
scan runs on a slower tier than the redraw — and the SENSORS card states its
own tier age the same way. A scan that hit the process cap says so
(`447 procs (+12 dropped)`). Panels that do not fit give way in a documented
order: the context strips first, then disk and network collapse to one-line
summaries, then the process table, and only then may the CPU leave its
per-core view. The CPU keeps numeric cells, shrinks to one glyph per core, and
only when even the heat strip cannot fit does its summary state the hidden
count — once, not repeated in the title — and name the key that opens the
per-core detail. Anything dropped is named in the footer
(`[+2 hidden: processes disk]`) — never silently. The help, explain and
per-core detail views replace the panels completely (the header and footer
stay), so no dashboard text or border shows through the overlay.

On terminals wider than 110 columns the gauge column grows with the window
(up to 100 cells) instead of staying at its minimum, every card keeps only
the rows its data needs, and surplus height is left blank rather than drawn
as a stretched empty box. `z` zooms the focused panel across the whole
interior — filter, sort, scrolling and pause keep working on it, the footer
names the restore key, and nothing is reported as "hidden" while zoomed
because nothing was dropped for height. `--only` (or the config `only` key)
limits the dashboard to named panels using the same identifiers as
`info --only`, minus `system`, which is the always-present header. `e` opens
an explain overlay — the dashboard face of `info --explain`: every section
stated as current, absent (with the same reason vocabulary and the source
attempted) or down since a timestamp, the slow tier ages, the sampling
window, and the partial gaps (mounts and interfaces without a rate window,
unreadable or out-of-cpuset cores, the frequency source, dropped scans).
While paused it explains the frozen snapshot. Filter
mode shows a prompt in the footer
(`filter: text_ · Enter apply · Esc cancel`) so the mode and its exit are
always visible, and an accepted filter is named on the process panel until
it is cleared.

### Configuration file

`monitor` reads `~/.config/vitals/config` (`$XDG_CONFIG_HOME` first, or a
path given with `--config`) with four keys — `theme`, `interval`, `mouse`
(`on`/`off`) and `only` — plus named preset blocks:

```ini
theme = light
interval = 500ms
only = cpu, network

[preset net]
only = network, processes
theme = default
```

Precedence is fixed: built-in defaults, then the config file's base keys,
then the selected preset (`vitals monitor --preset net`), then command-line
flags — each later source overrides only the options it sets. An invalid
file is a usage error naming the file and line; a missing default file is
silently defaults. `info` never reads a config file, and vitals never writes
one — persistence is a text editor.

Data the sampler already measures gets a surface: a GPU card lists each
adapter (model when the PCI database knows it, device id otherwise), an
environment strip names containers, VMs, WSL and cgroup memory/CPU limits —
bare metal with no limits renders nothing at all. Disk rows carry read/write
throughput when the rate window exists, network rows surface non-zero error
counters as text and IPv6 at wide widths, and the battery row shows the time
remaining when the source reports one. Absent values render nothing, never
zero.

The CPU panel adapts to the machine instead of assuming eight cores: numeric
cells carry the real `cpuN` label while every core fits, a one-glyph-per-core
heat strip grouped by socket or NUMA node takes over on larger hosts, and a
summary with the busiest cores and an explicit `shown/total` count is the last
resort. The title badge always states the core count, and `Enter` opens a
scrollable table of every core with package, core, usage, frequency and cpuset
membership. Process CPU values stay per-core (as in top/htop) but their colour
is the process's share of the whole machine, so 400 % on a 128-thread host is
not painted as an emergency.

The dashboard is strictly read-only: it never signals, reniced, mounts, or
opens a network connection.

## Honest behaviour

- **No fake zeros.** Every metric carries either a value or a reason
  (`not exposed`, `permission denied`, `needs root`, `parse failure`,
  `unavailable now`) plus the source path that was attempted. `--explain`
  prints both.
- **Rates require two samples.** `vitals info` reads each source once per
  invocation, so instantaneous rates (CPU %, disk and network throughput,
  per-process CPU) are reported as unavailable there. `vitals monitor`
  computes them from two samples and reports the sampling window.
- **Privacy.** Process command lines and environments are never read; they
  routinely contain credentials.
- **Untrusted text.** Process names and mount paths are sanitised before
  rendering and escaped in JSON, so a hostile process name cannot move the
  cursor or inject JSON.
- **Read-only.** World-readable interfaces only; no root, no setuid.

## Performance (measured)

`vitals monitor --interval 1s`, release build on Fedora 44 / i5-8300H, measured
from `/proc/<pid>/{stat,status}`:

| Run | CPU | Peak RSS |
|---|---|---|
| 5 minutes, pty 120×40 | **0.52 %** of one core | 6.2 MiB |
| 90 seconds, real ptyxis window (Wayland) | 0.63 % | 6.7 MiB |

Both targets are met (< 1 % CPU, < 50 MiB). This came from sampling tiers (the
proc scan every 5 s, `hwmon` on its own 10–60 s period feeding the SENSORS
card, static tables cached), an eventfd from the sampler instead of a 60 ms UI
poll, and a single-read proc helper. Each value that is intentionally older
than the tick carries its age in the UI. Method: ticks from `/proc/<pid>/stat`
fields 14+15, `CLK_TCK` from `sysconf`.

## Layout

```
src/domain/      strong unit types, Metric<T>, Result<T>, formatting, text width
src/parsers/     pure parsers over bytes (no I/O, no exceptions)
src/platform/    file descriptors, procfs access, decorators, Linux sources
src/sampling/    snapshot composition, rates, tiers, sampler
src/render/      frame grid, composite layout, themes
src/terminal/    capability detection, diffing driver, terminal guard, escapes
src/cli/         argument parsing, info rendering, JSON
src/app/         bindings table, interaction state machine, history, event loop
tests/           unit, fixture, fuzz, guardrail, process-level tests
```

`docs/json-schema.md` documents the machine-readable contract. Architecture
decisions are recorded in `docs/adr/` (see `0001-tui-technology.md` for why the
terminal backend and renderer are in-house).

## Tests

376 tests, including:

- pure-parser fixtures (real captures plus hostile synthetic cases), including
  `/proc/cpuinfo` two-socket, sparse-core and missing-topology captures
- a deterministic fuzz harness (100k inputs per parser when `VT_FUZZ_ITERS=100000`)
- golden text frames for layout and truncation, including bar/value agreement
  (a nonzero value never renders an empty bar)
- a synthetic many-core matrix (8, 16, 64, 128 and 256 cores at 80×24, 120×40,
  240×60 and 318×80) plus CPU mode, coverage, heat-glyph, cpuset and detail-view
  assertions; no test reads `/proc` to build a scale fixture
- data-surface tests for the cards the sampler already feeds: GPU adapters
  (model, device-id fallback, overflow count, hostile strings), environment
  markers and limits (with byte-identical CPU output when a cgroup limit
  exists), disk throughput width degradation, network error counters and IPv6,
  battery time, sensor-tier age and dropped-process badges
- shell tests: the config grammar and resolver (line-numbered errors, preset
  lookup, the full precedence chain against temp files), batch output proven
  byte-identical to `info --plain`, and plan tiling under zoom and panel
  selection
- process-level exit-code and closed-pipe tests against the real binary
- a strict JSON contract test that parses the whole document (all sections,
  absent sections, hostile strings)
- portability tests with injected page sizes and clock-tick rates
- mechanical guardrails that fail on a planted violation: parser purity, escape
  sequences confined to `terminal/`, read-only enforcement, no
  `cmdline`/`environ`, no manual byte-order decoding
- a pty-driven dashboard smoke test (`tests/monitor_smoke.py`, 117 checks) that
  replays the byte stream into a screen model and asserts rendering, header,
  pause with timestamp, filter, sorting, help, focus, mouse, resize, the
  hidden-panel marker, overlay replacement (no panel text through
  help/explain/detail), every core represented at 80 columns, the sensor card
  having no blank interior row, ASCII glyph fallback, the per-core detail
  overlay (open, scroll to the last core, close), quit and signal-time
  terminal restoration
- a real-desktop smoke test (`tests/desktop_smoke.sh`) that launches the app in
  a ptyxis window through `agent-desktop` and checks its lifecycle

## Troubleshooting unavailable values

| Reason | Meaning | What to do |
|---|---|---|
| `not exposed` | the platform has no interface for this metric | nothing; it is genuinely absent (common on macOS and in containers) |
| `needs root` | readable only with elevated privileges | the tool stays unprivileged by design; do not run it as root just for this |
| `permission denied` | the source exists but the process cannot read it | check `/proc` mount options (`hidepid`) or container restrictions |
| `unavailable now` | a transient failure or a missed deadline | retry; a hung NFS mount is the usual cause |
| `unreadable source` | the interface exists but its contents did not parse | the kernel or OS version is outside the documented shape; report it with `--explain` output |

`sensors` and `gpu` are routinely absent on servers and virtual machines. They
are omitted rather than shown as zero.

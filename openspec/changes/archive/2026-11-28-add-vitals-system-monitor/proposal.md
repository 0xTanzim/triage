# Proposal

## Why

People who run Linux and macOS need one trustworthy answer to "what is this machine, and what is it doing right now?" Today the choice is bad: `free`/`vmstat`/`iostat` are scriptable but unreadable; `btop`-class dashboards are attractive but pull in a large dependency tree, are awkward on exotic distros and ARM boards, and are unreliable over SSH or in a 80×24 tmux pane. `vitals` closes that gap with a single dependency-free binary that reports only facts it could actually read, on every platform and architecture the user runs.

## What Changes

- Introduce a new C++ project `vitals` that builds one self-contained binary with two subcommands.
- `vitals info` — a point-in-time snapshot of host, OS, CPU, memory, swap, disks, network, GPU, sensors and processes, in human, `--plain`, or `--json` form.
- `vitals monitor` — a live, full-screen dashboard over the same data: keyboard navigation plus optional mouse, strictly read-only, no process signals or system mutation.
- Cross-platform collection for Linux (procfs/sysfs) and macOS (sysctl/IOKit), on x86_64 and aarch64, glibc and musl.
- A capability model in which every metric is optional: absent data is shown as `—` with an inspectable reason, never as a fabricated zero.
- A terminal presentation layer that detects colour depth, Unicode support, mouse support and window size, and degrades cleanly from truecolor ultrawide down to 80×24 no-colour SSH.
- Modern C++ used deliberately rather than decoratively: strong unit types, `std::expected` for failure, ranges and generators for traversal, concepts for source contracts, `std::mdspan` for the frame grid, `std::jthread` for cancellable sampling — each adopted only where the toolchain proves support, with a documented fallback otherwise.
- An explicit edge-case contract: counter resets, suspend gaps, CPU hotplug, PID reuse, container/cgroup variants, hung mounts, hostile process names, broken pipes, degenerate terminal sizes and page-size differences each have a defined behaviour and a test.
- A CMake build, an automated test suite, and a CI matrix covering the platforms that cannot be exercised locally, with warnings treated as errors.
- **BREAKING**: none — this is a new, previously empty project.

## Capabilities

### New Capabilities

- `system-snapshot`: collecting and reporting one point-in-time description of the machine — system identity, CPU, memory, swap, disks, network, GPU, sensors and process summary — in human, plain and JSON forms.
- `live-monitoring`: continuous sampling and an interactive full-screen dashboard, including panel layout, refresh cadence, keyboard/mouse interaction, and read-only guarantees.
- `platform-support`: the OS/architecture abstraction, the availability model for metrics the host does not expose, and the declared supported target matrix with its degradation behaviour.
- `terminal-presentation`: terminal capability detection (colour, Unicode, mouse, dimensions), layout reflow, theming, and the fallback rules used by both `info` and `monitor`.
- `cli-contract`: the command surface — subcommands, flags, output-format selection, exit codes, and non-TTY behaviour — that scripts and humans depend on.

### Modified Capabilities

None. No existing specs exist in this project.

## Impact

- **New code**: `CMakeLists.txt`, `src/{cli,domain,collectors,sampling,render}/`, `tests/`, `.github/workflows/ci.yml`, `README.md`, `docs/`.
- **Dependencies**: none at runtime or build time beyond a C++23-capable compiler and CMake; no vendored tree, no network access during build.
- **Language level**: C++23 floor with C++26 library and feature use behind per-feature detection macros, each with a documented fallback. C++27 is not a published standard and is not targeted. Modules, `std::simd`, `std::execution` and `std::pmr` are deliberately not used; `design.md` records why for each.
- **Privileges and side effects**: no root, no setuid, no network, no telemetry, no writes outside the process's own stdout/stderr. Only world-readable kernel and system interfaces are read. Process command lines and environments are never read, because they routinely contain secrets.
- **Verification limits**: the development machine is Fedora 44 on x86_64 with GCC 16.2 and no Clang. macOS and aarch64 behaviour cannot be executed locally; they are covered by CI and must be reported as CI-verified rather than locally verified.

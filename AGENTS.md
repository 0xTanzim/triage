# AGENTS.md — triage

Project-specific instructions. The global engineering constitution still applies;
this file adds the facts and workflow rules an agent needs before changing this
repository.

## What this is

`triage` is a zero-dependency C++26 terminal system monitor: one full-screen
cockpit, no subcommands. It is Linux-only today, read-only by construction, and
runs without root. Availability is a first-class value (`Metric<T>`): an absent
measurement is never rendered as zero.

The only mutating action is a signal the operator explicitly confirms for one
selected process (`x` then `t`/`s`/`K`; `K` is Shift+K for SIGKILL). It is
confined to `src/app/signal.cpp`, verifies `(pid, starttime)`, refuses PID 1/2
and the monitor itself, and uses `pidfd_send_signal` so a recycled PID cannot
be hit.

Historical v1 prototype commits are preserved under tag `v1-final`
(`archive/v1`). Active development happens on `main`; the v3 blueprint in
`docs/blueprint-v3/` is the product reference.

## Build and verify

```sh
cmake --preset dev && cmake --build --preset dev && ./build/dev/triage_tests
cmake --preset strict && cmake --build --preset strict       # warnings are errors
cmake --preset fallbacks && cmake --build --preset fallbacks # no optional C++ features
python3 tests/monitor_smoke.py build/dev/triage              # pty: real escape stream
./tests/musl_static_smoke.sh                                 # Alpine edge, static-pie
./tests/ci_matrix.sh all                                     # every stage + summary
```

## Performance engineering toolkit

For agentic CPU / heap / BPF / stress / sanitizer work (not product deps):

```sh
./scripts/perf/install_toolkit.sh   # system layer: perf, bpftrace, heaptrack, GCC 16, …
./scripts/perf/doctor.sh            # fail closed if a tool is missing
./scripts/perf/measure.sh stat --bin build/release/triage --seconds 10
```

See [docs/perf-toolkit.md](docs/perf-toolkit.md) and the case study in
[docs/performance-engineering.md](docs/performance-engineering.md).

`tests/monitor_smoke.py` replays the pty byte stream into a screen model and
asserts what a user would see. It is the authoritative check for layout, keys,
mouse, resize, themes and terminal restore. Run it after any change to
`src/render/`, `src/app/`, `src/input/` or `src/terminal/`.

Unit suites: `tests/test_cockpit.cpp` (layout/overlays/rows), `test_fsm.cpp`
(keymap/modes/Esc/order lock), `test_diagnostics.cpp`, `test_parsers_v2.cpp`,
plus the retained parser/sampler/render/terminal tests. `tests/fake_cockpit.hpp`
builds explicit synthetic snapshots; do not sample the test host in unit tests.

## Desktop verification with agent-desktop

`agent-desktop` reads and operates desktop apps through AT-SPI. It is already
installed here. Bootstrap it before the first use:

```sh
agent-desktop status                     # platform, permissions, surfaces
agent-desktop skills get desktop         # the observe/act/verify loop
agent-desktop skills get platform        # Linux differences (AT-SPI, Wayland)
```

Launch the product in a real terminal and check the lifecycle:

```sh
./tests/desktop_smoke.sh build/release/triage
```

Known limits of this environment (GNOME on Wayland):

- VTE does not expose the terminal buffer through AT-SPI, so the cockpit text
  cannot be read back with `snapshot`/`get`. Use `tests/monitor_smoke.py` for
  content assertions.
- A Wayland session refuses `focus-window` and per-window `screenshot`
  (`ACTION_NOT_SUPPORTED`). Whole-screen capture works with
  `agent-desktop screenshot --screen 0 <path>` once the portal has consented.
- `press --app` requires the target window to be active, which Wayland does not
  let another client arrange. Do not steal focus from the user's session.

Do not run `agent-desktop close-app ptyxis`: it quits every ptyxis window,
including the user's session. Terminate the `triage` process by pid instead.

## Rules that are not negotiable

- **C++26 is required, not opt-in.** `CMakeLists.txt` fails at configure time
  when `cxx_std_26` is unavailable. Do not lower the standard to make a
  toolchain build. The language decision (C++26, not Rust, no mixed build) and
  the POSIX/FFI reasoning are recorded in
  `docs/adr/0002-language-cpp26-not-rust.md`.
- **No third-party dependencies**, including test-only ones. The standard
  library and POSIX only. NVML is a runtime `dlopen`, loaded once when the
  vendor library is present (`TRIAGE_DISABLE_NVML=1` opts out), never a build
  dependency. It is deliberately never unloaded: driver 580 leaks an eventfd
  per load/unload cycle.
- **Read-only by construction.** The only mutating surface is the confirmed,
  verified signal in `src/app/signal.cpp`. No priority changes, mounts, sockets,
  or signals to other processes anywhere else. `tests/test_guardrails.cpp`
  scans the tree and must keep passing; if you add a legitimate exception,
  update the guardrail with a reason, never silence it.
- **Never invent a measurement.** If a source is absent, say so with an
  `Availability` reason; never substitute zero, an estimate or a cached value
  without marking its age. Per-process command lines and working directories
  are read only for processes that own a listening socket (the 10 s port-context
  tier that fills APP / PROJECT and the Smart Free parent) and on an explicit
  Inspect request; `/proc/*/environ` remains forbidden everywhere. Smart Free
  verifies the captured `(pid, starttime)` pair through a pidfd and re-checks
  the port after delivery; it never claims a port is free without that check.
- **Escape sequences live only in `src/terminal/`**; a guardrail enforces it.
- **The renderer stays pure.** `src/render/cockpit.cpp` takes a snapshot and UI
  state and returns text/pixels; no clock, no I/O, no terminal calls. Keyboard
  behaviour lives in `src/input/fsm.cpp`, not in the renderer.
- Sanitizers are wired through `TRIAGE_SANITIZER_LIB_DIR` (see
  `docs/verification.md`). Run ASan, UBSan and TSan before claiming a threading
  or memory change is safe.
- **Commit every successful iteration.** Whenever a bug fix, planned step, or
  optimization iteration is completed and verified with passing tests, commit
  those changes cleanly on the active branch (one focused commit per successful
  iteration) before moving on or finishing.
- **Semantic Versioning & Release Policy (Strict):** Follow SemVer
  (`vMAJOR.MINOR.PATCH`, with pre-release suffixes `-alpha.N`, `-beta.N`,
  `-rc.N`). Never bump stable version numbers repeatedly on failed or
  unverified releases. Use pre-release tags while stabilizing, verify
  workflows locally with `act` before pushing, and always ask for explicit
  user approval before creating or bumping any release tag.

<!-- gortex:communities:start -->
## Community Skills

| Area | Description | Explore |
|------|-------------|---------|
| Tests 4 Dirs | 105 symbols | `analyze(operation:"communities", id:"community-5")` |
| Input 2 Dirs | 102 symbols | `analyze(operation:"communities", id:"community-11")` |
| Render 3 Dirs | 90 symbols | `analyze(operation:"communities", id:"community-10")` |
| Tests 5 Dirs Fake Snapshot | 80 symbols | `analyze(operation:"communities", id:"community-21")` |
| Tests 9 Dirs | 72 symbols | `analyze(operation:"communities", id:"community-9")` |
| Tests 7 Dirs | 71 symbols | `analyze(operation:"communities", id:"community-1")` |
| Domain 3 Dirs | 56 symbols | `analyze(operation:"communities", id:"community-8")` |
| Tests 5 Dirs To String | 37 symbols | `analyze(operation:"communities", id:"community-28")` |
| 1 Dirs Main | 36 symbols | `analyze(operation:"communities", id:"community-20")` |
| Render 2 Dirs Render Frame | 31 symbols | `analyze(operation:"communities", id:"community-29")` |
| Domain 4 Dirs | 31 symbols | `analyze(operation:"communities", id:"community-6")` |
| Terminal 2 Dirs | 28 symbols | `analyze(operation:"communities", id:"community-30")` |
| Platform Linux 2 Dirs | 26 symbols | `analyze(operation:"communities", id:"community-7")` |
| Sampling 1 Dirs Sampler | 19 symbols | `analyze(operation:"communities", id:"community-27")` |
| Tests 3 Dirs | 16 symbols | `analyze(operation:"communities", id:"community-4")` |
| 1 Dirs Screen | 15 symbols | `analyze(operation:"communities", id:"community-19")` |
| Tests Failure | 14 symbols | `analyze(operation:"communities", id:"community-23")` |
| Domain 1 Dirs | 14 symbols | `analyze(operation:"communities", id:"community-22")` |
| Render 2 Dirs Rgb | 13 symbols | `analyze(operation:"communities", id:"community-25")` |
| Sampling 3 Dirs | 13 symbols | `analyze(operation:"communities", id:"community-14")` |

<!-- gortex:communities:end -->

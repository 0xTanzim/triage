# AGENTS.md — vitals

Project-specific instructions. The global engineering constitution in
`~/.config/opencode/AGENTS.md` still applies; this file adds the facts an agent
needs before changing this repository.

## What this is

`vitals` is a zero-dependency C++23 terminal system monitor: `vitals info` for a
snapshot and `vitals monitor` for a live dashboard. It is strictly read-only and
runs without root. Availability is a first-class value (`Metric<T>`): an absent
measurement is never rendered as zero.

## Build and verify

```sh
cmake --preset dev && cmake --build --preset dev && ./build/dev/vitals_tests
cmake --preset strict && cmake --build --preset strict      # warnings are errors
cmake --preset fallbacks && cmake --build --preset fallbacks # no optional C++ features
python3 tests/monitor_smoke.py build/dev/vitals               # pty: real escape stream
./tests/desktop_smoke.sh build/release/vitals                 # real desktop window
```

`tests/monitor_smoke.py` replays the pty byte stream into a screen model and
asserts what a user would see. It is the authoritative check for layout, keys,
mouse, resize and terminal restore. Run it after any change to
`src/render/`, `src/app/` or `src/terminal/`.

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
./tests/desktop_smoke.sh build/release/vitals
```

Known limits of this environment (GNOME on Wayland):

- VTE does not expose the terminal buffer through AT-SPI, so the dashboard text
  cannot be read back with `snapshot`/`get`. Use `tests/monitor_smoke.py` for
  content assertions.
- A Wayland session refuses `focus-window` and per-window `screenshot`
  (`ACTION_NOT_SUPPORTED`). Whole-screen capture works with
  `agent-desktop screenshot --screen 0 <path>` once the portal has consented.
- `press --app` requires the target window to be active, which Wayland does not
  let another client arrange. Do not steal focus from the user's session.

Do not run `agent-desktop close-app ptyxis`: it quits every ptyxis window,
including the user's session. Terminate the `vitals` process by pid instead.

## Rules that are not negotiable

- **No third-party dependencies**, including test-only ones. The standard
  library and POSIX only.
- **Read-only**: no signals to other processes, no priority changes, no
  mounts, no sockets. `tests/test_guardrails.cpp` scans the tree and must keep
  passing; if you add a legitimate exception, update the guardrail with a
  reason, never silence it.
- **Never invent a measurement.** If a source is absent, say so with an
  `Availability` reason; never substitute zero, an estimate or a cached value
  without marking its age.
- **Escape sequences live only in `src/terminal/`**; a guardrail enforces it.
- Sanitizers are wired through `VITALS_SANITIZER_LIB_DIR` (see `docs/verification.md`);
  run ASan, UBSan and TSan before claiming a threading or memory change is safe.

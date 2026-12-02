# Contributing

These are enforced by tests, not by good intentions. Each rule names the test
that catches a violation; plant one and watch it fail.

| Rule | Enforced by |
|---|---|
| Parsers do no I/O and throw no exceptions | `parsers_are_pure_no_io_no_throw` |
| Escape sequences exist only under `src/terminal/` | `escape_sequences_only_exist_in_the_terminal_layer` |
| No privilege changes, sockets or unauthorised signals | `no_process_signalling_or_privileged_operations` (the confirmed signal in `app/signal.cpp` is the one documented exception) |
| Never read `/proc/*/environ`; cmdline only on explicit Inspect | `no_command_line_or_environment_reading` |
| No manual byte-order decoding | `no_manual_byte_order_decoding_exists` |
| A layer may include only itself and lower-numbered layers | `include_direction_respects_layer_order` |

## Code rules

- **C++26 is required.** The build fails at configure time without
  `cxx_std_26`; GCC 16 is the verified toolchain. `TRIAGE_FORCE_FALLBACKS=1`
  must still build and pass, but it does not lower the language level.
- No raw `new`/`delete`, no owning raw pointers, no C-style casts.
- No macros except feature detection.
- No ANSI escape literals outside `src/terminal/`. Parsing and emitting both
  use the constants in `terminal/escapes.hpp`.
- Values use the strong types in `domain/units.hpp`; a percentage cannot be
  constructed outside 0–100 and an undefined ratio returns `nullopt`.
- Unavailable data is `Metric<T>::absent(reason, source)`. Never encode absence
  as `0`, `-1`, or an empty string.
- Rate arithmetic uses `CLOCK_MONOTONIC` deltas and invalidates on counter
  reset, zero delta, or a suspend-sized gap.
- The renderer is pure: `src/render/cockpit.cpp` must not read a clock, do I/O
  or emit escapes. State transitions belong in `src/input/fsm.cpp`; layout and
  text belong in the renderer.
- A new workload/source must carry its `Availability` reason and source path;
  a new health rule needs a unit test for both the trigger and the threshold
  boundary, and must exclude kernel threads from actionable culprits.

## Workflow

```sh
cmake --preset dev && cmake --build --preset dev && ./build/dev/triage_tests
cmake --preset strict   # full warning matrix + -Werror
cmake --preset fallbacks # every optional modern-C++ feature disabled
python3 tests/monitor_smoke.py build/dev/triage  # after UI/input/terminal changes
```

For a memory or threading change, also run the sanitizers:

```sh
./tests/ci_matrix.sh sanitizers       # Clang ASan/UBSan/TSan, or GCC via TRIAGE_SANITIZER_LIB_DIR
```

Historical `v1` prototype commits live under tag `v1-final` (`archive/v1`); active development happens on `main`.

## Versioning and Releases

- Follow **Semantic Versioning** (`vMAJOR.MINOR.PATCH`, with pre-release tags
  such as `-alpha.1`, `-beta.1`, `-rc.1` during stabilization).
- Do not bump stable release versions repeatedly when testing or fixing CI/release
  pipelines; use pre-release tags until the release is verified.
- Verify workflow changes locally with `act` before pushing, and obtain explicit
  maintainer approval before creating or bumping any release tag.

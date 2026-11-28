# Contributing

These are enforced by tests, not by good intentions. Each rule names the test
that catches a violation; plant one and watch it fail.

| Rule | Enforced by |
|---|---|
| Parsers do no I/O and throw no exceptions | `parsers_are_pure_no_io_no_throw` |
| Escape sequences exist only under `src/terminal/` | `escape_sequences_only_exist_in_the_terminal_layer` |
| No signals, no privilege changes, no sockets | `no_process_signalling_or_privileged_operations` |
| Never read `/proc/*/cmdline` or `environ` | `no_command_line_or_environment_reading` |

## Code rules

- C++23 is the floor. C++26 features are used only behind the macros in
  `src/compat/features.hpp`, and `-DVITALS_FORCE_FALLBACKS=1` must still build.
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

## Workflow

```sh
cmake --preset dev && cmake --build --preset dev && ./build/dev/vitals_tests
cmake --preset strict   # full warning matrix + -Werror
cmake --preset fallbacks # every optional modern-C++ feature disabled
```

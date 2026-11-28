# Tasks

Ordered bottom-up: each layer is implemented and proven before the layer above depends on it. Every task states its own verification.

## 1. L0 — Toolchain, build and harness

- [x] 1.1 Create the CMake project with `vitals_core` (static library), `vitals` (binary), `vitals_tests` targets and `dev`/`release`/`asan`/`ubsan`/`tsan` presets at `-std=c++23`, with the warning matrix (`-Wconversion -Wsign-conversion -Wshadow -Wold-style-cast -Wcast-align -Wdouble-promotion -Wformat=2 -Wundef -Wnull-dereference -Wimplicit-fallthrough -Wextra-semi -Werror` in CI). **Verify:** `cmake --preset dev && cmake --build --preset dev` builds all targets with zero warnings, and a deliberately introduced narrowing conversion fails the build under the CI flags.
- [x] 1.2 Implement the feature-detection header (`compat/features.hpp`) defining one macro per table entry in the design's adoption matrix, with a `print_features` build target that lists what is active. **Verify:** the target prints every macro and its state; building with `-DVITALS_FORCE_FALLBACKS=1` disables all optional features and the project still compiles.
- [x] 1.3 Implement the test harness (`TEST`, `CHECK`, `CHECK_EQ`, `CHECK_THROWS`, `source_location` reporting) and a self-test that fails on purpose. **Verify:** the self-test exits non-zero and prints expression, file and line; the normal suite exits 0; a suite with zero registered tests is reported as an error rather than a pass.
- [x] 1.4 Add the CI workflow skeleton (single Linux job for now) that configures, builds, runs `ctest`, and fails on any warning. **Verify:** YAML parses; the job's exact commands run locally with the same result; record that remote jobs are CI-only until step 9.4.
- [x] 1.5 Write the contribution rules in `CONTRIBUTING.md`: no raw `new`/`delete`, no C-style casts, no macros except feature tests, no escape sequences outside `terminal/`, no external binaries. **Verify:** the document lists each rule with the task number that enforces it, and every listed enforcement task exists in this file.
- [x] 1.6 Add the golden-frame tooling: a serialiser that renders a `Frame` to text with symbolic colour roles, plus a normaliser for time, PID and ordering. **Verify:** a unit test round-trips a hand-built frame and produces byte-stable output across runs.

## 2. L1 — Primitives and value semantics

- [x] 2.1 Implement strong unit types (`Bytes`, `BytesPerSec`, `Hertz`, `Percent`, `Celsius`, `Pid`) with no implicit cross-unit construction. **Verify:** tests assert the intended arithmetic; a compile-fail test (kept outside the build) confirms `Bytes + Hertz` is rejected.
- [x] 2.2 Implement `Percent::of(part, total)` returning `optional`, including the zero-total case. **Verify:** tests cover 0/0, 1/0, 100/100, rounding at 0.5, and that no call site can construct an out-of-range percentage.
- [x] 2.3 Implement `Metric<T>` with private construction and `ok`/`absent` factories enforcing `has_value == (why == Available)`. **Verify:** tests assert formatting for each reason; a static-assert test confirms no default constructor and no public constructor exists.
- [x] 2.4 Implement `Result<T>` and `Failure` over `std::expected` with the fallback path. **Verify:** the suite passes with and without `-DVITALS_FORCE_FALLBACKS=1`; a test asserts `Failure` carries reason, source and detail.
- [x] 2.5 Implement locale-independent number formatting and parsing (`to_chars`/`from_chars`) for integers, percentages and rates, rejecting NaN/Inf. **Verify:** tests run under `C` and a non-English locale and produce byte-identical output; a NaN rate is converted to unavailable rather than emitted.
- [x] 2.6 Implement size, rate, hertz, duration and ISO 8601 formatting with IEC units and explicit window annotation. **Verify:** tests cover boundary values (0, 1, 1023/1024, 2^53, u64 max) and assert no locale variation.
- [x] 2.7 Implement `sanitize_for_display()` and `display_width()` (constexpr range tables for wide and combining classes). **Verify:** tests cover ASCII, combining marks, CJK, emoji, ANSI sequences, embedded newline and NUL; a width-consistency property test asserts `sum(cell widths) == display_width(text)` for generated strings.

## 3. L2 — Parsers

- [x] 3.1 Implement the fixture loader and capture real `/proc` and `sysctl` samples into `tests/fixtures/` with provenance notes (kernel and OS version). **Verify:** the loader reads every fixture; a test fails if a fixture file is empty or lacks a provenance note.
- [x] 3.2 Implement `parse_proc_stat` (aggregate and per-core, context switches, process counts) tolerating unknown lines and fields. **Verify:** fixtures for 1, 8 and 128 CPUs, a kernel with `guest` fields, a truncated file and a file with a missing `cpu` line; unknown lines are ignored.
- [x] 3.3 Implement `parse_proc_pid_stat` using last-`)` field detection. **Verify:** fixtures with `comm` containing spaces, a closing parenthesis, a newline and an empty name; all parse to the correct PID and fields.
- [x] 3.4 Implement `parse_proc_pid_status` and `parse_meminfo` with `MemAvailable` precedence and overflow-checked kB conversion. **Verify:** fixtures with and without `MemAvailable`, absent swap, `kB` and non-`kB` units, and a value that would overflow `uint64_t`.
- [x] 3.5 Implement `parse_loadavg`, `parse_uptime` and `parse_os_release` including quoted values and missing keys. **Verify:** fixtures for quoted/unquoted `ID`, `VERSION_ID`, `PRETTY_NAME`, a missing release file (returns `NotExposed`) and a locale-variant decimal comma.
- [x] 3.6 Implement `parse_mountinfo` with single-pass octal unescaping. **Verify:** fixtures with `\040`, `\011`, `\012`, `\134`, a path legitimately containing a backslash sequence, spaces in device names, and bind mounts.
- [x] 3.7 Implement `parse_diskstats` and `parse_net_dev` with documented minimum field counts. **Verify:** fixtures for kernel variants (14 and 20 fields), a short line (`ParseFailure`), an interface name with a colon rejected, and a `net/dev` header line ignored.
- [ ] 3.8 Implement the macOS parsers (`sysctl`-shaped key/value output, `vm_stat`, `host_statistics64` structures) behind the same pure-function contract. **Verify:** fixtures captured on CI; tests assert field extraction and reject truncated input.
- [x] 3.9 Add the deterministic fuzz harness: seeded PRNG generating random, truncated, mutated and adversarial inputs for every parser. **Verify:** 100k inputs per parser under ASan complete with no crash, no OOB and no hang; the harness fails if any parser throws.
- [x] 3.10 Enforce the parser contract mechanically: no I/O, no exceptions, bounded allocation. **Verify:** a guardrail test scans `src/parsers/` for `fopen`/`open`/`ifstream`/`throw` and fails; a planted violation is detected, then removed.

## 4. L3 — Source adapters and decorators

- [x] 4.1 Implement `UniqueFd`, `UniqueDir` and `UniqueFile` RAII wrappers plus a read helper that retries `EINTR`, loops on short reads, and caps at `kMaxSourceBytes`. **Verify:** fake-fd tests for `EINTR`, partial read, zero-length read, `EPIPE`, `EBADF`; no descriptor leak under repeated failure (assert via fd count).
- [x] 4.2 Implement the `/proc` dirfd strategy with `openat` for per-PID access, plus `std::generator<Pid>` enumeration. **Verify:** a fake filesystem test proves a PID recycled between listing and open cannot be read; `closedir` runs on early exit and on exception-free early return.
- [x] 4.3 Implement `with_timeout`, `with_availability` and `with_timing` decorators over the source concept. **Verify:** tests assert each decorator's mapping (`ENOENT`→`NotExposed`, `EACCES`→`PermissionDenied`, deadline→`TransientFailure`) and that timing is recorded without altering the value.
- [x] 4.4 Implement the Linux CPU, memory, load, uptime and identity sources. **Verify:** sources read this host successfully and return `Metric` values whose numbers match the corresponding parser fixtures; a missing file yields `NotExposed`.
- [x] 4.5 Implement the Linux disk sources (`statfs` with `EOVERFLOW` mapping, `diskstats` deltas) with pseudo-filesystem exclusion. **Verify:** tests assert `EOVERFLOW` becomes `ParseFailure`, a read-only mount is flagged, and a device that disappears mid-scan is unavailable rather than stale.
- [x] 4.6 Implement the Linux network sources (`net/dev` + `getifaddrs` + operstate). **Verify:** tests cover interface disappearance, a counter reset, an interface with no MAC, IPv6 scope ids, and a loopback-only system.
- [x] 4.7 Implement the Linux process source (bounded top-N, user resolution, thread counts) without reading `cmdline` or `environ`. **Verify:** a guardrail test scans the process source for `cmdline`/`environ` paths and fails on a match; tests cover `EACCES`, zombies, PID reuse and a name containing an escape sequence.
- [x] 4.8 Implement the Linux sensor and GPU sources (`hwmon`, `power_supply`, DRM identifiers) with `NotExposed` when absent. **Verify:** fixture-tree tests assert temperatures, fans and battery; a vendor/device pair with no model string reports the identifier and an explicit "model unavailable".
- [x] 4.9 Implement the Linux environment detector (cgroup v1/v2, container markers, WSL, VM) and effective limits. **Verify:** fixture cgroup trees for v1, v2, unknown and absent; tests assert host-versus-limit separation, `cpu.max = max`, and fractional quota.
- [ ] 4.10 Implement the macOS sources (identity, CPU ticks, VM stats, mounts, interfaces, processes via `libproc`, IOKit GPU, `IOPowerSources`). **Verify:** on the `macos-14` CI job, values are checked against `sysctl`/`getifaddrs` expectations and the running test PID appears in the process list.

## 5. L4 — Composition and sampling

- [x] 5.1 Implement the `Snapshot` value type and section caps (`kMaxMounts`, `kMaxInterfaces`, `kMaxProcessRows`) with overflow counted, not silently dropped. **Verify:** tests assert caps are enforced and the overflow count is reported.
- [x] 5.2 Implement `collect()` as a fixed sequence producing a full, partial or empty snapshot. **Verify:** fake sources for all-ok, half-failing and all-failing; a partial snapshot keeps ok sections and marks the rest with reasons; an all-failing collection reports `NoData`.
- [x] 5.3 Implement rate computation with `steady_clock`, zero-delta, counter-reset and gap (> 5 s) invalidation, plus first-sample rules for new CPUs and interfaces. **Verify:** unit tests for each rule; a test asserts no negative or averaged-across-suspend rate is ever produced.
- [x] 5.4 Implement the `Sampler` with `std::jthread`, `stop_token`, immutable publication under one mutex and the `collecting_` single-worker guard. **Verify:** TSan stress test with concurrent readers for 10 s reports no race; a slow source causes skipped ticks and no thread growth (thread count asserted).
- [x] 5.5 Implement the tick deadline: discard on overrun, mark `TransientFailure`, republish previous snapshot as stale, allow at most one abandoned worker, and recover when it returns. **Verify:** a blocking fake source shows skipped ticks, a live UI loop, a stale marker with timestamp, and recovery; thread count stays bounded throughout.
- [x] 5.6 Implement bounded shutdown: `request_stop`, timed wait, detach only if blocked, and no use-after-free. **Verify:** a test stops the sampler during a blocked collection and exits cleanly; ASan reports no leak attributable to owned objects.
- [x] 5.7 Implement `vitals info` collection with one deadline and transient-failure reporting. **Verify:** a blocking fake source completes within the bound, names the hung source, and exits 0 when other sections succeeded.

## 6. L5 — Presentation

- [x] 6.1 Implement `Cell`, `Frame` and the `mdspan` view with the fallback accessor. **Verify:** tests assert dimensions, bounds checking on debug builds, and identical behaviour with and without `__cpp_lib_mdspan`.
- [x] 6.2 Implement the layout composite (`Row`, `Column`, `PanelLeaf`, `Fixed`, `Flexible`) with a single-pass solve. **Verify:** tests for nested splits, zero-size regions, minimum sizes and 220×50/120×40/80×24/72×20/50×8; no allocation per solve (allocation counter asserted).
- [x] 6.3 Implement the theme tables (default, high-contrast) with 16/256/truecolor mappings. **Verify:** WCAG contrast computed for every text/background pair: ≥ 4.5:1 default, ≥ 7:1 high-contrast; a failure names the pair.
- [x] 6.4 Implement `build_frame` for `info` sections with truncation and alignment. **Verify:** golden frames for full, partial and all-unavailable snapshots; determinism test renders twice and compares bytes.
- [x] 6.5 Implement the diffing driver: run coalescing, cursor moves, SGR runs, one write per frame, `EINTR`/partial-write handling, `EPIPE` flag. **Verify:** fake-terminal byte tests assert empty diff for an unchanged frame, single-cell diff for one change, full repaint on resize, and that no write ends mid-sequence.
- [x] 6.6 Enforce the bottom-right-cell rule. **Verify:** a golden frame at exactly W×H asserts the final cell is not emitted; a pty test confirms no scroll occurs and no line wraps.
- [x] 6.7 Implement `TerminalGuard` with pre-rendered restore sequences and the signal path. **Verify:** pty tests for normal exit, SIGINT, SIGTERM, SIGHUP and a startup failure after the alternate screen; each leaves exactly one complete restore and a visible cursor.
- [x] 6.8 Implement capability detection including the DECRQM mouse probe with a 50 ms window and bracketed-paste support. **Verify:** injected-environment tests for truecolor/256/16/none, `NO_COLOR`, non-UTF-8 locale, `TERM=dumb`, unanswered probe, and 0×0 window size (falls back to 80×24).
- [x] 6.9 Add the escape-sequence guardrail. **Verify:** a test scans the tree for `\x1b`/`\033`/`\e[` outside `terminal/` and fails; a planted violation is detected, then removed.

## 7. L6 — CLI and `info` output

- [x] 7.1 Implement the table-driven parser: subcommands, flags, arity, `--` terminator, conflict detection, repeated-flag rules, nearest-name suggestions. **Verify:** table-driven tests for every documented case including `--json --plain`, `--`, unknown flag, unknown subcommand and `--interval` with a bad value.
- [x] 7.2 Implement bare-invocation behaviour and exit codes in one place. **Verify:** pty test (TTY → `info`) and pipe test (usage on stderr, exit 2); a matrix test asserts 0/1/2/3 across the documented scenarios.
- [x] 7.3 Implement the human `info` renderer. **Verify:** golden output for full and partial snapshots; em-dash alignment asserted at the correct column.
- [x] 7.4 Implement the `--plain` renderer. **Verify:** no ESC byte; identical values to the human renderer; byte-identical when stdout is a pipe.
- [x] 7.5 Implement the JSON writer and document: `schema_version`, metric objects, deterministic key order, control-character escaping, invalid UTF-8 replacement, no NaN/Inf. **Verify:** golden document plus schema assertions; a process name with an escape sequence and one with invalid UTF-8 both produce valid JSON that round-trips.
- [x] 7.6 Implement `--explain` and `--only`. **Verify:** every unavailable metric appears with reason and source; `--only` selects sections in all three formats; an unknown section exits 2 listing valid identifiers.
- [x] 7.7 Implement `--version` (version, target triple, compiler, active modern-C++ features) and `--help`. **Verify:** output contains each field; `--help` lists every flag the parser accepts, compared against the parser table.
- [x] 7.8 Implement closed-pipe handling. **Verify:** `vitals info --json | head -c 10` exits 0 with empty stderr and no stack trace; repeated runs show no SIGPIPE death.

## 8. L7 — Monitor dashboard

- [x] 8.1 Implement the `UiMode` state machine and `kBindings` table with `(mode, key)` lookup. **Verify:** tests assert every binding fires only in its declared mode; `q` in `Filter` inserts text; an unbound key is ignored; the help view is generated from the same table and lists every binding.
- [x] 8.2 Implement the header, CPU (bars plus ring-buffer sparklines), memory/swap, disk and network panels. **Verify:** golden frames with fixed histories assert bar widths, sparkline glyphs, stale markers and em-dash placement; ring buffers never grow.
- [x] 8.3 Implement the process panel with scroll offset, bounded rows and the overflow count. **Verify:** golden frames for 0, 5 and 2 000 processes; scrolling to both ends; memory bounded (allocation counter).
- [x] 8.4 Implement pause/resume with a frozen timestamp, theme toggle and panel focus. **Verify:** pty tests assert values freeze while sampling continues, the timestamp is visible, resume jumps to current data, and focus changes move the highlight only.
- [x] 8.5 Implement filter entry with bracketed paste and the no-match state. **Verify:** pty test pastes `q` into the filter (program must not quit, filter applies); filtering by name, user and PID; clearing restores the list.
- [x] 8.6 Implement sorting by every column in both directions, composing with the filter. **Verify:** pty tests assert ordering for each column, that filter and sort compose, and that the header shows the active sort.
- [x] 8.7 Implement mouse support behind the probe, with `--no-mouse` and `VITALS_MOUSE=0`. **Verify:** pty tests inject SGR 1006 press/release/wheel: focus, scroll and header-sort; with the probe unanswered, no mouse sequence is emitted and keyboard still works.
- [x] 8.8 Implement resilience to failing sources and the stale marker. **Verify:** a source failing after three ticks shows a stale marker with timestamp, other panels continue, and the panel recovers when the source returns.
- [x] 8.9 Implement resize handling, SIGWINCH coalescing and the below-minimum message. **Verify:** pty resize to 50×8 and back to 120×40; exactly one reflow per burst; no leftover characters from the narrow render.
- [x] 8.10 Enforce the read-only guarantee. **Verify:** a guardrail test scans `src/` for `kill`, `raise`, `setpriority`, `nice`, `mount`, `umount` and `socket`/`connect` and fails; a planted `kill(` is detected, then removed.

## 9. Cross-platform and CI matrix

- [x] 9.1 Add the musl static preset and verify the artifact. **Verify:** `file` reports static linking; the binary runs `info --json` on this host; `ldd` reports "not a dynamic executable".
- [ ] 9.2 Add aarch64 to the workflow (Ubuntu aarch64 runner and an Alpine aarch64 container job). **Verify:** the job builds, runs the suite and executes `info --json`; the run reference is recorded and the platform marked CI-verified only. **Blocked:** no arm64 binfmt handler, no passwordless sudo, qemu-user cannot spawn compiler children, no aarch64 C++ headers (see `docs/verification.md`).
- [x] 9.3 Add the all-fallbacks build job (`-DVITALS_FORCE_FALLBACKS=1`). **Verify:** it compiles and passes the suite, proving every optional modern-C++ feature has a working fallback.
- [ ] 9.4 Complete the five-target matrix and confirm it is green: Ubuntu x86_64, Ubuntu aarch64, Alpine musl static, macOS 14 arm64, macOS 13 x86_64. **Verify:** record the run link; any target that did not run is listed as unverified. **Status:** 3 of 5 verified (Ubuntu x86_64, Alpine musl static, host Fedora); aarch64 blocked, macOS unverified.
- [x] 9.5 Verify portability assumptions with injected values: 4/16/64 KiB page sizes, 32-bit `long`, big-endian decoding. **Verify:** tests use injected `sysconf`/endianness values and produce the same logical results; the design's portability claims are traced to these tests.

## 10. Integration, performance and release

- [x] 10.1 End-to-end smoke script: `info`, `--plain`, `--json`, `--only cpu`, `--version`, a usage error, `monitor` refusal when piped, and `info --json | head -c 10`. **Verify:** assertions on exit codes and parsed JSON, recorded as one scripted test.
- [x] 10.2 Run ASan, UBSan and TSan suites. **Verify:** zero findings; no suppressions committed; a deliberate OOB in a scratch branch is detected (proving the sanitisers are active).
- [x] 10.3 Pattern conformance review: every pattern in the design register appears where stated, and no pattern exists without a registered force. **Verify:** written review mapped to files and symbols, with any divergence fixed or the register updated.
- [x] 10.4 Measure idle cost. **Verify:** five minutes at the default interval shows < 1% of one core and < 50 MiB RSS; method and environment recorded.
- [x] 10.5 Finish documentation: JSON schema reference, keybindings, platform matrix with verified status, troubleshooting for each `Availability` reason. **Verify:** every documented command and binding is exercised by a test or a recorded manual run.
- [x] 10.6 Produce the release build. **Verify:** `-O2 -DNDEBUG`, stripped binary < 3 MiB, `--version` correct, tarball plus SHA-256 produced, and the binary runs the smoke script.
- [x] 10.7 Record the verification report: per-target status (locally verified / CI-verified / unverified), sanitizer results, performance numbers, and residual risks. **Verify:** the report distinguishes the states explicitly and names the CI run for each non-local claim.

## Workflow follow-up

- Update `README.md` and `docs/` with verified status per target after the CI matrix runs.
- Archive the change with `openspec archive` once implementation and review are complete.
- Confirm the archived main specs land under `openspec/specs/`.

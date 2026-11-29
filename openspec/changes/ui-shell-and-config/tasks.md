# Tasks

## 1. Shared vocabulary and pure config grammar

- [x] 1.1 Move `parse_interval` from `cli/parse.cpp` to `parsers/config.hpp` as `parse_interval_ms` (same 250 ms..10 s range), and add the pure config grammar in `src/parsers/config.{hpp,cpp}`: scopes (base + `[preset <name>]`), `(key, value, line)` records, `#` comments, structural errors (unknown key, duplicate key in a scope, malformed header or preset name, empty value, line without `=`) each carrying a line number. Verify: `tests/test_config.cpp` parser table tests pass; `parsers_are_pure_no_io_no_throw` still passes.
- [x] 1.2 Add `std::optional<PanelId> panel_for_section(std::string_view)` beside `kPanelSpecs` mapping the eight `info` section identifiers to panels (`system` maps to nothing). Verify: unit test covering every valid identifier, `system`, and an unknown name.
- [x] 1.3 Update `cli/parse.cpp`: `monitor` accepts `--only` (comma list validated against `known_sections()`, `system` rejected with the header-is-always-present message, same unknown-name error shape as `info --only`), `--preset`, `--config`, `--batch`, `--count` (usage error without `--batch`); `MonitorCmd` fields become optionals and gain the new ones; usage text lists the new flags and the precedence rule. Verify: `tests/test_cli.cpp` (or its file) cases for each flag, both `--count`-without-`--batch` and `--only system` errors, and `--help` output.

## 2. Config resolution in the app layer

- [x] 2.1 Add `src/cli/config.{hpp,cpp}`: default path (`$XDG_CONFIG_HOME/vitals/config`, else `~/.config/vitals/config`), explicit `--config` path, file reading, semantic validation mapping errors to `vitals: <path>:<line>: <message>` (theme against `kThemeNames`, interval via `parse_interval_ms`, `only` via `panel_for_section`), preset lookup, and the four-step precedence (defaults → base → preset → flags) writing only set options. Verify: `tests/test_config.cpp` resolver tests with temp files — precedence chain, missing default file silently defaults, missing `--config` errors, invalid value names file and line.
- [x] 2.2 Wire resolution into `run_monitor` before any terminal work; resolved `MonitorOptions` stays concrete (theme, interval, mouse, only, batch, count). Verify: dev build; manual `vitals monitor --config <bad file>` exits 2 with the line message before any terminal output.

## 3. Planner: panel selection and zoom

- [x] 3.1 Add `PanelSelection` to `render/dashboard.hpp` and the four-argument `plan_layout` overload (three-argument stays as a delegating overload): `limited` filters candidates before presence gating, sacrifice order runs within the selection, zoom renders one interior-spanning region with `hidden` empty. Verify: `tests/test_dashboard.cpp` — regions tile (area sum == interior) on default, limited and zoomed plans; `--only cpu,network` plan shows exactly those; only-sensors-absent yields no regions; sacrifice within a selection names only dropped selected panels; zoomed plan has empty `hidden`.
- [x] 3.2 Thread `only` and zoom through `build_dashboard` and the footer: `DashboardState` gains `bool zoomed`; the footer names `z restore all panels` while zoomed and skips hidden naming; the too-small message path is unchanged. Verify: `tests/test_dashboard.cpp` footer assertions + `tests/test_availability_matrix.cpp` still green.

## 4. Input and bindings

- [x] 4.1 Add `ZoomToggle` to the action enum and `z` (Normal mode) to the binding table with help text; `UiState` gains `bool zoomed`; input handles toggle (only when the focused panel is focusable), Esc-unzooms-first in Normal mode, and keeps `zoomed` set across `Focus` actions so the zoom follows the number keys. Verify: `tests/test_input.cpp` — z toggles, Esc restores, `1`–`5` move the zoom, filter/sort still apply while zoomed, help text includes the zoom line.

## 5. Batch mode

- [x] 5.1 Add `run_batch` in `src/app/monitor.cpp`: dispatch before terminal setup, same signal handlers and `Sampler`, per-sample write of the `--- <format_iso8601(wall)> ---` divider plus `render_info(..., plain, non-tty caps)` (or one-line `snapshot_to_json` with `--json`), flush per sample, `--count` bound, EPIPE/closed stream → status 0 silently. Verify: `tests/test_batch.cpp` (or smoke-side) — a `--count 2` run produces two divider blocks and exits 0.
- [x] 5.2 Prove the batch text contract: for one captured snapshot, the lines under a divider equal `info --plain` output for the same snapshot and `--only`; every byte is free of escape sequences; `--json --count 2` yields two parseable JSON lines each carrying `sampled_at`. Verify: dedicated unit test plus smoke-stage checks.

## 6. End-to-end verification and docs

- [x] 6.1 Extend `tests/monitor_smoke.py`: pty checks for z-zoom (footer hint, zoomed panel alone), Esc restore, number-key zoom move, `--only cpu,network` argv narrowing, and a `--config` temp file driving theme/interval; no-tty checks for `monitor --batch --count 2` (text + json). Verify: smoke run against dev and release binaries passes with the new checks and no regressions.
- [x] 6.2 Add batch invocations (text and `--json`, both with `--count`) to the `smoke` stage of `tests/ci_matrix.sh` so the no-terminal contract is verified in CI. Verify: `./tests/ci_matrix.sh smoke` passes with the new checks.
- [x] 6.3 Sanitizers + full matrix: ASan, UBSan, TSan suites clean (the new config file reads and batch writes are memory-adjacent), then `./tests/ci_matrix.sh all` green including containers. Verify: matrix summary shows no FAIL rows; record any SKIP with its reason.
- [x] 6.4 Docs: README (new flags, config file format, precedence, batch examples), `docs/verification.md` counts, and `--help` text agree with the implemented behavior. Verify: `--help` output matches README wording; matrix counts updated.
- [x] 6.5 Strict + fallbacks builds clean (warnings are errors; no optional C++ features). Verify: `cmake --preset strict && cmake --build --preset strict` and the fallbacks preset both succeed; `openspec validate ui-shell-and-config --type change --strict` passes.

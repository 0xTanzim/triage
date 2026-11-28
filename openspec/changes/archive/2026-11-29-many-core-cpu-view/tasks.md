# Tasks

## 1. Scale-test foundation

- [x] 1.1 Add a synthetic snapshot builder in `tests/fake_snapshot.hpp` that can produce N cores (0–256) with indices, topology, frequency and availability flags; verify a unit test renders a 128-core snapshot without reading `/proc`
- [x] 1.2 Add frame invariant helpers (no line over width, no ESC in frame, no `fg == bg`, regions tile and stay in bounds) and apply them at 60×10, 80×24, 120×40 and 240×60; verify the existing suite still passes
- [x] 1.3 Add failing core-coverage tests for 8 cores at 80×24 and 128 cores at 120×40 (every core drawn or explicitly counted); verify they fail on the current implementation and record the failure mode in the test message

## 2. CPU data model and collection

- [x] 2.1 Replace the parallel `core_percent`/`core_mhz` vectors with `std::vector<CoreSample>` carrying `index`, `percent`, `mhz` and optional topology; remove the dead `core_mhz` field and update every compile site; verify dev build and existing tests pass
- [x] 2.2 Extend `/proc/cpuinfo` parsing with per-logical `package_id`, `core_id` and MHz, computing physical cores from distinct `(package, core)` pairs and socket count from distinct packages; verify fixtures for two sockets, sparse core ids and missing ids
- [x] 2.3 Make `physical_cores` optional and add `sockets`/`numa_nodes` optional fields; verify an unreadable cpuinfo produces null topology and no `0C` state
- [x] 2.4 Collect NUMA node cpulists and cgroup cpuset membership on a 60 s tier, parsing range syntax; verify fixtures for multi-node, single-node, absent and restricted cases
- [x] 2.5 Implement the frequency probe (one timed `cpufreq` read), 500 µs fallback threshold, sysfs 2 s tier, `/proc/cpuinfo` fallback and `NotExposed` reason; verify fast, slow and absent injections and that no tick reads 256 paths
- [x] 2.6 Add sampling tests for sparse CPU numbering and hotplug add/remove (new core `?` until two samples, removed core disappears, baselines keyed by index); verify the existing CPU-set requirements still pass
- [x] 2.7 Extend JSON with `core_indices[]`, `per_core_mhz[]`, `frequency` and `topology`, keep `per_core_percent[]` unchanged, and make `physical_cores` null when unknown; update `docs/json-schema.md` and verify the JSON contract test parses and checks nulls

## 3. CPU layout algorithm

- [x] 3.1 Add `CpuViewMode`, `CpuGroup`, `CpuLayout` and the pure `choose_cpu_layout(inner_width, max_rows, cores, topology)` function; verify unit tests cover empty, 1, 4, 5 and 8 cores
- [x] 3.2 Implement tier selection and cell-width calculation for tiers 2/1/0, choosing the widest tier that fits all cores within `max_rows`; verify the 8/16/48/49-core boundaries
- [x] 3.3 Implement heat-strip row and group computation (socket, else complete NUMA, else one group; first-row label loss; wrapping); verify row counts at widths 46, 56 and 76
- [x] 3.4 Implement the summary fallback with per-group averages and busiest three, including the hidden-count field; verify exact counts for 128 and 256 cores when heat cannot fit
- [x] 3.5 Put `CpuLayout` in `LayoutPlan`, compute it in `plan_layout` with the `clamp(panel_height/3, 3, 16)` content cap, and recompute after sacrifice; verify regions tile the screen and the CPU panel no longer exceeds its budget at 80×24 and 120×40

## 4. CPU panel rendering

- [x] 4.1 Render numeric cell mode with real `cpuN` labels, optional bar and frequency, row-major columns; verify golden frames for 8, 16 and 32 cores at 120×40
- [x] 4.2 Render heat mode with the eight Unicode levels, documented ASCII levels, `?` for unread values and `-` for cpuset-excluded cores; verify Unicode, ASCII, no-colour and high-contrast golden frames
- [x] 4.3 Render the summary with aggregate, socket/NUMA averages, busiest three and shown/total count in the panel title badge; verify unknown physical topology never prints `0C` and the badge survives narrow widths
- [x] 4.4 Wire the height budget and sacrifice order so 32+ cores at 120×40 keep the sensors panel and a 256-core CPU panel stays bounded; verify the 120×40 golden frame and footer hidden-panel list
- [x] 4.5 Add the full golden matrix (8/16/64/128/256 cores at 80×24, 120×40, 240×60, 318×80) and verify every core is drawn or counted with no width overflow

## 5. Per-core detail overlay

- [x] 5.1 Add `Mode::Detail`, `OpenDetail`/`CloseDetail` and detail-scroll actions to the binding table, with Enter, Esc, `q` and `j/k/d/u/g/G` entries; verify input unit tests and that `help_text()` lists every new binding
- [x] 5.2 Add `detail_scroll` to `UiState` and `DashboardState`, map it in `to_dashboard_state`, and reset it on open; verify the state-mapping test
- [x] 5.3 Implement the detail table (CPU, PKG, CORE, USE, FREQ, SET) with width-based column dropping, scroll clamp, range indicator and unavailable frequency; verify a 256-core golden frame reaches the last core
- [x] 5.4 Integrate the overlay in `build_dashboard` with header/footer retained and the CPU-unavailable reason path; verify mode precedence, pause, stale and resize behaviour in tests
- [x] 5.5 Extend `tests/monitor_smoke.py` for Enter/detail/scroll/close on the real binary and help completeness; verify the pty smoke passes
- [x] 5.6 Cover interaction edges: Enter only acts on CPU focus, mouse events are ignored in Detail, Esc closes Detail before Help/Filter; verify input tests

## 6. Process CPU percentage

- [x] 6.1 Widen the CPU column from 6 to 8 cells and update header/row formatting; verify existing process-table and pty header tests still pass
- [x] 6.2 Colour process CPU by machine share (`percent / logical_cores`) with an absolute fallback when the count is zero; verify 400 % on 128 threads is not critical and 700 % on 8 threads is
- [x] 6.3 Update `tests/monitor_smoke.py` column positions and sort-click coordinates if the wider column moves them; verify the pty smoke passes

## 7. Integration and verification

- [x] 7.1 Run dev, strict, fallbacks and C++26 builds and test suites; verify 0 failures in each
- [x] 7.2 Run ASan, UBSan and TSan with the documented `VITALS_SANITIZER_LIB_DIR` setup; verify no findings
- [x] 7.3 Run the pty smoke on the dev and ASan binaries and the desktop smoke on release; verify all checks pass
- [x] 7.4 Benchmark layout + render for 256 cores at 120×40 and measure RSS/binary size; verify ≤1 ms/frame, ≤8 MiB RSS and ≤800 KiB stripped
- [x] 7.5 Update README, `docs/json-schema.md` and `docs/verification.md` with the new behaviour, the nullable `physical_cores` note and the measured matrix; verify the documented commands run as written
- [x] 7.6 Run the guardrails, include-direction check and `openspec validate --change many-core-cpu-view --strict`; verify all pass

## Workflow follow-up

- Archive the change after the project's review requirements are satisfied, then verify the archived spec contains the new CPU requirements.

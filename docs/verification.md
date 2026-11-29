# Verification report

Date: 2026-11-29. Host: Fedora 44, x86_64, GCC 16.2.1, CMake 4.3.0, Ninja 1.13.
No macOS host, no aarch64 sysroot with C++ headers, no musl-built libstdc++.

Every row below was produced by a command in this repository on this host. Where
something could not be verified, it says so instead of implying success.

## How to re-run the matrix

One command runs everything CI runs, in order:

```sh
./tests/ci_matrix.sh all          # every stage, then a summary table
./tests/ci_matrix.sh sanitizers   # or any single stage
```

Stages: `strict` (warnings-as-errors build + full suite + fuzz), `fallbacks`
(optional features disabled), `smoke` (release CLI contract + pty dashboard
smokes), `sanitizers` (ASan/UBSan/TSan builds + suites), `containers` (musl
static inside Alpine). Every stage records PASS, SKIP(reason) or FAIL; `all`
exits non-zero only on FAIL. A stage whose toolchain piece is missing — the
sanitizer runtime libraries on this host (see the recipe below) or Docker —
skips loudly with the reason printed; a skip is never reported as a pass.
`.github/workflows/ci.yml` runs these same stages through the same script, so
the workflow cannot drift from what this document claims. On its first full
local run the matrix caught a real defect (an unused test helper that only the
warnings-as-errors build flags) and now reports:

```
strict           PASS
fallbacks        PASS
smoke            PASS
sanitizers       PASS   (with the runtime libraries below; SKIP without)
containers       PASS
``` The desktop smoke
stays outside the matrix: it needs a real desktop session (AT-SPI), not just a
terminal. **CI status: the workflow is ready but this repository has no remote
yet, so no remote CI run has ever happened — the classification below is
CI-verified-locally (script on this host + containers), not CI-verified-remotely.**

## Built and executed here — verified

| Check | Result |
|---|---|
| `cmake --preset dev && cmake --build` | clean |
| `cmake --preset strict` (full warning matrix, `-Werror`) | clean |
| `cmake --preset fallbacks` (`std::expected` fallback path) | clean |
| `vitals_tests` (dev / strict / fallbacks) | **376 passed, 0 failed** in each |
| `ctest --test-dir build/strict` | 1/1 suite passed |
| ASan (`detect_leaks=1`) | 376 passed, 0 findings |
| UBSan (`halt_on_error=1`) | 376 passed, 0 findings |
| TSan (`halt_on_error=1`) | 376 passed, 0 findings |
| C++26 opt-in (`-DVITALS_CXX_STANDARD=26`) | build clean, 376 passed |
| Fuzz parsers + pty input parser, `VT_FUZZ_ITERS=100000` | passed |
| Guardrails fail on planted violations | `fopen(`, `kill(` and `htons(` each detected, then removed |
| pty dashboard smoke, 117 checks | all passed on the dev and release binaries |
| Desktop smoke (real ptyxis window, AT-SPI) | all 3 checks passed |
| `vitals info`, `--plain`, `--json`, `--only`, `--explain` | run against this host |
| Exit codes 0 / 1 / 2 / 3 and closed-pipe quiet exit | process-level tests |
| Release build | 815 KiB, stripped 728 KiB (target < 3 MiB) |
| Ubuntu 24.04 x86_64 container: strict build + tests | **376 passed** |
| Alpine 3.22 x86_64 (musl) static: build + tests | **376 passed**, `file` statically linked, `ldd` not a dynamic executable, `info --json` valid on the host |
| Idle cost, 90 s run, pty 120×40 | **0.49 %** of one core, 6.0 MiB peak RSS |
| Idle cost, 90 s in a real ptyxis window | 0.63 % of one core, 6.7 MiB RSS |

### How the sanitizers were unblocked

The runtime libraries are not installed and there is no root. The Fedora RPMs
were downloaded and extracted into `/tmp/opencode/rpms`, and the build picks
them up through `VITALS_SANITIZER_LIB_DIR`:

```sh
dnf download --destdir /tmp/opencode/rpms libasan libubsan libtsan
cd /tmp/opencode/rpms && for f in *.x86_64.rpm; do rpm2cpio "$f" | cpio -idm -D x; done
# The runtime RPMs ship only the versioned sonames; -lasan needs the unversioned
# names, because the host GCC's libasan.so points at a runtime path that is not
# installed. These symlinks satisfy both the linker and the loader.
cd x/usr/lib64
ln -sf libasan.so.8.0.0 libasan.so && ln -sf libtsan.so.2.0.0 libtsan.so && ln -sf libubsan.so.1.0.0 libubsan.so
export VITALS_SANITIZER_LIB_DIR=/tmp/opencode/rpms/x/usr/lib64
export LD_LIBRARY_PATH=$VITALS_SANITIZER_LIB_DIR
cmake --preset asan && cmake --build --preset asan && ./build/asan/vitals_tests
```

This is a local verification method, not a supported installation.

### Defects verification found

1. **TSan: use-after-close on the notification eventfd.** The descriptor was
   owned by `Sampler`; when a worker was detached because it was blocked in a
   syscall, the destructor could close the fd while that thread still wrote to
   it. Ownership moved into `Sampler::Shared`, which the detached worker keeps
   alive (`src/sampling/sampler.cpp`).
2. **The JSON document was structurally invalid whenever sensors were
   present** (`"value":"temperatures":[...]`). The section writer was missing
   its object braces. The pty smoke could not see it and no unit test parsed the
   whole document, so `tests/test_json_contract.cpp` now contains a strict
   recursive-descent JSON validator and parses the document for every section
   combination and for hostile strings. The test fails on the reintroduced bug.
3. **ASan: heap-use-after-free in the dashboard help overlay.** `help_text()`
   returned an owning `std::string` while `DashboardState::help` is a
   `std::string_view`, so `state.help = help_text();` left a view into freed
   memory. `help_text()` now builds its immutable text once in a function-local
   static and returns a view, and a `static_assert` in
   `tests/test_dashboard.cpp` keeps the owning return type from coming back.
4. **ASan: stack-use-after-scope in the `--only` CLI test** (ui-shell-and-config
   first run). The test bound a `const std::string&` to the `message` member of
   the temporary `Parsed` that `parse_args` returns, so the next line read
   freed stack. The product code was clean; the test now binds the `Parsed` to
   a named local first — the same discipline the harness comment requires.
5. **P1: the help, explain and core-detail overlays never cleared their
   interior** (UX audit, dashboard-render-fixes). They drew a border and text
   lines over the live panels, so process rows, `GiB` gauges, `PID`/`USER`
   headings and panel borders showed through the "replaced" view — at 100×24
   the footer even printed the hidden-panel note inside the keys list. The
   overlays now fill their interior with the canvas style before drawing.
   `tests/test_dashboard.cpp` asserts the interior holds only overlay text, and
   `tests/monitor_smoke.py` asserts no panel token appears inside the boxes on
   the real binary; with the fill removed, five unit tests and the pty bleed
   checks fail.
6. **P1: the CPU fell to its summary tier (0 shown) while the heat strip fit**
   (UX audit, dashboard-render-fixes). On this 8-thread host the dashboard
   printed `0/8 shown` at 80×24 and 80×20 because the height-sacrifice loop
   spent the CPU budget before disk and network compacted — a conformance
   failure against the spec's 80×24 heat-strip requirement, not a taste issue.
   The narrow sacrifice order now compacts disk/net first and refuses to shrink
   the CPU below the heat tier until the process table and the summaries are
   gone; `tests/test_dashboard.cpp` renders an 8/32/128/256-core matrix at
   60×14–200×52 and fails on the old order, and the pty smoke reproduces it on
   the real host (`summary tier instead ... where the strip fits`).

## Many-core CPU view — measured matrix

The CPU panel chooses its representation from core count, interior width and
the content-row budget (`clamp(interior / 3, 3, 16)`). Measured by rendering the
synthetic fixture through `plan_layout` and `build_dashboard`:

| Cores | 80×24 | 120×40 | 240×60 | 318×80 |
|---|---|---|---|---|
| 8 | cells tier2, 2 rows | cells tier2, 4 rows | cells tier2, 2 rows | cells tier2, 2 rows |
| 16 | cells tier1, 4 rows | cells tier2, 8 rows | cells tier2, 6 rows | cells tier2, 4 rows |
| 32 | cells tier0, 4 rows | cells tier1, 11 rows | cells tier2, 11 rows | cells tier2, 8 rows |
| 64 | heat, 2 rows (S0/S1) | heat, 2 rows (S0/S1) | cells tier1, 13 rows | cells tier2, 16 rows |
| 128 | heat, 2 rows (S0/S1) | heat, 4 rows (S0/S1) | heat, 2 rows (S0/S1) | cells tier0, 15 rows |
| 256 | heat, 4 rows (S0/S1) | heat, 6 rows (S0/S1) | heat, 4 rows (S0/S1) | heat, 4 rows (S0/S1) |

`cells tier2` = label + bar + percent + frequency; tier1 = label + percent +
frequency; tier0 = label + percent. Heat rows are one glyph per core; `S0/S1`
means grouped by the two synthetic sockets, and the ungrouped one-row form is
chosen when socket groups would not fit. A summary states `shown/total` once
(in the summary row, not repeated in the title badge), lists the three busiest
cores, and names the key that opens the per-core detail view; it is never
silent about the hidden count.
`Enter` on the focused CPU panel lists every core with package, core, usage,
frequency and cpuset membership, and scrolls to the last one at 256 cores.

The same fixture (`tests/fake_snapshot.hpp::fake_machine`) drives the coverage,
glyph-set, cpuset, detail-view and 60/80/120/240 invariant tests, so none of
these measurements requires a many-core host.

### Render budget (release, 256 cores at 120×40)

`build/bench_cores` (disposable): 2,100 iterations of `plan_layout` +
`build_dashboard` + a full `render_frame` encode. The fixture speaks through
both context cards (four GPU adapters, container with cgroup limits), so the
measured frame includes them. The 2026-11-29 wide-layout rework (gauge column
`clamp(width/3, 50, 100)`, capped card filler, canvas remainder) is included.

| Measure | Result | Budget |
|---|---|---|
| layout + frame + encode | **0.33–0.43 ms/frame** (desktop load average ~3.4 during the run; 0.29 ms was measured idle earlier the same day) | ≤ 1 ms |
| peak `VmRSS` of the benchmark process | **4.7 MiB** | ≤ 8 MiB |
| stripped release binary | **728 KiB** | ≤ 800 KiB |

## Wide-layout balance and filter visibility — measured

Reproduced before fixing, verified after (all frames rendered by
`plan_layout` + `build_dashboard`, no /proc):

| Property | Before | After | Verified by |
|---|---|---|---|
| Gauge column at 180×50 | 50 of 180 columns (28 %) | 60 (33 %) | plan test (50→60→73→80→100 across 110/180/220/240/300) |
| Gauge column at 240×60 | 60 (25 %) | 80 (33 %) | plan test; disk rates fit the wider column |
| NETWORK box, 1 interface, 180×50 | 34 bordered rows, 95 % blank | 3 rows (its data) + 31 rows of plain canvas | unit + canvas-renders-nothing test |
| Card growth | leftover to one card, unbounded | every card capped at its data max | filler-caps test with sensors/GPU speaking |
| Filter mode visibility | none (mode invisible on screen) | footer `filter: text_ · Enter apply · Esc cancel` while typing | unit + pty (prompt shows, q types as text, Esc restores) |
| Accepted filter | invisible once accepted | process badge names it (`100 procs · filter: nginx`) until cleared | unit + pty |

## Narrow-layout sacrifice order — measured (dashboard-render-fixes)

Reproduced before fixing, verified after. The 80-column rows are pty captures of
the release binary on this 8-thread host; the core-count rows render the
synthetic fixture through `plan_layout` + `build_dashboard`:

| Property | Before | After | Verified by |
|---|---|---|---|
| 8 cores at 80×24, real host | summary tier, `0/8 shown`; disk and network full panels | cells (bar + percent + frequency, 2 rows); disk/net one-line summaries | pty smoke — fails on the old build |
| 8 cores at 80×20, real host | summary tier, `0/8 shown` | cells, 1 row | pty smoke |
| 128 cores at 80×24 | summary tier, `0/128 shown` + hot 3 | heat, 2 rows (S0/S1) | unit matrix |
| 256 cores at 60×10 | summary tier, `0/256 shown` + hot 3 | heat needs 4 rows and does not fit: summary `0/256 shown`, `Enter detail` named | unit matrix |
| Shown count | `0/8 shown` in title badge and summary row | badge `8 cores`; summary owns the single count | unit (`shown` appears once in the panel) |
| Bars at 8 % on a 4-cell track | empty bar beside "8%" | at least one filled cell; exact zero stays empty | unit table (0/1/8/50/100 %, widths 4 and 11, both glyph modes) |
| Sensor card with stopped fans | 7-row card for 3 readings, 2 blank interior rows | card height equals rendered rows, no blank row | unit fixtures at 200×52/120×40 + pty |
| Help view | alias keys listed twice, modes interleaved, interior `KEYS` heading | one row per action per mode, grouped, border titles the view | unit (each action once) + pty paging |

## Data surfaces — rendered where the sampler already measured

Every card below is fed by a `Snapshot` field that existed before this change;
nothing new is collected. Measured on this host (2 GPU adapters, bare-metal
environment, no battery) plus synthetic fixtures:

| Surface | Rule | Verified by |
|---|---|---|
| GPU card | one line per adapter (`vendor model (driver)` when known, `vendor device_id (driver)` otherwise), `+N more adapters` past the row cap; hidden before sensors | 16 unit tests incl. 1/4/6/10 adapters and hostile strings; pty host-conditional assertions |
| Environment strip | `container · docker · mem limit … · cpu limit …`; absent on bare metal with no limits; planner-owned presence | unit fixtures (container/VM/WSL/limit-only); CPU panel byte-identity test; pty bare-metal assertion |
| Disk throughput | `r … w …` after the capacity tail when the rate window exists; dropped by width before the bar; no placeholder on the first tick | golden frames at 80×24 (shown) and 120×40 (narrow left column drops them) |
| Network diagnostics | `err N` text only when `rx_errs + tx_errs > 0` (Warn role, text not colour alone); IPv6 column at interior ≥ 96 cells, blank in place when an interface has none | unit tests incl. overflow + idle dimming; wide 160×23 vs 80×24 |
| Battery time | `format_duration(seconds_left)` appended in card and strip; absent estimate renders no duration | unit tests with and without the estimate |
| Sensor age | SENSORS title badge `age_text(sensors_age)`, exactly the process badge's shape | unit tests fresh (no badge) and 8 s stale |
| Scan overflow | process badge composes `447 procs (+12 dropped)  5s` only when `dropped > 0` | unit tests for 0, non-zero, combined with age |
| Sacrifice order | environment → gpu → sensors → the existing order; the footer names what was hidden | hidden-order unit test at 60×10; pty 80×24 assertion |

The planner owns presence (`gpu_speaks` / `environment_speaks`): no region is
allocated for a silent source, so no card renders a placeholder, and a source
that dies mid-session disappears at the next plan.

## Container targets — verified

Three matrix rows were produced by running the project in containers, not by
asserting that it should work:

| Target | Method | Result |
|---|---|---|
| Ubuntu 24.04 x86_64 | `docker run ubuntu:24.04`, `build-essential cmake ninja-build`, strict CMake build + tests | 272 passed; `--version` and `info --json` correct |
| Alpine 3.22 x86_64, musl static | `docker run alpine:3.22`, `cmake --preset musl-static` (`-static`), tests inside; artifact verified on the host | 272 passed; statically linked; `ldd` reports a static executable; `info --json` parses |
| Fedora 44 x86_64 (host) | dev / strict / fallbacks / sanitizers / pty / desktop | see the tables above |

Reproduce the musl row with `tests/musl_static_smoke.sh` (skips cleanly without
Docker). The `musl-static` preset is the same build the script runs; the
container is only the toolchain.

## aarch64 — blocked, with the exact evidence

Four routes were attempted:

```
$ docker run --rm --platform linux/arm64 alpine:3.22 uname -m
exec /bin/uname: exec format error

$ ls /proc/sys/fs/binfmt_misc/
register  status                       # no qemu-aarch64 handler

$ sudo -n true
sudo: a password is required

$ qemu-aarch64-static -L /tmp/opencode/armroot2 /tmp/opencode/armroot2/usr/bin/g++ helloworld.cpp
g++: fatal error: cannot execute '.../cc1plus': posix_spawn: Exec format error
```

- Without a binfmt handler, an arm64 container image can be pulled but not run.
- Registering the handler or installing a cross sysroot needs root; this account
  has no passwordless sudo.
- The qemu-user fallback runs the arm64 `g++` driver but cannot start its child
  processes, so it cannot compile anything even with a complete arm64 userland
  cross-installed via `apk --root --arch aarch64`.
- Fedora publishes no `libstdc++-devel.aarch64`, so the glibc cross compiler has
  no target C++ headers either.

Task 9.2 stays open. It cannot be completed from this host without a root
capability the user has not granted.

## Five-target matrix (9.4)

| Target | Status |
|---|---|
| Ubuntu x86_64 | **verified** (container, 272 tests) |
| Alpine musl static x86_64 | **verified** (container, 272 tests) |
| Ubuntu aarch64 | **blocked** (binfmt + root; see above) |
| macOS 14 arm64 | **unverified** — no macOS host, SDK or runner |
| macOS 13 x86_64 | **unverified** — same |

The matrix is therefore 3 of 5, and not green. 9.4 stays open.

## pty-driven dashboard checks — verified

`python3 tests/monitor_smoke.py build/dev/vitals` replays the pty byte stream
into a screen model and asserts what a user would see:

- panels, header (host, OS, load, uptime, active interval), PID column
- alternate screen and hidden cursor
- pause with the timestamp of the frozen sample
- filter no-match state and clearing it
- sort glyph moving between columns and reversing
- help overlay listing every binding and hiding the data panels; paging to the
  detail bindings at the end of the table
- per-core detail overlay: Enter opens it, `G` reaches the last host core, the
  mouse cannot act behind it, and `q` closes it without quitting
- theme toggle, panel focus by key and by mouse click, header click sorting
- short terminal: disk and network summarised, nothing clipped, width respected
- below-minimum size message, and restoring the layout afterwards
- `q` exits 0; SIGINT, SIGTERM, SIGHUP each restore the cursor and leave the
  alternate screen; injected startup failure restores and exits 1

This test found three real defects during implementation: the footer wiping the
frame with `Frame::fill`, an `Esc` that could never close the filter because it
was always treated as the start of a sequence, and a mouse test assumption that
was simply wrong (the click landed on the CPU panel).

## Real desktop — verified, with stated limits

`tests/desktop_smoke.sh` launches `vitals monitor` in a real ptyxis window and
verifies through `agent-desktop` (AT-SPI) that the window appears, the process
survives, and the window disappears when the process exits. Passed here.

What this cannot verify on GNOME/Wayland: VTE does not expose the terminal
buffer through AT-SPI, `focus-window` and per-window `screenshot` are refused,
and `press --app` needs the window to be active. Content assertions therefore
stay in the pty test; the desktop test covers launch/lifecycle only.

## Not verified — environment or scope limits

| Area | Status |
|---|---|
| macOS parsers and sources (3.8, 4.10) | **not implemented**. No macOS host, SDK or CI runner; shipping ~300 lines of uncompiled adapter code was rejected. |
| aarch64 build (9.2) | **blocked**: no binfmt handler for arm64 containers, no passwordless sudo to register one, qemu-user cannot spawn the compiler's children, and Fedora publishes no aarch64 C++ headers. Exact outputs above. |
| Five-target matrix (9.4) | **not green**: 3 of 5 targets verified (Ubuntu x86_64, Alpine musl static, host Fedora); aarch64 blocked, macOS unverified because no macOS host or runner exists. |
| Dashboard golden frames at every size | covered by assertions over the rendered text at 60×10, 72×20, 80×24, 120×40, 220×50 and the 8–256 core matrix at 80×24, 120×40, 240×60 and 318×80, not by stored golden files. |
| Unicode width beyond the constexpr tables | wide/combining handled; ZWJ emoji clusters are approximated (documented in the design). |

## Measurements

CPU: ticks delta from `/proc/<pid>/stat` fields 14+15 divided by
`sysconf(SC_CLK_TCK)` and elapsed wall time. RSS: peak `VmRSS` from
`/proc/<pid>/status`, sampled every 10 s. Interval 1 s, release binary,
`--no-mouse` in the pty run.

The earlier 1.94 % figure came from a build that scanned processes every tick,
read `hwmon` every tick, re-read the mount table every tick and polled the UI
every 60 ms. The current figures come from the tiers and caches described in the
design (L4), an eventfd instead of polling, and a single-read proc helper.

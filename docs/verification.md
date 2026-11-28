# Verification report

Date: 2026-11-29. Host: Fedora 44, x86_64, GCC 16.2.1, CMake 4.3.0, Ninja 1.13.
No macOS host, no aarch64 sysroot with C++ headers, no musl-built libstdc++.

Every row below was produced by a command in this repository on this host. Where
something could not be verified, it says so instead of implying success.

## Built and executed here — verified

| Check | Result |
|---|---|
| `cmake --preset dev && cmake --build` | clean |
| `cmake --preset strict` (full warning matrix, `-Werror`) | clean |
| `cmake --preset fallbacks` (`std::expected` fallback path) | clean |
| `vitals_tests` (dev / strict / fallbacks) | **272 passed, 0 failed** in each |
| `ctest --test-dir build/strict` | 1/1 suite passed |
| ASan (`detect_leaks=1`) | 272 passed, 0 findings |
| UBSan (`halt_on_error=1`) | 272 passed, 0 findings |
| TSan (`halt_on_error=1`) | 272 passed, 0 findings |
| C++26 opt-in (`-DVITALS_CXX_STANDARD=26`) | build clean, 272 passed |
| Fuzz, `VT_FUZZ_ITERS=100000` | passed (10.6 s) |
| Guardrails fail on planted violations | `fopen(`, `kill(` and `htons(` each detected, then removed |
| pty dashboard smoke, 56 checks | all passed on the dev and ASan binaries |
| Desktop smoke (real ptyxis window, AT-SPI) | all 3 checks passed |
| `vitals info`, `--plain`, `--json`, `--only`, `--explain` | run against this host |
| Exit codes 0 / 1 / 2 / 3 and closed-pipe quiet exit | process-level tests |
| Release build | 802 KiB, stripped 716 KiB (target < 3 MiB) |
| Ubuntu 24.04 x86_64 container: strict build + tests | **272 passed** |
| Alpine 3.22 x86_64 (musl) static: build + tests | **272 passed**, `file` statically linked, `ldd` not a dynamic executable, `info --json` valid on the host |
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

### Defects the sanitizers and the JSON check found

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

## Many-core CPU view — measured matrix

The CPU panel chooses its representation from core count, interior width and
the content-row budget (`clamp(interior / 3, 3, 16)`). Measured by rendering the
synthetic fixture through `plan_layout` and `build_dashboard`:

| Cores | 80×24 | 120×40 | 240×60 | 318×80 |
|---|---|---|---|---|
| 8 | cells, 1 row | cells tier2, 2×4 | cells tier2, 3×3 | cells tier2, 3×3 |
| 16 | heat, 1 row (ungrouped) | cells tier2, 2×8 | cells tier2, 2×8 | cells tier2, 3×6 |
| 32 | heat, 1 row | cells tier1, 3×11 | cells tier2, 2×16 | cells tier2, 3×11 |
| 64 | heat, 1 row | heat, S0/S1 in 2 rows | cells tier0, 6×11 | cells tier1, 4×16 |
| 128 | summary, 0/128 shown + hot 3 | heat, S0/S1 in 4 rows | heat, 4 rows | heat, 4 rows |
| 256 | summary, 0/256 shown + hot 3 | heat, S0/S1 in 6 rows | heat, 6 rows | heat, 6 rows |

`cells tier2` = label + bar + percent + frequency; tier1 = label + percent +
frequency; tier0 = label + percent. Heat rows are one glyph per core; `S0/S1`
means grouped by the two synthetic sockets, and the ungrouped one-row form is
chosen when socket groups would not fit. A summary states `shown/total` and
lists the three busiest cores; it is never silent about the hidden count.
`Enter` on the focused CPU panel lists every core with package, core, usage,
frequency and cpuset membership, and scrolls to the last one at 256 cores.

The same fixture (`tests/fake_snapshot.hpp::fake_machine`) drives the coverage,
glyph-set, cpuset, detail-view and 60/80/120/240 invariant tests, so none of
these measurements requires a many-core host.

### Render budget (release, 256 cores at 120×40)

`build/bench_cores` (disposable): 2,100 iterations of `plan_layout` +
`build_dashboard` + a full `render_frame` encode.

| Measure | Result | Budget |
|---|---|---|
| layout + frame + encode | **0.32 ms/frame** | ≤ 1 ms |
| peak `VmRSS` of the benchmark process | **4.5 MiB** | ≤ 8 MiB |
| stripped release binary | **716 KiB** | ≤ 800 KiB |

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

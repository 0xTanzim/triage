# ADR-0002: C++26 for triage, not Rust

- **Status:** accepted (2026-12-01; updated 2026-12-02 for single-worker sampler and Clang sanitizers)
- **Decides:** the implementation language of `triage`.
- **Decision:** C++26 only. No Rust rewrite and no mixed C++/Rust build for v2.
- **Related:** `docs/adr/0001-tui-technology.md` decides the terminal backend and
  renderer, not the language. This ADR is the language decision.

## Context

`triage` is a Linux system monitor with an unusually specific execution
environment:

- one long-running process: a UI thread plus one `"triage:sampler"` worker thread;
- a read-only `/proc` and `/sys` data plane;
- direct terminal ownership: `termios`, `ioctl(TIOCGWINSZ)`, `poll`,
  `eventfd`, raw ANSI output and guaranteed terminal restore;
- a `pidfd`-based signal path that must verify `(pid, starttime)`;
- optional runtime `dlopen` of NVML, never a build dependency;
- no third-party dependencies, including test-only dependencies;
- no garbage collector, bounded allocations and no background work beyond the
  sampler;
- a static-musl build on Alpine edge;
- ASan, UBSan, TSan and a `-Werror` warning matrix as release gates;
- rootless operation, with permission-denied data rendered as unavailable, not
  as zero.

The language question is therefore not "which language has the nicest
ecosystem?" It is "which language lets this program own these boundaries
directly, portably and verifiably?" C++26 is the better fit for those
boundaries. Rust is a strong language, but the parts of this program where Rust
is strongest are not the parts that dominate its risk.

## Decision

Use C++26 for the monitor. Keep the POSIX surface in C++ with the system
headers that define the platform ABI. Do not introduce a Rust component, a
Rust static library, or a mixed build.

If a pure-Rust implementation is ever wanted, it should be a separate v3
against the same observable behavior contract, not a second language inside
this binary.

## Why C++26 fits this project

### 1. The platform interfaces are native C++ headers, not a foreign ABI

The code needs the following interfaces in the same process:

| Need | C++26 source | What it gives |
|---|---|---|
| Terminal mode and size | `<termios.h>`, `<sys/ioctl.h>` | The libc's own `termios`, `winsize` and ioctl numbers |
| Readiness and wakeups | `<poll.h>`, `<sys/eventfd.h>` | Direct `poll`/`eventfd`; no event-loop framework |
| Signals and terminal restore | `<signal.h>`, `sigaction` | Async-signal-safe flags plus RAII cleanup |
| Mount/filesystem data | `<sys/statvfs.h>`, `<sys/stat.h>` | Native `statvfs`/`stat` layout |
| Interface enumeration | `<ifaddrs.h>`, `<net/if.h>` | Native `getifaddrs` records |
| Dynamic NVML load | `<dlfcn.h>` | `dlopen`/`dlsym` without a wrapper crate |
| Process signalling | `syscall(SYS_pidfd_open, ...)` | Direct pidfd path |
| `/proc` and `/sys` | POSIX file APIs | Ordinary files and directories |
| Lazy process iteration | `std::generator` (C++26) | A lazy, allocation-controlled record stream |

These are not incidental details. They are the product. A wrong `termios`
layout or ioctl number corrupts the terminal; a wrong `statvfs` layout reports
false disk data; a wrong `ifaddrs` layout loses interfaces. C++ uses the
platform's own declarations, so the compiler and libc agree by construction.

### 2. C++26 provides the reliability vocabulary without a runtime

The implementation already uses, and the build requires:

- `std::expected` for fallible collection without exceptions as control flow;
- `std::format` / `std::print` for bounded, type-safe text construction;
- `std::span` and `std::string_view` for non-owning views with explicit
  lifetimes;
- `std::generator` for lazy `/proc` and `/sys` walks;
- `std::chrono` for the tiered sampling deadlines;
- `constexpr` and templates for compile-time checked tables and format helpers;
- RAII for file descriptors, terminal state, pidfds and sampler lifetime.

None of this needs a garbage collector, a runtime, a package manager or an
async executor. Destruction order is deterministic. A failed read is an absent
`Metric<T>`, not an exception crossing a callback boundary or a zero value.
C++26 makes that style direct rather than approximated.

C++26 is fixed as the baseline rather than "whatever the compiler defaults
to". The code does not have to guard the library features above with vendor
feature-test macros, and `CMakeLists.txt` refuses to configure a weaker
dialect. Some of the vocabulary (`expected`, `format`, `span`, `generator`)
originates in C++20/23; the C++26 requirement is a contract that the whole
current library surface is present, not a claim that every C++26-only facility
is used today. C++26-only facilities such as `std::inplace_vector` or
`std::submdspan` can then be adopted without changing the build contract.

### 3. The memory model matches the actual concurrency

The concurrency model is deliberately small: one `"triage:sampler"` worker schedules
its own ticks, publishes an immutable `shared_ptr<const Snapshot>`, and frees
snapshots retired by the UI thread so cross-thread allocations stay on the
worker's arena. There is no task graph, no work stealing, no shared mutable domain
model and no async runtime.

C++ expresses this with `std::atomic`, `std::mutex`, `std::condition_variable`
and immutable snapshots. The ownership rule is explicit: the sampler owns the
baseline state; the UI owns the frame buffer; shared snapshots are immutable.
Rust would make some of those relationships easier to encode in the type
system, but it would not change the design or remove the need to verify the
sampler/UI handoff with TSan.

### 4. The build and verification stack is native to the same toolchain

The verified matrix is:

- GCC 16.2.1 with `-std=c++26`, `-Wall -Wextra -Wpedantic -Werror` and
  conversion/old-style-cast/shadow checks;
- GCC ASan, UBSan and TSan on the same source and build system;
- CMake presets for dev, strict, fallbacks, release and sanitizers;
- a static-pie musl build with GCC 15.2 on Alpine edge;
- a pty smoke test replaying the real escape stream;
- a real-desktop lifecycle smoke through AT-SPI.

C++ gets all of this from the compiler and the operating system. There is no
second compiler, runtime or package manager to keep in sync with the release
binary. The sanitizer flags are stable compiler options, not a separate
toolchain channel.

### 5. The renderer is a pure grid, not a framework problem

`src/render/` turns `Snapshot + CockpitState` into a `Frame` of cells. The
driver diffs the frame and writes the minimum escape stream. The renderer has
no clock, no I/O and no terminal calls. This is a data-structure problem:
strings, spans, rectangles and a cell grid.

C++ gives direct control over allocation, object layout and buffer reuse for
that grid. Rust could implement the same design, but the TUI ecosystem that
would make Rust attractive (`ratatui`, `crossterm`, etc.) is exactly what the
zero-dependency rule excludes. Without those crates, both languages are doing
the same cell-grid and width-handling work.

### 6. Support, packaging and debugging stay on one toolchain

The shipped artifact is one static binary built by GCC, inspected with the same
binutils, debugged with the same DWARF tooling, profiled with the same
`perf`/`gdb`/`valgrind` surface, and checked by the same sanitizer runtime.
There is no language runtime, no package manager at run time, no interpreter
and no second standard library to audit.

Rust has excellent tooling too, but under this project's rules its most useful
parts are unavailable: Cargo's dependency resolution is irrelevant when no
crates are allowed, and the crate ecosystem is exactly where the POSIX and TUI
wrappers live. What remains is a Rust toolchain plus a hand-written libc layer,
verified by a separate sanitizer story. That is more support surface for the
same product.

### 7. A language change is not a portability plan

`triage` is Linux-only because of `/proc`, `/sys`, `termios`, `pidfd` and
hierarchical cgroups — not because of C++. Rust would not make macOS or Windows
work; those platforms still need a new data source and terminal backend behind
the same `Capabilities`/driver seam described in ADR-0001. Choosing Rust to
"get portability" would therefore buy nothing without the platform work that
actually delivers it.

## Where a Rust implementation would face real problems

This is not a claim that Rust cannot implement a terminal monitor. It can.
These are the specific costs and risks for *this* program under *these*
constraints.

### 1. The zero-dependency rule versus Rust's standard library

Rust's `std` covers files, threads, `Result`, formatting and basic Unix file
descriptors. It does not provide:

- `termios` get/set or `ioctl(TIOCGWINSZ)`;
- `poll`, `eventfd`, `sigaction` or `pidfd_open`/`pidfd_send_signal`;
- `statvfs`, `getifaddrs`, `sysconf` or `uname`;
- `dlopen`/`dlsym`.

The normal Rust answer is `libc`, `nix`/`rustix`, `signal-hook`, `mio` or
`libloading`. Those are third-party crates. Using them violates the project's
dependency rule. Not using them means hand-writing the C ABI:

- redeclare `termios`, `winsize`, `statvfs`, `ifaddrs` and `sigaction`;
- redeclare ioctl numbers, syscall numbers and platform constants;
- add `unsafe extern "C"` declarations for every call;
- keep those layouts correct across glibc, musl and architectures.

That is not "Rust without unsafe". It is a hand-maintained libc binding layer
inside the product, with more unsafe code than the current C++ interface and
more ABI risk. The alternative — adding crates — breaks a rule that exists to
keep the binary auditable and buildable without a network dependency graph.

### 2. Rust's safety guarantee stops at the syscall boundary

The risky operations in this product are not linked-list manipulation. They
are:

- passing a correctly laid-out `termios` to `tcsetattr`;
- issuing an ioctl with the correct request number;
- receiving `ifaddrs` pointers and walking them without a lifetime mistake;
- opening a pidfd and delivering a signal to the exact process instance;
- calling into a vendor NVML library through `dlsym`;
- restoring the terminal from a signal path.

In Rust these are still `unsafe` FFI. The borrow checker cannot prove that a
`winsize` pointer is valid for an ioctl, that an NVML function pointer has the
right signature, or that a `/proc` file did not change between `read` calls.
Rust removes some classes of bugs; it does not remove the classes that dominate
this program.

### 3. The platform ABI becomes application code

C++ includes the system's definitions. Rust without `libc` must reproduce them.
The failure mode is not a compile error on the development host; it is a
miscompiled struct on a different libc or architecture, discovered at runtime
as a corrupted terminal or wrong measurement. This directly conflicts with the
project's "never invent a measurement" and terminal-restore guarantees.

### 4. Sanitizer and warning coverage would be toolchain-gated

The release gate is not only "it compiles". It is:

- ASan with leak detection;
- UBSan with halt-on-error;
- TSan with halt-on-error;
- `-Werror` with conversion and old-style-cast checks;
- a musl static build.

In C++ these come from the same GCC toolchain used to build the product. In
Rust, the equivalent sanitizer flags are not part of the stable compiler
surface in the same way; using them means pinning a nightly/toolchain-specific
configuration, or accepting weaker runtime verification. That is a support and
reproducibility regression for a project whose correctness claims depend on
those sanitizers.

### 5. Signal-handler and terminal-restore constraints do not disappear

The monitor installs handlers for `SIGINT`, `SIGTERM`, `SIGHUP` and `SIGWINCH`.
The handler may only touch async-signal-safe state. Terminal restore must run
on every exit path. Rust's type system does not make `sigaction` async-signal-
safe rules automatic; the handler still has to be written to the same
constraints, through FFI. C++ at least keeps the handler and the `termios`
state in the same language and the same RAII guard.

### 6. A mixed build is worse than either pure choice

A C++/Rust split would add:

- an FFI boundary for snapshots, strings, spans and callbacks;
- two toolchains and two dependency policies;
- two static-link and symbol-visibility stories;
- another place where the "escape sequences only in `src/terminal/`" guardrail
  and the read-only guardrail must be enforced;
- two debugging and sanitizer workflows for one process.

There is no product capability that this split buys. It increases the number
of boundaries the project must verify.

## What Rust genuinely improves

This ADR should not pretend the comparison is one-sided:

- compile-time prevention of use-after-free, double-free and many aliasing
  bugs;
- `Send`/`Sync` making cross-thread ownership violations harder to write;
- exhaustive `enum` matching and `Result` propagation;
- Cargo's reproducible dependency resolution and test runner;
- a strong ecosystem for parsing and network services.

Those are real advantages. They are why Rust is the right default for many new
systems. They are not sufficient here because the product deliberately refuses
the ecosystem, owns a small amount of unsafe platform code, and already
enforces its memory and concurrency rules with RAII, immutable snapshots,
sanitizers and tests.

## What C++ costs, and how this project controls it

C++ does not give memory safety for free. The project accepts that cost and
controls it explicitly:

- no owning raw pointers in the domain model; ownership is `unique_ptr` /
  `shared_ptr` / value types;
- `std::span` and `std::string_view` are non-owning by contract, with lifetime
  rules stated at the boundary;
- `std::expected` for fallible operations instead of sentinel values;
- RAII for every file descriptor, terminal state and pidfd;
- immutable `shared_ptr<const Snapshot>` for cross-thread data;
- ASan, UBSan and TSan on every relevant change (Clang 22.1.8 out of the box, or GCC 16 with `TRIAGE_SANITIZER_LIB_DIR`);
- 294 unit, fuzz and guardrail tests, up to 100 pty checks, a real-desktop smoke and `-Werror` warning gates;
- `-Werror` and a strict warning set, not "warnings are advisory".

That is the trade: C++ requires discipline, but it keeps the platform boundary
direct, the runtime absent and the verification toolchain unified. Rust would
move some of that discipline into the compiler while moving the platform
boundary into handwritten unsafe FFI.

## Decision matrix

| Requirement | C++26 | Rust without crates | Rust with crates |
|---|---|---|---|
| Direct `termios`/ioctl | System headers | Manual ABI + `unsafe` | `libc`/`nix` dependency |
| `poll`/`eventfd` | System headers | Manual ABI + `unsafe` | `mio`/`nix` dependency |
| `sigaction`/terminal restore | System headers + RAII | Manual ABI + `unsafe` | `signal-hook` dependency |
| `statvfs`/`getifaddrs` | System headers | Manual ABI + `unsafe` | `nix` dependency |
| `dlopen` NVML | `<dlfcn.h>` | Manual ABI + `unsafe` | `libloading` dependency |
| pidfd signal | `syscall(2)` | Manual syscall + `unsafe` | `rustix` dependency |
| Zero third-party dependencies | Yes | Yes, but more unsafe code | No |
| Stable ASan/UBSan/TSan | GCC / Clang options | Toolchain-gated | Toolchain-gated |
| Static musl build | Verified on Alpine | Possible, must re-prove | Possible, must re-prove |
| Memory safety in domain logic | Discipline + sanitizers | Stronger by default | Stronger by default |
| Terminal/frame control | Direct | Direct | Framework may take over |

## Revisit triggers

Reconsider only if the conditions that drove this decision change:

1. The dependency rule changes and a vetted, stable POSIX/TUI crate set becomes
   acceptable.
2. Rust's sanitizer and static-musl tooling becomes the same kind of stable,
   first-class verification path that GCC provides here.
3. The platform layer moves behind a separate service or a pure-Rust v3, where
   the unsafe FFI boundary is isolated and measured rather than spread through
   the monitor.
4. A pure-Rust v3 is explicitly commissioned against the same behavior contract
   and the same pty/sanitizer/static-musl gates.

Until then, mixing languages or rewriting the current binary in Rust would add
boundaries without removing the hard ones. The decision remains C++26.

## Evidence in this repository

- `CMakeLists.txt` — configure-time C++26 requirement.
- `CMakePresets.json` — dev/strict/fallbacks/release/ASan/UBSan/TSan presets.
- `src/platform/linux/sources.cpp` — direct POSIX, `/proc`, `/sys`, `dlopen`
  and pidfd-facing sources.
- `src/terminal/` — the only escape-emitting module.
- `src/sampling/` — sampler subsystem, immutable snapshots and tiered collection.
- `src/app/signal.cpp` — pidfd signal path.
- `docs/adr/0001-tui-technology.md` — terminal backend/renderer decision.
- `docs/verification.md` — 294 unit/fuzz/guardrail tests, 100 pty checks,
  sanitizer results, static-musl check and measured steady-state cost.

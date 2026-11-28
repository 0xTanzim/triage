# Design

## Context

Greenfield project: `openspec/` exists; there is no source, build system or test suite. Development host: Fedora 44, x86_64, GCC 16.2.1, CMake 4.3, Ninja 1.13, `xterm-256color` with truecolor. No Clang and no macOS/aarch64 hardware locally, so those targets are CI-verified only.

Requirements: `specs/`. Motivation: `proposal.md`. This document is the low-level design: it defines the layers bottom-up, the contracts at each boundary, the modern-C++ features actually used (and the ones deliberately refused), the patterns that earn their place, and the edge cases each layer must survive.

## Goals / Non-Goals

**Goals**

- Every layer independently compilable and testable, built from primitives upward.
- Failure modelled in the type system: impossible states unrepresentable, absence distinct from zero.
- Modern C++ used where it removes a class of bug, not where it decorates.
- A documented, testable answer for every edge case the platform can throw at us.
- Byte-identical output across locales; no dependency on external programs.

**Non-Goals**

- Process actions, GPU utilisation/clocks, SMART, per-process sockets, fan control, remote mode, config files, plugins, inline images, Windows/BSD, C++27.
- Reading process command lines or environments (privacy: they contain secrets).
- Full Unicode grapheme clustering (UAX #29). We implement a bounded, documented approximation.

## LLD — bottom-up

Dependencies point downward only. No layer includes headers from a layer above it.

```
L7 app      mode state machine, keymap table
L6 cli      parsing, exit codes, format selection
L5 render   frame, layout composite, diffing driver, terminal guard
L4 sampling snapshot assembly, jthread sampler, baselines
L3 sources  OS adapters + timeout/availability decorators
L2 parsers  pure byte-range → typed values
L1 prims    units, Metric, Result, formatting, sanitising
```

### L1 — Primitives and value semantics

```cpp
// units.hpp — distinct types; no implicit cross-unit arithmetic
struct Bytes      { std::uint64_t v; };
struct BytesPerSec{ double v; };
struct Hertz      { std::uint64_t v; };
struct Percent    { double v; };          // invariant 0 <= v <= 100
struct Celsius    { double v; };
struct Pid        { std::int32_t v; };

// Percent has no public constructor: it cannot be built from an invalid ratio.
static std::optional<Percent> Percent::of(std::uint64_t part, std::uint64_t total);
```

`Percent::of` returns `nullopt` when `total == 0`, which is the only way a percentage can be undefined. This removes the divide-by-zero class entirely rather than guarding it at each call site.

```cpp
enum class Availability : std::uint8_t {
  Available, NotExposed, NeedsRoot, PermissionDenied,
  UnsupportedPlatform, TransientFailure, ParseFailure
};
struct SourceId { std::string_view path; };   // static storage; no allocation

template <class T> class Metric {
public:
  static Metric ok(T v, SourceId s);
  static Metric absent(Availability why, SourceId s);   // requires why != Available
private:
  Metric(...);                                   // no other construction path
  std::optional<T> value_;
  Availability why_;
  SourceId source_;
};
```

Invariant enforced by construction: `value_.has_value() == (why_ == Available)`. There is no way to express "unavailable but looks like zero".

`Result<T>` is `std::expected<T, Failure>` where `Failure { Availability why; SourceId source; std::string detail; }`, with an `ostream`-based fallback under `__cpp_lib_expected` absence. Parsers and sources return `Result`; they do not throw.

Formatting lives here too, because every unit needs exactly one textual form: IEC sizes, hertz, percentages, durations, ISO 8601. Numbers use `std::to_chars` / `std::from_chars`, never `printf` or locale-aware streams. `sanitize_for_display()` and `display_width()` also live here: they are used by every renderer and must not be duplicated.

Complexity: all O(1) except formatting O(length). Allocation: none for `Metric`, `SourceId`, or number conversion; `Failure::detail` uses the small-string buffer where available.

### L2 — Parsers

Every parser is a total function over bytes:

```cpp
Result<CpuTimes>  parse_proc_stat (std::string_view);
Result<MemInfo>   parse_meminfo   (std::string_view);
Result<LoadAvg>   parse_loadavg   (std::string_view);
Result<ProcStat>  parse_proc_pid_stat(Pid, std::string_view);
Result<ProcStatus>parse_proc_pid_status(std::string_view);
Result<MountTable>parse_mountinfo (std::string_view);
Result<DiskStats> parse_diskstats (std::string_view);
Result<NetDev>    parse_net_dev   (std::string_view);
```

Contract for all of them: no I/O, no allocation beyond the returned value, no exceptions, single pass, bounded input (`kMaxSourceBytes = 1 MiB`; larger input is `ParseFailure`), and **any byte sequence returns Ok or ParseFailure** — never a crash, never an out-of-bounds read. That last clause is what makes fuzzing meaningful.

Parsing rules that exist because the naive version is wrong:

- `/proc/<pid>/stat`: field 2 is `comm` in parentheses and **may contain spaces and `)`**. Parse by finding the **last** `)` in the line, then split the remainder. This is the single most common procfs bug.
- `/proc/stat`: ignore unknown lines and extra fields (`guest`, `guest_nice`), require at least the four documented time fields, and accept any number of `cpuN` lines.
- `/proc/meminfo`: `Key: <number> kB`; convert with overflow-checked multiply; unknown keys ignored; missing `MemAvailable` falls back to `MemFree + Cached + SReclaimable` and is labelled as derived.
- `mountinfo`: field 5 is the mount point with octal escapes (`\040` space, `\011` tab, `\012` newline, `\134` backslash). Unescape in one pass; do not run a second decode over already-decoded text.
- `diskstats`: field count varies by kernel; require ≥ 14 fields and read only the documented offsets, otherwise `ParseFailure`.
- `net/dev`: interface names cannot contain `:` or `/` on Linux, so split at the first `:`; still sanitise the name for display.
- Numbers: `from_chars` on the exact byte range, no `strtoull` (locale, errno, and leading-whitespace surprises).

Complexity O(n) in input size. Fuzz harness targets: random bytes, truncated fixtures, fixtures with one field removed, and fixtures with adversarial `)` / `\` / `:` placement.

### L3 — Source adapters and decorators

An adapter is a thin object that performs the syscalls and hands raw bytes or typed records upward. It owns file descriptors, not policy.

```cpp
struct ProcStatSource {
  using value_type = CpuTimes;
  static constexpr SourceId id{"procfs:/proc/stat"};
  Result<CpuTimes> read(std::stop_token) const;
};
```

Cross-cutting behaviour is applied once, by decorators, rather than re-implemented per adapter:

```cpp
auto src = with_timing(with_availability(ProcStatSource{}, Availability::NotExposed));
```

- `with_timeout` — for pollable descriptors; not applicable to blocking `statfs`, which is covered by the L4 tick deadline.
- `with_availability` — maps `ENOENT`/`EACCES`/`EINVAL` to the right `Availability` and never to zero.
- `with_timing` — records collection duration for `--explain` and the stale marker.

Resource rules: every descriptor is owned by a `UniqueFd` (RAII, `close` in the destructor, move-only). Reads loop on `EINTR`, cap at `kMaxSourceBytes`, and treat a short read as EOF. `/proc/<pid>` access uses `openat` against a held `/proc` dirfd so a recycled PID cannot be read through a stale path.

Process enumeration returns `std::generator<Pid>`: `readdir` streamed, `closedir` in a scope guard, non-numeric entries skipped, `EACCES` skipped rather than failing the whole scan. Nothing materialises the full process table.

Platform selection is a single `#if` in one file (`platform/select.hpp`) choosing the adapter set. No platform header appears above L3.

### L4 — Composition and sampling

```cpp
struct Baselines {                 // owned exclusively by the sampler thread
  bool valid; std::chrono::steady_clock::time_point at;
  std::optional<CpuStat> cpu; std::optional<DiskStats> disks; std::optional<NetDev> net;
  std::unordered_map<std::uint64_t, std::uint64_t> process_ticks;   // keyed by pid+start
  std::unordered_map<std::int32_t, std::string> users;
  std::unordered_map<std::uint64_t, std::int32_t> process_uids;

  // Slow-tier caches, with the instant each was taken.
  std::optional<Metric<ProcessSummary>> processes; std::chrono::steady_clock::time_point processes_at;
  bool processes_primed;
  std::optional<Metric<SensorSet>> sensors;        std::chrono::steady_clock::time_point sensors_at;
  // Rarely-changing tables: the mount list, the CPU model, the GPU set, the environment.
  std::optional<MountTable> mounts;  std::optional<CpuInfo> cpu_info;
  std::optional<Metric<std::vector<GpuInfo>>> gpus;
  std::optional<EnvironmentInfo> environment;

  // Consecutive failures per section, so a down source is reported, not flapped.
  std::unordered_map<std::string, Health> health;
  void note(std::string_view section, bool ok, steady_clock::time_point now, Availability why);
};

Snapshot collect(const Options&, Baselines&);   // fixed sequence, no builder
```

**Sampling tiers.** Cost is dominated by the sources that read one file per
process or per sysfs node. Those run on their own period while the cheap
sources (cpu, memory, disk usage, network rates) run on every tick:

| Tier | Sources | Period at the default 1 s interval |
|---|---|---|
| Fast | `/proc/stat`, `/proc/meminfo`, mount *usage*, `/proc/diskstats`, `/proc/net/dev` | every tick |
| Process | full `/proc/<pid>` scan | 5 ticks (clamped 2–15 s) |
| Sensors | hwmon/power walk (not shown by the dashboard; `info` only) | 10 ticks, and disabled in `monitor` |
| Static | mount table, CPU model, GPU set, environment | 30–60 s, or when absent |

The snapshot carries `processes_age` and `sensors_age`. A rate is always divided
by the window since *that tier's* previous scan, never by the tick, so a
five-second process window reports a five-second average. The panel prints the
age once it exceeds about one and a half ticks ("447 procs 5s"). Step 10.4
measured the result: 0.52 % of one core at 1 Hz in a pty, 0.63 % in a ptyxis
window, 6.2 MiB peak RSS.

Each section is collected into a `Metric` independently: a section that fails does not abort the snapshot, it becomes `absent(reason, source)`. `Snapshot` is a value with vectors for mounts/interfaces/processes, capped at `kMaxMounts`, `kMaxInterfaces`, `kMaxProcessRows`; overflow is recorded as a count, not silently dropped.

```cpp
class Sampler {
  std::thread ticker_;                         // cadence
  std::thread worker_;                         // exactly one collector
  std::shared_ptr<Shared> shared_;             // mutex, condition variables, latest, flags
  int notify_fd_;                              // eventfd in Shared, for the UI
};
```

`std::jthread`/`stop_token` was replaced by an explicit condition-variable
handshake because the worker also has to be told *when to run* (tick), not only
when to stop. The eventfd is owned by the shared state, so a detached worker can
never write a closed descriptor.

Lifecycle: `Idle → Collecting → Publishing → Idle`. A tick while `collecting_` is true is skipped, not queued — no work piles up behind a hung mount. On tick-deadline overrun the worker's result is discarded, affected sources become `TransientFailure`, and the previous snapshot is republished with `stale_ = true`. The abandoned thread exits when the syscall returns; at most one can exist.

Rate computation: `(now − prev) / Δt` with `Δt` from `steady_clock`. Rules:

- `Δt == 0` → rate unavailable.
- Any counter lower than its previous value → that rate unavailable for the tick (reset, VM migration, driver reload).
- `Δt` above `kGapThreshold` (default 5 s) → rates unavailable, because suspend/stall makes the average meaningless.
- First observation of a CPU or interface → unavailable until it has two samples.

Concurrency contract: the mutex protects only the pointer swap; no allocation, no I/O, no formatting inside it. `Snapshot` is immutable once published; renderers hold `shared_ptr<const Snapshot>` and never mutate. Shutdown: `request_stop()`, bounded wait, then detach the worker if it is still blocked in a syscall (documented cost: one thread at process exit).

### L5 — Presentation

```cpp
struct Cell { std::string text; Style style; std::uint8_t width; bool continuation; };
class Frame {
  std::vector<Cell> cells_; int w_{}, h_{};
  // mdspan view when <mdspan> is available; (x,y) accessor otherwise
};
Frame build_dashboard(int w, int h, const Snapshot&, const DashboardState&, const Capabilities&);
std::string render_frame(const Frame&, const Frame* previous, const Capabilities&, const Theme&);
```

`Cell::text` owns its bytes: a cell is a grapheme or a padding space, so it
cannot dangle when the source string dies, and the diff compares cells by
value. `build_dashboard` is pure and returns the frame; `render_frame` is the
only writer.

`build_frame` is pure: identical inputs produce an identical frame. That is what lets layout and colour be tested as text.

- **Layout** is a flat list of row splits (`split_rows` over `SplitSpec`) solved in one pass; every screen is a row stack, so a node tree would add depth without adding a case. `plan_layout` applies the drop/collapse policy below and returns the regions plus the list of panels it had to drop.
- **Height policy, in order of sacrifice:** spare CPU core rows, the swap row, disk and network collapse to one summary line each, the process table is dropped, then disk and network. CPU, memory usage and (normally) the process table survive longest. Whatever was dropped is named in the footer (`[+2 hidden: disk network]`), so a missing panel is never silent.
- **Width policy:** the process table adds STATE and THR columns at 116 content cells and gives the rest to COMMAND; all text is truncated with a visible ellipsis at the column edge.
- **Interaction:** the same `process_columns()` table drives rendering and mouse hit-testing, so a header click sorts the column it appears to name.
- **Diffing** compares cell runs and emits cursor moves plus SGR only for changed spans. Unchanged frames write nothing.
- **Bottom-right cell is never written.** Writing the last cell of the last row sets the terminal's pending-wrap flag; the next byte can scroll the screen. This is the single most common full-screen TUI corruption bug, and it is handled by construction: the frame's last cell is rendered as "no write" and the driver refuses to emit it.
- **Width** is computed from a constexpr table of East Asian Wide/Fullwidth and combining ranges. ZWJ emoji sequences and flags are approximated as a single two-cell cluster using the first code point. This is a documented limitation, not a hidden bug, and `--ascii` exists as the deterministic escape hatch.
- **Writes** go through one buffer per frame, then `write` with `EINTR` retry and partial-write loop. `EPIPE` sets the quiet-exit flag.

Terminal state is owned by `TerminalGuard`: raw mode, alternate screen, mouse, bracketed paste and cursor visibility are each an entry in a fixed array with a pre-rendered reverse sequence. The destructor reverses them; the signal handler only `write`s the pre-built restore buffer and re-raises. Nothing else in the codebase may write an escape sequence.

Capabilities are detected once (`COLORTERM`, `TERM`, `NO_COLOR`, locale, `isatty`, `TIOCGWINSZ`, DECRQM probe with a 50 ms window) and carried as an immutable value.

### L6 — Command surface

```cpp
using Command = std::variant<InfoCmd, MonitorCmd, HelpCmd, VersionCmd, ParseError>;
```

The parser is a table-driven loop over `argv`: one table for subcommands, one for flags with arity. Rules:

- `--` terminates option parsing.
- `--json` and `--plain` are mutually exclusive → `ParseError` with both names.
- A repeated scalar flag takes the last value; a repeated list flag appends.
- Unknown flag or subcommand → `ParseError` with the nearest known name.
- No subcommand: `isatty(stdout)` selects `InfoCmd`, otherwise usage on stderr and exit 2.
- Nothing reads stdin. Nothing prompts.

Exit codes are produced in one place: `0` success, `1` internal failure, `2` usage, `3` no data.

### L7 — Application state

Interaction is a state machine, not a pile of booleans:

```cpp
enum class Mode { Normal, Filter, Help };
enum class Action { Quit, Pause, FilterStart, ..., Focus };
struct Binding { std::optional<Mode> mode; char key; Action action; std::string_view help; };
std::span<const Binding> bindings();               // data, not classes
std::optional<Action> lookup_binding(Mode, char);
std::string help_text(bool ascii);                 // generated from the same table
```

`(mode, key)` lookup; no match means the key is ignored in that mode. This is why `q` typed into the filter cannot quit the program, and why a new binding cannot accidentally act in two modes. The `?` help view is generated from `bindings()`, so help and behaviour cannot drift, and it scrolls rather than truncating when the terminal is short. Pause is not a mode: it is a flag, because keys keep their meaning while paused.

A lone `Esc` is ambiguous with the start of a sequence; the loop flushes it after 25 ms with no following byte. Without that, Esc could never close the filter on a real terminal.

Frame timing: input and resize events are drained between frames; a SIGWINCH storm sets one flag, so at most one reflow happens per frame.

## Modern C++ adoption

C++23 is the floor. C++26 features are used only when the feature-test macro proves support, through `compat/` shims. There is no `-std=c++27`.

| Feature | Standard | Used for | Guard | Fallback |
|---|---|---|---|---|
| `std::expected` | 23 | All fallible operations | `__cpp_lib_expected` | Project `Result<T>` |
| `std::print` / `std::format` | 23 | Human output, diagnostics | `__cpp_lib_print` | `std::format` or `ostream` |
| `std::span` | 20 | Parser inputs, buffer views | always | — |
| `std::string_view` | 17 | Zero-copy names and paths | always | — |
| Ranges + views | 20/23 | Traversal, filtering, `to<vector>` | `__cpp_lib_ranges` | Indexed loops |
| `std::generator` | 23 | Streaming `/proc` directory entries | `__cpp_lib_generator` | Callback-based iterator |
| Concepts / `requires` | 20 | Source and parser contracts | always | SFINAE (not expected to be needed) |
| `std::jthread` + `stop_token` | 20 | Sampler cancellation | always | `std::thread` + atomic flag |
| `std::mdspan` | 23 | 2-D frame access | `__cpp_lib_mdspan` | `at(x,y)` accessor |
| `std::chrono` durations | 11 | Every time value; no bare `double` seconds | always | — |
| `from_chars` / `to_chars` | 17 | Locale-independent numbers | always | — |
| `optional` monadic ops | 23 | `and_then`, `transform`, `or_else` | `__cpp_lib_optional` | Explicit `if` |
| `std::variant` + `visit` | 17 | Command, layout nodes, availability | always | — |
| `std::bit_cast` | 20 | Struct field extraction | always | `memcpy` |
| `std::endian`, `std::byteswap` | 20/23 | Endianness-explicit decoding | macros | Manual shifts |
| `std::countl_zero` | 20 | Bit maths in parsers | always | Builtin |
| `std::to_underlying` | 23 | Enum serialisation | `__cpp_lib_to_underlying` | `static_cast` |
| `std::unreachable` | 23 | Exhaustive `visit` arms | `__cpp_lib_unreachable` | `assert(false)` |
| `std::source_location` | 20 | Test assertions, diagnostics | always | `__FILE__`/`__LINE__` |
| `std::stacktrace` | 23 | Panic path only | `__cpp_lib_stacktrace` | Nothing (panic message only) |
| `if consteval` | 20 | Compile-time tables | always | — |
| `constinit` | 20 | Binding and theme tables | always | — |
| `[[nodiscard]]`, `[[likely]]` | 17/20 | API contracts, branch hints | always | — |
| `resize_and_overwrite` | 23 | Formatting into buffers | `__cpp_lib_string_resize_and_overwrite` | `resize` + copy |
| `std::ssize`, `std::erase_if` | 20 | Container code | always | Manual |
| `[[no_unique_address]]` | 20 | `Metric<T>` layout | always | — |

**Deliberately not used, with reasons:**

| Rejected | Why |
|---|---|
| C++20 modules | Compiler and CMake support is still uneven across the matrix; build fragility would undermine the portability goal. Headers with strict include hygiene instead. Revisit when all five CI targets agree. |
| `std::simd` | No SIMD-bound hot path. Rendering is string and layout work; claiming vectorisation would be decoration. |
| `std::execution` / senders | One sampler thread and one UI thread. Adopting an async framework here is resume-driven complexity. |
| `std::pmr` | No measured allocation problem; allocation happens at 1 Hz, not per frame in the hot path. |
| `std::hive` | No stable-address requirement. |
| `std::flat_map` | Lookups are ≤ 20 entries; a `constexpr` array with linear search is smaller and faster. |
| Coroutines (user-written) | No async I/O; `generator` is the only coroutine use. |
| Exceptions for control flow | Expected failures are values. Exceptions remain enabled for the standard library and for `bad_alloc` at startup. |
| `std::filesystem` | `openat`/`readdir`/`statfs` give explicit error codes and dirfd-relative safety; `filesystem` throws and hides errno. |

House rules enforced by compiler flags (`-Werror` in CI): `-Wconversion -Wsign-conversion -Wshadow -Wold-style-cast -Wcast-align -Wdouble-promotion -Wformat=2 -Wundef -Wnull-dereference -Wimplicit-fallthrough -Wextra-semi`. No raw `new`/`delete`, no owning raw pointers, no C-style casts, no macros except feature tests.

## Design patterns

Only patterns with a demonstrated force are used. The rest are listed with the reason they were rejected, so the decision is reviewable rather than implicit.

| # | Force | Pattern | Where | Alternative rejected | Why rejected |
|---|---|---|---|---|---|
| P1 | Foreign OS interfaces (procfs, sysfs, sysctl, IOKit) must not reach shared code | **Adapter** | `platform/*` source types | Platform `#ifdef`s in shared modules | Every new metric would touch every platform; nothing testable without a kernel |
| P2 | Nested layout with mixed fixed/flexible regions | **Composite** | `render/layout.hpp` node tree | Hand-computed rectangles per screen | Arithmetic duplicated per breakpoint, breaks on resize |
| P3 | Modal interaction where the same key means different things | **State** (explicit transition table) | `app/bindings.hpp` | Boolean flags (`filtering`, `paused`, `help`) | 2ⁿ illegal states; `q` in a filter would quit |
| P4 | Timeout, availability mapping and timing must apply to every source identically | **Decorator** (higher-order function) | `platform/decorators.hpp` (`vt::decorate`) | Per-adapter timeout code | Duplicated policy that drifts; one source inevitably forgets |
| P5 | Platform choice is fixed at build time, not at runtime | **Policy-based compile-time dispatch** (concepts, no vtable) | the build compiles one `platform/<os>/sources.cpp`; shared headers name that adapter set (no `select.hpp` alias layer) | Runtime `Strategy` with virtual `ICollector` | Pays indirection, lifetime and ABI cost for a decision already made by the compiler |
| P6 | Terminal modes must be restored on every exit path | **RAII guard** (idiom) | `terminal/guard.hpp` | Manual cleanup at each return | Missed path leaves the terminal broken |
| P7 | Keys must map to actions and help must match behaviour | **Data table** (not Command) | `app/bindings.hpp` | `Command` objects per action | Actions are one-liners; objects add allocation and indirection with no undo/queue/audit force |
| P8 | Bytes → typed value → view | **Pipeline** (function composition) | `parsers/` → `sampling/` → `render/` | One monolithic “get and draw” function | Untestable middle, no seam for fixtures |

**Composition check.** P1+P4 (adapter translates, decorator adds cross-cutting policy) keep distinct responsibilities and cannot be merged without mixing translation with policy. P2+P3 never share mutable state: layout is rebuilt on resize, the state machine owns only UI mode. P5 avoids the classic “Strategy + Factory” duplication because there is no runtime selection to wrap.

**Rejected outright, with the force that is missing:**

- **Observer** — the only event is resize; an atomic flag is smaller and cannot leak subscribers.
- **Builder** — snapshot assembly is a fixed sequence with no optional parts.
- **Repository / Unit of Work** — no persistence; there is no transaction boundary.
- **Singleton** — the composition root owns the sampler, terminal and capabilities; globals would make tests order-dependent.
- **Null Object** — `std::optional`/`std::variant` already express absence without a lookalike value.
- **Flyweight** — the theme is one table and process names are transient; no measured sharing pressure.
- **Abstract Factory** — one adapter set per platform, selected once.
- **Visitor / Template Method** — parsers are free functions; inheritance would add nothing.
- **Proxy** — no lazy or guarded access pattern beyond what the decorators already do.

## Decisions

**D1. Layered core with compile-time platform adapters** (unchanged). `domain` has no platform headers; one `#if` selects adapters. *Rejected:* single file with branches throughout; runtime `dlopen` plugins (platforms are known at compile time).

**D2. Zero third-party dependencies.** Renderer, argument parser, JSON writer, test harness and unit formatter are project code. *Rejected:* FTXUI/notcurses — configure-time network or vendored tree, ABI and standard-version surface, and a borrowed visual language, for a tool whose premise is that it builds anywhere. *Cost accepted:* ~1–1.5k lines.

**D3. C++23 floor, C++26 feature-detected, documented rejections.** See the adoption matrix. *Rejected:* C++20-only (loses `expected`, `print`); C++26-only (libc++ and older GCC reject it); C++27 (not a standard).

**D4. Sampling via `jthread`, immutable snapshot, one bounded worker.** Rates from `steady_clock`, gap and reset invalidation, at most one outstanding collection. *Rejected:* per-source threads (hundreds of mounts → thread explosion, non-deterministic ordering); lock-free publish (no measured contention at 1 Hz); unbounded retry (accumulating threads behind a hung mount).

**D5. Pure frame construction plus diffing presentation.** `mdspan`-backed cell grid, composite layout, bottom-right cell never written. *Rejected:* direct printing per panel (flicker, entangled logic); full repaint (bandwidth over SSH); immediate-mode library (dependency).

**D6. Capability detection before any styling.** Colour, UTF-8, size, TTY, mouse, bracketed paste. Nothing assumed. *Rejected:* assuming modern terminals and letting users pass `--no-color` after the fact.

**D7. Terminal state owned by one guard with pre-rendered restore bytes.** *Rejected:* per-callsite cleanup; `printf` inside a signal handler.

**D8. Availability modelled in the type system.** `Metric<T>` factories, no public constructor. *Rejected:* sentinel `-1`/`0` values; a separate `bool valid` field that can desynchronise.

**D9. Untrusted text sanitised at the display boundary and escaped at the JSON boundary.** *Rejected:* trusting process names (attacker-controlled via `prctl`).

**D10. Errors are values.** `Result<T>` with a `Failure` carrying reason, source and detail. *Rejected:* exceptions across layer boundaries (invisible control flow, cost in a poll loop).

**D11. Strong unit types.** `Bytes`, `Hertz`, `Percent`, `Celsius`, chrono durations. *Rejected:* raw integers and `double` everywhere (unit mix-ups that compile).

**D12. Text width is a bounded approximation, documented.** Constexpr tables; no ICU; `--ascii` escape hatch. *Rejected:* full grapheme clustering (a dependency and a much larger surface for a monitor's column alignment).

**D13. No command lines or environments.** Process names only. *Rejected:* reading `cmdline`/`environ` (routinely contains credentials).

**D14. Testing strategy** — table below.

| Layer | Evidence |
|---|---|
| L1 | Unit tests for unit arithmetic, `Percent::of` zero-total, `Metric` invariant, locale-independent formatting |
| L2 | Fixture tests (real, truncated, malformed, hostile) plus a deterministic fuzz harness: 100k generated inputs under ASan, asserting no crash and no out-of-bounds |
| L3 | Adapter tests against fixture trees and a fake fd layer; `EINTR`, short read, `EACCES`, `ENOENT` mid-scan |
| L4 | Snapshot assembly (full/partial/none), rate reset and gap tests, TSan stress, hung-source overrun and recovery |
| L5 | Golden frames at 220×50/120×40/80×24/72×20/50×8, byte-level driver tests, pty tests for the guard and signals |
| L6 | Process-level tests for every exit code, format conflict, unknown flag, non-TTY behaviour |
| L7 | pty-driven state-machine tests: every binding in every mode, paste safety, pause, resize storms |

Compiled with `-Wall -Wextra -Werror` plus the warning matrix above, and run under ASan/UBSan and TSan presets in CI.

**D15. Build and CI.** CMake ≥ 3.28 with presets; targets `vitals_core`, `vitals`, `vitals_tests`. Matrix: Ubuntu x86_64, Ubuntu aarch64, Alpine musl static, macOS 14 arm64, macOS 13 x86_64; each builds, tests, and runs `info --json`.

**D16. Versioning.** SemVer for the binary; integer `schema_version` for JSON, bumped only on breaking change.

## Edge-case catalogue

Each row is a required behaviour with a named test. Nothing here is “handled” by hope.

### Kernel and procfs

| Case | Required behaviour | Test |
|---|---|---|
| `comm` contains spaces or `)` | Parse from the last `)` | fixture `stat-paren-comm` |
| Source truncated mid-line | `ParseFailure`; no partial value | fixture `stat-truncated` |
| Unexpected extra fields | Ignore unknown fields; require documented minimum | fixtures per kernel variant |
| `/proc/<pid>` vanishes between readdir and open | Skip silently; not an error | fake fs |
| PID recycled during scan | Key on pid + start time; never merge two processes | fake fs |
| Permission denied on `status` | Count the process; mark fields unavailable | fixture + `EACCES` fake |
| 10 000 processes | Bounded top-N; `EMFILE` never reached | scale fixture |
| `/proc` unavailable (unusual container) | Section `NotExposed`; other sections continue | fake fs |

### Counters, time and maths

| Case | Required behaviour | Test |
|---|---|---|
| Counter decreases | Rate unavailable this tick | unit |
| `Δt == 0` | Rate unavailable | unit |
| Suspend/resume gap > 5 s | Rates unavailable for that sample | unit + integration |
| 32-bit jiffies wrap | Use 64-bit accumulation | unit |
| `Percent::of(x, 0)` | `nullopt`, rendered as dash | unit |
| Huge byte counts | Overflow-checked multiply; saturate with `Unavailable` | property test |
| 16 KiB / 64 KiB pages | Uses `sysconf`, not 4096 | unit with injected page size |
| 32-bit `long`, big-endian | No pointer-width or endian assumption | CI + unit |

### Disks and filesystems

| Case | Required behaviour | Test |
|---|---|---|
| `statfs` `EOVERFLOW` | `ParseFailure` with reason, not a negative size | fake syscall |
| Hung NFS mount | Tick deadline; single abandoned worker; others continue | blocking fake |
| Mount path with spaces | Octal-unescaped and displayed correctly | fixture |
| Bind mount duplicates | Deduplicated by mount id | fixture |
| Pseudo filesystems | Excluded from totals | fixture |
| Device disappears | Row marked unavailable; no stale rate | fake fs |
| `diskstats` short field list | `ParseFailure` | fixture |

### Network

| Case | Required behaviour | Test |
|---|---|---|
| Interface disappears | Omitted; baseline dropped | fake |
| Counter reset | No negative rate | unit |
| IPv6 link-local with scope | Displayed without ambiguity | fixture |
| No default route | Reported as absent, not an error | fixture |
| Loopback only | Valid snapshot | fixture |
| Interface name with control chars | Sanitised | unit |

### Terminal and rendering

| Case | Required behaviour | Test |
|---|---|---|
| Exact W×H fill | Bottom-right cell not written; no scroll | golden + pty |
| 0×0 size (tmux before attach) | Falls back to 80×24 | pty |
| Resize during render | Applied next frame; no torn output | pty |
| SIGWINCH storm | Coalesced to one reflow | pty |
| `TERM=dumb` | Plain output, no escapes | unit |
| Mouse probe unanswered | No mouse sequences emitted | pty |
| 1000-only mouse (no 1006) | Falls back to 1000 encoding or disabled | pty |
| Wide/combining char at boundary | Never crosses the column edge | golden |
| Paste containing `q` into filter | Inserted as text, no quit | pty |
| Terminal closed mid-run | Restore attempted, clean exit | pty |
| `EPIPE` (`\| head`) | Quiet exit 0, no stderr | process test |

### CLI and output

| Case | Required behaviour | Test |
|---|---|---|
| `--json --plain` | Exit 2 naming both | process |
| Unknown flag/subcommand | Exit 2, nearest suggestion | process |
| `--interval 0`/`-1`/`abc` | Exit 2 | process |
| `--only` with empty/duplicate names | Empty → error; duplicates collapsed | process |
| Non-UTF-8 name in JSON | U+FFFD, valid JSON | unit |
| Control char in JSON string | Escaped, round-trips | unit |
| `u64` above 2^53 | Documented boundary; integers exact below it | unit |
| `LC_ALL=de_DE` | Byte-identical to `C` | process |
| `--` before positional | Accepted; no option parsing after | process |

### Concurrency and lifecycle

| Case | Required behaviour | Test |
|---|---|---|
| Slow source > interval | Ticks skipped, not queued | fake clock |
| Stop while collecting | `request_stop`, bounded wait, detach at exit | integration |
| Renderer reads during publish | Never sees a torn snapshot | TSan stress |
| SIGINT during startup | Guard reverses only what was enabled | pty |
| `bad_alloc` at startup | Minimal message, exit 1, terminal restored | fault injection |

## Error taxonomy

| Reason | Trigger | Human | JSON `available` | Exit effect |
|---|---|---|---|---|
| Available | Read succeeded | value | `true` + `value` + `source` | — |
| `NotExposed` | Platform has no interface | `—` + “not exposed” | `false` + reason | none |
| `NeedsRoot` | Data requires privilege | `—` + “needs root” | `false` + reason | none |
| `PermissionDenied` | `EACCES` | `—` + “permission denied” | `false` + reason | none |
| `UnsupportedPlatform` | Built without adapter | `—` + “unsupported” | `false` + reason | none |
| `TransientFailure` | Deadline, `ENOENT` mid-scan | `—` + “unavailable now” | `false` + reason | none |
| `ParseFailure` | Source malformed | `—` + “unreadable source” | `false` + reason | none |
| — | Usage error | message on stderr | n/a | 2 |
| — | No section readable | message on stderr | empty document | 3 |
| — | Internal failure | message on stderr | n/a | 1 |

## Build order (bottom-up)

Each layer ships with its tests before the next begins. A layer is “done” when its tests pass on the development host and the CI matrix.

| Step | Layer | Exit criterion |
|---|---|---|
| L0 | Toolchain, CMake presets, test harness with a failing self-test, warning matrix | `ctest` runs; the self-test fails for the intended reason |
| L1 | Units, `Metric`, `Result`, formatting, sanitising, width | Unit tests green under both `expected` and fallback |
| L2 | Parsers (Linux and macOS) + fixtures + fuzz harness | Fixtures and 100k fuzz inputs, ASan clean |
| L3 | Adapters, decorators, fd/readdir RAII | Error-path tests for `EINTR`, `EACCES`, `ENOENT`, short reads |
| L4 | Snapshot assembly, sampler, rates, deadline worker | Full/partial/none snapshots; TSan stress; hung-source recovery |
| L5 | Frame, layout, theme, driver, guard | Golden frames; byte-level diff tests; pty restore tests |
| L6 | CLI parser, `info` in three formats, exit codes | Process-level contract tests |
| L7 | Monitor state machine, panels, input, mouse | pty tests for every binding and mode |
| X | Cross-platform (musl, aarch64), CI matrix | Static build runs; arm64 CI green |
| R | Integration, sanitizers, performance, release | Smoke script, zero sanitizer findings, measured idle cost, tarball |

Presentation (L5) depends only on L1 types and a `Snapshot` shape, so it may begin once L1 and the `Snapshot` contract are frozen; the default order remains bottom-up so every layer is proven before the next one depends on it.

## Risks / Trade-offs

- **macOS exposes less than Linux** (per-core frequency, most sensors) → `NotExposed` in the capability model; fewer panels, documented, never emulated.
- **procfs/sysfs vary by kernel** → documented minimum fields, `ParseFailure` over guesses, fixtures per variant.
- **cgroup v1 vs v2, nested containers** → detect both, prefer v2, fall back with the environment labelled.
- **A zero-dependency TUI is a large surface** → scope bounded by non-goals; one module owns escapes; golden frames guard layout.
- **Text width approximation is imperfect for ZWJ emoji** → documented limitation plus `--ascii`; column arithmetic uses the same function everywhere so alignment stays self-consistent.
- **Abandoned worker thread at exit** → at most one, only when a syscall blocks; acceptable and stated.
- **Modern-C++ features are a portability risk** → feature-test macros with fallbacks; a CI job builds with every optional feature disabled to prove the fallback path compiles.
- **Golden tests can be brittle** → normalise time, PIDs and ordering; compare frames, not bytes.
- **No local macOS/aarch64 verification** → reported as CI-verified only, never as locally verified.

## Migration Plan

Not applicable: no users, data or interfaces. Rollout is a versioned binary; rollback is the previous version. JSON `schema_version` is the only compatibility surface.

## Open Questions

None that affect the specs, approach or task breakdown. Theme palettes, default panel widths and whether to add a `--watch` alias remain implementation-time choices.

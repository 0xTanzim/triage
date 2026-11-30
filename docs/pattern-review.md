# Pattern conformance review (v1, historical)

> **Superseded by the v2 rebuild.** The files named below (`app/bindings.hpp`,
> `app/input.cpp`, `render/dashboard.cpp`, `platform/decorators.hpp`) were
> removed or replaced. The current architecture is described in `README.md`
> and `AGENTS.md`; the v2 pattern decisions were re-derived against
> `src/render/cockpit.cpp`, `src/input/fsm.cpp` and `src/core/diagnostics.cpp`.
> This review is kept only as the v1 record.


Task 10.3: every pattern in the design register must appear where stated, and no
pattern may exist without a registered force. This review was done against the
tree at 204+ unit tests and a passing pty/desktop smoke, not against the design
document alone.

Verdict: **conformant with two register corrections** (P4 and P5 pointed at file
paths that no longer exist). No unregistered pattern was found that changes a
boundary, and nothing was added merely for symmetry.

## Register, checked against code

| # | Force | Pattern | Register says | Actual location and symbols | Status |
|---|---|---|---|---|---|
| P1 | Foreign OS interfaces must not reach shared code | Adapter | `platform/*` | `linux_sources::*` in `src/platform/linux/sources.cpp` (`cpu_stat`, `meminfo`, `mounts`, `processes`, `sensors`, `gpus`, …) return `Metric<T>`; shared code only sees those types | **Conformant** |
| P2 | Nested layout with mixed fixed/flexible regions | Composite | `render/layout.hpp` node tree | `split_rows`/`split_cols` over `SplitSpec` in `src/render/layout.cpp`, used by `plan_layout` | **Conformant, simpler than described**: the tree is a flat split list resolved in one pass. A node tree was not needed because every screen is a row stack; the force (no duplicated rectangle arithmetic) is met. |
| P3 | Modal interaction where one key means different things | State (transition table) | `app/bindings.hpp` | `Binding`, `bindings()`, `lookup_binding(mode, key)` in `src/app/bindings.hpp`; `process_input` in `src/app/input.cpp` dispatches through it | **Conformant** (this file did not exist before this review; the table is now the single source for dispatch *and* help text, so the documented keys cannot drift from behaviour) |
| P4 | Timeout, availability mapping and timing applied uniformly | Decorator (higher-order) | `sources/decorators.hpp` | `vt::decorate::with_availability`, `with_timing`, `with_deadline` in `src/platform/decorators.hpp` | **Register corrected**: the path is `platform/decorators.hpp`. Behaviour unchanged. |
| P5 | Platform choice fixed at build time | Compile-time dispatch (concepts, no vtable) | `platform/select.hpp` | No such file. The build compiles one platform's `sources.cpp` (the CMake glob includes `src/platform/linux/*.cpp` only), and shared headers name `linux_sources` directly | **Register corrected and decision recorded**: a `select.hpp` alias would add a namespace indirection with no behaviour. The real mechanism is one adapter set per build. When a second platform is added the alias becomes worthwhile; until then it would be an empty layer. |
| P6 | Terminal modes restored on every exit path | RAII guard | `terminal/guard.hpp` | `TerminalGuard` in `src/terminal/guard.cpp`, constructed before the monitor loop, destructor emits the restore sequence; proven by pty tests for normal exit, SIGINT, SIGTERM, SIGHUP and a startup failure | **Conformant** |
| P7 | Keys map to actions and help must match behaviour | Data table (not Command) | `app/bindings.hpp` | `bindings()` is read by `lookup_binding` for dispatch and by `help_text()` for the overlay; the unit test `every_help_line_comes_from_the_binding_table` fails if they diverge | **Conformant** |
| P8 | Bytes → typed value → view | Pipeline | `parsers/` → `sampling/` → `render/` | `parsers::parse_*` (pure, no I/O — guardrail `parsers_are_pure_no_io_no_throw`), `collect()` in `src/sampling/collect.cpp`, `build_dashboard` in `src/render/dashboard.cpp` | **Conformant** |

## Not patterns, and why that is correct

| Thing | What it is | Why it is not a registered pattern |
|---|---|---|
| `Metric<T>` | A value wrapper whose absence carries a reason | The rejected **Null Object** alternative is exactly what it avoids: there is no lookalike zero. It is a sum type (`optional<T>` + `Availability`), not an object hierarchy. |
| `History` (`src/app/history.hpp`) | Fixed-capacity series | A container with a policy, not **Flyweight** or **Memento**: no identity sharing, no restore. Its capacity is fixed at construction, which the tests assert. |
| `Sampler` | Active object: one worker plus a ticker, one mutex over the published `shared_ptr<const Snapshot>` | Not **Observer**: there is one consumer and one event (a new snapshot), delivered through an eventfd plus a pointer swap. Subscriber lists would be unused machinery. |
| `PanelMode` inside `plan_layout` | Local enumeration for the layout solver | Not **Strategy**: no runtime substitution, no interface, three values consumed in one function. |
| `process_columns()` | Data table of column definitions | Same **Data table** force as P7, already registered; it is reused by hit-testing so rendering and hit-testing cannot disagree. |
| `TerminalGuard` | RAII | P6. |
| `Baselines` caches (`mounts`, `cpu_info`, `gpus`, `users`, `process_uids`) | Per-worker memoisation with explicit expiry | Not **Cache-aside/Proxy**: no lazy loading policy, no eviction beyond wholesale replacement, and every entry is refreshed by the same collector that owns it. |

## Composition check

- **P1 + P4**: adapters translate; decorators attach availability and timing.
  Neither can absorb the other without mixing translation with policy.
- **P3 + P7** are now one table with two readers (dispatch, help). A `Command`
  hierarchy would add allocation and indirection for one-line actions with no
  undo, queue or audit force.
- **P2 + P3** do not share mutable state: layout is rebuilt from the snapshot
  each frame; the state machine owns only UI mode and the scroll offset.
- **P5** deliberately has no `Factory`/`Strategy` partner: the choice is made
  when the build picks a source file.

## Divergences fixed in this review

1. `app/bindings.hpp` did not exist although P3/P7 named it; dispatch was a
   `switch` in `input.cpp` and the help text was a separate literal. Both now
   read the table, and a test enforces it.
2. P4 and P5 pointed at paths that do not exist; the register now names the
   real files and records why the `select.hpp` layer was dropped.
3. No pattern was removed: every registered pattern still has a live force, and
   no abstraction was added without one.

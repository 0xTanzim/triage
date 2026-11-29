# Proposal

## Why

The product's core identity is honesty about measurement, and `info --explain`
already states that story on the one-shot face: why a value is absent, which
source was tried, why a rate window is missing. The dashboard surfaces only
fragments of it — a dash here, a `down since` line there, tier ages on two
panels — and never the whole picture in one place. There is no way while
watching the live view to answer "why is that blank / how old is that number /
what did the sampler actually manage to read?" without quitting and re-running
`vitals info --explain`, which is a different snapshot at a different moment.
An in-dashboard explain overlay closes that gap with data the sampler already
carries: `Metric<T>` reasons and sources, `FailingSection` since/why, the slow
tier ages, the rate window, cpuset and frequency caveats — no new collection.

## What Changes

- **`e` opens an explain overlay** — a modal, scrollable view replacing the
  data panels (header and footer stay, exactly like help and the core detail)
  that states every section's availability story for the snapshot currently on
  screen: current/absent/down-since per section with the reason vocabulary and
  the source attempted, the slow tier ages (processes, sensors), the sampling
  window, and per-panel partial gaps (mounts and interfaces without a rate
  window, cores whose rate is unreadable or outside the cpuset, the frequency
  source and its reason, the dropped-process count).
- **Esc or `q` closes it**, `j`/`k`/`d`/`u`/`g`/`G` scroll it, and the help
  view lists the key. While paused, the overlay explains the frozen snapshot.
- **Footer hint names `e explain`** so the key is discoverable without the
  help view; the wide hint drops `r reverse` to stay within width.
- Nothing changes on the CLI: no flags, no JSON, no new data collection, no
  new processes read.

## Capabilities

### New Capabilities

None — the overlay is dashboard interaction and content, owned by the
live-monitoring capability that already owns help, detail, filter and zoom.

### Modified Capabilities

- `live-monitoring`: keyboard control gains the explain overlay; new
  requirements define the overlay interaction and the content it must state.

## Impact

- `src/render/dashboard.{hpp,cpp}`: new pure `explain_text(const Snapshot&)`
  producing the overlay lines from the model's honesty fields; a title
  parameter for the scrollable panel (help keeps "KEYS", explain gets
  "EXPLAIN"); footer hint update.
- `src/app/bindings.hpp`, `src/app/input.{hpp,cpp}`: `Mode::Explain`,
  `ExplainOpen`/`ExplainClose` actions, `e` binding, Esc/q close, scroll
  routing inside the overlay, help text.
- `src/app/monitor.cpp`: build the explain text from the shown snapshot per
  redraw and pass it through `DashboardState`.
- Tests: pure `explain_text` matrix (healthy, absent, failing, stale tiers,
  missing rate windows, cpuset, ASCII), input transitions, dashboard overlay
  rendering, pty smoke checks.
- Guardrails untouched: no new dependencies, no I/O, no escape sequences
  outside `src/terminal/`.

# Design

## Context

The monitor currently has no user-controlled view shape (focus highlights a
panel but never changes the layout), no panel selection, no config file, and
the TUI loop is the only consumer of the sampler. The pieces this change needs
all exist and are already exported: `kPanelSpecs` names every panel,
`plan_layout` is pure, `render_info` renders the plain snapshot shape,
`snapshot_to_json` emits a compact single-line document, `format_iso8601`
formats sample times, and `kThemeNames` drives both `--theme` validation and
the `t` cycle. The layer table (compat/domain 0 → parsers 1 → platform 2 →
sampling 3 → render 4 → terminal 5 → app/cli 6) constrains where new code may
sit and is enforced by a guardrail test.

## Goals / Non-Goals

**Goals:**
- One shared definition of the interval grammar and the panel-selection
  vocabulary, used by flags, config and batch alike.
- Zoom and selection as *planner inputs*: the existing region-tile and
  sacrifice machinery decides everything, so zoom cannot break layout
  invariants.
- Batch mode as a sibling of the TUI loop, not a fork: same sampler, same
  renderers, forced non-tty capabilities.
- Loud, line-numbered config errors; silent absence of the default file.

**Non-Goals:**
- The tool never writes any file — no theme persistence, no "save settings"
  key. A config file is authored by the user.
- `info` never reads a config file: scripts get byte-stable default behavior.
- No new themes, no theme definition format, no per-preset panel *ordering*.
- No daemon, no remote output, no log rotation.

## Decisions

### D1 — Config grammar is a pure parser; semantics live in the resolver

`src/parsers/config.{hpp,cpp}` (layer 1, no I/O, no throwing — the parser
guardrail holds) parses the text and returns, per scope (base + each preset),
the ordered list of `(key, value, line)` records plus structural errors:
unknown key, missing/duplicate `=` in a line, duplicate key within a scope,
malformed `[preset <name>]` header, empty value, bad preset name (lowercase
letters, digits, dash). Comments (`#`) and blank lines are skipped.

Semantic validation — theme name against `kThemeNames`, interval against the
250 ms..10 s range, `only` names against the section vocabulary — happens in
`src/cli/config.{hpp,cpp}` (layer 6), which maps each failure back to the
record's line and produces `vitals: <path>:<line>: <message>`. Rationale: the
theme and section vocabularies live in render/cli (layers 4 and 6) and the
pure parser cannot include them; moving the vocabularies down would couple
domain to presentation. This mirrors the existing split where `parse_args`
validates `--only` names at the CLI layer.

`parse_interval` moves from `cli/parse.cpp`'s anonymous namespace to
`parsers/config.hpp` as `parse_interval_ms` (text → optional ms with the same
range check), so `--interval`, the config `interval` key and any future
consumer share one definition. `cli` including `parsers` is downward and
legal.

### D2 — Precedence is explicit optionals, applied in four steps

`MonitorCmd` fields become optionals (`theme`, `interval_ms`, `mouse`, `only`,
plus new `preset`, `config`, `batch`, `count`) so "flag not given" is
representable; `MonitorOptions` stays concrete (resolved values). Resolution
in `cli/config.cpp`: start from built-in defaults → apply base keys → apply
the preset's keys → apply given flags, each step writing only the options it
sets. Config path: `--config` wins, else `$XDG_CONFIG_HOME/vitals/config`,
else `~/.config/vitals/config`; a missing default file is defaults, a missing
`--config` file is exit 2 naming the path. Alternative considered — merging
per-key with deep defaults or a VITALS_CONFIG env var — rejected: both add
precedence cases the spec would have to define for no observed need.

### D3 — Panel selection and zoom are one `PanelSelection` parameter

```cpp
struct PanelSelection {
  bool limited{false};            // false = every panel
  std::vector<PanelId> panels;    // when limited: exactly these
  PanelId zoom{PanelId::Header};  // Header doubles as the "no zoom" sentinel
};
LayoutPlan plan_layout(int width, int height, const Snapshot&, const PanelSelection&);
```

The old three-argument signature stays as a delegating overload so the ~40
existing test call sites keep compiling. Inside the planner: `limited` filters
the candidate set before presence gating (`gpu_speaks`/`environment_speaks`
still gate within the selection); sacrifice order operates on the selected set
so `plan.hidden` names only panels dropped *for height*; zoom renders one
region spanning the interior with `hidden` empty (nothing was sacrificed, and
selection/zoom exclusions never enter `hidden` — the footer therefore cannot
name them). The existing regions-must-tile invariant is asserted on zoomed and
limited plans as well.

`PanelId` mapping from section names lives next to `kPanelSpecs`:
`std::optional<PanelId> panel_for_section(std::string_view)`. `--only system`
is rejected by the CLI parse with the header-is-always-present message.

### D4 — Zoom is UiState + input, never a Mode

`UiState` gains `bool zoomed`; `z` binds to a new `ZoomToggle` action in
Normal mode. Toggle only when `panel_for_focus(ui.focus)` exists (cards have
focus −1 and can never be zoomed). While zoomed: `Focus` actions keep
`zoomed` set (the zoom follows the number keys); Esc unzooms *first* — before
any existing Normal-mode Esc behaviour — so the restore gesture is
unambiguous; filter, sort, scroll, pause and help are untouched because the
mode enum does not change. `DashboardState` gains `bool zoomed`; the footer
prompt then names `z restore all panels` and skips the hidden-note (belt and
braces: `plan.hidden` is empty while zoomed anyway). Help text is generated
from the binding table, so it cannot drift.

### D5 — Batch mode is a second loop over the same sampler

`main` dispatches `--batch` to `run_batch` in `src/cli/batch.cpp` before any
terminal work: no capability detection, no `TerminalGuard`, no input reading —
the process installs signal handlers (SIGINT/SIGTERM/SIGHUP → quit; no
terminal state to restore), starts the same `Sampler` with the same options,
and for each newly published snapshot writes:

- text: `--- <format_iso8601(wall)> ---` then `render_info(snapshot, {plain:true}, non-tty caps)` — byte-identical to `info --plain` for the same snapshot and selection;
- `--json`: `snapshot_to_json(...)` on one line (the builder is already compact, so each sample is one line; consumers get valid NDJSON).

`--only` feeds both faces as the same section list. Writes go to stdout with
a flush per sample; a failing write (EPIPE) or a closed stream ends the run
with status 0 and no diagnostic — the existing SIGPIPE policy covers this.
`--count N` stops after N samples. Alternative considered — reusing the TUI
loop with a flag — rejected: the loops share the sampler but diverge at
capabilities, input, resize and teardown; a separate ~80-line loop is smaller
than threading those concerns through conditionals.

Layer note: the batch printer must live in `cli/`, not `app/`, because it
renders through `render_info` and `snapshot_to_json` (cli modules) and the
enforced layer table forbids same-level `app → cli` includes. The resolved
`MonitorOptions` correspondingly moves to `domain/monitor_options.hpp` — the
one type every consumer (app loop, cli batch, cli config resolver, main)
shares — following the precedent of the `kSection*` vocabulary already living
in `domain/samples.hpp`. Zoom overrides a panel selection: zooming names
exactly one panel to render, the user's latest and most specific intent.

### D6 — CLI vocabulary is shared, not forked

`monitor --only` accepts exactly the `info` section identifiers except
`system`, validated in `parse.cpp` against `known_sections()`; the same list
is what the config resolver accepts for the `only` key. Unknown names produce
the usage error that lists valid identifiers — the same message shape as
`info --only`.

## Risks / Trade-offs

- [Config file changes behavior for users who have one] → the file is opt-in
  by existence (missing default = defaults), errors are loud with line
  numbers, and precedence is documented in `--help` and the README.
- [Zoom could break the tiling invariant] → the planner does the work, and
  the layout tests assert the area-sum invariant on zoomed and limited plans,
  not just the default plan.
- [Batch with no `--count` writes forever] → that is the documented contract
  (like `top -b`); closed-stream handling ends it with status 0, and tests
  always pass `--count`.
- [New `parsers/config` tempts semantic validation into layer 1] → the guard
 rail test blocks render/cli includes; the resolver owns vocabularies and the
  tests plant a vocabulary error to prove the split.
- [500-char requirement texts] → batch is split into "Batch mode" (lifecycle)
  and "Batch output format" (shape); config into file/precedence/presets.

## Migration Plan

No data or on-disk format changes; the feature ships behind new flags and a
file that does not exist until a user creates it. Rollback is reverting the
commit. The pty smoke keeps its existing checks green because the default
dashboard layout, default theme and default interval are unchanged.

## Open Questions

None — the spec scenarios fix the observable behavior for every decision
above.

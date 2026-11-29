# Proposal

## Why

The dashboard shell is the last part of the roadmap with no user control over its
shape: every run starts from the same full layout, the same theme and the same
interval, and the only way to watch a narrow slice (one panel, or two panels) is
to squint at a crowded screen. There is also no way to run the live sampler
without a terminal — scripting and cron can only get one-shot `info` snapshots —
and nothing remembers a preferred theme or interval between runs. The product
already has the vocabulary (panel ids, section names, themes, interval parsing);
this change exposes it instead of adding new machinery.

## What Changes

- **Panel zoom (focused views)**: `z` zooms the focused panel across the whole
  dashboard interior; `z` or Esc restores all panels; the number keys move the
  zoom between focusable panels while zoomed; the help view and footer state the
  key. Zoom is a layout choice, not a mode: filter, sort, scrolling and pause
  keep working on the zoomed panel.
- **Panel selection**: `vitals monitor --only cpu,network` shows only the named
  panels, using the same section identifiers as `info --only` (except `system`,
  which has no panel — the header is always present). A requested context card
  whose source reports nothing still vanishes rather than rendering a placeholder.
- **Configuration file**: `monitor` reads `$XDG_CONFIG_HOME/vitals/config`
  (default `~/.config/vitals/config`) with `theme`, `interval`, `mouse` and
  `only` keys plus named `[preset <name>]` blocks. `--config <path>` points at an
  explicit file. An invalid file is a usage error naming the line and problem; a
  missing default file is silently defaults; `info` never reads a config file;
  the tool never writes one.
- **Configuration precedence**: command-line flags override the preset, the
  preset overrides the base keys, the base keys override built-in defaults.
- **Themes**: the theme is selectable from the config file (`theme = light`)
  under the same precedence rule; `t` still cycles in-session and nothing is
  persisted by the tool, so the existing never-persist guarantee holds.
- **Batch mode (compat mode)**: `vitals monitor --batch` runs the sampler
  without a terminal — one plain-text snapshot per interval in the exact
  `info --plain` shape, separated by a divider carrying the ISO 8601 sample
  time; `--batch --json` writes one compact JSON document per line;
  `--count N` bounds the run to N samples. No escapes are ever emitted, a
  closed downstream pipe is treated as normal termination, and the non-tty
  refusal gains exactly this carve-out.

## Capabilities

### New Capabilities

None — the batch command surface belongs to `cli-contract`, and zoom, selection
and theme source belong to the monitoring and presentation capabilities that
already own them.

### Modified Capabilities

- `cli-contract`: monitor gains `--only`, `--preset`, `--config`, `--batch`,
  `--count`; the non-interactive refusal gains the batch carve-out; new
  requirements define the config file, its precedence, named presets and batch
  output.
- `live-monitoring`: keyboard control gains panel zoom; new requirements define
  the zoomed view and how a panel selection limits the dashboard.
- `terminal-presentation`: the theme is additionally selectable from the config
  file (still never persisted by the tool); the piped-monitor refusal gains the
  batch carve-out; a new requirement fixes the zoomed layout shape.

## Impact

- `src/cli/parse.cpp`, `src/cli/options.hpp`: new monitor flags, validation,
  usage text; `MonitorCmd` grows `only`, `preset`, `config`, `batch`, `count`.
- New `src/parsers/config.hpp/.cpp`: pure config grammar (keys, values,
  `[preset name]` blocks, line-numbered errors) — no I/O, no throwing, so the
  parser guardrail holds; interval parsing moves there so `--interval` and the
  config share one definition.
- New `src/cli/config.hpp/.cpp`: locate and read the file, apply precedence,
  produce the effective `MonitorOptions`.
- `src/cli/batch.hpp/.cpp`: the no-terminal sampling loop (it renders through
  cli modules; the layer table forbids `app → cli` includes) beside the TUI loop
  in `src/app/monitor.cpp`, which keeps the zoom plumbing into the plan.
- `src/domain/monitor_options.hpp`: the resolved options record shared by the
  app loop, cli config resolver and cli batch printer.
- `src/app/input.hpp/.cpp`, `src/app/bindings.hpp`: `ZoomToggle` action, zoom
  state in `UiState`, `z` binding and help text.
- `src/render/dashboard.hpp/.cpp`: `plan_layout` gains the selection/zoom
  inputs; footer hint; hidden-note suppression while zoomed.
- `tests/`: new config parser + resolution tests, panel-selection and zoom
  layout tests, input tests, batch smoke checks, pty smoke checks.
- Guardrails untouched: still zero dependencies, still read-only (the tool
  reads its config and writes nothing), escapes stay in `src/terminal/`.

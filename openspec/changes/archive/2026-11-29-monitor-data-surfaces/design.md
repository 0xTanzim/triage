# Design

## Context

Everything this change renders is already measured and already leaves the process:

- `Snapshot.gpus` (`Metric<std::vector<GpuInfo>>`, vendor/device_id/driver/model + `model_known`) is collected on a slow tier (`collect.cpp` ~690), serialised by `write_gpus` and printed by `vitals info`; the monitor has no GPU panel.
- `Snapshot.environment` (`EnvironmentInfo`: container/wsl/virtual_machine flags, cgroup memory and CPU limits, detail string) is collected on a slow tier, serialised and printed by `vitals info`; the monitor shows nothing.
- `DiskSample::read_bps`/`write_bps` are computed per tick from diskstats deltas, serialised and printed by `vitals info`; the DISK panel renders mount, percent, bar and used/total only.
- `NetSample::rx_errs`/`tx_errs` and `ipv6` are collected and serialised; neither the monitor nor `info` shows them. The monitor's network row is name, state, IPv4 and rates.
- `BatteryReading::seconds_left` is collected and serialised; the battery row prints charge and state only.
- `ProcessSummary::dropped` (scan overflow past `kProcessCap`) is collected and serialised; the badge prints `N procs [age]` only.
- `Snapshot::sensors_age` is set by the collector; the SENSORS card prints no age while the process panel prints its tier age.

`PanelId` and `kPanelSpecs` are the single table for panel identity, focus index and footer naming; `plan_layout` already handles "the card exists only when its source speaks" for sensors. The renderer is a pure `Snapshot -> Frame` function.

## Goals / Non-Goals

**Goals:**

- Every value the sampler already measures is visible somewhere on the dashboard, unless the terminal has no room — and then the footer names what was hidden.
- New surfaces obey the product's honesty rules: absent renders nothing, never zero; a value older than the tick says so.
- The two new cards cannot evict CPU, memory, disk, network or the process table; they are first in the sacrifice order.
- Zero new collection, JSON or CLI changes.

**Non-Goals:**

- GPU utilisation, VRAM or temperature (not readable read-only without vendor tooling).
- MAC address display (identity trivia; JSON-only).
- Interpreting CPU percentages against a cgroup CPU cap (a semantics change, not a surface).
- Per-core temperature mapping, process tree, settings persistence, new dependencies.

## Decisions

### D1. Two new cards as table rows, non-focusable

`PanelId::Gpu` and `PanelId::Environment` join `kPanelSpecs` with `focus = -1` (like sensors): informational cards do not need a focus slot, a number key or hit-testing behaviour, so the binding table and mouse path stay untouched. The footer's hidden list gains `"gpu"` and `"environment"`.

- Why: adding a focusable panel would grow `kPanelSpecs`, the focus-cycling keys and the click model for cards that carry no interaction.
- Alternatives rejected: folding GPU into the sensors card (mixes two sources under one heading); a header badge (the header is already dense and truncates).

### D2. The planner owns "only when it speaks"

`plan_layout` allocates a GPU or environment region only when the source has something to say — GPU when `snapshot.gpus` is available and non-empty, environment when any marker or limit is set. The renderer then only ever draws present values. A source that dies mid-session disappears at the next plan, not as a blank card.

- Why: the sensors panel already works this way (`show_sensors`), and it is the only honest option: an "environment: none" card would be noise, a placeholder would be a fabricated value.
- Alternatives rejected: always draw the card with an em dash (noise on every bare-metal desktop); renderer-side skipping (the planner would still reserve rows, leaving holes).

### D3. Sacrifice order: new cards give way first

Both layouts gain `show_gpu` / `show_environment` flags dropped **before** the sensor strip in the existing sacrifice sequence; after that the order is unchanged (spare CPU rows, swap row, disk/network summaries, process table). In the wide layout the cards sit at the bottom of the left column, below sensors; in the stacked layout they are one-row strips like the sensors strip.

- Why: GPU and environment are context, not core vitals; the change's promise is that they cannot starve the panels people watch.
- Alternatives rejected: placing them above sensors (steals rows from readings on short terminals); fixed reserved rows (reintroduces eviction pressure).

### D4. Card heights follow the sensors pattern

GPU card height = `2 + min(4, adapters)` in the wide layout (borders + up to four adapter lines), one compact line when height 1. Environment card height = 3 wide (title border + one content line + bottom border; corrected during implementation — the title shares the top border row, so "title + one content line" needs three rows), one strip row stacked. Growth slack in the wide column may extend the GPU card to `2 + min(8, adapters)` before filler, mirroring how disk/network grow.

- Why: reuses the sensors sizing logic; bounded so five GPUs cannot push memory out.
- Alternatives rejected: one GPU per screen row unbounded; always exactly one row (truncates a dual-GPU + iGPU machine).

### D5. Disk rates ride the existing row, gated by width

Each mount row appends `r <rate> w <rate>` (the same `format_rate` shapes `info` uses) after the capacity tail when the interior width has at least `rates_width + 2` spare cells after head, bar and tail. Below that, rates vanish by width tier — never by clipping mid-token. The one-line compact summary (` DISK / 40%`) is unchanged.

- Why: the row already has five aligned fields; adding a fixed column would force every row narrower everywhere. Width gating matches how the network panel already drops IPv4.
- Alternatives rejected: a second disk table for I/O (duplicates mount lists); rates inside the bar (unreadable).

### D6. Network diagnostics: text after state, IPv6 by width tier

The row becomes `name state [err N] ipv4 [ipv6] rates`. `err N` appears only when `rx_errs + tx_errs > 0`, styled `Warn` but always as text. IPv6 joins at interior width ≥ 96 (truncated with the standard ellipsis), sitting between IPv4 and rates; below the tier it is dropped entirely. Interface ordering, the idle dimming and the `+N more interfaces` overflow are unchanged.

- Why: errors are rare but actionable; a zero errors column would be noise on every healthy row. IPv6 is identity-plus-diagnostics; 96 interior cells is where the existing row still has slack.
- Alternatives rejected: colour-only error highlight (violates the no-colour-alone rule); a separate errors panel (one row per interface is already the budget).

### D7. Battery time and sensor age reuse the existing shapes

Battery rows and the sensors strip append `format_duration(seconds_left)` (e.g. `2h 05m`) when `seconds_left` has a value. The SENSORS card title badge prints `age_text(sensors_age)` exactly as the process badge does. The process badge composes dropped when `summary.dropped > 0`: `447 procs (+12 dropped 5s)`.

- Why: three one-line additions to existing renderers; no new formatting vocabulary (durations and rates already have helpers).
- Alternatives rejected: a battery sub-panel; a footer staleness segment (footer is shared and dense).

### D8. No model, JSON or CLI changes

Every field rendered here already exists on `Snapshot` and in the JSON document. `docs/json-schema.md` is untouched; README gains the new cards in the dashboard description and keys table stays the same (no new keys).

## Low-level design

### New panels

```cpp
enum class PanelId : std::uint8_t { Header, Cpu, Memory, Disk, Network, Processes,
                                    Footer, Sensors, Gpu, Environment };

inline constexpr PanelSpec kPanelSpecs[] = {
    {PanelId::Cpu, "cpu", 0},        {PanelId::Memory, "memory", 1},
    {PanelId::Disk, "disk", 2},      {PanelId::Network, "network", 3},
    {PanelId::Processes, "processes", 4},
    // Gpu and Environment are presentational: focus = -1.
    {PanelId::Gpu, "gpu", -1},       {PanelId::Environment, "environment", -1},
};

bool gpu_speaks(const Snapshot& s);        // gpus available && !empty
bool environment_speaks(const Snapshot& s); // any marker or limit set
```

### Planner

- Wide layout: after the sensors block, `gpu_height = 2 + min(4, adapters)` when `gpu_speaks`, else 0; `environment_height = 3` when `environment_speaks`, else 0 (title border + one content line + bottom border). Both are appended to the left-column specs after sensors, and the leftover-filler step may extend the GPU card to `2 + min(8, adapters)`.
- Stacked layout: `show_gpu` / `show_environment` strips of height 1 (h1 form), dropped in the sacrifice loop before `show_sensors`.
- Sacrifice order in both layouts: `environment` → `gpu` → `sensors` → (existing order). `plan.hidden` gains `"environment"` and `"gpu"` in that order; the footer already prints whatever `plan.hidden` holds.
- Regions tile: the new specs are fixed-height rows, so the existing tiling invariant (`sum of region areas == width*height`) holds unchanged.

### Renderers

```cpp
void gpu_panel(Frame&, const Box&, const Snapshot&, bool ascii, bool focused);
// h==1: compact_panel " GPU " with "vendor model" of the first adapter(s)
// h>=2: card, one line per adapter:
//   model_known ? "vendor model (driver)" : "vendor device_id (driver)"
//   line fitted to width; more adapters than rows -> "+N more adapters" Dim row

void environment_panel(Frame&, const Box&, const Snapshot&, bool ascii, bool focused);
// content: detail string + markers "container|vm|wsl" (whichever true)
//          + "mem limit X" + "cpu limit N" when set; fitted to width.
// Only called when environment_speaks(); no unavailable path is drawn.
```

- Disk row: after the existing head/bar/tail layout, `const std::string rates = (read && write) ? std::format("r {} w {}", format_rate(*read_bps), format_rate(*write_bps)) : ""`; appended at `x + tail_width + 2` only when `display_width(rates) > 0` and it fits.
- Network row: `err` text inserted after `state_text` when `rx_errs + tx_errs > 0` (`std::format("err {}", rx_errs + tx_errs)`, `ColorRole::Warn`); IPv6 column included when `box.w - 4 >= 96`, truncated by `fit` to the remaining space before rates.
- Battery: in `sensors_panel`'s battery row and `sensors_summary`, append `format_duration(std::chrono::seconds{*seconds_left})` when present.
- Sensors badge: `panel_title(frame, box, "SENSORS", age_text(snapshot.sensors_age), ascii, focused)`.
- Process badge: `badge = std::format("{} procs{}{}", total, dropped > 0 ? std::format(" (+{} dropped)", dropped) : "", age.empty() ? "" : "  " + age)`.

### Patterns

- **Table-driven registry**: panel identity/focus/footer naming stays in `kPanelSpecs`; no switch grows a case for naming.
- **Presenter / pure function**: all rendering stays inside `build_dashboard`; the planner owns presence so geometry and content cannot disagree (same split as ADR-0001).
- **Nullable availability**: `gpu_speaks`/`environment_speaks` gate presence; no card is drawn from an absent `Metric<T>`, and no zero, em-dash placeholder or "unknown" strip appears.
- Not used: no new abstraction, no polymorphic widget, no observer — two functions and two table rows.

## Edge-case matrix

| Case | Expected behaviour | Test |
|---|---|---|
| No GPU adapter | No GPU region in the plan; footer never names it | unit |
| 1–4 GPUs | Card with one line each; all visible | unit + golden |
| 5+ GPUs | Card shows 4, then `+N more adapters`; slack may grow it to 8 | unit |
| GPU source dies mid-session | Card disappears at the next plan; no blank region | unit |
| Bare metal, no limits | No environment strip | unit |
| Container with memory limit only | Strip names container + mem limit, no cpu text | unit |
| cgroup CPU limit only | Strip prints the limit; CPU percentages unchanged | unit |
| 80×24, both cards speaking | Cards hidden first; CPU/mem/disk/net/process untouched; footer names them | golden |
| Wide layout at 240×47 | Cards below sensors; regions still tile; sacrifice unaffected | golden |
| Disk rate window absent (first tick) | No rate text, no zero | unit |
| Narrow disk panel | Rates dropped by width tier before bar or tail | golden |
| Both disk rates absent for one mount | That mount shows no rate; others still do | unit |
| Healthy NIC (errs 0) | No `err` text anywhere | unit |
| NIC with tx errors only | `err N` shown, `Warn` role, text present | unit |
| IPv6 at 80×24 | Dropped (below width tier) | golden |
| IPv6 empty on some interfaces | Blank in place; others show theirs | unit |
| Battery with seconds_left | Duration appended in card and strip | unit |
| Battery without seconds_left | Row unchanged | unit |
| Sensors fresh | No badge | unit |
| Sensors 8 s old | Badge `8s` like the process badge | unit |
| dropped == 0 | Badge unchanged (`447 procs`) | unit |
| dropped == 12 | Badge `447 procs (+12 dropped)` | unit |
| 60×10 minimum | Everything optional hidden; footer names all; nothing clipped | golden |
| ASCII locale | No Unicode in any new text | golden |
| regions tile with new panels | Invariant test at 60×10/80×24/120×40/240×60 still passes | unit |

## Risks / Trade-offs

- **Budget pressure at small sizes** → the new cards are first in the sacrifice order and their heights are bounded; the golden 80×24 test pins the process table surviving.
- **Left column filler changes** → the wide layout previously grew the last card with slack; the GPU card now absorbs some of it. Capped at 8 adapter rows so it cannot balloon.
- **Row-density regressions on disk/network** → rates and IPv6 are width-gated and appended last; golden frames at 80×24 and 120×40 pin the existing shapes.
- **Host-dependent pty assertions** → the pty smoke only asserts host-conditional facts (e.g. GPU badge present iff the host reports adapters); exact-content tests stay in unit golden frames with synthetic fixtures.
- **`vitals info` asymmetry** (info also lacks IPv6/errors) → deliberate: `info` is a one-shot report at a fixed width; extending it would touch the CLI contract for no dashboard need. Recorded as out of scope.

## Migration Plan

- Add panels + planner slots with tests first (cards hidden everywhere until renderers land), then renderers one panel at a time with golden frames, then the one-line additions (battery/sensors/dropped), then smoke/docs.
- Rollback is a revert; no persisted data, flags or contracts change.
- No feature flag: presence is driven by the sources themselves.

## Open Questions

- Exact width thresholds (96 interior for IPv6, rates fitting rule) are tunable after testing; the spec requires degradation by width, not specific numbers.

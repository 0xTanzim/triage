# Design

## Context

See `proposal.md` for motivation. Current state that shapes the approach:

- `CpuSample` (`src/sampling/snapshot.hpp`) stores `core_percent` and a never-populated `core_mhz` as parallel vectors; there is no kernel CPU index in the model.
- `collect_cpu` (`src/sampling/collect.cpp`) matches baselines by kernel index internally but discards that index when publishing.
- `cpu_panel` and `plan_layout` (`src/render/dashboard.cpp`) derive labels from array positions, cap the grid at two columns, and let CPU height grow linearly with core count; the sacrifice loop can reduce it to zero bar rows.
- The renderer is a pure `Snapshot -> Frame` function; `src/terminal/` is the only module allowed to emit escapes; the monitor is read-only and zero-dependency.
- ADR-0001 keeps the in-house terminal backend and renderer. No TUI framework is introduced.
- Existing specs already require per-core frequency where exposed and correct behaviour when the CPU set changes; that behaviour is currently incomplete.

## Goals / Non-Goals

**Goals:**

- Every online logical CPU is represented or explicitly counted at every supported terminal size, with no silent loss and no unreachable cores.
- Correct identity (real `cpuN`), socket/NUMA grouping where the kernel exposes it, and cpuset membership without fabrication.
- A bounded CPU panel that cannot evict sensors, memory, disk or network as core count rises.
- A scrollable per-core detail view reachable from the keyboard, including when the dashboard has no room for core cells.
- Process CPU percentages that remain meaningful on 128+ thread hosts.
- Additive JSON fields and a tested migration for the one nullable field.

**Non-Goals:**

- GPU, environment, disk-I/O or battery panels; configuration persistence; per-core history.
- Per-core temperature mapping (ambiguous on hybrid and multi-socket systems).
- Mouse selection inside the heat strip; a TUI framework; a Rust rewrite.
- Any new process, thread, socket, signal, file write, dependency or privilege.

## Decisions

### D1. Three presentation modes, auto-selected (Strategy, not inheritance)

Use `Cells`, `Heat` and `Summary`, selected purely from core count, interior width and a content-row budget. Numeric cells are used only when every core fits; otherwise a one-glyph-per-core heat strip; if even that does not fit, a summary with group averages, busiest cores and an explicit count. The detail overlay is always available.

- Why: every competitor measured either truncates silently or collapses to averages; none shows all cores and keeps exact values reachable. Cells preserve precision where the screen allows it; the heat strip is the only representation that scales to 256 cores in a few rows.
- Alternatives rejected: fixed 1–2 column grid (current failure); top-N only (hides cores); aggregate-only (loses per-core diagnosis); a user-configured mode only (bad default on a new machine).
- Patterns: Strategy for mode selection/drawing; no polymorphic widget hierarchy, because the modes differ in data layout, not in interface.

### D2. Kernel identity lives in the core sample

Replace the parallel vectors with one `std::vector<CoreSample>` where each entry carries `index`, `percent`, `mhz` and optional topology. The array order stays ascending by kernel index; the label comes from `index`, never from the position.

- Why: positional labels mislabel sparse/hotplugged CPU sets and make per-core topology and frequency impossible to attach safely. One struct removes parallel-vector drift.
- Alternatives rejected: keep `core_percent` and add `core_indices`/`core_mhz` vectors (three arrays to keep in sync); a map keyed by index (more allocation, worse locality for ≤256 entries).

### D3. Topology is slow-tier, optional and never inferred

Collect `physical id`/`core id` from `/proc/cpuinfo` (60 s), NUMA node cpulists from sysfs (60 s), and cgroup cpuset membership (60 s). Group by socket only when every core has a package id; otherwise by NUMA when complete; otherwise one ungrouped set.

- Why: invented grouping is worse than no grouping; containers and VMs vary widely.
- Alternatives rejected: derive sockets from index ranges (wrong under hotplug and CPU numbering holes); read topology every tick (pure cost); parse `/sys` per core every tick.

### D4. Frequency is probed, tiered and optional; temperature is not mapped per core

On the first frequency refresh, time one `cpufreq` read. If it exceeds 500 µs, fall back to `/proc/cpuinfo` MHz and skip sysfs for a while (the mitigation htop adopted after multi-second stalls on large EPYC/Threadripper hosts). Refresh on a 2 s tier. If neither source exists, mark frequency unavailable with `NotExposed`. Do not map hwmon `Core N` labels to logical CPUs; sensors stay label-based.

- Why: per-core frequency is useful but can be pathologically slow; per-core temperature mapping is wrong on Intel hybrid and multi-socket systems (btop #1945/#497).
- Alternatives rejected: unconditional sysfs reads; package temperature copied to every core; a vendor library.

### D5. Detail view is a modal mode, not a separate screen or framework

Add `Mode::Detail` to the existing binding/state machine. `Enter` on a focused CPU panel opens it; `Esc`, `Enter` or `q` closes it without quitting; `j/k/d/u/g/G` scroll. It replaces the data panels while the header and footer stay, exactly like the help overlay.

- Why: the existing event loop, pause, stale, resize and terminal restore already work; a second screen or framework would duplicate them.
- Alternatives rejected: a separate `vitals cores` command (breaks the inspection flow); a framework overlay; reusing `Mode::Help` with different content (entangles two state machines).

### D6. CPU height is budgeted, not linear in core count

Content rows are capped at `clamp(panel_height / 3, 3, 16)`. The planner computes the preferred layout and height, then the existing sacrifice order applies; if height is reduced, the layout downgrades `Cells -> Heat -> Summary` rather than dropping the tail. The CPU floor becomes "summary only" (height 3), not "no cores with no way to see them".

- Why: the current panel can take 28 of 38 rows and still hide 103 cores; cores must not starve every other panel.
- Alternatives rejected: fixed percentage of height (wastes space on small core counts); unlimited growth (current); hiding the CPU panel when short (loses the primary metric).

### D7. The overflow count moves to the panel title badge

The CPU title carries the total or shown/total count (`128 cores`, `24/128 shown`), which is not subject to the flexible summary truncation. The summary keeps the aggregate, topology and busiest cores in priority order.

- Why: the current `+N more` note can be clipped by `fit()`, which silently destroys the honesty signal.
- Alternatives rejected: footer-only count (footer is shared and already dense); a separate warning row (costs a row on the smallest screens).

### D8. Process CPU values stay per-core; colour uses machine share

Keep the raw per-core percentage in the model and JSON (htop/top semantics). Colour by `percent / logical_cores` (machine share), with a fallback to the old absolute rule when `logical_cores == 0`. Widen the CPU column from 6 to 8 cells so values up to `999999.9` are not truncated.

- Why: the value is useful for diagnosing a busy thread; the colour must not call a 4-thread process critical on a 128-thread host.
- Alternatives rejected: change the model to machine-share (breaks existing JSON meaning and htop/top familiarity); leave colour absolute (current misleading state).

### D9. JSON changes are additive except the unknown physical count

Add `core_indices[]`, `per_core_mhz[]`, `frequency` and `topology` objects. Keep `per_core_percent[]` in the same order and type. `physical_cores` becomes nullable: when topology cannot be read it is `null`, not a false `0`. This is the one **BREAKING** case, limited to hosts where `/proc/cpuinfo` is unreadable.

- Why: a monitor that never invents a measurement cannot serialize an unknown count as zero. The alternative (keep `0` plus a boolean flag) leaves a false number in the document.
- Alternatives rejected: schema-version bump (too broad for one rare field); omit the key (violates key stability).

### D10. Layout is planned once and carried in `LayoutPlan`

`LayoutPlan` gains a `CpuLayout` value containing mode, columns, rows, cell width, tier and group spans. `plan_layout` computes it; `build_dashboard` consumes it. External callers passing a hand-built plan get a recompute if the layout is invalid.

- Why: the monitor already plans once for hit-testing; recomputing the CPU layout differently in the renderer would let geometry and content disagree.
- Alternatives rejected: renderer recomputes from `Snapshot` only (duplicate policy); store layout in `DashboardState` (UI state should not own geometry).

## Low-level design

### Types

```cpp
struct CoreSample {
  int index{0};
  std::optional<double> percent;
  std::optional<double> mhz;
  std::optional<int> package_id;
  std::optional<int> core_id;
  std::optional<int> numa_node;
  bool in_cpuset{true};
};

struct CpuSample {
  std::string model;
  std::optional<int> physical_cores;   // null when topology is unreadable
  int logical_cores{0};                // from /proc/stat
  std::optional<double> total_percent;
  std::vector<CoreSample> cores;       // ascending kernel index
  std::optional<int> sockets;
  std::optional<int> numa_nodes;
  bool cpuset_known{false};
  bool frequency_known{false};
  std::optional<Availability> frequency_why;
  // load1/5/15, context switches, procs_running stay as today
};

enum class CpuViewMode : std::uint8_t { Cells, Heat, Summary };

struct CpuGroup {
  std::string label;   // "S0", "N1", or empty for one group
  int begin{0};        // index into CpuLayout::order
  int count{0};
};

struct CpuLayout {
  bool valid{false};
  CpuViewMode mode{CpuViewMode::Summary};
  int columns{1};
  int rows{0};         // content rows, excluding borders and summary row
  int cell_width{0};
  int tier{0};         // 2 = bar+freq, 1 = freq, 0 = percent only
  std::vector<int> order;      // kernel indices in draw order
  std::vector<CpuGroup> groups;
};
```

`LayoutPlan` gains `CpuLayout cpu;`. `UiState` gains `int detail_scroll{0}` and `Mode::Detail`. `DashboardState` gains `int detail_scroll{0}`. `Mode` is already mapped to a string in `to_dashboard_state`; add `"detail"`.

### Collection

- `/proc/stat` parsing already returns cores sorted by index; keep that, and build `CoreSample` entries from it.
- `/proc/cpuinfo`: parse per-processor blocks into `{index, package_id, core_id, mhz}`; compute `physical_cores` from distinct `(package, core)` pairs and `sockets` from distinct package ids. If the file is unreadable, leave `physical_cores` and topology null.
- NUMA: read `/sys/devices/system/node/node*/cpulist`, parse ranges into `index -> node`. `numa_nodes` is the count of nodes that contain CPUs. If no node interface, null.
- cpuset: read `cpuset.cpus.effective` from the cgroup v2 path (fall back to the v1 path); parse the same range syntax. If unreadable, `cpuset_known=false` and no core is marked outside.
- Frequency: probe one `scaling_cur_freq` read; if fast, refresh all cores every 2 s; otherwise use `cpuinfo` MHz on the same tier and set `frequency_why=NotExposed` only when neither source works.
- Hotplug: each tick rebuilds `CoreSample` entries from the current `/proc/stat` set. Baseline matching remains by kernel index. A new core has `percent=nullopt` until its second sample; removed cores disappear. Topology/frequency may lag one slow-tier refresh and stays optional.
- Cadences live in `Baselines` (`topology_at`, `numa_at`, `cpuset_at`, `freq_at`, `freq_source`), not in the renderer.

### Layout algorithm

```
choose_cpu_layout(inner_w, max_rows, cores, topology):
  if cores.empty() or inner_w < 8: return Summary
  groups = complete-socket groups, else complete-NUMA groups, else one group
  for tier in [2, 1, 0]:                 # widest first
    cell_w = label_w(max index) + gap + percent_w
             + (tier >= 1 ? gap + freq_w : 0)
             + (tier == 2 ? gap + bar_w : 0)
    cols = max(1, (inner_w + gap) / (cell_w + gap))
    rows = ceil(N / cols)
    if cols >= 1 and rows <= max_rows and cols*cell_w + (cols-1)*gap <= inner_w:
      return Cells{tier, cols, rows, cell_w, order=0..N-1, groups}
  heat_rows = sum over groups of rows needed with a label on the first row
  if heat_rows <= max_rows: return Heat{groups, order=0..N-1, rows=heat_rows}
  return Summary{groups, busiest=top 3, rows=min(max_rows, group_rows + 3)}
```

- `max_rows = clamp(panel_height / 3, 3, 16)`; at 120×40 the wide gauge column gives 38 rows, so the cap is 12; at 80×24 the stacked area gives 8.
- Row-major order for cells (c0 c1 c2 across); stable ascending order for heat. No dynamic sorting in the dashboard; the busiest list is explicitly labelled.
- Heat rows: first row of a group loses `label_w` cells (3 for `S0 `); subsequent rows use the full interior width. Groups always start on a new row.
- `CpuLayout.rows` is content only; panel height is `3 + rows` (borders + summary + content). The summary mode has one summary line plus at most `rows` group/busiest lines.
- The planner uses the preferred layout height in `left_total()`/`total()`; the existing sacrifice loops may reduce it, after which `plan.cpu` is recomputed with the smaller `max_rows`. If even summary does not fit, the panel is height 3 and only the summary row is drawn; the detail remains reachable.

### Rendering

- Cells: one row per line, `columns` cells; each cell is `label + optional 4-cell bar + percent + optional freq`. `100%` is the maximum percentage width. No temperature.
- Heat: `heat_glyph(percent, ascii)` maps 0–100 into eight levels (`▁▂▃▄▅▆▇█` / `.:-=+*#@`); `?` for an unread value; `-` for a core outside a known cpuset. Glyph height carries the value, so colour is secondary. A group label prefixes its first row.
- Summary: aggregate percent, socket/core/thread counts, average frequency when known, busiest three, and the shown/total count when numeric cells were not used. Priority order is percent → counts → shown/total → topology → busiest → model; the title badge carries `N cores` / `shown/total` so truncation cannot hide it.
- Detail: overlay area `{0, 1, width, height-2}`. Columns: CPU, PKG, CORE, USE (bar + %), FREQ, SET. At `width < 100` drop PKG/CORE/SET; at `< 70` keep CPU/USE. Rows scroll by `detail_scroll`, page = 10; the last line shows `first-last of N  Esc back`. Frequency `--` with reason when unknown; cpuset `yes`/`out`; no temperature.
- If the CPU metric is unavailable, both panel and detail show the existing `unavailable_text` reason; no rows are fabricated.
- The focused CPU title/help mentions `Enter` only when the panel can open detail (CPU available and cores non-empty); the binding remains harmless otherwise.

### Interaction state machine

```
Normal --Enter (focus 0)--> Detail --Esc | Enter | q--> Normal
Normal --?--> Help --? | q | Esc--> Normal
Normal --/--> Filter --Enter--> Normal --Esc--> Normal (restores filter)
Detail: j/k/d/u/g/G scroll; mouse events ignored; pause/stale/resize still apply
```

- New actions: `OpenDetail`, `CloseDetail`, `DetailScrollUp/Down/PageUp/PageDown/Top/Bottom`. Bindings are table entries, so `help_text()` lists them automatically.
- `apply_escape` closes Detail first, then Help, then cancels Filter.
- `q` in Detail closes Detail, not the monitor; `q` in Normal still quits.
- Opening Detail sets `detail_scroll=0`; closing leaves the process scroll untouched.
- Mouse hit-testing still runs only in Normal; clicking the CPU panel focuses it, then Enter opens Detail. Heat-cell selection is deferred.

### Process percentage

`process_columns` gives CPU 8 cells. Format remains one decimal. Colour computes `share = logical_cores > 0 ? percent / logical_cores : percent` and applies the existing 60/85 thresholds to `share`. The displayed number remains the per-core value.

### JSON

- Keep `per_core_percent[]` exactly as today, in core order.
- Add `core_indices[]`, `per_core_mhz[]` (nullable entries), `frequency` (`available`, `reason`, `source`), and `topology` (`sockets`, `numa_nodes`, `cpuset_known`, `cpuset[]`).
- `physical_cores` is a number when known, `null` when topology is unreadable.
- `docs/json-schema.md` documents the additions and the nullable case; the JSON contract test parses every section and asserts no NaN/Inf and no numeric zero for an unavailable utilisation.

### Patterns used and deliberately not used

- **Strategy** for `Cells/Heat/Summary` selection and drawing; no abstract base class because the interface is a pure function, not polymorphic objects.
- **Adapter** for platform topology/frequency reads; `domain/records` DTOs stay platform-neutral.
- **Presenter / pure function** for `build_dashboard`; it remains the only place that knows layout.
- **Table-driven** registries already used for bindings and panel specs; reuse for the new actions.
- **Nullable value** (`std::optional`, `Metric<T>`) for unknown data; no sentinel zeros.
- Not used: Observer (the sampler already publishes immutable snapshots), Visitor, a widget framework, global terminal state.

## Edge-case matrix

| Case | Expected behaviour | Test |
|---|---|---|
| 0 cores / CPU metric absent | Panel and detail show the availability reason; no rows or zero percent | unit + golden |
| 1–4 cores | Cells if they fit; all cores visible; no heat strip unless needed | golden |
| 5 cores (odd) | Cells or heat; no missing last core; counts exact | unit |
| 8 cores at 80×24 | All 8 represented (heat if cells do not fit); no 2-of-8 | golden + pty |
| 16/32 cores at 120×40 | Cells if they fit; sensors remain visible | golden |
| 64 cores at 120×40 | Heat strip (all cores) or cells if they fit; explicit count | golden |
| 128 cores at 120×40 | Heat in 3 rows, busiest three, no hidden core without count | golden |
| 256 cores at 80×24 | Heat or summary; every core counted; detail reaches the last | golden + unit |
| Sparse cpuN (0,2,3) | Labels c0,c2,c3; topology maps by index | unit |
| Hotplug add/remove | New core `?` until two samples; removed core disappears; no stale | sampling |
| cpuinfo unreadable | physical_cores null, no `0C`; logical utilisation still works | sampling + golden |
| Two sockets | Heat/cells grouped `S0/S1`; summary says `2S`; detail shows package | golden |
| Four sockets / partial topology | Group only if complete; otherwise one group and no invented label | unit |
| NUMA present | Group by NUMA only when sockets are unavailable and NUMA is complete | unit |
| cpuset restricted | `-` in heat, `out` in detail, summary count; not colour-only | golden |
| Frequency fast | Per-core MHz shown in cells/detail | unit |
| Frequency slow/absent | Probe fallback; `--` + reason; no tick stall | sampling |
| Temperature only package-level | Sensors panel unchanged; detail does not invent per-core temps | design |
| 60×10 minimum | Summary only; detail reachable; no clipped line | golden |
| 80×24 / 72×20 | No line exceeds width; details degrade by width | golden + pty |
| 110/239/240 width boundary | Same layout policy; 240 may use more columns | unit |
| 318×80 ultrawide | Extra width used for cells; not empty margins | golden |
| ASCII locale | Eight ASCII levels; no Unicode glyph | golden + pty |
| No colour / high contrast | Glyph shape/labels carry meaning; contrast test passes | unit |
| Detail open + pause | Frozen snapshot values; timestamp stays | pty |
| Detail open + resize | Scroll clamps; layout reflows; no corruption | pty |
| Detail open + q | Monitor stays alive; only detail closes | input test |
| Detail open + Esc | Closes detail before help/filter handling | input test |
| Filter/help while detail open | Detail is modal; no key leakage | input test |
| Mouse disabled | Keyboard-only path works | pty |
| Process 400 % on 128 threads | Display 400.0; colour by 3.1 % machine share | golden |
| Process 700 % on 8 threads | 87.5 % share → critical role | unit |
| logical_cores = 0 | No division by zero; fallback colour | unit |
| JSON old consumers | Existing keys keep type/meaning; new keys additive; null only for unknown physical count | json contract |
| 256-core render budget | Layout + frame ≤1 ms at 120×40 (release) | benchmark |

## Risks / Trade-offs

- **Heat strip readability** → eight-level glyphs plus numeric busiest list and detail; golden frames at 80×24/120×40; user feedback before adding config.
- **Topology is partial or wrong in VMs/containers** → group only when complete; label unknown; never infer from index ranges.
- **cpuset semantics differ between v1/v2** → read `effective` first; if unreadable, mark unknown and do not mark cores.
- **Frequency sysfs is slow** → probe once, fall back to cpuinfo, refresh on a slow tier; no per-tick read.
- **Physical null breaks a JSON consumer** → documented breaking edge, release note, JSON contract test; numeric values unchanged elsewhere.
- **CPU height cap hides a core numerically** → heat/summary plus detail; the spec requires representation or explicit count, not numeric cells for every core.
- **Mode interactions** → Detail is modal and scroll state is separate; input tests cover Esc/q/filter/help precedence.
- **Performance/allocation churn** → O(N) layout, O(N) top-three, bounded group/rows; benchmark and allocation budget.
- **Guardrail pressure** → no new escape literals; heat glyphs live in the renderer as text; `src/terminal/` remains the only escape emitter.

## Migration Plan

- Add the new model fields and tests first (red); keep `per_core_percent` output during the transition.
- Implement layout modes and detail; update golden/pty tests; then remove the old positional label code and the dead `core_mhz` field.
- Update `docs/json-schema.md`, README, and verification matrix; no persisted data or config migration.
- Rollback is a revert of the change; the JSON additions are ignored by older consumers, and the nullable `physical_cores` is the only intentional incompatibility (documented).
- No feature flag: the change is internal to the monitor and the old layout is not a supported configuration.

## Open Questions

- Whether the heat strip should default above a specific threshold or always be chosen by fit is settled by the algorithm; the exact cell-tier widths may be tuned after testing on 128/256-thread hardware without changing the specs.
- Per-core temperature mapping and mouse selection in the heat strip are deliberately deferred; they would be separate changes.

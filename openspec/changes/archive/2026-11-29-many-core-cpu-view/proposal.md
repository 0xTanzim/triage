# Proposal

## Why

On a 128-thread machine the dashboard shows 25 cores at 120×40 and only 2 at 80×24; the rest exist solely as a `+N more` note that can itself be clipped, and no screen can reach them. Multi-socket machines lose the highest-numbered socket first because the tail is dropped. Process CPU% is per-core but coloured with machine-wide thresholds, so a normal four-thread application looks critical on a large host. More hardware currently makes the product worse — exactly where a monitor should get more useful.

This change makes CPU visibility scale-correct and inspectable before any new panel is added. It is the first implementable change in the modernization plan; the data-surface, UI-shell and verification-matrix changes follow.

## What Changes

- Carry the real `cpuN` index for every per-core sample instead of using the array position as the label.
- Collect CPU topology on a slow tier: sockets (`physical_package_id`), NUMA nodes, and the cgroup cpuset; collect per-core frequency from `cpufreq` with a probe-then-fallback policy, and never render an unknown physical-core count as `0C`.
- **BREAKING** (JSON only, rare): `physical_cores` becomes `null` when the platform cannot report physical topology, instead of a false `0`. Numeric values on hosts that do expose topology are unchanged.
- Replace the fixed 1–2 column core grid with three presentation modes chosen from cores, width and height:
  - tiered numeric cells (`cN  87%  3.8G`), columns computed from available space;
  - a heat strip with one glyph per core (`▁▂▃▄▅▆▇█`, ASCII `.:-=+*#@`), grouped by socket/NUMA;
  - a summary fallback (aggregate, per-group averages, busiest three) with an explicit count.
- Bound the CPU panel height so core count can never evict sensors, memory or disk; keep a minimum core row and never drop cores silently.
- Add a CPU detail overlay: `Enter` on the focused CPU panel opens a scrollable table of every core (index, package/core, utilisation, frequency, cpuset membership), with page keys and a back action. The help view lists the new bindings.
- Fix process CPU% presentation: keep per-core values, colour by share of all logical CPUs, and widen the column so values above 999.9 % are not truncated.
- Add synthetic scale tests (8, 16, 64, 128, 256 cores at 80×24, 120×40, 240×60, 318×80) and layout/core-coverage invariants that fail on today's code.
- Extend JSON additively: `core_indices[]`, `per_core_mhz[]`, and a `topology` object. Existing keys keep their type and meaning.

**Out of scope:** GPU/environment/disk-I/O panels, configuration persistence, per-core history, per-core temperature mapping, a TUI framework dependency, and any Rust rewrite.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `live-monitoring`: the CPU panel must represent every core at every supported size, expose an inspectable per-core detail view, and keep process CPU colouring meaningful on high-core-count hosts.
- `system-snapshot`: the CPU report gains real per-core indices, socket/NUMA/cpuset topology, per-core frequency availability, and an explicit unknown physical-core count.
- `terminal-presentation`: core heat-strip glyphs obey the existing UTF-8/ASCII and display-width rules, including at 80×24 and above 160 columns.

## Impact

- Code: `src/sampling/snapshot.hpp`, `src/sampling/collect.cpp`, `src/parsers/linux.cpp`, `src/platform/linux/sources.{hpp,cpp}`, `src/render/dashboard.{hpp,cpp}`, `src/app/{bindings.hpp,input.cpp,monitor.cpp}`, `src/cli/json.cpp`, `docs/json-schema.md`, `README.md`, `tests/*` (dashboard, input, sampling, json contract), `tests/monitor_smoke.py`.
- APIs: JSON gains additive fields; `per_core_percent` remains present and unchanged in type. No public CLI flag changes are required.
- Dependencies: none. No new process, thread, socket, signal, file write or privilege.
- Performance: layout and drawing stay O(cores + visible cells); top-three selection is O(N); the 256-core render budget remains ≤1 ms at 120×40. Frequency reads are probed and tiered so a slow `cpufreq` cannot stall a tick.

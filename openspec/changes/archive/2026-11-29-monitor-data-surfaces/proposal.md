# Proposal

## Why

The sampler already collects data the dashboard never shows. A laptop user gets no battery time remaining; a gamer gets no GPU card; a container or VM occupant gets no indication that they are confined or capped — even though every one of these values is already measured, already in `vitals info`, and already in the JSON document. Disk and network panels hide the throughput and error counters the sampler computes every tick, and the two honesty signals the product otherwise leads with (a slow tier's age, a scan that dropped processes) are silently discarded in the monitor. The data exists; only the surface is missing.

This change renders the collected-but-unshown data on the live dashboard, under the same rules as everything else: a value that is absent renders nothing, never zero; anything new must fit the existing layout budget and sacrifice order without evicting CPU, memory, disk or network.

## What Changes

- Add a **GPU** card: one line per adapter (vendor, model when known, device id and driver otherwise), shown only when `/sys/class/drm` reports a card; non-focusable, like sensors. Participates in the height budget and sacrifice order after sensors.
- Add an **ENVIRONMENT** one-row strip: container / VM / WSL marker plus cgroup memory and CPU limits, shown only when the environment says something worth saying (a marker or a limit). Bare metal with no limits renders nothing.
- **DISK panel**: show per-mount read/write throughput when the rate window exists; degrade by width, keep the one-line compact summary unchanged.
- **NETWORK panel**: show interface error counters only when they are non-zero (stated in text, never colour alone), and IPv6 addresses at wide widths.
- **SENSORS card**: show the tier age of the sensor reading, exactly as the process panel does.
- **BATTERY**: show time remaining when the source reports `seconds_left`.
- **PROCESSES badge**: name dropped processes when a scan overflowed (`447 procs (+12 dropped)`).
- Layout: the two new cards slot into the existing plan, are the first things sacrificed when height is short, and are named in the footer's hidden list.
- No JSON changes: every field rendered here is already serialized. No new sources, threads, privileges or reads.

**Out of scope:** GPU utilisation/temperature (not collectible read-only without vendor tooling), MAC address display (JSON-only), interpreting CPU percentages against a cgroup CPU cap, per-core temperature mapping, configuration persistence, a process tree, and any new dependency.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `live-monitoring`: the dashboard gains GPU and environment cards that obey availability, height-budget and sacrifice rules, and the disk, network, sensors and process panels gain the diagnostics their sources already provide.

## Impact

- Code: `src/render/dashboard.{hpp,cpp}` (panels, plan, sacrifice), `tests/*` (dashboard golden, sampling fixtures), `tests/monitor_smoke.py` (host-conditional assertions), `README.md`, `docs/verification.md`.
- APIs: none. JSON, CLI flags and `vitals info` output are unchanged.
- Dependencies: none. No new process, thread, socket, signal, file write or privilege.
- Performance: the two new cards are fed by the existing slow-tier caches; the fast tick redraws text only. Layout and frame cost stay within the measured 256-core budget; disk/network rows add bounded string work per visible row.

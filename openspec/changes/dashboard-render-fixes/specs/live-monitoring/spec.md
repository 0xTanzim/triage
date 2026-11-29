# Spec Delta

## MODIFIED Requirements

### Requirement: CPU core visibility
The dashboard SHALL represent every online logical CPU at every supported terminal size, using numeric cells, a one-glyph-per-core strip, or — only when neither fits — a summary. The summary SHALL state the number of hidden cores exactly once and SHALL name the key that opens the per-core detail view. It MUST NOT drop cores without an explicit count and MUST NOT present an unknown core as idle.

#### Scenario: All cores at a standard size
- **WHEN** the host has 128 logical CPUs and the terminal is 120×40
- **THEN** every CPU is represented by a numeric cell or a heat-strip glyph, and any core not shown numerically is counted in the panel summary

#### Scenario: Small terminal
- **WHEN** the host has 8 logical CPUs and the terminal is 80×24
- **THEN** all 8 CPUs are represented, at minimum as distinct heat-strip glyphs, and none is silently omitted

#### Scenario: Core count does not evict other panels
- **WHEN** the host has 32 or more logical CPUs and the terminal is 120×40
- **THEN** the CPU panel stays within its height budget and the sensors, memory, disk and network panels that fit before the CPU change remain available

#### Scenario: Sparse kernel numbering
- **WHEN** `/proc/stat` reports cpu0 and cpu2 but not cpu1
- **THEN** the display labels those entries c0 and c2, and does not relabel them c0 and c1

#### Scenario: Topology unavailable
- **WHEN** socket or NUMA information cannot be read
- **THEN** the cores are presented as a single ungrouped set and no socket or node label is invented

#### Scenario: CPU outside the cgroup cpuset
- **WHEN** the process is confined to a cgroup cpuset that excludes some online CPUs
- **THEN** excluded CPUs are visually distinct from idle CPUs and the distinction is stated in text, not colour alone

#### Scenario: CPU source unavailable
- **WHEN** the CPU source cannot be read
- **THEN** the panel shows the unavailable reason and no core, count or percentage is rendered as zero

#### Scenario: Summary names the detail view
- **WHEN** even the heat strip cannot fit at the current height
- **THEN** the summary states the hidden-core count once and names the key that opens the per-core detail, so the representation is never a dead end

#### Scenario: Count appears once
- **WHEN** the summary tier renders
- **THEN** the shown/hidden count appears once in the panel, not duplicated between the title badge and the summary line

### Requirement: Keyboard control
The dashboard SHALL support quit, pause, process filter, process sort, theme switch, panel focus, panel zoom, the explain overlay, help and scrolling through documented keys, and the help view SHALL list every action once, grouped by the mode it applies in.

#### Scenario: Help is complete
- **WHEN** the user presses `?`
- **THEN** every key the dashboard responds to appears in the help overlay, including the explain key, and `q` or `Esc` closes it

#### Scenario: Help lists each action once
- **WHEN** the help overlay is open
- **THEN** each action appears exactly once, alias keys such as the two Enter bytes collapse into one row, and filter and overlay keys are grouped under their modes rather than interleaved

#### Scenario: Quit
- **WHEN** the user presses `q`
- **THEN** the dashboard exits with status 0 and the terminal is restored

## ADDED Requirements

### Requirement: Overlays replace the panels
The help, explain and per-core detail overlays SHALL replace the data panels completely: the overlay interior SHALL be cleared before it is drawn, so no panel text, border or sparkline shows through at any terminal size or glyph mode.

#### Scenario: Help clears the panels
- **WHEN** the help overlay is open at 100×24 on a busy host
- **THEN** the interior holds only help lines — no process rows, badges or disk values show through

#### Scenario: Explain clears the panels
- **WHEN** the explain overlay is open at 120×40
- **THEN** the interior holds only explain lines and the header and footer bands, with no leftover panel content

#### Scenario: Core detail clears the panels
- **WHEN** the per-core detail is open at 120×40
- **THEN** its header row and core rows render without fragments of the dashboard that was underneath

#### Scenario: Clean under zoom and pause
- **WHEN** a panel is zoomed or the display is paused and an overlay opens
- **THEN** the overlay is still complete, and closing it restores the zoomed or paused dashboard unchanged

#### Scenario: ASCII mode
- **WHEN** the terminal uses glyph fallback
- **THEN** the overlay clearing and content hold in ASCII mode

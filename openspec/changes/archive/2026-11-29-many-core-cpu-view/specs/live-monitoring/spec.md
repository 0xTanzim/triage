# Spec Delta

## ADDED Requirements

### Requirement: CPU core visibility
The dashboard SHALL represent every online logical CPU at every supported terminal size, using numeric cells, a one-glyph-per-core strip, or a summary that explicitly states how many cores are not shown. It MUST NOT drop cores without an explicit count and MUST NOT present an unknown core as idle.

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

### Requirement: Per-core inspection
The dashboard SHALL provide a keyboard-reachable detail view that lists every logical CPU with its kernel index, utilisation and frequency when exposed. The view SHALL scroll to every entry even when the host has more CPUs than screen rows, and closing it MUST NOT quit the monitor.

#### Scenario: Open and close the detail view
- **WHEN** the CPU panel is focused and the user presses Enter
- **THEN** the per-core detail view opens, and Esc or Enter closes it and returns to the dashboard with the monitor still running

#### Scenario: Every core is reachable
- **WHEN** the host has 256 logical CPUs in a detail view of 20 visible rows
- **THEN** scrolling reaches the last CPU, and the view shows the visible range and total count

#### Scenario: Frequency not exposed
- **WHEN** a CPU has no readable frequency
- **THEN** the detail view shows an unavailable marker with a reason or source note instead of zero

#### Scenario: Detail available from the summary fallback
- **WHEN** the terminal is too short for numeric cells and the CPU panel shows only a summary
- **THEN** Enter still opens the detail view and every CPU can be inspected

#### Scenario: Help lists the detail keys
- **WHEN** the user opens the help view
- **THEN** the Enter, scrolling and close bindings for the per-core detail view are listed

### Requirement: Process CPU percentage presentation
The process table SHALL display per-core CPU percentages and SHALL colour them by the process's share of all logical CPUs, so a multi-threaded process on a large host is not marked critical solely for exceeding one core. The displayed value MUST remain readable up to the logical core count.

#### Scenario: Multi-threaded process on a large host
- **WHEN** a 4-thread process uses 400 % of one core on a 128-thread host
- **THEN** the table shows 400.0 and the value is not coloured as critical because it is 3.1 % of the machine

#### Scenario: Genuinely saturated small host
- **WHEN** processes consume 7 of 8 logical CPUs
- **THEN** the affected process values use the attention or critical role according to machine share

#### Scenario: Logical core count unknown
- **WHEN** the logical core count is unavailable or zero
- **THEN** CPU percentage colouring falls back to the previous absolute behaviour and no division by zero occurs

#### Scenario: Wide percentage value
- **WHEN** a process percentage needs more digits than the column normally holds
- **THEN** the value is shown without silent digit loss, or the column widens within the available table width

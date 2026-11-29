# Spec Delta

## MODIFIED Requirements

### Requirement: Dashboard panels
The dashboard SHALL present a header with host, OS, uptime and load, plus CPU, memory and swap, disk, network and process panels, plus a GPU card and an environment strip when their sources report anything, showing every panel that fits the available height.

#### Scenario: Standard terminal
- **WHEN** the terminal is 120×40
- **THEN** all panels are visible with their values current to the latest sample

#### Scenario: Limited height
- **WHEN** the terminal has too few rows for every panel
- **THEN** lower-priority panels are summarised to one line and then dropped in a defined priority order, the footer names what was dropped, and no content is clipped mid-line

#### Scenario: GPU present
- **WHEN** the host exposes at least one GPU adapter
- **THEN** the dashboard shows one card listing each adapter's vendor and model when known, or vendor with device id and driver otherwise

#### Scenario: GPU source silent
- **WHEN** no GPU adapter is readable
- **THEN** no GPU card, heading or placeholder is rendered

#### Scenario: Constrained environment
- **WHEN** the process runs in a container, virtual machine or WSL, or a cgroup memory or CPU limit is set
- **THEN** the environment strip names it and prints the limits, and the strip takes part in the height sacrifice order

#### Scenario: Unconstrained environment
- **WHEN** the host is bare metal with no cgroup limits
- **THEN** the environment strip is not rendered

#### Scenario: New panels are sacrificed before the core ones
- **WHEN** height is too short for the gauge column
- **THEN** the environment strip and GPU card are hidden before the sensor strip, memory, disk or network are reduced

## ADDED Requirements

### Requirement: Disk throughput presentation
The disk panel SHALL show each visible mount's read and write throughput when the current sample has a rate window, and SHALL show nothing for a rate it cannot compute.

#### Scenario: Rates available
- **WHEN** a mount has both read and write rates for this sample
- **THEN** its row shows both rates in bytes per second without moving the mount name, usage percentage or capacity tail

#### Scenario: Narrow panel
- **WHEN** the panel is too narrow for the rates alongside the existing fields
- **THEN** the rates are dropped by width first and the row never exceeds the panel width

#### Scenario: No rate window
- **WHEN** the sampler has no previous counter reading for a mount
- **THEN** the row shows no rate placeholder rather than a zero

### Requirement: Network diagnostics presentation
The network panel SHALL surface per-interface error counters and IPv6 addresses as text, scaled by terminal width, and SHALL NOT render error counters that are zero.

#### Scenario: Interface with errors
- **WHEN** an interface's receive or transmit error counter is greater than zero
- **THEN** its row states the error count in text, distinct from idle and down states

#### Scenario: Error-free interface
- **WHEN** both error counters are zero
- **THEN** no error text is rendered for that interface

#### Scenario: Wide terminal
- **WHEN** the panel has width for a second address column
- **THEN** interfaces with an IPv6 address show it, and interfaces without one show nothing in its place

### Requirement: Battery time remaining
When the battery source reports a time-to-empty or time-to-full estimate, the sensors presentation SHALL show it alongside charge and state, and SHALL show no time when the source reports none.

#### Scenario: Time estimate available
- **WHEN** the battery reports seconds remaining
- **THEN** the battery row shows the estimate as a human duration beside the charge percentage and state

#### Scenario: No time estimate
- **WHEN** the battery reports charge and state but no time estimate
- **THEN** the battery row is unchanged and no zero or placeholder duration appears

### Requirement: Slow-tier staleness and scan overflow
The dashboard SHALL state the age of the sensor tier's value and SHALL name processes dropped by a full scan that exceeded its cap, in both cases only when the value is non-zero.

#### Scenario: Sensor value older than the tick
- **WHEN** the sensor tier last refreshed more than one tick ago
- **THEN** the sensors card states the age of its readings the way the process panel does

#### Scenario: Sensor value fresh
- **WHEN** the sensor tier refreshed this tick
- **THEN** the sensors card shows no age marker

#### Scenario: Process scan overflow
- **WHEN** a full process scan hit the process cap and dropped entries
- **THEN** the process panel's badge names the dropped count alongside the total

#### Scenario: No overflow
- **WHEN** the scan captured every process
- **THEN** the badge shows no dropped count

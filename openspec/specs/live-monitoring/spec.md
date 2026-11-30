# live-monitoring Specification

> **v1 specification (historical).** This describes the v1 product on `main` (info/monitor, batch, JSON, config). The v2 rebuild on `rebuild/v2` is a single full-screen `triage` cockpit; use `docs/blueprint-v3/`, `README.md` and `AGENTS.md` as the current contract. Do not implement against this file on v2.


## Purpose
Continuously samples machine state and presents it as an interactive, strictly read-only dashboard that stays legible and responsive from an 80×24 SSH session through to an ultrawide local terminal.

## Requirements

### Requirement: Continuous sampling and redraw
The dashboard SHALL sample and redraw on a fixed interval defaulting to one second and configurable between 250 milliseconds and 10 seconds, and SHALL process keyboard input between redraws.

#### Scenario: Configured interval
- **WHEN** the user starts `vitals monitor --interval 500ms`
- **THEN** the display refreshes approximately twice per second and the header shows the active interval

#### Scenario: Sampling slower than the interval
- **WHEN** a source takes longer than the configured interval to return
- **THEN** the affected panel keeps its last value marked stale, and input and other panels remain responsive

#### Scenario: A source on a slower cadence
- **WHEN** a source is refreshed less often than the redraw interval, such as the process table
- **THEN** its panel shows the age of its value and the panels that can refresh continue to do so on the interval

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

### Requirement: Mouse support
The dashboard SHALL enable mouse interaction only after a successful terminal capability probe, and when enabled SHALL support clicking to focus a panel, scrolling the process list and clicking a sortable column header.

#### Scenario: Mouse unsupported
- **WHEN** the terminal does not answer the mouse capability probe
- **THEN** mouse handling is disabled silently, no mouse escape sequences are emitted, and keyboard control is unaffected

### Requirement: Read-only operation
The dashboard MUST NOT send signals to processes, alter process priority, mount or unmount filesystems, write files, or in any other way mutate system state, and MUST NOT open network connections.

#### Scenario: No process actions exist
- **WHEN** a process is selected in the process panel
- **THEN** no key sequence signals, stops, kills or reniced that process, and the help lists no such action

### Requirement: Terminal state restoration
The dashboard SHALL restore the cursor, alternate screen, mouse mode and terminal modes on normal exit, on SIGINT, SIGTERM and SIGHUP, and on an internal error or panic.

#### Scenario: Interrupted by signal
- **WHEN** the user presses Ctrl-C while the dashboard is running
- **THEN** the terminal is left with a visible cursor, normal screen and echoed input, and the exit status reflects an interruption

#### Scenario: Internal error
- **WHEN** rendering fails mid-frame
- **THEN** the terminal is restored before a short error message is printed, and no raw escape text is left on screen

### Requirement: Resilience to failing sources
A source that fails during a session SHALL mark only its own metrics unavailable with a timestamp, and the dashboard SHALL keep running and recover automatically when the source returns.

#### Scenario: Device removed at runtime
- **WHEN** a monitored disk is unmounted or a network interface disappears
- **THEN** its panel entry is marked unavailable, the remaining panels continue updating, and no crash occurs

### Requirement: Pause and inspect
Pause SHALL freeze the displayed values while sampling continues, SHALL show when the frozen values were taken, and SHALL resume cleanly to current data.

#### Scenario: Pause then resume
- **WHEN** the user pauses, waits, then resumes
- **THEN** values remain fixed during the pause with the frozen timestamp visible, and after resume the display jumps to current data without replaying intermediate samples

### Requirement: Process filtering and sorting
The process panel SHALL filter by substring over process name, user and PID, SHALL sort by any column in either direction, SHALL compose filter and sort, and SHALL show a clear empty state when nothing matches. While a filter is active outside filter mode, the process panel SHALL name it, so a narrowed list is never unexplained.

#### Scenario: Filter with no matches
- **WHEN** the user types a filter string that matches no process
- **THEN** the panel displays an explicit no-match state that still shows the active filter, and clearing the filter restores the full list

#### Scenario: Active filter named outside filter mode
- **WHEN** a filter has been accepted and the dashboard is back in normal mode
- **THEN** the process panel states the active filter, and the statement disappears when the filter is cleared

### Requirement: Paste-safe filter input
The filter field SHALL enable bracketed paste while it is active so that pasted text is inserted as text and never interpreted as an action key.

#### Scenario: Paste containing action keys
- **WHEN** the user pastes text containing `q` into the filter field
- **THEN** the text is inserted into the filter, the dashboard does not quit, and the filter applies to the pasted string

### Requirement: Resize handling
The dashboard SHALL reflow on terminal resize without leaving partially drawn or corrupted output, and below its minimum usable size SHALL display a clear message instead of a garbled layout.

#### Scenario: Resize below minimum
- **WHEN** the terminal is resized to fewer than 60 columns or fewer than 10 rows
- **THEN** the dashboard shows a single readable message stating the minimum size, and restores the full layout when the terminal grows again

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

### Requirement: Filter mode is visible and escapable
While the filter field is active, the dashboard SHALL show a filter prompt containing the current text and naming the keys that leave it, so the mode and its exit are visible without documentation. Every printable character SHALL remain typeable as filter text. Esc cancels and restores the pre-filter text; Enter accepts. The help view SHALL list the prompt's keys.

#### Scenario: Prompt shows while typing
- **WHEN** the user presses `/` and types
- **THEN** a prompt names filter mode, echoes the current text as it grows and shrinks, and states how to accept and cancel; leaving filter mode removes the prompt

#### Scenario: Letters type as filter text
- **WHEN** the user types `q` or any other printable character while the field is active
- **THEN** the character is appended to the filter text, the dashboard keeps running, and the prompt shows it

#### Scenario: Esc cancels filter mode
- **WHEN** the user presses Esc while the field is active
- **THEN** the filter text is restored to what it was before the field opened, the prompt disappears, and the dashboard returns to normal mode

#### Scenario: Enter accepts filter mode
- **WHEN** the user presses Enter while the field is active
- **THEN** the typed text becomes the active filter, the prompt disappears, and the dashboard returns to normal mode

#### Scenario: Help lists the filter keys
- **WHEN** the user opens the help view
- **THEN** the filter prompt, the accept key and the cancel key are listed

### Requirement: Panel zoom
The `z` key SHALL toggle a zoom on the focused panel: the panel spans the whole dashboard interior, and `z` or Esc restores every panel. While zoomed, the number keys SHALL move the zoom to the named panel. Zoom SHALL NOT change the interaction mode: filter, sort, scrolling, pause and help keep working on the zoomed panel, and the footer SHALL name the restore key while zoomed.

#### Scenario: Zoom and restore
- **WHEN** the user focuses the process panel and presses `z`, then presses Esc
- **THEN** the process panel first spans the interior alone and afterwards all panels return

#### Scenario: Zoom follows the number keys
- **WHEN** the network panel is zoomed and the user presses `1`
- **THEN** the CPU panel is zoomed instead

#### Scenario: Keys keep working while zoomed
- **WHEN** the process panel is zoomed and the user applies a filter and sorts
- **THEN** the zoomed panel applies both, exactly as it would unzoomed

#### Scenario: Restore key is visible
- **WHEN** a panel is zoomed
- **THEN** the footer states how to restore every panel

### Requirement: Panel selection
`monitor` SHALL accept a panel selection — the `--only` flag or the config `only` key — using the `info` section identifiers except `system`, which has no panel. The header and footer SHALL always render. The dashboard SHALL show exactly the selected panels that speak, no placeholder for a selected card whose source reports nothing, and the height sacrifice order SHALL still apply within the selection; the footer names only panels dropped for height, not ones excluded by the selection.

#### Scenario: Selected panels only
- **WHEN** monitor runs with `--only cpu,network` on a healthy host
- **THEN** the interior shows the CPU and network panels and no others

#### Scenario: System is not a panel
- **WHEN** monitor runs with `--only system`
- **THEN** the command is a usage error explaining that the header is always present

#### Scenario: Selected card with no data
- **WHEN** monitor runs with `--only sensors` on a host exposing no sensors
- **THEN** the interior shows no sensor card and no placeholder, and the canvas stays deliberately empty

#### Scenario: Selection and short height
- **WHEN** the selection names more panels than the height can show
- **THEN** the sacrifice order drops the lower-priority selected panels and the footer names exactly those

### Requirement: Explain overlay
The `e` key SHALL open a modal explain overlay that replaces the data panels while the header and footer stay, and Esc or `q` SHALL close it. The overlay SHALL scroll with `j`, `k`, `d`, `u`, `g` and `G`, and the help view SHALL list `e`. While the display is paused, the overlay explains the frozen snapshot.

#### Scenario: Open and close
- **WHEN** the user presses `e` and then Esc
- **THEN** the overlay replaces the data panels while the header and footer stay, and afterwards the panels return

#### Scenario: Scrollable
- **WHEN** the overlay holds more lines than the screen and the user presses `d` or `G`
- **THEN** the overlay pages and jumps like the help view, bounded at its ends

#### Scenario: Paused explains the frozen snapshot
- **WHEN** the user pauses and then presses `e`
- **THEN** the overlay states the frozen values' story, including the paused-at timestamp already shown by the footer

#### Scenario: Help lists the explain key
- **WHEN** the user opens the help view
- **THEN** `e` appears with its explain binding

### Requirement: Explain names absence and staleness
For every section, the overlay SHALL state whether its value is current, absent or down. An absent section SHALL carry the same reason vocabulary `info --explain` uses and the source that was attempted. A down section SHALL carry the instant it went down and the reason. A slow tier SHALL state its value's age.

#### Scenario: Absent section names reason and source
- **WHEN** a section is absent because its source is not exposed
- **THEN** the overlay names the reason and the source path, exactly as `info --explain` would

#### Scenario: Down section names since and why
- **WHEN** a section failed during the session
- **THEN** the overlay states the instant it went down and the failure reason

#### Scenario: Slow tier states its age
- **WHEN** the process scan or sensor walk is older than one fast tick
- **THEN** the overlay states that value's age instead of implying it is current

### Requirement: Explain names partial gaps
The overlay SHALL name the partial gaps inside otherwise-current sections: mounts and interfaces without a rate window, cores whose rate is unreadable or outside the cpuset, the frequency source and its reason when absent, and the dropped-process count when a scan hit the cap.

#### Scenario: Missing rate window named
- **WHEN** a mount or interface has no rate window yet
- **THEN** the overlay names it as lacking a rate, never as zero

#### Scenario: Cpuset and unread cores named
- **WHEN** cores are outside the cpuset or their rate is unreadable
- **THEN** the overlay counts them explicitly instead of implying they are idle

#### Scenario: Dropped processes named
- **WHEN** a process scan hit the cap
- **THEN** the overlay states how many processes were dropped, matching the panel badge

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

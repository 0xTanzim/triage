# live-monitoring Specification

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
The dashboard SHALL present a header with host, OS, uptime and load, plus CPU, memory and swap, disk, network and process panels, showing every panel that fits the available height.

#### Scenario: Standard terminal
- **WHEN** the terminal is 120×40
- **THEN** all panels are visible with their values current to the latest sample

#### Scenario: Limited height
- **WHEN** the terminal has too few rows for every panel
- **THEN** lower-priority panels are summarised to one line and then dropped in a defined priority order, the footer names what was dropped, and no content is clipped mid-line

### Requirement: Keyboard control
The dashboard SHALL support quit, pause, process filter, process sort, theme switch, panel focus, help and scrolling through documented keys, and the help view SHALL list every binding.

#### Scenario: Help is complete
- **WHEN** the user presses `?`
- **THEN** every key the dashboard responds to appears in the help overlay, and `q` or `Esc` closes it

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
The process panel SHALL filter by substring over process name, user and PID, SHALL sort by any column in either direction, SHALL compose filter and sort, and SHALL show a clear empty state when nothing matches.

#### Scenario: Filter with no matches
- **WHEN** the user types a filter string that matches no process
- **THEN** the panel displays an explicit no-match state that still shows the active filter, and clearing the filter restores the full list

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

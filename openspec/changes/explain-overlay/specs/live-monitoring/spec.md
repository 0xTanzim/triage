# Spec Delta

## MODIFIED Requirements

### Requirement: Keyboard control
The dashboard SHALL support quit, pause, process filter, process sort, theme switch, panel focus, panel zoom, the explain overlay, help and scrolling through documented keys, and the help view SHALL list every binding.

#### Scenario: Help is complete
- **WHEN** the user presses `?`
- **THEN** every key the dashboard responds to appears in the help overlay, including the explain key, and `q` or `Esc` closes it

#### Scenario: Quit
- **WHEN** the user presses `q`
- **THEN** the dashboard exits with status 0 and the terminal is restored

## ADDED Requirements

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

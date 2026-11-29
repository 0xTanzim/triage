# Spec Delta

## MODIFIED Requirements

### Requirement: Non-interactive output
When standard output is not a terminal, `monitor` SHALL refuse to start with an actionable message naming the `info` subcommand unless `--batch` is given, and `info` SHALL default to plain, non-escape output.

#### Scenario: Piped info
- **WHEN** the user runs `vitals info | cat`
- **THEN** the output contains no escape sequences and is valid aligned text

#### Scenario: Piped monitor
- **WHEN** the user runs `vitals monitor | cat`
- **THEN** the command exits non-zero with a message directing the user to `vitals info`

#### Scenario: Piped batch monitor
- **WHEN** the user runs `vitals monitor --batch | cat`
- **THEN** the command runs, writes plain-text samples and emits no escape sequences

### Requirement: Theme selection
The tool SHALL provide a default theme and at least one high-contrast alternative, selectable per invocation by flag or environment variable, and for `monitor` additionally from the config file under the documented precedence, where a flag beats the config. The tool MUST NOT persist theme state to disk in this version.

#### Scenario: High-contrast selection
- **WHEN** the user selects the high-contrast theme
- **THEN** text and background pairs meet a contrast ratio of at least 7:1 for body text

#### Scenario: Theme from config, flag wins
- **WHEN** the config sets `theme = light` and monitor runs with `--theme high-contrast`
- **THEN** the session starts in the high-contrast theme and no file was written

#### Scenario: In-session cycling does not persist
- **WHEN** the user cycles themes with `t` and quits
- **THEN** the chosen theme applies for that session only and no file changed

## ADDED Requirements

### Requirement: Zoomed layout
While a panel is zoomed, it SHALL span the whole dashboard interior between the unchanged header and footer bands, other panels SHALL NOT render, and the height sacrifice and dropped-panel note SHALL NOT apply because no panel was dropped for height. The minimum-size message SHALL behave as before.

#### Scenario: Zoomed panel fills the interior
- **WHEN** the terminal is 120×40 and the process panel is zoomed
- **THEN** the process panel's region is the full interior and the header and footer bands are unchanged

#### Scenario: No dropped-panel note while zoomed
- **WHEN** a panel is zoomed at any size where the unzoomed layout would sacrifice panels
- **THEN** the footer names no hidden panels

#### Scenario: Zoom below minimum size
- **WHEN** the terminal is smaller than the minimum usable size
- **THEN** the too-small message is shown exactly as unzoomed, regardless of zoom state

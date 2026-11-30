# terminal-presentation Specification

> **v1 specification (historical).** This describes the v1 product on `main` (info/monitor, batch, JSON, config). The v2 rebuild on `rebuild/v2` is a single full-screen `triage` cockpit; use `docs/blueprint-v3/`, `README.md` and `AGENTS.md` as the current contract. Do not implement against this file on v2.


## Purpose
Makes every output correct and readable on whatever terminal vitals is attached to, from a monochrome 80×24 SSH session to a truecolor ultrawide display, by detecting capabilities and degrading deliberately instead of assuming a modern terminal.

## Requirements

### Requirement: Colour depth detection and fallback
The tool SHALL determine the terminal's supported colour depth among none, 16, 256 and truecolor, SHALL honour `NO_COLOR`, and MUST NOT emit escape sequences above the detected capability.

#### Scenario: Truecolor terminal
- **WHEN** `COLORTERM` indicates truecolor support
- **THEN** colours are emitted as 24-bit SGR sequences

#### Scenario: 256-colour terminal
- **WHEN** the terminal supports 256 colours but not truecolor
- **THEN** every colour is mapped to the nearest 256-colour palette entry and no 24-bit sequence is emitted

#### Scenario: No colour
- **WHEN** `NO_COLOR` is set or the terminal reports no colour support
- **THEN** the output contains no colour escape sequences and remains fully legible

### Requirement: Unicode fallback
The tool SHALL use Unicode box-drawing, bar, sparkline and core-level glyphs only when the locale and terminal indicate UTF-8 support, and SHALL substitute ASCII equivalents otherwise.

#### Scenario: ASCII-only environment
- **WHEN** the active locale is not UTF-8
- **THEN** every box, bar and sparkline is rendered with ASCII characters and no Unicode glyph appears in the output

#### Scenario: ASCII core strip
- **WHEN** the host exposes more cores than the panel can draw as numeric cells and the locale is not UTF-8
- **THEN** each core is represented by a distinct ASCII level glyph from a documented eight-level set and no Unicode block or heat glyph appears in the output

### Requirement: Display width correctness
Rendered output MUST NOT exceed the terminal width; widths SHALL be computed from the number of terminal columns occupied by each glyph, including wide and combining characters, and over-long values SHALL be truncated with a visible marker at a documented position.

#### Scenario: Long process name
- **WHEN** a process name is wider than its column
- **THEN** it is truncated with an ellipsis at a consistent position and the row does not wrap

#### Scenario: Wide characters in a name
- **WHEN** a process name contains double-width characters
- **THEN** the column alignment of following fields is preserved

### Requirement: Layout adaptation
The layout SHALL remain usable at 80×24, SHALL collapse panels in a defined priority order below that width, and above 160 columns SHALL divide the width so that both columns carry data: the gauge column SHALL grow with the terminal up to a documented cap instead of staying at its minimum, and surplus height that no card can fill SHALL be left as plain canvas rather than a stretched box.

#### Scenario: Narrow terminal
- **WHEN** the terminal is 72 columns wide
- **THEN** lower-priority panels are collapsed or summarised and no line exceeds 72 columns

#### Scenario: Gauge column grows with width
- **WHEN** the terminal widens from 120 to 220 columns
- **THEN** the gauge column widens with it up to the documented cap, wide enough for fields that narrower widths drop, such as disk throughput and second addresses

#### Scenario: No stretched empty box
- **WHEN** the gauge cards cannot fill the gauge column's height
- **THEN** each card keeps at most the rows its data needs and any remainder is plain canvas, so no bordered card is mostly empty rows

#### Scenario: Sensor card rows match its data
- **WHEN** the sensors source includes stopped fans that the card does not render
- **THEN** the card's height counts only the rows it renders and no interior row is blank

#### Scenario: Ultrawide terminal
- **WHEN** the terminal is 220 columns wide
- **THEN** both columns use their width for data — wider gauge panels and additional process columns — and content is not padded with empty margins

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

### Requirement: Meaning is never carried by colour alone
Every state the interface conveys with colour SHALL also be conveyed by a label, glyph or position, so the interface remains fully interpretable without colour.

#### Scenario: Monochrome interpretation
- **WHEN** the output is rendered with colour disabled
- **THEN** every state still distinguishable, including availability, severity, and selected panel

### Requirement: Clean teardown
No exit path SHALL leave an unterminated escape sequence, a hidden cursor, an active alternate screen or an active mouse mode, including error and signal paths.

#### Scenario: Error during startup
- **WHEN** initialisation fails after enabling the alternate screen
- **THEN** all terminal modes enabled so far are reversed before the error message is printed

### Requirement: Untrusted text is sanitised
Text obtained from the system, including process names, interface names and mount paths, SHALL be neutralised before rendering so that embedded control characters or escape sequences cannot alter the terminal.

#### Scenario: Malicious process name
- **WHEN** a process name contains an ANSI escape sequence
- **THEN** the sequence is rendered as inert visible text or replaced, and the terminal state is unaffected

### Requirement: No autowrap or scrolling
Rendering SHALL NOT trigger terminal autowrap, scrolling, or displacement of existing content, and the bottom-right cell of the screen SHALL be treated as unsafe to write.

#### Scenario: Layout exactly fills the screen
- **WHEN** the layout exactly fills a terminal of W columns by H rows
- **THEN** the final cell is not written and the display does not scroll

#### Scenario: Value at the boundary
- **WHEN** a value would occupy the last column of the last row
- **THEN** it is truncated one cell earlier so that no wrap occurs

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

### Requirement: Bars agree with their values
A bar SHALL render at least one filled cell for any nonzero value when its track fits, and no filled cells for exactly zero; a value and its bar SHALL never disagree about whether the value is zero.

#### Scenario: Small nonzero load
- **WHEN** a core reports 8% and the bar track has four cells
- **THEN** the bar shows at least one filled cell next to the printed 8%

#### Scenario: Exact zero
- **WHEN** a core reports exactly 0%
- **THEN** the bar has no filled cells and the printed value says 0%

#### Scenario: ASCII mode
- **WHEN** the terminal uses glyph fallback
- **THEN** the bar agreement holds with ASCII fill glyphs

# Spec Delta

## MODIFIED Requirements

### Requirement: Keyboard control
The dashboard SHALL support quit, pause, process filter, process sort, theme switch, panel focus, panel zoom, help and scrolling through documented keys, and the help view SHALL list every binding.

#### Scenario: Help is complete
- **WHEN** the user presses `?`
- **THEN** every key the dashboard responds to appears in the help overlay, including the zoom key, and `q` or `Esc` closes it

#### Scenario: Quit
- **WHEN** the user presses `q`
- **THEN** the dashboard exits with status 0 and the terminal is restored

## ADDED Requirements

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

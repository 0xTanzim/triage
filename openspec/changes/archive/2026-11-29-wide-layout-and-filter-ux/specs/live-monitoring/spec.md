# Spec Delta

## MODIFIED Requirements

### Requirement: Process filtering and sorting
The process panel SHALL filter by substring over process name, user and PID, SHALL sort by any column in either direction, SHALL compose filter and sort, and SHALL show a clear empty state when nothing matches. While a filter is active outside filter mode, the process panel SHALL name it, so a narrowed list is never unexplained.

#### Scenario: Filter with no matches
- **WHEN** the user types a filter string that matches no process
- **THEN** the panel displays an explicit no-match state that still shows the active filter, and clearing the filter restores the full list

#### Scenario: Active filter named outside filter mode
- **WHEN** a filter has been accepted and the dashboard is back in normal mode
- **THEN** the process panel states the active filter, and the statement disappears when the filter is cleared

## ADDED Requirements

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

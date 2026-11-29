# Spec Delta

## MODIFIED Requirements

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

#### Scenario: Ultrawide terminal
- **WHEN** the terminal is 220 columns wide
- **THEN** both columns use their width for data — wider gauge panels and additional process columns — and content is not padded with empty margins

# Spec Delta

## MODIFIED Requirements

### Requirement: Unicode fallback
The tool SHALL use Unicode box-drawing, bar, sparkline and core-level glyphs only when the locale and terminal indicate UTF-8 support, and SHALL substitute ASCII equivalents otherwise.

#### Scenario: ASCII-only environment
- **WHEN** the active locale is not UTF-8
- **THEN** every box, bar and sparkline is rendered with ASCII characters and no Unicode glyph appears in the output

#### Scenario: ASCII core strip
- **WHEN** the host exposes more cores than the panel can draw as numeric cells and the locale is not UTF-8
- **THEN** each core is represented by a distinct ASCII level glyph from a documented eight-level set and no Unicode block or heat glyph appears in the output

# Proposal

## Why

Two user-visible problems, both reproduced from the running dashboard on this host:

1. **The wide layout wastes its own width.** The gauge column is `clamp(width / 4, 50, 64)` cells while the process column takes everything else: 28 % vs 72 % at 180×50, 25 % vs 75 % at 240×60. Worse, when the gauge cards cannot fill the column the leftover-filler hands **every** remaining row to the last visible card with no cap — at 180×50 the NETWORK panel is a bordered box of 42 blank rows for one interface. The `terminal-presentation` spec already promises "additional width above 160 columns for more data rather than stretched empty space"; the current layout breaks the second half of that promise.

2. **Filter mode is invisible, so it feels inescapable.** Pressing `/` changes nothing on screen (no prompt, no field), typing narrows the process list silently, and `q` — which closes Help and Detail — types the letter `q` into the hidden filter instead. A pty probe confirms the mechanics work (Enter accepts, Esc cancels, both verified live), but the user reported being trapped because nothing on screen says filter mode exists or how to leave it, and once a filter is accepted there is no visible sign it is still active.

## What Changes

- **Gauge column grows with the terminal.** The left column width becomes `clamp(width / 3, 50, 96)`: gauges keep a workable minimum at 110–150 columns and gain real room on wide ones — enough for disk rates, IPv6 and full memory bars that are currently dropped for width. The process column keeps the remainder; extra width above the table's column set stretches only the command column, which is data.
- **No stretched empty boxes.** Leftover height in the gauge column is distributed to visible cards up to their existing maxima (mounts, interfaces, memory rows, adapter rows, sensor rows). A remainder that no card can honestly absorb becomes a plain canvas strip at the bottom of the column — background only, no border, no title, no fake rows. The regions still tile; nothing renders data that is not there.
- **Filter mode gets a visible prompt.** While the filter field is active, the footer shows `filter: <text>` with the current text plus its exit keys (`Enter apply · Esc cancel`), so typing is visible and the way out is on screen. Every printable character stays typeable as filter text — a text field must not hijack `q` (a filter for `qemu` or `sqlite3` must keep working); what changes is that the user can *see* where their keystrokes go.
- **An accepted filter is visible everywhere.** When a filter is active outside filter mode, the process panel's badge names it (`filter: nginx`), so "no match" states and narrowed lists are explainable, and clearing it (re-open `/`, erase, Enter) is discoverable.
- **No sampling, JSON or CLI changes.** Render and input only.

**Out of scope:** focused panel views / Tab cycling, presets and persisted configuration, compat mode (the next roadmap changes), any new data surfaces, GPU process mapping, mouse behaviour changes.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `terminal-presentation`: the layout adaptation requirement's width rule becomes real — the gauge column grows with width, every card is capped at its data, and surplus height is plain canvas rather than a stretched box.
- `live-monitoring`: filter mode is visibly presented with its exit keys on screen, and an active filter is named outside filter mode.

## Impact

- Code: `src/render/dashboard.{hpp,cpp}` (column split, filler caps, canvas region, filter badge, footer prompt), `src/app/bindings.hpp` (help text for the filter keys), tests under `tests/`. No input-dispatch change: Enter/Esc already carry accept/cancel.
- APIs: none. JSON, CLI flags and `vitals info` are unchanged.
- Dependencies: none. Read-only rules untouched; no new reads, threads or signals.
- Performance: layout arithmetic only; the canvas strip costs nothing. Measured budgets (≤1 ms/frame, ≤8 MiB RSS, ≤800 KiB stripped) must still hold.

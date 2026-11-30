# UX & Hand-Rolled C++20 TUI Architecture Specification

This document translates the interactive HTML/CSS prototype (`prototype/index.html`) into exact terminal cell-grid rules for a **hand-rolled C++20 TUI engine** (no external UI library).

---

## 1. Visual System: 4-Tier Luminance Hierarchy ("Dark Cockpit")

Never use arbitrary bright colors for borders or idle metrics. Map all UI elements to 4 strict luminance tiers plus semantic signals:

| Tier / Token | Dark Cockpit RGB | ANSI-16 Fallback | Usage Rules |
| :--- | :--- | :--- | :--- |
| **Tier 1: Ghost** | `#3c4657` | `Bright Black (8)` | Panel borders, `0` / `0 B/s` (`·`), sleeping state (`·`), unit suffixes (`M`, `G`, `°C`, `%`) |
| **Tier 2: Muted** | `#788496` | `White (7)` | Column headers (`PID`, `CPU%`), secondary metadata (`dev`, `fs`), inactive tabs |
| **Tier 3: Ink** | `#dde4ee` | `Bright White (15)` | Primary metric values, active process names, healthy sensor numbers |
| **Tier 4: Bright** | `#f4f7fb` | `Bold White (15)` | Brand title, top-level CPU%, alert headlines |
| **Signal: Accent** | `#6aa2e8` | `Bright Blue (12)` | **Active focused panel border & title ONLY**, selected row highlight, port tags |
| **Signal: OK** | `#5bb98c` | `Green (2)` | `● NOMINAL`, `R` (Running) state, `UP` interface |
| **Signal: Amber** | `#e2a94b` | `Yellow (3)` | Warning thresholds (`75–89%`), `ORDER LOCKED`, `REPLAY` mode, `T` (Stopped) |
| **Signal: Red** | `#e56464` | `Red (1)` | Critical thresholds (`≥90%`), `D` (Disk stall) state, thermal alerts |

### Typographic & Tabular Discipline in Terminal Cells
1. **1-Cell Inner Padding:** Every panel reserves `1` space left/right padding inside its box-drawing border (`╭─ TITLE ───╮`). Text must never touch border lines.
2. **Right-Aligned Numbers, Left-Aligned Text:** All numeric columns (`PID`, `CPU%`, `MEM`, `I/O`, `TEMP`) align right with fixed precision (`18.4%`, `1.4G`).
3. **Zero-Value Suppression:** Render `0 B/s`, `0.0%` I/O, and `sleeping` state as a single Ghost-tier centered dot (`·`) so real activity (`R`, `D`, `14.5M/s`) pops immediately.
4. **Middle Truncation:** Truncate long paths/commands in the middle (`/usr/…/bin/node`) rather than the right so executable names remain readable.

---

## 2. Responsive Breakpoint Engine (`SIGWINCH` Debounced 20ms)

On terminal resize (`ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws)`), compute `cols` and `rows` and select one of 4 deterministic layout tiers:

| Tier | Terminal Width | Grid Layout (`[1] Overview`) | Process Table Columns Visible |
| :--- | :--- | :--- | :--- |
| **`XL`** | `cols >= 160` | 3 Rows: Top (`65% CPU │ 35% GPU`), Mid (`34% Mem │ 33% Disk │ 33% Net`), Bot (`72% Procs │ 28% Thermals`) | `PID`, `APP`, `ST`, `CPU%`, `MEM`, `DISK I/O`, `FDs` |
| **`MD`** | `110 – 159` | Same 3-Row grid; `FDs` column shed | `PID`, `APP`, `ST`, `CPU%`, `MEM`, `DISK I/O` |
| **`SM`** | `75 – 109` | 2-Column split-pane friendly: Top (`100% CPU`), Mid (`50% Mem │ 50% Disk`, `Net` spans 2 cols), Bot (`100% Procs`; `Thermals` moves to top status strip) | `PID`, `APP`, `CPU%`, `MEM` |
| **`XS`** | `< 75` or `rows < 20` | Single-column focus: 1-row compact summary strip (`CPU · MEM · TEMP`) + `100% Procs` | `APP`, `CPU%`, `MEM` |

### Strict Slot Budget Rule
A widget **never** expands vertically beyond its allocated rectangle `Rect{x, y, w, h}`.
- If items exceed `h - 2`, clip cleanly and show `+N more` in the panel header.
- When the user focuses that panel (`Tab` or `g`-jump), `j`/`k` scrolls its internal viewport.

---

## 3. High-Core-Count CPU Rendering (3-Tier Adaptive Widget)

When `logical_cores > 16`, switch from per-thread bars to the **3-Tier High-Core Widget** (cycle tiers with `[` / `]` when `CPU` is focused):

1. **Tier A — Split Heatmap + Outlier Telemetry (Default for >16T):**
   - **Left (`~62%` width):** NUMA/CCD rows with **8-core visual chunking** (1 space gap every 8 threads) so CCD boundaries are visible. A white cursor bracket highlights `selected_core` (moved via `h/j/k/l` or `←/↓/↑/→`).
   - **Right (`~38%` width):** `PINNED ≥90%` count, `IDLE` count, and **Top 4 Busy Cores** (`c042 99% 3.7GHz 97°C cargo`).
   - **Bottom 1-line strip:** Live telemetry for the cursor-selected core (`▸ Core 42 (NUMA 0): 99% (usr 86% sys 13% iow 0%) · 3.72 GHz · 97.2°C · PID 195820 cargo`).
2. **Tier B — Compact Numeric Grid (`]`):**
   - Fixed 13-char cells (`c042 99% ▉ `) tiled across full terminal width (`12` columns at `160` cols = all `128` cores visible with exact numbers in `11` rows).
3. **Tier C — Sortable Core Table (`]`):**
   - Full table (`CORE | NUMA | TOTAL% | USR% | SYS% | IOW% | FREQ | TEMP | RUNNING PID`), sortable via `s`.

---

## 4. Zero-Conflict Unified Input FSM

Implement input handling as a pure state machine with **one unified keymap** (no separate "Power Mode" toggle):

```cpp
enum class InputMode {
    Normal,        // Default navigation & actions
    FilterPrompt,  // Typing after '/'
    CommandPalette,// Typing after ':' or Ctrl+P
    GoPrefix,      // Waiting 1.5s after 'g' (shows which-key bar in footer)
    ConfirmModal,  // Signal confirmation dialog
    ReplayScrub    // Time-travel history scrubbing ('p')
};
```

### Sacred Key Invariants (Never Violate)
1. `h, j, k, l` and `ArrowLeft, ArrowDown, ArrowUp, ArrowRight` are **strictly reserved for movement** across every panel. Never bind `kill` or `help` to `k` or `h`.
2. **Dual Aliases:** Bind both standard and Vim keys to the exact same internal `Action`:
   - Focus next/prev panel: `Tab` / `Shift+Tab` AND `g + {c,g,m,s,n,p,t}`
   - Move selection: `Up/Down` AND `k/j` (`PgUp/PgDn` AND `Ctrl+u/Ctrl+d`)
   - Expand / Collapse / Core cursor: `Left/Right` AND `h/l`
   - Cycle panel lens: `[` and `]`
   - Universal filter: `/` and `Ctrl+F`
   - Command palette: `:` and `Ctrl+P`
   - Explain / Inspect: `e` and `i`
   - Safe process action: `x` or `Delete`
   - Help overlay: `?`
   - Universal step-back: `Esc` (closes modal → closes drawer → clears filter → unlocks row sort → exits zoom).
3. **Dynamic Context Footer:** Render only the 4–5 relevant bindings for the currently focused panel in the bottom bar.

---

## 5. Hand-Rolled C++20 Engine Architecture

```text
src/
├── main.cpp                  # CLI flags (--ascii, --no-mouse, --rate), signal setup
├── core/
│   ├── capabilities.hpp/.cpp # 5ms startup hardware/OS probe
│   ├── snapshot.hpp          # Immutable SystemSnapshot, RingBuffer<300>, Diff logic
│   └── diagnostics.hpp/.cpp  # PSI/Swap/D-state/Thermal rules + offline Explain text
├── collectors/
│   ├── scheduler.hpp/.cpp    # Tiered worker pool (1s / 2s / 5s) + 200ms watchdog
│   ├── procfs.hpp/.cpp       # /proc reader, PID cmdline cache, App/cgroup v2 grouping
│   ├── hwmon.hpp/.cpp        # 3-layer sensor classifier & anomaly bubbling
│   ├── gpu.hpp/.cpp          # dlopen("libnvidia-ml.so.1") + /sys/class/drm
│   └── net_io.hpp/.cpp       # Netlink SOCK_DIAG ports, NICs, st_dev disk dedup
├── input/
│   ├── term_raw.hpp/.cpp     # termios raw mode, Kitty/CSI/SGR-mouse parser
│   └── fsm.hpp/.cpp          # Zero-conflict InputMode state machine & keymap
└── render/
    ├── screen_buf.hpp/.cpp   # 2D Cell grid (wchar_t/UTF-8, fg, bg, attrs) + diff engine
    ├── ansi_emit.hpp/.cpp    # DEC Mode 2026 sync output, TrueColor/256/16 fallback
    ├── layout.hpp/.cpp       # Rect splitter + XL/MD/SM/XS breakpoint solver
    └── widgets.hpp/.cpp      # CPU (3-tier), Stacked Mem, Procs, Sensors, Drawers
```

### Key Implementation Rules for the AI Agent
1. **Zero `fork/exec`:** Never invoke `ps`, `ss`, `nvidia-smi`, or `sensors` via `popen`/`system`. Read `/proc`, `/sys`, Netlink, and `dlopen` NVML directly.
2. **Pre-Allocated Buffers:** Reuse `std::vector` and fixed `char` buffers across collector ticks to keep RSS `< 15 MB` and CPU `< 0.5%`.
3. **Atomic Snapshot Swap:** Collectors write to a back-buffer and publish via `std::atomic<std::shared_ptr<const SystemSnapshot>>`. The UI thread never blocks on I/O.
4. **Synchronized Output:** Wrap every differential frame flush in `\x1b[?2026h` ... `\x1b[?2026l` to eliminate terminal tearing.

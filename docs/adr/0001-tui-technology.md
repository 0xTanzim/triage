# ADR-0001: Keep the in-house terminal backend and renderer

- **Status:** accepted (2026-11-28); re-confirmed for the v2 rebuild (2026-12-01)
- **Decides:** whether the monitor (`triage` in v2) should adopt a third-party C++ TUI
  library (FTXUI, ncurses, Notcurses, cpp-terminal, termbox2) or keep the
  custom capability-driven backend plus the pure `Frame` renderer.
- **Standards context:** C++26 is required by the v2 product; GCC 16 is the
  verified toolchain.

## Context

The repository rule is zero third-party dependencies, including test-only ones.
`src/terminal/` is the only module allowed to emit escape sequences, and
`src/render/` builds a pure `Snapshot -> Frame` grid that the driver diffs
against the previous frame. Before this decision the alternatives were
investigated with a small PoC per candidate, compiled and run on the host
(Fedora 44, GCC 16), not chosen from documentation.

## Decision

Keep the in-house terminal backend and the `Frame` renderer. No TUI framework,
no Rust rewrite. `src/terminal/` stays the single escape emitter; capabilities
detection, the diffing driver and the RAII guard remain there.

## Alternatives considered, with evidence

| Candidate | Licence | What the PoC showed | Verdict |
|---|---|---|---|
| **FTXUI 7.1.0** | MIT | Diffing only works on the newest main line; the stable 7.0.3 release repaints fully. Measured ~2,482 allocations and ~222 KB churn per 128-core frame, and ~60 idle wake-ups/s in its event loop. | Strongest library option and the right default for a greenfield app, but it replaces the diff strategy and allocation profile this project already controls and measures. |
| **ncurses 6.6** | MIT (open-group variant) | Solid terminfo handling, but indexed colour only for our use, an extra `-ltinfo` link, and a C API that forces stateful global windows. | Would add a dependency to solve a problem the custom driver already solves. |
| **Notcurses** | Apache-2.0 | Best raw visual capability, but pulls FFmpeg, libunistring, libdeflate, qrcodegen and gpm (`dnf repoquery --requires`); `ldd` on the Fedora build showed missing `libqrcodegen`. | Directly violates the zero-dependency rule. |
| **cpp-terminal** | MIT | Full-repaint model and no display-width handling; the project's width/UTF-8 rules would have to be rebuilt on top anyway. | No net gain. |
| **termbox2** | MIT, single header | Cell-diff model close to our driver; clean, tiny. | The only candidate worth reconsidering — as a future *backend seam* behind `src/terminal/`, not as a framework taking over layout. |

The custom path was also measured: relinking the bench against the release
library gives ~0.10 ms/frame for the renderer before this change, ~0.32
ms/frame for a full 256-core layout + frame + encode after it, with no idle
wake-ups beyond the sampler's eventfd.

## Consequences

- Capability gaps remain our bugs: wide/combining width, mouse probing, DECRQM
  and bracketed paste are handled in `src/terminal/` and covered by the pty
  smoke test, which is the contract for every future terminal feature.
- The renderer stays pure and testable (`Snapshot + state -> Frame`); layout
  policy lives in `plan_cockpit`, never in the driver.
- A second platform (macOS) means a second backend behind the same
  `Capabilities`/driver seam, not a rewrite of render code.
- Idle cost stays bounded by design: no framework event loop, no per-frame
  allocation churn we do not own.

## Revisit triggers

Reconsider this decision if any of the following becomes true:

1. A second platform lands and the shared `Frame` contract fights the new
   backend for more than one change cycle.
2. The product needs widget-level complexity (trees, forms, viewports) that the
   panel model cannot express without duplicating framework work.
3. Terminal-handling defects reach a rate where maintenance of the custom
   driver exceeds the cost of owning a dependency — measured, not assumed.
4. termbox2 (or equivalent) is acceptable under the dependency rule and its
   cell-diff backend measurably beats ours at equal correctness.

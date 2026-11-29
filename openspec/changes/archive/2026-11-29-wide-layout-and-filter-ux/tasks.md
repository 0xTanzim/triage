# Tasks

## 1. Gauge column width

- [x] 1.1 Change the wide-layout split to `clamp(width / 3, 50, 100)` (`kGaugeMin`/`kGaugeMax` constants); verify the 110×24 minimum keeps the 50-cell column and the plan-level unit tests pass
- [x] 1.2 Add plan tests: gauge column width grows 50 → 60 → 80 → 100 across 110/180/240/300 columns and stays capped at 100 above that; verify the process column keeps the remainder and its column set still appears at wide widths

## 2. Capped filler and canvas region

- [x] 2.1 Replace the post-sacrifice leftover block with the capped absorber (sensors → gpu → net → disk → mem, each at its existing max); verify a plan with one interface and no sensors leaves NETWORK at `2 + min(4, mounts)`-style bounded heights and never a 40-row box
- [x] 2.2 Add `PanelId::Canvas` (no `kPanelSpecs` row) and append the leftover as a canvas region after the last card; verify the render switch draws nothing for it, it is never in `plan.hidden`, never focusable, and hit-testing is unaffected
- [x] 2.3 Verify the frame-invariant matrix (60×10, 80×24, 120×40, 180×50, 240×60, 318×80) still tiles with canvas regions present; pin golden frames at 180×50 and 240×60 showing bounded cards and a plain bottom strip

## 3. Filter prompt in the footer

- [x] 3.1 Render the footer hint as `filter: <text>_ · Enter apply · Esc cancel` when `state.mode == "filter"`, fitted with the existing `fit`, clock slot preserved; verify unit frames with empty and non-empty text, and that the prompt disappears when the mode leaves filter
- [x] 3.2 Verify in ASCII mode the prompt is all-ASCII and that typing `q` still appends to the filter (`qemu` case) without quitting

## 4. Active-filter badge

- [x] 4.1 Append `· filter: <text>` to the process badge when `state.filter` is non-empty outside filter mode; verify unit tests for the badge with and without dropped/age segments, and that the existing badge-width guard truncates it gracefully on narrow panels

## 5. Help and input polish

- [x] 5.1 Update the `/` binding's help text to "filter processes (Enter apply, Esc cancel)"; verify the help-lists-every-binding test still passes and the new keys are visible in the help overlay
- [x] 5.2 Add pty smoke assertions: the prompt is visible while typing, `q` inside the field does not quit, Esc leaves filter mode and restores the list, Enter accepts, and the badge names an accepted filter

## 6. Integration and verification

- [x] 6.1 Run dev, strict, fallbacks and C++26 builds and suites; verify 0 failures in each
- [x] 6.2 Run ASan, UBSan and TSan with the documented `VITALS_SANITIZER_LIB_DIR` setup; verify no findings
- [x] 6.3 Run the pty smoke on dev and ASan binaries and the desktop smoke on release; verify all checks pass
- [x] 6.4 Benchmark layout + render for 256 cores at 120×40 and measure RSS/binary size; verify the ≤1 ms/frame, ≤8 MiB RSS and ≤800 KiB stripped budgets still hold
- [x] 6.5 Update README (wide-layout description, filter keys) and `docs/verification.md` (measured results, new checks); verify the documented commands run as written
- [x] 6.6 Run the guardrails, the fuzz suite and `openspec validate --change wide-layout-and-filter-ux --strict`; verify all pass

## Workflow follow-up

- Archive the change after the project's review requirements are satisfied, then verify the archived spec contains the modified layout and filter requirements.

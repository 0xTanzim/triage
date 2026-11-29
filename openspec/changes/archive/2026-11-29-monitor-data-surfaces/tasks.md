# Tasks

## 1. Panel plumbing

- [x] 1.1 Add `PanelId::Gpu`/`PanelId::Environment`, the two `kPanelSpecs` rows with `focus = -1`, and the `gpu_speaks`/`environment_speaks` predicates; verify the panel-table test still passes and the new ids are named in every place that switches over `PanelId`
- [x] 1.2 Reserve the cards in `plan_layout` (wide: fixed rows under sensors with the `2 + min(4, adapters)` and height-2 budgets; stacked: one-row strips) and drop them first in both sacrifice loops with `"gpu"`/`"environment"` in `plan.hidden`; verify regions tile via the frame-invariant tests at 60×10, 80×24, 120×40 and 240×60
- [x] 1.3 Add layout tests: no region when the source is silent, regions present when it speaks, hidden list order `environment` then `gpu` before `sensors`, and the 80×24 golden frame keeps the process table; verify existing suite passes

## 2. GPU card

- [x] 2.1 Implement `gpu_panel` (h==1 compact line, h≥2 card with `model_known ? vendor model (driver) : vendor device_id (driver)`, per-line `fit`, `+N more adapters` overflow row); verify golden frames for 1, 4 and 6 adapters at 120×40 and the ASCII variant
- [x] 2.2 Cover the availability edges: absent metric renders nothing anywhere, a mid-session disappearance removes the card on the next plan, hostile device/driver strings are sanitised; verify the control-character test extended to GPU text

## 3. Environment strip

- [x] 3.1 Implement `environment_panel` (detail + container/vm/wsl markers + `mem limit`/`cpu limit` segments, single fitted line in both the card and strip forms); verify golden frames for container-with-limits, VM-only, WSL-only and limit-only fixtures
- [x] 3.2 Verify bare metal with no limits produces no strip in either layout and no hidden-list entry; verify the CPU panel's percentages and colours are byte-identical with and without a cgroup CPU limit present

## 4. Disk throughput

- [x] 4.1 Append `r … w …` rates to full disk rows when both rates exist and the width tier allows, dropping rates before bar or tail as width shrinks; verify golden frames at 80×24, 120×40 and a 50-cell gauge column
- [x] 4.2 Verify the no-window case (first tick, `nullopt` rates) renders no placeholder, the compact one-line ` DISK / 40%` summary is unchanged, and per-mount independence (one mount without rates) holds

## 5. Network diagnostics

- [x] 5.1 Add the `err N` text (Warn role) after the state field only when `rx_errs + tx_errs > 0`, and the IPv6 segment at the documented width tier with standard truncation; verify golden frames for error-free, rx-error, tx-error and IPv6 rows at 80×24, 120×40 and 160×48
- [x] 5.2 Verify ordering, idle dimming and the `+N more interfaces` overflow are unchanged with the new segments, and that no-colour and high-contrast modes still carry the error state in text

## 6. Battery time and sensor age

- [x] 6.1 Append `format_duration(seconds_left)` to the battery row and the sensors strip when present; verify with and without `seconds_left` in card, strip and ASCII forms
- [x] 6.2 Print `age_text(sensors_age)` as the SENSORS title badge; verify fresh (no badge) and stale (`8s`) cases and that a stale sensor tier keeps the card honest at 80×24

## 7. Dropped-process badge

- [x] 7.1 Extend the process badge to `N procs (+K dropped  age)` composition with the dropped segment only when `dropped > 0`; verify unit tests for 0, non-zero and combined-with-age cases, and that `info`/JSON output is unchanged

## 8. Integration and verification

- [x] 8.1 Run dev, strict, fallbacks and C++26 builds and suites; verify 0 failures in each
- [x] 8.2 Run ASan, UBSan and TSan with the documented `VITALS_SANITIZER_LIB_DIR` setup; verify no findings
- [x] 8.3 Run the pty smoke on dev and ASan binaries and the desktop smoke on release, adding host-conditional assertions for the GPU/environment cards; verify all checks pass
- [x] 8.4 Benchmark layout + render for 256 cores at 120×40 and measure RSS/binary size; verify the ≤1 ms/frame, ≤8 MiB RSS and ≤800 KiB stripped budgets still hold
- [x] 8.5 Update README (dashboard description) and `docs/verification.md` (measured results, new checks); verify the documented commands run as written
- [x] 8.6 Run the guardrails, the include-direction check and `openspec validate --change monitor-data-surfaces --strict`; verify all pass

## Workflow follow-up

- Archive the change after the project's review requirements are satisfied, then verify the archived spec contains the new live-monitoring requirements.

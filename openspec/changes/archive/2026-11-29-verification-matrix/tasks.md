# Tasks

## 1. The matrix script

- [x] 1.1 Create `tests/ci_matrix.sh` with stages `strict`, `fallbacks`, `smoke`, `sanitizers`, `containers`, `all`; each stage records PASS/SKIP(reason)/FAIL and `all` prints the summary table, exiting non-zero only on FAIL; verify `./tests/ci_matrix.sh` on this host passes with at most a documented skip
- [x] 1.2 Make skips loud: the sanitizer stage probes the runtimes (honouring `VITALS_SANITIZER_LIB_DIR`) and the containers stage checks Docker; verify both skip paths print a reason — plant the skip by unsetting the env/hiding docker, then restore

## 2. Workflow in lockstep

- [x] 2.1 Rewrite `.github/workflows/ci.yml` so every job runs `tests/ci_matrix.sh <stage>` (linux → strict+smoke; fallbacks; sanitizers — new job; musl-static → containers) with no hand-listed build commands left; verify the YAML parses and every stage name the workflow calls exists in the script
- [x] 2.2 Verify the pty smoke runs headless inside the smoke stage on this host exactly as a CI runner would (no TTY on stdin/stdout of the script itself)

## 3. Include-direction guardrail

- [x] 3.1 Add `include_direction_respects_layer_order` to `tests/test_guardrails.cpp` with the layer table (0: compat/domain, 1: parsers/platform, 2: sampling, 3: render, 4: terminal, 5: app/cli); verify the suite passes with today's graph
- [x] 3.2 Verify the guardrail fails on planted violations: a parser including `sampling/snapshot.hpp` and a same-level cross-include (`app` including `cli/...`); remove the plants after the failure is observed and re-run

## 4. Availability matrix test

- [x] 4.1 Create `tests/test_availability_matrix.cpp`: nine sections × five states (healthy, absent with each reason, failing, stale, partial) asserted through `build_dashboard`; verify the honesty rules per cell (no invented zeros, reason text, down-since line, age badge)
- [x] 4.2 Assert the same fixtures through `render_info`: absent shows dash + reason, never zero; verify the table covers every section and the test names failing cells

## 5. Input fuzzer

- [x] 5.1 Add `input_parser_survives_random_streams` to `tests/test_fuzz.cpp`: seeded streams from the escape/mouse/paste/printable pool plus mutated valid sequences; invariants — no throw, mode stays in the declared set, filter bytes all ≥ 0x20; verify default and `VT_FUZZ_ITERS=100000` runs pass

## 6. Documentation and validation

- [x] 6.1 Update `docs/verification.md`: a "How to re-run the matrix" section with the stage table and skip semantics; restate platform tiers as script-derived (CI-verified-locally vs best-effort with the recorded aarch64/macOS blockers); verify the documented command runs as written
- [x] 6.2 Update README's build-and-verify block to lead with the matrix command; verify counts and commands match reality
- [x] 6.3 Run dev, strict, fallbacks and C++26 builds and suites, the pty smoke on dev and ASan binaries, and the desktop smoke on release; verify all pass
- [x] 6.4 Run the fuzz suite, the guardrails and `openspec validate --change verification-matrix --strict`; verify all pass

## Workflow follow-up

- Archive the change after the project's review requirements are satisfied, then verify the archived platform-support spec contains the reproducibility requirement.

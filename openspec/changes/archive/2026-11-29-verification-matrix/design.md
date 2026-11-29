# Design

## Context

- `.github/workflows/ci.yml` has three jobs (linux: strict build + tests + fuzz 10k + release CLI smoke + pty smoke on strict and release; fallbacks; musl-static) that hand-duplicate local commands. The repository has **no git remote**, so the workflow has never run; local verification is the only reality.
- `docs/verification.md` is the de facto matrix but nothing re-runs it as a unit, and the sanitizers are a separate `/tmp` recipe (`VITALS_SANITIZER_LIB_DIR`) that agents must remember.
- The include graph today (verified by grepping every `#include "..."` in `src/`): `domain` and `compat` are leaves; `parsers` → domain; `platform` → domain, compat; `sampling` → domain, parsers, platform; `render` → domain, compat, sampling; `terminal` → domain, compat, render; `app` → domain, render, sampling, terminal; `cli` → domain, render, sampling, terminal. The only enforcement is `parsers_are_pure_no_io_no_throw` and the escape-sequence guardrail — layer direction is checked by ad hoc grep.
- `tests/test_fuzz.cpp` already runs seeded, deterministic fuzz over the `/proc` parsers (`VT_FUZZ_ITERS`, default low in-suite). `tests/test_input.cpp` hand-picks sequences for `process_input`; the pty byte parser has no fuzzer.
- Section absence/staleness is covered by scattered cases (`dashboard_handles_a_snapshot_with_every_section_absent`, failing-section, stale-badge tests); no single test walks every section through every state.

## Goals / Non-Goals

**Goals:**

- One command (`tests/ci_matrix.sh`) runs every stage the workflow runs; ci.yml calls the script; a missing toolchain piece prints `SKIP: <reason>` and the stage is recorded as skipped, never silently passed.
- Layer include direction enforced by the standard suite.
- Every dashboard section rendered in every availability state as one systematic test.
- The pty input parser fuzzed with the same seeded pattern as the `/proc` parsers.
- Documentation claims derived from the script's results.

**Non-Goals:**

- Allocation budgets, performance gates, macOS/aarch64 enablement.
- Pushing to a remote (the workflow stays CI-ready; remote verification is a user action).
- Any product-code change.

## Decisions

### D1. Staged script, not a monolith

`tests/ci_matrix.sh <stage>` with stages `strict`, `fallbacks`, `smoke`, `sanitizers`, `containers`, `all`. `all` runs them in order and prints a final table: `PASS`/`SKIP(<reason>)`/`FAIL` per stage, exiting non-zero only on `FAIL`.

- Why: ci.yml jobs map one-to-one onto stages (parallelism stays), and a local run gets the whole truth in one command.
- Alternatives rejected: one monolithic script per CI job (drifts the other way — N scripts); a Makefile (another surface to keep in sync).

### D2. Skips are loud and structured

Every stage begins by checking its toolchain piece: sanitizer stages probe whether the runtimes link (a 3-line compile probe, honouring `VITALS_SANITIZER_LIB_DIR` when set); `containers` checks `docker info`. Missing → `SKIP: sanitizers (no libasan runtime; see docs/verification.md)` and a `SKIP` row in the summary.

- Why: the sanitizers chapter in `docs/verification.md` exists precisely because a missing runtime once silently blocked the whole matrix; a structured skip keeps honesty without failing machines that cannot run a stage.
- Alternatives rejected: hard-failing (CI runners have the runtimes, but local machines may not — the matrix must stay locally green); silent skip (the defect this change removes).

### D3. Include direction as a layer table in `test_guardrails.cpp`

Layers, highest number may include lower, same layer fine, cross-layer at the same number forbidden:

```
0: compat, domain
1: parsers, platform
2: sampling
3: render
4: terminal
5: app, cli
```

The test scans every `src/**/*.{cpp,hpp}` for `#include "..."`, resolves the target layer from the path, and fails naming `file -> include` on violation. This encodes today's real graph; a new legitimate edge is added by editing the table with a comment, never by weakening the scan.

- Why: the constitution demands mechanically enforced policy; the graph is small and stable; the suite already scans the tree for other guardrails.
- Alternatives rejected: a shell grep in the CI script only (not enforced by the suite every developer runs); CMake module dependencies (oversized for this repository).

### D4. Availability matrix: table-driven, two renderers

A new `tests/test_availability_matrix.cpp`: for each of the nine sections (`system`, `cpu`, `mem`, `disks`, `net`, `processes`, `sensors`, `gpus`, `environment`) × five states — healthy, absent(reason), failing(since), stale(tier age), partial — build a snapshot fixture, render via `build_dashboard` and via `render_info`, and assert the honesty rules: an absent section shows its reason (or the em dash) and no fabricated value; failing shows `down since <time> (<why>)`; stale names the age the way the panel does; partial shows the readable parts and honest gaps for the rest. Assertions are per-section tables, not one mega-assertion, so a failure names the section and state.

- Why: this is the systematic version of the scattered cases; both renderers must agree because `info` and the dashboard are the two faces of the same snapshot.
- Alternatives rejected: property-based generation (harder to debug; the point is coverage, not discovery).

### D5. Input fuzzer with output invariants

`tests/test_fuzz.cpp` gains `input_parser_survives_random_streams`: seeded `mt19937_64`, streams assembled from a grammar-ish pool (raw bytes, `ESC`, CSI fragments, mouse reports `ESC[<b;x;yM/m`, paste start/end blocks, printable runs) plus mutated valid sequences. Invariants per iteration: no exception; `ui.mode` ∈ declared set; `ui.filter` contains only bytes ≥ 0x20; the pending buffer only ever holds a trailing `ESC`/CSI prefix (never a half mouse report once parsing completes).

- Why: `process_input` consumes untrusted bytes with hand-rolled sequence parsing; the parser fuzzer found real defects in better-tested code.
- Alternatives rejected: fuzzing through a real pty (the smoke covers the real stream; the unit fuzzer needs determinism and speed).

### D6. ci.yml jobs map onto stages

`linux` job → `strict` + `smoke`; `fallbacks` job → `fallbacks`; **new** `sanitizers` job → `sanitizers` (ubuntu-24.04 runners link libasan/libubsan/libtsan from the system toolchain — no `/tmp` recipe needed there); `musl-static` job → `containers`. Each step is `tests/ci_matrix.sh <stage>`; nothing in ci.yml hand-lists build commands any more. The pty smoke stays inside `smoke` (it runs headless through `pty.fork`).

- Why: the workflow becomes a thin launcher; drift between local and CI becomes structurally impossible.
- Alternatives rejected: reusable workflows/composite actions (heavier than this repo needs).

### D7. Documentation claims follow the script

`docs/verification.md` gains a "How to re-run the matrix" section (one command, the stage table, what each skip means) and the platform tiers become script-derived: Linux x86_64 glibc + musl CI-verified-locally (this host + containers; remote CI pending a repository remote), aarch64 and macOS best-effort with the recorded blockers. README's build-and-verify block points at the matrix command.

## Low-level design

### Script skeleton

```sh
#!/bin/sh
# stages: strict fallbacks smoke sanitizers containers all
set -u
result_file=$(mktemp)
run_stage() { ... }          # records PASS/SKIP(reason)/FAIL into result_file
stage_strict()    { cmake --preset strict && cmake --build --preset strict && ctest --test-dir build/strict --output-on-failure; }
stage_fallbacks() { ... same for fallbacks ... }
stage_smoke()     { cmake --preset release && cmake --build --preset release
                    ./build/release/vitals --version
                    ./build/release/vitals info --json > tmp && python3 -c 'json.load(...)'
                    ! ./build/release/vitals monitor < /dev/null
                    python3 tests/monitor_smoke.py build/strict/vitals
                    python3 tests/monitor_smoke.py build/release/vitals; }
probe_sanitizers() { printf '#include <sanitizer/asan_interface.h>\nint main(){return 0;}' | $CXX -fsanitize=address -x c++ - -o /tmp/probe 2>/dev/null; }
stage_sanitizers() { for s in asan ubsan tsan; do ... configure/build/test, VITALS_SANITIZER_LIB_DIR honoured ...; done; }
stage_containers() { ./tests/musl_static_smoke.sh; }
```

POSIX sh, no new dependencies; `python3` is already a documented prerequisite (the pty smoke).

### Guardrail test

```cpp
VT_TEST(include_direction_respects_layer_order) {
  // 0=compat/domain 1=parsers/platform 2=sampling 3=render 4=terminal 5=app/cli
  // include allowed iff layer(target) <= layer(source) and, at equal levels,
  // only within the same directory.
}
```

Runs over `src/` with `std::filesystem` (already used by the guardrail file), skipping comments naively is unnecessary — a plain line scan for `#include "` suffices because a commented include is harmless to over-approximate... (commented-out includes must NOT fail the scan: strip lines whose first non-space is `//`).

### Availability matrix fixtures

Reuse `fake_snapshot()` as the healthy base; per-state mutators: `absent(section, reason)`, `failing(section, why)`, `stale(section, age)`, `partial(section)`. The assertions table lives in the test file as data, e.g. `{Section::Sensors, State::Absent, "—", {"0%"}}` meaning "must show dash, must not show 0%".

### Input fuzzer

```cpp
VT_TEST(input_parser_survives_random_streams) {
  std::mt19937_64 rng(0xFEEDFACE);
  for (n = iterations()) {
    UiState ui; std::string buffer = random_stream(rng);
    const auto result = process_input(ui, buffer);   // must not throw
    VT_CHECK(valid_mode(ui.mode));
    for (char c : ui.filter) VT_CHECK(static_cast<unsigned char>(c) >= 0x20);
  }
}
```

`random_stream` mixes the pool above with uniform bytes; a mutated-valid mode reuses the smoke's sequence shapes.

## Edge-case matrix

| Case | Expected behaviour | Test |
|---|---|---|
| Matrix on a clean checkout, this host | Every stage PASS except `containers` if Docker is down (SKIP with reason) | manual + script exit code |
| CI runner | strict/smoke/fallbacks/sanitizers/containers all PASS | ci.yml (first push to a remote) |
| Sanitizer runtime absent | `SKIP: sanitizers (reason)`, matrix exit 0 | script probe test (local /tmp env) |
| Docker absent | `SKIP: containers (docker unreachable)` — existing script behaviour preserved | musl_static_smoke.sh |
| Include violation planted (`terminal/x.cpp` includes `render/...` beyond its layer is legal — plant e.g. `parsers` including `sampling`) | Suite fails naming file and include | planted-violation check, then removed |
| Violation inside a `//` comment | Not flagged | unit |
| Section absent with every reason enum value | Reason + source shown, no value | availability matrix |
| Section failing | `down since` + why | availability matrix |
| Slow tier stale | Age badge on sensors/processes | availability matrix |
| Partial section (e.g. sensors without battery; net with one iface down) | Readable parts shown, gaps honest | availability matrix |
| Random input stream with half mouse report | No crash, no mode corruption, buffer holds only a prefix | input fuzzer |
| Paste block containing `q` | Text inserted, no quit (existing paste guard under fuzz) | input fuzzer |
| cxx26 preset on an unsupported toolchain | Not a matrix stage; remains a documented opt-in preset | design note |

## Risks / Trade-offs

- **ci.yml has still never executed remotely** → the change makes the matrix locally authoritative and the workflow a thin launcher; the first real remote run remains pending a remote and is documented as such, never claimed.
- **The layer table may need exceptions someday** → adding an edge is a reviewed table edit with a comment; weakening the scan silently is what the guardrail forbids.
- **Matrix runtime** → strict+fallbacks+release builds ≈ the existing three presets; sanitizers add three builds. CI parallelism keeps wall time near today's.
- **Availability matrix could duplicate existing tests** → the scattered cases stay (they pin specifics); the matrix pins coverage of the cross-product.

## Migration Plan

- Script + ci.yml first (behaviour-neutral), guardrail test, then the two new test files, then docs. Rollback is a revert; no product code touched.

## Open Questions

- Whether the sanitizers stage should build all three sanitizers or stop at ASan+UBSan in CI for minutes (TSan stays local-first; decided: all three, the stage skips cleanly if a runtime is missing).

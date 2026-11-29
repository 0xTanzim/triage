# Proposal

## Why

The verification story is strong locally but not reproducible or honest about its own status:

- A GitHub Actions workflow exists (`.github/workflows/ci.yml`, three jobs) but **has never run** — the repository has no remote — and its steps are hand-duplicated from the local commands, so the two can drift silently.
- Running the full matrix locally means typing ~10 commands from `docs/verification.md`; nothing enforces that the document, the workflow and reality agree.
- The mechanical guards have gaps the 2026-11-28 survey called out and the modernization plan recorded: the include-direction check was an ad hoc grep (no script, not part of the suite), the availability matrix (absent / failing / stale / partial per section) is enforced only by scattered cases rather than a systematic test, and the terminal **input** path — a parser that consumes untrusted pty bytes: escape sequences, mouse reports, bracketed paste — has no seeded fuzzer while the `/proc` parsers have had one since the overhaul.
- Sanitizers run only when an agent remembers them; the CI workflow has no sanitizer job even though the product rules demand ASan/UBSan/TSan before any threading or memory change is claimed safe.
- `docs/verification.md` marks container targets verified and aarch64/macOS blocked with evidence, but the `platform-support` spec's rule — "no target is claimed as verified without a passing build and test run on that target" — is enforced by diligence, not mechanics.

## What Changes

- **One command runs the whole matrix locally**: `tests/ci_matrix.sh` with stages (`build`, `test`, `smoke`, `sanitizers`, `containers`) that runs exactly what CI runs. A stage whose toolchain piece is missing (sanitizer runtime, Docker) is skipped with a printed `SKIP` and a reason, never silently.
- **The workflow calls the same script**: `ci.yml` jobs invoke `tests/ci_matrix.sh <stage>` instead of hand-listed steps, so local and CI cannot drift. A sanitizers job is added.
- **Include-direction becomes a guardrail test**: `tests/test_guardrails.cpp` gains a mechanical test asserting the dependency direction (terminal/ does not include render/, render/ does not include app/, parsers and platform do not include render or cli, cli includes everything but nothing includes cli from below) — the same guardrail the constitution demands, now enforced by the suite instead of grep.
- **Availability matrix as one systematic test**: every section (system, cpu, mem, disks, net, processes, sensors, gpus, environment) rendered in every state — healthy, absent with reason, failing with timestamp, stale tier age, partial (some subsections readable) — through both `build_dashboard` and `vitals info`, asserting the documented honesty rules (no invented zeros, reasons shown, ages stated).
- **Seeded input fuzzer**: random and mutated byte streams (escape sequences, mouse reports, paste blocks, plain keys) driven through `process_input` with the same deterministic-seed pattern as the parser fuzzer; invariants: no crash, no throw, mode transitions stay in the declared set, the filter only ever holds printable text.
- **Honest tier classification**: `docs/verification.md` and the spec distinguish CI-verified-locally (script, this host + containers) from CI-verified-remotely (once the repository gains a remote — noted as the follow-up that needs a GitHub push, which is a user action, out of scope here).

**Out of scope:** allocation budgets, performance gates in CI, new product behaviour of any kind, pushing the repository to a remote, macOS/aarch64 enablement (blocked, documented), JSON/CLI changes.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `platform-support`: the supported-target matrix's tier classification becomes derived from the script's results, plus three added requirements — one command re-runs the matrix with loud skips, CI runs the same stages through the same script, and include direction is enforced by the standard suite.

## Impact

- Code: `tests/ci_matrix.sh` (new), `.github/workflows/ci.yml` (stages call the script, sanitizers job added), `tests/test_guardrails.cpp` (include-direction test), `tests/test_sampling.cpp` or a new `tests/test_availability_matrix.cpp` (per-section availability states), `tests/test_fuzz.cpp` (input fuzzer), `docs/verification.md`, `README.md`.
- Product code: none. No sampling, rendering, JSON or CLI changes.
- Dependencies: none. The script is POSIX shell + the existing Python smoke; CI actions are already in use (`actions/checkout`).
- Performance: no product change; the matrix adds CI minutes only.

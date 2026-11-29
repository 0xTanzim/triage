# Spec Delta

## MODIFIED Requirements

### Requirement: Supported target matrix
The project SHALL build and run on Linux x86_64 and aarch64 with glibc 2.28 or newer, Linux x86_64 and aarch64 with musl, and macOS 13 or newer on arm64 and x86_64. The classification of every target SHALL be derived from the verification matrix's recorded results, and the matrix SHALL be re-runnable with a single command that runs the same stages the CI workflow runs.

#### Scenario: Tier classification is explicit
- **WHEN** the project documents its platform support
- **THEN** each target is marked as CI-verified or best-effort, and no target is claimed as verified without a passing build and test run on that target

#### Scenario: Tier classification follows the matrix
- **WHEN** the verification matrix reports a stage skipped with a reason, or a container target without a passing run
- **THEN** the documented classification names that stage as skipped or best-effort rather than verified, and no documentation claims a pass the matrix did not produce

## ADDED Requirements

### Requirement: One command re-runs the verification matrix
A single command SHALL re-run the project's verification stages — builds with warnings as errors and with every optional feature disabled, the full test suite, the release CLI smoke, the pty dashboard smoke, the sanitizer builds and suites, and the container targets — and SHALL print a per-stage result. Every stage SHALL either pass or be skipped with a printed reason naming the missing toolchain piece.

#### Scenario: One command runs the matrix
- **WHEN** a contributor runs the matrix command from a clean checkout
- **THEN** every stage passes, or the output names the stage skipped and the toolchain piece that is missing

#### Scenario: Missing toolchain piece skips loudly
- **WHEN** a stage's runtime is absent, such as the sanitizer runtime libraries or Docker for the container stage
- **THEN** the stage prints a skip with the reason and the matrix reports the run honestly, instead of failing the whole run or silently pretending the check ran

### Requirement: CI runs the same stages as the local matrix
The CI workflow SHALL execute each verification stage through the same script the local matrix command uses, and SHALL contain no verification step that the script does not also run.

#### Scenario: CI uses the same stages
- **WHEN** the CI workflow runs
- **THEN** each job executes a stage of the same script the local command runs, and no verification step exists only in the workflow or only in the script

### Requirement: Include direction is enforced by the suite
The dependency direction between source layers SHALL be enforced by a test in the standard suite that fails naming the offending file and include.

#### Scenario: Layer violation fails the suite
- **WHEN** a source file includes a header from a layer it must not depend on, such as a parser including the sampling layer or the app layer including the CLI
- **THEN** the standard test suite fails naming the file and the include

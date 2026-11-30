# platform-support Specification

> **v1 specification (historical).** This describes the v1 product on `main` (info/monitor, batch, JSON, config). The v2 rebuild on `rebuild/v2` is a single full-screen `triage` cockpit; use `docs/blueprint-v3/`, `README.md` and `AGENTS.md` as the current contract. Do not implement against this file on v2.


## Purpose
Defines which platforms vitals supports, which data sources it uses on each, and the guarantee that anything a platform does not expose becomes a labelled gap rather than a failure or an invented value.

## Requirements

### Requirement: Supported target matrix
The project SHALL build and run on Linux x86_64 and aarch64 with glibc 2.28 or newer, Linux x86_64 and aarch64 with musl, and macOS 13 or newer on arm64 and x86_64. The classification of every target SHALL be derived from the verification matrix's recorded results, and the matrix SHALL be re-runnable with a single command that runs the same stages the CI workflow runs.

#### Scenario: Tier classification is explicit
- **WHEN** the project documents its platform support
- **THEN** each target is marked as CI-verified or best-effort, and no target is claimed as verified without a passing build and test run on that target

#### Scenario: Tier classification follows the matrix
- **WHEN** the verification matrix reports a stage skipped with a reason, or a container target without a passing run
- **THEN** the documented classification names that stage as skipped or best-effort rather than verified, and no documentation claims a pass the matrix did not produce

### Requirement: Availability reasons are enumerated
Every unavailable metric SHALL carry exactly one reason from a fixed set covering not exposed by the platform, requires root, permission denied, unsupported platform, transient failure, and parse failure, together with the source that was attempted.

#### Scenario: Root-only data
- **WHEN** a metric could be produced only with elevated privileges
- **THEN** it is reported with reason `NeedsRoot` and the tool continues unprivileged

#### Scenario: Malformed source
- **WHEN** a source exists but its contents cannot be parsed
- **THEN** the metric is reported with reason `ParseFailure` and the attempted source is identified, and no partial or guessed value is emitted

### Requirement: Unprivileged operation
The tool MUST run fully as an unprivileged user, MUST NOT request or attempt privilege escalation, and MUST NOT depend on any capability or permission beyond reading world-readable system interfaces.

#### Scenario: Runs as a normal user
- **WHEN** an unprivileged user runs any subcommand
- **THEN** no permission error prevents the report, and any root-only data appears as `NeedsRoot`

### Requirement: No external program dependencies
The tool MUST NOT execute external programs such as lspci, system_profiler, df, top or ps to obtain data; all readings SHALL come from system interfaces or libraries linked into the binary.

#### Scenario: Minimal container image
- **WHEN** the binary runs in a container without coreutils, procps or pciutils installed
- **THEN** the report still produces every metric its system interfaces allow

### Requirement: Container, virtual machine and WSL awareness
The tool SHALL detect whether it is running in a container, a virtual machine, WSL or on bare metal, SHALL report that environment, and on Linux SHALL use cgroup CPU and memory limits when readable so reported capacity reflects the enforced limit.

#### Scenario: Container with a memory limit
- **WHEN** the process runs in a container whose cgroup memory limit is lower than host memory
- **THEN** the report shows the effective limit and identifies the host total separately

#### Scenario: Bare metal
- **WHEN** no virtualisation or container marker is detectable
- **THEN** the environment is reported as bare metal and no cgroup-derived limit is substituted

### Requirement: Partial snapshots are valid
A missing or failing source MUST NOT abort a report while at least one source is readable; the tool SHALL emit everything it obtained and mark the rest unavailable.

#### Scenario: Minimal environment
- **WHEN** only process and uname data are readable
- **THEN** the report is produced with those sections populated, the rest unavailable, and the exit status indicates a partial result

### Requirement: Architecture neutrality
The tool SHALL produce correct values on 4 KiB, 16 KiB and 64 KiB page sizes, on 32-bit and 64-bit `long`, and on both little- and big-endian targets, without assuming pointer width, page size, or endianness in size and conversion arithmetic.

#### Scenario: Apple Silicon page size
- **WHEN** the tool runs on a system with a 16 KiB page size
- **THEN** memory totals, resident set sizes and disk block counts match the platform's own accounting

### Requirement: Single source of truth per fact
Each reported fact SHALL be read from exactly one authoritative source per platform, and derived values SHALL be computed from that source rather than merged from several.

#### Scenario: Overlapping memory interfaces
- **WHEN** a platform exposes both a legacy and a current memory interface
- **THEN** only the current authoritative one is used, and the choice is documented

### Requirement: Platform isolation
Platform-specific headers, syscalls and data formats SHALL be confined to platform adapter code and MUST NOT appear in shared domain, presentation or command-line code.

#### Scenario: Shared code portability
- **WHEN** shared modules are compiled for an unsupported platform
- **THEN** they still compile, and only the platform adapter selection step fails with a clear unsupported-platform message

### Requirement: Process command lines and environments are not read
The tool MUST NOT read process argument vectors or environments and MUST NOT expose them in any output, because they routinely contain credentials, tokens and personal data.

#### Scenario: Secrets in arguments
- **WHEN** a process was started with a credential in its argument list
- **THEN** no command-line or environment content for that process appears in any output format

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

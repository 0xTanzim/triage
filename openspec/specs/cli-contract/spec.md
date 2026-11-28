# cli-contract Specification

## Purpose
Provides a stable, documented command surface and machine-readable output so vitals works predictably for interactive users, shell scripts, cron jobs and monitoring pipelines.

## Requirements

### Requirement: Subcommand surface
The tool SHALL provide exactly two subcommands, `info` for a one-shot report and `monitor` for the live dashboard, and a bare invocation with no subcommand SHALL run `info` when standard output is a terminal and otherwise print usage to standard error and exit with the usage status.

#### Scenario: Bare invocation on a terminal
- **WHEN** the user runs `vitals` with no arguments in an interactive shell
- **THEN** the `info` report is shown

#### Scenario: Bare invocation in a pipeline
- **WHEN** the user runs `vitals` with no arguments and standard output is redirected
- **THEN** usage is written to standard error and the process exits with status 2

### Requirement: Output format selection
`info` SHALL support human-readable output by default, `--plain` for aligned text without escapes, and `--json` for machine-readable output, and requesting more than one format SHALL be a usage error.

#### Scenario: JSON output
- **WHEN** the user runs `vitals info --json`
- **THEN** a single JSON document is written to standard output containing every section and no other text

#### Scenario: Conflicting formats
- **WHEN** the user passes both `--json` and `--plain`
- **THEN** the command prints a usage error naming the conflict and exits with status 2

### Requirement: JSON schema stability
JSON output SHALL declare a schema version, represent every metric as an object carrying either a value or an unavailable reason, use stable key names, and evolve only additively within a schema version.

#### Scenario: Unavailable metric in JSON
- **WHEN** a metric cannot be read
- **THEN** its JSON object reports the metric as unavailable with a reason and source, and contains no numeric zero standing in for it

#### Scenario: Unknown keys are tolerated
- **WHEN** a consumer written against an earlier build reads output from a later build of the same schema version
- **THEN** every key it relied on is still present with the same type and meaning

### Requirement: Exit status contract
The tool SHALL exit with 0 on full success, 1 on an unexpected runtime failure, 2 on a usage error, and 3 when no metric at all could be collected.

#### Scenario: Partial availability is success
- **WHEN** some metrics are unavailable but at least one is reported
- **THEN** the exit status is 0 and availability is conveyed in the output rather than by the exit code

#### Scenario: Nothing readable
- **WHEN** no source can be read at all
- **THEN** the exit status is 3 and the reason is stated on standard error

### Requirement: Section selection
`info` SHALL allow restricting output to a named subset of sections, SHALL accept the same section identifiers in every output format, and SHALL reject an unknown identifier with a usage error that lists the valid identifiers.

#### Scenario: Selected sections only
- **WHEN** the user runs `vitals info --only cpu,memory --json`
- **THEN** the JSON document contains exactly those sections plus document metadata

#### Scenario: Unknown section
- **WHEN** the user requests a section identifier that does not exist
- **THEN** the command exits with status 2 and lists the valid identifiers

### Requirement: Bounded completion time
Collection SHALL be bounded by a deadline rather than by per-call interruption, and `vitals info` SHALL complete within a bounded total time even when a source such as an unresponsive network filesystem blocks.

#### Scenario: Hanging filesystem
- **WHEN** a mount point does not respond and the collection deadline elapses
- **THEN** the affected source is reported as a transient failure, the remaining sections are reported, and the command exits within the stated bound

### Requirement: Standard flags
The tool SHALL accept `--help`, `--version`, `--no-color` and `--explain` on every subcommand, `monitor` SHALL additionally accept `--interval` and `--theme`, and an unknown flag SHALL be a usage error.

#### Scenario: Version output
- **WHEN** the user runs `vitals --version`
- **THEN** the output states the program version, the target platform triple and the compiler used to build it

#### Scenario: Unknown flag
- **WHEN** the user passes a flag that does not exist
- **THEN** the command prints a usage error and exits with status 2 without starting any collection

### Requirement: Units and time formats
Output SHALL use explicitly labelled IEC units for sizes, hertz for frequencies, and ISO 8601 timestamps with a UTC offset, and these formats SHALL not vary with the process locale.

#### Scenario: Locale independence
- **WHEN** the process runs under a non-English locale
- **THEN** numbers, units and timestamps are byte-for-byte identical to the English-locale output of the same command

### Requirement: Non-interactive safety
No subcommand SHALL prompt for input, read from standard input, or depend on terminal interaction to complete, except that `monitor` requires an interactive terminal and refuses otherwise.

#### Scenario: Run under cron
- **WHEN** `vitals info --json` runs from cron with no terminal attached and stdin closed
- **THEN** it produces its normal JSON document and exits without waiting or prompting

### Requirement: Closed output stream
The tool SHALL treat a closed output stream as normal termination: it MUST ignore SIGPIPE, stop writing, exit with status 0, and write no diagnostic, stack trace or partial escape sequence.

#### Scenario: Consumer exits early
- **WHEN** the output is piped to a program that reads part of the report and closes the pipe
- **THEN** the tool stops writing, exits 0, and leaves standard error empty

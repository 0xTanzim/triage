# cli-contract Specification

> **v1 specification (historical).** This describes the v1 product on `main` (info/monitor, batch, JSON, config). The v2 rebuild on `rebuild/v2` is a single full-screen `triage` cockpit; use `docs/blueprint-v3/`, `README.md` and `AGENTS.md` as the current contract. Do not implement against this file on v2.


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
The tool SHALL accept `--help`, `--version`, `--no-color` and `--explain` on every subcommand, and `monitor` SHALL additionally accept `--interval`, `--theme`, `--no-mouse`, `--only`, `--preset`, `--config`, `--batch`, `--count` and `--json`, and an unknown flag SHALL be a usage error.

#### Scenario: Version output
- **WHEN** the user runs `vitals --version`
- **THEN** the output states the program version, the target platform triple and the compiler used to build it

#### Scenario: Unknown flag
- **WHEN** the user passes a flag that does not exist
- **THEN** the command prints a usage error and exits with status 2 without starting any collection

#### Scenario: Count without batch
- **WHEN** the user passes `--count` to `monitor` without `--batch`
- **THEN** the command prints a usage error naming the conflict and exits with status 2

### Requirement: Units and time formats
Output SHALL use explicitly labelled IEC units for sizes, hertz for frequencies, and ISO 8601 timestamps with a UTC offset, and these formats SHALL not vary with the process locale.

#### Scenario: Locale independence
- **WHEN** the process runs under a non-English locale
- **THEN** numbers, units and timestamps are byte-for-byte identical to the English-locale output of the same command

### Requirement: Non-interactive safety
No subcommand SHALL prompt for input, read from standard input, or depend on terminal interaction to complete, except that `monitor` requires an interactive terminal and refuses otherwise — unless `--batch` is given, in which case it runs without a terminal.

#### Scenario: Run under cron
- **WHEN** `vitals info --json` runs from cron with no terminal attached and stdin closed
- **THEN** it produces its normal JSON document and exits without waiting or prompting

#### Scenario: Piped monitor without batch
- **WHEN** the user runs `vitals monitor | cat`
- **THEN** the command exits non-zero with a message directing the user to `vitals info`

#### Scenario: Piped monitor with batch
- **WHEN** the user runs `vitals monitor --batch --count 3 | cat`
- **THEN** three plain-text samples are written and the process exits with status 0

### Requirement: Closed output stream
The tool SHALL treat a closed output stream as normal termination: it MUST ignore SIGPIPE, stop writing, exit with status 0, and write no diagnostic, stack trace or partial escape sequence.

#### Scenario: Consumer exits early
- **WHEN** the output is piped to a program that reads part of the report and closes the pipe
- **THEN** the tool stops writing, exits 0, and leaves standard error empty

### Requirement: Configuration file
`monitor` SHALL read a config file before applying flags: `--config <path>` when given, else `$XDG_CONFIG_HOME/vitals/config`, else `~/.config/vitals/config`. Recognised keys are `theme`, `interval`, `mouse` (taking `on` or `off`) and `only`, taking the same value forms as their flags, plus `[preset <name>]` blocks. `info` SHALL NOT read a config file and no subcommand SHALL write one.

#### Scenario: Missing default file
- **WHEN** no config file exists at the default location and no `--config` is given
- **THEN** monitor starts with built-in defaults and exits 0 on quit

#### Scenario: Key set
- **WHEN** the config file sets `theme = light`
- **THEN** monitor starts in the light theme

#### Scenario: Info ignores config
- **WHEN** a config file exists and the user runs `vitals info`
- **THEN** info behaves exactly as it would with no config file present

#### Scenario: Explicit path missing
- **WHEN** `--config` names a file that does not exist
- **THEN** monitor exits with status 2 naming the path

### Requirement: Configuration validity
A malformed config value, an unknown key or a `--config` file that does not exist SHALL be a usage error naming the file and the offending line. A missing default config file SHALL be treated as defaults.

#### Scenario: Invalid value
- **WHEN** the config file sets `interval = 5x`
- **THEN** monitor exits with status 2 and the message names the file and the offending line

#### Scenario: Unknown key
- **WHEN** the config file contains a key that is not in the recognised set
- **THEN** monitor exits with status 2 and the message names the file, line and key

### Requirement: Configuration precedence
Effective `monitor` options SHALL resolve in one documented order — built-in defaults, then base config keys, then the selected preset's keys, then command-line flags — and each later source SHALL override only the options it sets.

#### Scenario: Flag beats preset beats config
- **WHEN** the config sets `theme = light`, the selected preset sets `interval = 2s`, and the command line passes `--theme high-contrast`
- **THEN** the effective run uses the high-contrast theme and the preset's two-second interval

#### Scenario: Unset keys fall through
- **WHEN** neither the config nor the preset nor the flags set an option
- **THEN** the built-in default for that option applies

### Requirement: Named presets
`--preset <name>` SHALL select a `[preset <name>]` block from the config file, and an unknown preset name SHALL be a usage error listing every name the file defines. Without `--preset`, preset blocks SHALL have no effect.

#### Scenario: Preset selection
- **WHEN** the config defines `[preset net]` with `only = network, processes` and monitor runs with `--preset net`
- **THEN** the dashboard shows only the network and process panels

#### Scenario: Unknown preset name
- **WHEN** `--preset` names a block the config file does not define
- **THEN** monitor exits with status 2 listing the defined preset names

### Requirement: Batch mode
`monitor --batch` SHALL run the sampling loop without a terminal and SHALL NOT require one. `--count N` SHALL end the run after N samples with status 0; without it the run continues until interrupted or the output stream closes. A closed downstream stream SHALL end the run with status 0, and a closed-stream or interrupted run SHALL print no diagnostic.

#### Scenario: Bounded batch run
- **WHEN** monitor runs `--batch --count 3` with no terminal
- **THEN** exactly three samples are produced and the exit status is 0

#### Scenario: Consumer closes the pipe
- **WHEN** the batch output is piped to a reader that exits after the first sample
- **THEN** the run ends with status 0 and standard error stays empty

#### Scenario: Count without batch
- **WHEN** `--count` is passed without `--batch`
- **THEN** the command is a usage error

### Requirement: Batch output format
Batch output SHALL be plain text with no escape sequences: each sample is introduced by a divider line carrying its ISO 8601 sample time, followed by that sample's text exactly as `info --plain` would render the same snapshot. With `--json`, each sample SHALL instead be one compact JSON document on a single line carrying the same `sampled_at` field.

#### Scenario: Text sample shape
- **WHEN** batch and `info --plain` render the same snapshot with the same `--only`
- **THEN** the lines under the divider are identical

#### Scenario: JSON lines
- **WHEN** batch runs with `--json --count 2`
- **THEN** the output is two lines and each line parses as one JSON document with a `sampled_at` field

#### Scenario: No escapes ever
- **WHEN** any batch output byte stream is examined
- **THEN** it contains no escape sequences and no tab or carriage-return control bytes beyond newlines

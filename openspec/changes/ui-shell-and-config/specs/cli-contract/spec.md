# Spec Delta

## MODIFIED Requirements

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

## ADDED Requirements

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

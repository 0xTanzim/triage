# system-snapshot Specification

> **v1 specification (historical).** This describes the v1 product on `main` (info/monitor, batch, JSON, config). The v2 rebuild on `rebuild/v2` is a single full-screen `triage` cockpit; use `docs/blueprint-v3/`, `README.md` and `AGENTS.md` as the current contract. Do not implement against this file on v2.


## Purpose
Gives users and scripts a single, verifiable, point-in-time description of the machine they are on — its identity, hardware, and current resource state — without elevated privileges or a long-running process.

## Requirements

### Requirement: System identity
The report SHALL include hostname, operating-system name and version, kernel version, machine architecture, boot time, and uptime, marking each unavailable rather than blank or zero when the host does not expose it.

#### Scenario: Linux identity
- **WHEN** `vitals info` runs on a Linux host with `/etc/os-release` and `/proc/uptime` readable
- **THEN** the report shows the distribution name and version from `/etc/os-release`, the kernel from `uname`, and an uptime consistent with `/proc/uptime`

#### Scenario: Identity source missing
- **WHEN** the OS release file cannot be read
- **THEN** the OS version field is reported unavailable with its reason, and every other section still renders

### Requirement: CPU report
The report SHALL include CPU model and vendor, physical and logical core counts, aggregate and per-core utilisation, per-core frequency where exposed, and 1/5/15-minute load averages.

#### Scenario: Per-core entries match the system
- **WHEN** the host exposes N logical CPUs
- **THEN** exactly N per-core utilisation entries are reported and the aggregate is derived from all of them

#### Scenario: Frequency not exposed
- **WHEN** the platform provides no per-core frequency interface
- **THEN** frequency is reported unavailable with reason `NotExposed` and the CPU section otherwise renders normally

### Requirement: Memory and swap report
The report SHALL include physical memory total, used, cached, buffers and available, swap total and used, and the page-fault rate.

#### Scenario: Linux memory accounting
- **WHEN** `/proc/meminfo` is readable
- **THEN** available memory is taken from `MemAvailable` and is not recomputed from free plus cached

#### Scenario: Swap absent versus swap zero
- **WHEN** the host has no swap configured
- **THEN** swap is reported as a true zero with availability available, which is distinguishable from an unreadable swap source

### Requirement: Disk report
The report SHALL include per mounted filesystem the device, filesystem type, total, used and available capacity and usage percentage, and per block device the read and write throughput, IOPS and average latency.

#### Scenario: Pseudo filesystems excluded from totals
- **WHEN** proc, sysfs, tmpfs or overlay filesystems are mounted
- **THEN** they are not counted toward physical disk capacity totals

#### Scenario: Read-only mount
- **WHEN** a filesystem is mounted read-only
- **THEN** the report marks it read-only instead of reporting a failure

### Requirement: Network report
The report SHALL include, per interface, its name, operational state, IPv4 and IPv6 addresses, MAC address, receive and transmit byte and packet rates, and error and drop counters.

#### Scenario: Interface disappears between samples
- **WHEN** an interface present in a previous sample is absent from the current one
- **THEN** it is omitted or marked unavailable for that sample and no rate is computed from a stale baseline

### Requirement: Process summary
The report SHALL include process counts grouped by state and the top processes by CPU and by resident memory, each with PID, name, owning user, state, CPU percentage, resident memory and thread count.

#### Scenario: Permission-limited process metadata
- **WHEN** some process details cannot be read because of permissions
- **THEN** those processes are still counted, the unreadable fields are marked unavailable, and the report does not fail

### Requirement: GPU and sensor report
The report SHALL include GPU vendor, device identifier, driver and VRAM when readable, and temperature, fan and battery readings when the platform exposes them.

#### Scenario: No sensor interface present
- **WHEN** the host exposes no temperature, fan or battery interface
- **THEN** the sensor section is omitted from human output, represented as unavailable in JSON, and reported without error

#### Scenario: GPU model string unknown
- **WHEN** only a vendor and device identifier are readable
- **THEN** the report shows the identifier with the vendor name and states that the model string is unavailable, rather than guessing a marketing name

### Requirement: Unavailable metrics are never zero
Human output SHALL render an unavailable metric as an em dash with a reason reachable through `--explain`, and machine-readable output SHALL represent it as an explicit unavailable value; no unavailable metric SHALL be serialised as numeric zero.

#### Scenario: Missing source does not become zero
- **WHEN** a metric's source cannot be read
- **THEN** human output shows an em dash and `vitals info --explain` names both the reason and the source path that was attempted

### Requirement: Rate accuracy and sampling window
Every rate SHALL be computed from monotonic-clock deltas and reported together with the window it was measured over, and a counter that decreased between samples SHALL invalidate that rate rather than produce a negative or wrapped value.

#### Scenario: Counter reset
- **WHEN** a cumulative counter is lower than its previous reading
- **THEN** the affected rate is reported unavailable for that sample and no negative rate appears in any output format

### Requirement: One-shot execution
`vitals info` SHALL read each source at most once per invocation, emit one report, and exit without leaving background threads, child processes, open descriptors, or temporary files.

#### Scenario: No lingering state
- **WHEN** `vitals info` completes
- **THEN** the process has exited with no child processes and nothing written outside stdout and stderr

### Requirement: CPU set changes between samples
The tool SHALL detect a changed set of online CPUs between two samples, SHALL resize per-core data to match, and SHALL reset only the baselines of CPUs that newly appeared.

#### Scenario: Core brought online
- **WHEN** a CPU is brought online between two samples
- **THEN** the per-core entry count grows, the new core's utilisation is unavailable until it has two samples, and the aggregate remains correct

#### Scenario: Core taken offline
- **WHEN** a CPU is taken offline between two samples
- **THEN** its entry is removed and no stale value is reported for it

### Requirement: Time gaps invalidate rates
When the elapsed time between samples indicates the system was suspended or stalled beyond a defined threshold, the tool SHALL mark the affected rates unavailable for that sample instead of averaging across the gap.

#### Scenario: Resume from suspend
- **WHEN** the machine suspends and resumes during a monitoring session
- **THEN** rates from the first sample after resume are reported unavailable and are recomputed normally from the following sample

### Requirement: CPU topology report
The CPU report SHALL identify each logical CPU by its kernel index and, where the platform exposes it, its physical package, core id, NUMA node and membership in the process's cgroup cpuset. Unknown topology SHALL be reported as unavailable rather than fabricated.

#### Scenario: Multi-socket host
- **WHEN** a host exposes 128 logical CPUs across two physical packages
- **THEN** every per-core entry carries its kernel index and package id, and the report states that two sockets are present

#### Scenario: Sparse or hotplugged CPU numbers
- **WHEN** the online CPU set is not contiguous, for example cpu0, cpu2 and cpu3
- **THEN** the reported entries carry those exact indices and no entry is renumbered by position

#### Scenario: NUMA information unavailable
- **WHEN** the platform exposes no NUMA node interface
- **THEN** NUMA topology is reported unavailable and the rest of the CPU report still renders

#### Scenario: cgroup cpuset restriction
- **WHEN** the process is confined to a subset of online CPUs
- **THEN** each per-core entry reports whether it is inside the cpuset, and the report distinguishes allocated from merely online CPUs

#### Scenario: Physical topology unreadable
- **WHEN** the platform cannot report physical packages or core ids
- **THEN** the physical core count and topology are reported unavailable, the logical per-core utilisation is still reported, and no zero is substituted for the unknown count

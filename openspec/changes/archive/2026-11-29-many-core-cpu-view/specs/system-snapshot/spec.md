# Spec Delta

## ADDED Requirements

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

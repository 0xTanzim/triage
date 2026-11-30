# JSON schema (version 1) — historical

> **Superseded in the v2 rebuild.** `triage` has no `info` subcommand and no
> JSON exporter; this document describes the v1 `vitals info --json` contract
> that still exists on `main` for reference. Do not implement against it on
> `rebuild/v2`.


`vitals info --json` emits one JSON object. Evolution is additive only; the
`schema_version` integer changes only on a breaking revision.

```json
{
  "schema_version": 1,
  "sampled_at": "2026-11-27T23:48:44+00:00",
  "window_ms": 0,
  "system": { "available": true, "value": { "...": "..." } },
  "cpu": { "available": false, "reason": "not exposed", "source": "/proc/stat" }
}
```

## Metric objects

Every section is a metric object:

| Field | Type | Meaning |
|---|---|---|
| `available` | boolean | whether the value could be measured |
| `value` | object / array | present only when `available` is true |
| `reason` | string | present only when unavailable |
| `source` | string | the interface that was attempted |

`reason` is one of: `not exposed`, `needs root`, `permission denied`,
`unsupported platform`, `unavailable now`, `unreadable source`.

An unavailable metric is **never** emitted as `0`. Consumers must treat
`available: false` as "unknown", not as zero.

## Values

Numbers are JSON numbers. Byte counts are exact integers; rates are decimal
values with two places and are never `NaN` or infinite (non-finite values are
emitted as `null`). Strings are UTF-8; invalid input is replaced with U+FFFD and
control characters are escaped.

Unit conventions:

- `*_bytes`, `*_bps` — bytes and bytes per second
- `*_percent` — 0–100
- `*_seconds`, `window_ms` — seconds and milliseconds
- timestamps — ISO 8601 with a UTC offset

## Sections and keys

| Section | Keys |
|---|---|
| `system` | `hostname`, `os`, `os_version`, `kernel`, `arch`, `uptime_seconds`, `boot_time` |
| `cpu` | `model`, `physical_cores` (number or null), `logical_cores`, `total_percent`, `per_core_percent[]`, `core_indices[]`, `per_core_mhz[]`, `frequency`, `topology`, `load_1`, `load_5`, `load_15`, `context_switches_per_sec`, `procs_running` |
| `memory` | `total_bytes`, `used_bytes`, `available_bytes`, `cached_bytes`, `buffers_bytes`, `swap_total_bytes`, `swap_used_bytes`, `used_percent` |
| `disks` | array of `mount_point`, `device`, `fstype`, `total_bytes`, `used_bytes`, `available_bytes`, `use_percent`, `read_only`, `read_bps`, `write_bps` |
| `network` | array of `name`, `state`, `ipv4`, `ipv6`, `mac`, `rx_bps`, `tx_bps`, `rx_errs`, `tx_errs` |
| `processes` | `total`, `running`, `sleeping`, `zombie`, `stopped`, `dropped`, `top_cpu[]`, `top_mem[]` (each process: `pid`, `name`, `user`, `state`, `cpu_percent`, `rss_bytes`, `threads`) |
| `gpu` | array of `vendor`, `device_id`, `driver`, `model` (null when only PCI ids are readable) |
| `sensors` | `temperatures[]` (`label`, `celsius`), `fans[]` (`label`, `rpm`), `battery` (`name`, `percent`, `state`, `seconds_left`) or null |
| `environment` | `container`, `wsl`, `virtual_machine`, `detail`, `cgroup_memory_limit`, `cgroup_cpu_limit` |

`--only cpu,memory` limits the document to those sections plus the three
metadata fields. Unknown section names are a usage error (exit 2).

## CPU topology and frequency

`core_indices[]` carries the kernel index (`cpuN`) for each entry in
`per_core_percent[]` and `per_core_mhz[]`; the arrays are parallel and in
ascending kernel order. A sparse or hotplugged CPU set therefore keeps its real
numbers instead of being renumbered by array position.

`physical_cores` is `null` when the platform does not expose physical packages
and core ids (common on ARM, some VMs and containers). This is the one
intentional type widening inside version 1: consumers must accept `null` where
they previously saw a number. A number, when present, is never synthesized from
the logical count.

`frequency` is an object:

| Field | Type | Meaning |
|---|---|---|
| `available` | boolean | at least one CPU reported a frequency |
| `reason` | string or null | `not exposed` when unavailable, null otherwise |
| `source` | string or null | `cpufreq` or `cpuinfo` when available |
| `average_mhz` | number or null | mean of the readable per-CPU values |

`topology` is an object:

| Field | Type | Meaning |
|---|---|---|
| `sockets` | number or null | distinct physical package ids, only when complete |
| `numa_nodes` | number or null | nodes with CPUs, only when every CPU mapped |
| `cpuset_known` | boolean | whether the cgroup cpuset was readable |
| `cpuset[]` | array of integers | CPUs inside the cpuset; empty when unknown |

An unavailable frequency or topology is never serialized as zero.

## Compatibility

A consumer written against version 1 must keep working when new keys are added.
Keys are never removed or retyped inside version 1. Process CPUs may exceed
100 % on multi-core systems, by convention.

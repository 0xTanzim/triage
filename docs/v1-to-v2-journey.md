# From `v1` to `v2`: Rebuilding `triage` in Modern C++26

`triage` started on `main` (tag `v1-final`, `7a972f9`) as a multi-command CLI/TUI prototype. On `rebuild/v2`, we stripped it down to one live diagnostic cockpit, enforced a 9-layer dependency DAG with automated guardrails, modernized the codebase to C++26, and cut instruction throughput by more than 3x.

```mermaid
flowchart LR
  V1["v1 (main / 7a972f9)<br/>Multi-mode CLI + batch/JSON/config<br/>Coarse panels, monolithic input"]
  V2["v2 Rebuild (fa9e8c6, 21cce8c, b8a3b37)<br/>Single live cockpit, 4 workspaces<br/>Diagnostic verdicts + Smart Free pidfd"]
  CPP["C++26 Hardening (b68a81b..3646e8a)<br/>9-layer include DAG + guardrails<br/>GCC 16 & Clang 22 ASan/UBSan/TSan"]
  PERF["Systems Tuning (cb4cf9a..3eb758d)<br/>16B Cell frames, pread FDs,<br/>single worker + retire queue"]
  V1 --> V2 --> CPP --> PERF
```

## 1. Where `v1` stood (`7a972f9`)

`v1` proved the core idea: reading Linux `/proc` and `/sys` with zero third-party dependencies and verifying escape sequences through a Python PTY screen model. By the time `v1-final` landed, though, the codebase had three structural problems:
- **Competing subcommands:** `batch`, `info`, `json`, and `config` subcommands lived alongside the live monitor (`src/cli/{batch,info,json,config}`), duplicating formatting and slowing down every schema change.
- **Large coupled UI and input files:** key bindings, panel layout, and widget drawing sat in multi-thousand-line modules.
- **Silent fallbacks and missing developer workflows:** missing telemetry blurred into zero, NVML unloaded on every poll (leaking an eventfd every 15 s on driver 580), and there was no listening-port attribution or safe tree kill flow for stuck dev servers.

## 2. Three cuts that defined `v2` (`fa9e8c6`, `21cce8c`, `b8a3b37`)

Rather than layering patches onto `v1`, `rebuild/v2` narrowed the product around three choices:

1. **One command, four workspaces (`21cce8c`).** Deleted `batch`, `info`, `json` exports, and config file parsing so `triage` is strictly a zero-config live terminal monitor (`[1] Overview`, `[2] Workloads`, `[3] Hardware`, `[4] I/O & Net`). Only `--help` and `--version` support `--json` for tooling discovery.
2. **Diagnostic verdicts ahead of raw tables (`fa9e8c6`).** Added deterministic threshold rules for `MEMORY THRASHING`, `DISK I/O STALL`, and `THERMAL THROTTLING` backed by named non-kernel culprits, Explain (`e`) and Inspect (`i`) drawers, baseline diffing (`b`), and 30-snapshot replay (`p`, configurable up to `600` via `--history`).
3. **Developer Port Workbench and `pidfd` Smart Free (`b8a3b37`).** Added port attribution (`Dev`, `Exposed`, `All`, `Ifaces`, `Conns`) linking listening sockets to process command lines, working directories, and systemd/container ancestors without reading `/proc/*/environ`. Process signals live exclusively in [signal.cpp](../src/app/signal.cpp), require explicit confirmation (`x` -> `t`/`s`/`K`), open `pidfd_open` before checking `(pid, starttime)` to close the PID-reuse window, and re-verify `/proc/net` before claiming a port is free.

### The 9-layer include boundary

[test_guardrails.cpp](../tests/test_guardrails.cpp) fails the test binary whenever an include crosses upward or sideways between peers (other than `compat/`), keeping the dependency graph acyclic across 104 source and test files:

| Layer | Directory | Enforced boundary |
|---|---|---|
| `0` | `src/compat`, `src/domain` | Feature detection, `Availability`, `Metric<T>`, units, sample records (no I/O) |
| `1` | `src/parsers` | Pure functions over byte spans (`open`/`fopen`/`ioctl`/`poll` and `ntohs`/`htons` banned) |
| `2` | `src/platform` | OS descriptors (`read_cached_into`, `/proc`, `/sys`, single-load NVML) |
| `3` | `src/sampling` | `"triage:sampler"` thread, `Snapshot` publication, `Baselines` |
| `4` | `src/core` | Pure `Snapshot -> Diagnosis` verdict & culprit selection |
| `5` | `src/render` | Pure `Snapshot + State -> 16B Frame` (no clocks, no I/O, no ANSI escapes) |
| `6` | `src/terminal` | `Capabilities`, `TerminalGuard`, ANSI diff output (sole escape emitter) |
| `7` | `src/input` | Modal/drawer/filter FSM and mouse hit-testing (no terminal I/O) |
| `8` | `src/app`, `src/cli` | `signalfd` + `eventfd` `poll()` loop, history ring, `pidfd` signalling, CLI |

The trade-offs behind each boundary are captured in five Architecture Decision Records:
- [ADR-0001](adr/0001-tui-technology.md): in-house terminal driver and `Frame` grid vs FTXUI/ncurses/Notcurses/termbox2.
- [ADR-0002](adr/0002-language-cpp26-not-rust.md): C++26 vs Rust under the zero-dependency rule.
- [ADR-0003](adr/0003-read-only-and-pidfd-signalling.md): read-only boundary, `/proc/*/environ` ban, and `pidfd`-pinned signalling.
- [ADR-0004](adr/0004-layered-dag-and-availability-model.md): 9-layer DAG, `Metric<T>`, and single-load NVML.
- [ADR-0005](adr/0005-single-worker-sampling-and-frame-layout.md): single-worker sampling, `pread` descriptor caching, and 16-byte `Cell` layout.

## 3. C++26 modernization and compiler hardening (`b68a81b..3646e8a`)

With the cockpit working, the next set of commits eliminated legacy C++ idioms and turned compiler/sanitizer checks into release gates:
- Replaced raw C arrays with `std::array`, `std::vector<bool>` bitmasks with typed byte flags, `std::function` with `std::move_only_function`, `std::thread` with `std::jthread` + `std::stop_token`, `sigaction` self-pipes with synchronous `signalfd` polling, and every `reinterpret_cast` type-pun with explicit byte/span helpers (`d905c63`, `a6ce595`, `87b80a6`, `1e5cc91`, `f685ae7`).
- Enforced `-std=c++26`, `-Wall -Wextra -Wpedantic -Wshadow -Werror=format-security` (`-Werror -Wconversion -Wsign-conversion -Wdangling-pointer=2` in `strict`), `-D_FORTIFY_SOURCE=3`, `-fstack-protector-strong`, `-fstack-clash-protection`, `-fcf-protection=full`, `-ftrivial-auto-var-init=zero`, and `_GLIBCXX_ASSERTIONS` / `_LIBCPP_HARDENING_MODE_FAST`.
- Expanded tests to **293 registered unit, fuzz, and guardrail checks** (`./tests/ci_matrix.sh`), verified clean under GCC `16.2.1` (`dev`, `strict`, `fallbacks`) and Clang `22.1.8` (`clang-asan`, `clang-ubsan`, `clang-tsan`), plus 100 PTY screen-model assertions in `tests/monitor_smoke.py` (97 on release without debug fault injection).

## 4. Deep performance tuning (`cb4cf9a..3eb758d`)

Once correctness and thread safety passed ASan/UBSan/TSan, we profiled release builds with `perf stat`, `strace`, `SIGPROF`, and `smaps` to cut idle overhead while holding `1000 ms` cadence. Packing `Cell` to 16 bytes, collapsing `ticker_` into a single `"triage:sampler"` worker with a `retire()` free queue, caching fixed seqfile FDs with `pread()`, demand-gating `/proc/net` and `readlinkat` sweeps, and fixing tier jitter cut instruction throughput `~3.3x` and reduced Phase 3 -> Phase 4 `task-clock:u` by `39.2%` in simultaneous A/B runs.

Full measurement methodology and hardware counters are in [docs/performance-engineering.md](performance-engineering.md).

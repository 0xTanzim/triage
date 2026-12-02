# ADR-0003: Read-only monitoring, `/proc/*/environ` ban, and `pidfd`-pinned signalling

- **Status:** accepted (2026-12-01; verified through v2 audit and Smart Free)
- **Decides:** what host mutations `triage` may perform, how far it inspects per-process `/proc` metadata for port attribution, and how operator-confirmed process signals avoid PID reuse races.

## Context

Many terminal monitors and "port killer" utilities blur monitoring with administration: they read `/proc/*/environ` to guess app frameworks, change `nice` or `ionice`, drop caches, or send `kill(pid, sig)` from a stale screen row. Running as an always-open terminal cockpit on a personal workstation or production box makes all three habits risky. Reading arbitrary environment blocks leaks API keys and session tokens into UI buffers; silent priority changes violate unprivileged safety; plain `kill()` after reading a PID from a list creates a classic TOCTOU window if the process exited and the kernel reused the PID.

## Decision

1. **Read-only everywhere except one path.** `triage` does not mount, change scheduling priorities, open listening sockets, or modify external state. Every mutation lives in `src/app/signal.cpp` (`send_process_signal` and `send_process_signals`), and even there only after explicit operator confirmation (`x` followed by `t`, `s`, or `K` for `SIGKILL`).
2. **Hard ban on `/proc/*/environ`.** `triage` never reads process environments anywhere, even inside the Inspect (`i`) drawer. Port attribution in the listening-socket workbench (`App / Project` and Smart Free parent chains) reads `/proc/<pid>/cmdline` and `/proc/<pid>/cwd` strictly for processes that actually own a listening socket, plus on-demand when the user explicitly opens Inspect for a row.
3. **Pin first, verify `(pid, starttime)`, then signal.** Before delivering a signal, `send_process_signal`:
   - refuses PID `1`, PID `2`, the monitor's own `::getpid()`, and `expected_starttime == 0`;
   - calls `pidfd_open(pid, 0)` *first* so the file descriptor pins the kernel's `struct pid`;
   - re-reads `process_starttime(pid)` from `/proc/<pid>/stat` and aborts if it differs from the `expected_starttime` captured when the row was selected;
   - delivers the signal through `pidfd_send_signal`, falling back to verified `::kill()` only when the kernel returns `ENOSYS`.
4. **Deduplicate Smart Free trees and re-check the port.** `send_process_signals` deduplicates targets by `(pid, starttime)` (using `std::flat_set` when available, else `std::set`), continues signalling valid siblings if one descendant already vanished, and uses a post-signal `free_watch` re-check on `/proc/net` before clearing the port status.

## Why `pidfd_open` comes before the `starttime` read

During the 2026-12-01 cleanup audit, we noticed the original code checked `starttime` first and opened `pidfd` second. Under load or PID wrap, a process can exit and have its PID reassigned inside that microsecond gap, so `pidfd_open` ends up pinning the *new* tenant while `pidfd_send_signal` looks safe. Reversing the order closes the window: once `pidfd_open` succeeds, the fd references that exact process instance regardless of what exits later, and the `starttime` check right after confirms the fd actually belongs to the row the user saw.

## Alternatives considered

- **Plain `kill(pid, sig)` with a fast refresh:** Simple, zero syscalls beyond `kill`, works on 20-year-old kernels. Rejected because a short-lived worker dying between refresh and keypress can be replaced by an unrelated process at the same PID.
- **Read `/proc/*/environ` to label node/python/docker services in the port workbench:** Gives marginally richer framework names when `cmdline` is generic (`node dist/index.js`). Rejected because `environ` routinely holds secrets (`AWS_SECRET_ACCESS_KEY`, DB DSNs, bearer tokens), and surfacing them in snapshots, logs, or OSC 52 copies is an unacceptable privacy hazard. `cmdline` plus basename of `cwd` and systemd/cgroup parent covers real developer attribution safely.
- **Broadcast signals (`SIGTERM` to whole process groups) without per-target verification:** Leaves a shell or sibling process exposed if PGIDs are shared across unrelated tasks. Rejected in favor of walking the child tree explicitly and gating every member through its own `pidfd`.

## Consequences and enforcement

These are mechanical rules, not polite guidelines:

- `tests/test_guardrails.cpp` scans the source tree and fails the build if `/environ` appears anywhere or if mutating syscalls (`kill`, `pidfd_send_signal`, `setpriority`, `mount`, `unlink`, socket bind/connect) appear outside `src/app/signal.cpp` and whitelisted tests.
- `tests/test_signal.cpp` spawns real child processes, tests wrong `starttime` rejection, reaped PID refusal, actual `SIGTERM` delivery, and mixed valid/stale trees in `send_process_signals`.
- Trade-off: processes that drop privileges (`PR_SET_DUMPABLE=0`) or belong to other users cannot be resolved via `/proc/<pid>/cwd`, so `triage` records `Availability::PermissionDenied` instead of guessing or requesting root.

## Revisit triggers

Reconsider only if:
1. A future non-Linux backend lacks a `pidfd`-equivalent handle and needs a different kernel identity token (`kinfo_proc` start time + process handle) behind a platform seam.
2. An explicit administrative sub-feature (such as unit restart via D-Bus/systemd) is deliberately scoped and authorized with its own security review.

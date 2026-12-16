# Agentic performance-engineering toolkit

This is the tool layer agents use to find where `triage` spends CPU, cache,
heap, and syscalls — without guessing from source. Methodology and historical
numbers live in [performance-engineering.md](performance-engineering.md).

## What gets installed

| Layer | Tools | What they answer |
|---|---|---|
| CPU / PMU | `perf stat`, `perf record -g` (when recording works), FlameGraph, speedscope | Where user-time and call stacks go |
| SIGPROF fallback | `scripts/perf/uprof.c` → `uprof.so` | Flat PC samples when `perf record` is blocked |
| Syscalls | `strace -c`, BCC/`bpftrace` | Hot syscalls, FD/path churn |
| Heap | `heaptrack`, Valgrind Massif | Allocation volume, peak, leaks vs arenas |
| Layout | `pahole`, `nm -nC`, `eu-readelf` | Cache-line packing, symbol maps |
| Dual guard | Clang/GCC ASan+LSan, UBSan, TSan + `clang-tidy`/`cppcheck` | Memory/thread correctness before tuning |
| Stress / timing | `stress-ng`, `hyperfine`, `pidstat` | Neighbor interference and microbenches |
| Dual A/B | `scripts/perf/measure.sh ab` | Simultaneous runs kill P-state bias |

C++ has no GC. Treat “GC questions” as allocator / arena / RSS questions:
glibc arenas, `mprotect`/`brk`/`mmap`, snapshot lifetime, and `smaps` rollups.

## Bootstrap

```sh
# One-shot system install (Cloud Agent baseInstall / local root)
./scripts/perf/install_toolkit.sh

# Verify
./scripts/perf/doctor.sh
```

Product toolchain floor after install: **GCC 16.2**, **Clang 20**, **CMake 3.31**,
**Ninja**, plus the table above. The installer detects `x86_64` and `aarch64`.

## Agent workflow (repeatable)

1. **Build release** (always measure `-O3 -flto` product bits). For symbolized
   `uprof` / `perf` output, keep DWARF (`-g`) so `eu-addr2line` can name
   functions (`dladdr` alone only sees the dynamic symbol table):
   ```sh
   cmake --preset release && cmake --build --preset release
   # optional symbols:
   cmake -S . -B build/rel-sym -G Ninja -DCMAKE_BUILD_TYPE=Release \
     -DTRIAGE_BUILD_TESTS=OFF -DTRIAGE_LTO=ON \
     -DCMAKE_CXX_FLAGS_RELEASE='-O3 -g -DNDEBUG' && cmake --build build/rel-sym
   ```
2. **Doctor** — fail closed if a needed tool is missing:
   ```sh
   ./scripts/perf/doctor.sh
   ```
3. **Hardware counters** (10–20 s, PTY 180×54):
   ```sh
   ./scripts/perf/measure.sh stat --bin build/release/triage --seconds 10
   ```
4. **Dual A/B** when comparing two commits (run both at once):
   ```sh
   ./scripts/perf/measure.sh ab --bin-a build/old/triage --bin-b build/release/triage --seconds 20
   ```
5. **Syscall summary** after a short warmup skip:
   ```sh
   ./scripts/perf/measure.sh strace --bin build/release/triage --seconds 10 --skip 4
   ```
   On hosts with `kernel.yama.ptrace_scope=1` (Ubuntu default) a non-root
   tracer may only attach to its own descendants, so run the strace
   measurement as root: `sudo ./scripts/perf/measure.sh strace ...`.
6. **CPU call stacks** — use `perf record -g` when recording is allowed. When it
   is blocked, fall back to flat PC sampling (not stacks — `backtrace()` is not
   async-signal-safe). `uprof` dumps `hits runtime_pc +file_off` so PIE load
   bias is handled; `measure.sh` sorts by hits and runs `eu-addr2line` on the
   hottest file offsets:
   ```sh
   # preferred (call stacks):
   perf record -g -p <pid> -- sleep 20 && perf script | stackcollapse-perf.pl | flamegraph.pl > /tmp/fg.svg
   # fallback (flat PC samples + eu-addr2line on hottest offsets):
   ./scripts/perf/measure.sh uprof --bin build/rel-sym/triage --seconds 20
   ```
7. **Heap** (`heaptrack` wraps `triage` inside the PTY, not the Python holder):
   ```sh
   ./scripts/perf/measure.sh heap --bin build/release/triage --seconds 15
   ```
8. **RSS attribution**:
   ```sh
   ./scripts/perf/measure.sh smaps --pid <pid>
   ```
9. **Dual guard before claiming a win**:
   ```sh
   ./tests/ci_matrix.sh sanitizers
   ```

Artifacts land under `build/perf/` (gitignored via `/build/`).

## Host constraints (Cloud / locked kernels)

- `kernel.perf_event_paranoid=2` blocks many kernel samples; use `:u` events and
  `uprof.so` flat PC samples. The installer lowers paranoid to `1` when permitted.
- Many cloud VMs expose **no hardware PMU** (`cycles:u` / `instructions:u` show
  `<not supported>`). Still use `task-clock:u`, `/proc/<pid>/status`,
  `schedstat`, `strace -c`, and `uprof` PC hits — that is enough for agentic
  hotspot finding. On bare metal / nested virt with PMU, the full counter set
  lights up automatically.
- Ubuntu `linux-tools` often lags custom host kernels; `/usr/local/bin/perf` is
  wired to the newest installed userspace `perf`. Doctor fails closed if that
  backend is missing.
- GCC 16 needs **binutils ≥ 2.44** (`as` understands `.base64`). The installer
  puts only `/opt/binutils/bin/as` on PATH so Ubuntu `ar`/`ld` keep GCC LTO
  plugins working.
- Some `bpftrace`/BCC probes need `sudo` and matching headers; prefer
  userspace-safe scripts first (`profile`, `offcputime` may be limited).

## Non-goals

This toolkit does **not** replace the PTY screen-model suite
(`tests/monitor_smoke.py`) or the read-only guardrails. Performance work still
must keep absent metrics as `Availability`, and must not invent measurements.

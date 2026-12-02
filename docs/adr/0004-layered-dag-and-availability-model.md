# ADR-0004: Nine-layer include DAG, `Availability`-typed telemetry, and single-load NVML

- **Status:** accepted (2026-12-01; updated 2026-12-02 for automatic once-per-process NVML)
- **Decides:** how modules depend on each other, how missing or transient kernel data is represented, and how vendor GPU libraries are loaded without build dependencies or fd leaks.

## Context

In `v1`, rendering helpers, `/proc` reads, formatting, and input handling drifted into a tangled graph. UI code occasionally touched clocks or kernel paths directly, and unavailable metrics fell back to `0` or empty strings. Meanwhile, periodic GPU polling called `dlopen("libnvidia-ml.so")` and `dlclose()` on every cycle, leaking one `anon_inode:[eventfd]` every 15 seconds (~240 per hour) inside NVIDIA driver 580.

When we rebuilt on `rebuild/v2`, we needed structural rules that hold up under refactoring without adding runtime overhead or external libraries.

## Decision

### 1. Strict 9-layer dependency DAG

Every source directory under `src/` sits at an integer layer from `0` to `8`:

```text
0: compat, domain        (units, Availability, Metric<T>, records/samples; zero I/O)
1: parsers               (total byte-slice functions over /proc & /sys; zero I/O/throws)
2: platform              (OS fd/proc/sys/dlopen adapters; no upward includes)
3: sampling              (Sampler thread, Snapshot assembly, Baselines)
4: core                  (pure Snapshot -> Diagnosis verdict + culprit rules)
5: render                (pure Snapshot + State -> Frame; zero clock, zero I/O, zero ANSI)
6: terminal              (Capabilities, TerminalGuard, ANSI diff emission — sole escape layer)
7: input                 (modal/drawer/filter FSM & mouse hit-testing; zero terminal I/O)
8: app, cli              (signalfd/eventfd poll loop, history ring, pidfd signal, CLI parse)
```

No module may include a higher layer or a peer at the same layer (except `compat/`). Escapes (`\x1b`, `\033`) are forbidden outside `src/terminal/` and tests. Byte-order macros (`ntohs`/`htons`/`ntohl`/`htonl`) are forbidden so endian-clean parsing stays self-contained inside `src/parsers/`.

### 2. First-class `Availability` (`Metric<T>`)

Every fallible reading in a `Snapshot` wraps `Metric<T>` with an explicit `Availability` state (`Available`, `NotExposed`, `NeedsRoot`, `PermissionDenied`, `UnsupportedPlatform`, `TransientFailure`, `ParseFailure`) plus its `SourceId`. Renderers and diagnostic rules inspect `metric.available()` before reading `*metric` and render absent values as dashes or explicit availability labels rather than `0.0%` or `0 B`.

### 3. Single-load `dlopen` NVML with opt-out

`src/platform/linux/nvml.cpp` loads `libnvidia-ml.so` at most once per process when `/dev/nvidiactl` and the vendor library exist (`TRIAGE_DISABLE_NVML=1` disables loading entirely), initializes it once, and intentionally never calls `dlclose()` at teardown or between polls. Heavy NVML `ioctl` queries (`enc_util`, `dec_util`, clocks, pstate, PCIe link info, throttle reasons) only run when `collect_gpu_processes` is active (Hardware view or GPU zoom).

## Alternatives considered

- **Compile-time CMake targets alone without include scans:** CMake static libraries catch link cycles between targets, but header-only types and `PRIVATE` include paths can still sneak cross-layer includes past a single executable link if include dirs stay permissive. Keeping both separate CMake targets and an AST-free line scan in `tests/test_guardrails.cpp` catches violations in milliseconds during normal `ctest` runs.
- **Unloading NVML between GPU polls to save ~20 MiB RSS:** Tested earlier in v2. Unloading and re-opening NVIDIA driver 580 leaked an eventfd on every poll cycle. Keeping NVML loaded once trades ~20 MiB of shared library/driver RSS on NVIDIA hosts for a flat descriptor table, while giving users `TRIAGE_DISABLE_NVML=1` and `--no-gpu` when memory matters more than NVML clocks and VRAM stats.
- **Silent zeros or exceptions for missing sensors:** Using `0` hides broken permissions (`chmod` on RAPL `energy_uj` in hardened kernels) and triggers false "0% busy / 0°C" UI states. Exceptions cross thread and parser boundaries poorly here (`parsers/` uses `std::expected` / `std::optional`).

## Consequences and enforcement

- `tests/test_guardrails.cpp` runs in every test preset (`dev`, `strict`, `fallbacks`, sanitizers) and verifies the layer DAG, `src/terminal/` escape confinement, parser purity (`fopen`/`open`/`ioctl`/`poll` banned), zero `ntohs`/`htons`, and Gate 1 (`std::endl`, `reinterpret_cast`, `std::bind`, `using namespace` in headers).
- Because `render/` and `core/` are pure over `Snapshot` and `CockpitState`, UI layout, workspace shedding, and diagnostic verdicts can be tested deterministically with synthetic fixtures (`tests/fake_cockpit.hpp`) without sampling the host.
- Trade-off: keeping `libnvidia-ml.so` mapped raises resident RSS from `~4.7 MiB` (`triage` heap + `~1.8 MB` binary + glibc) to `~29.9 MiB` on NVIDIA machines unless opted out.

## Revisit triggers

1. NVIDIA ships a fix and we confirm across supported drivers that `nvmlShutdown` + `dlclose` frees all kernel descriptors cleanly.
2. A second OS backend (`macOS` or `FreeBSD`) enters `src/platform/` and exposes shared domain types that justify splitting `src/domain/` further.

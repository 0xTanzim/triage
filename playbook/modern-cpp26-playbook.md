# Modern C++26 Universal Engineering, Systems & AX/DX Playbook (v3)

**Standards Target:** ISO C++26 (Finalized Nov 2026) | ISO C++23 Fallback | C++29 Anti-Hallucination Guardrails  
**Compilers Supported:** GCC 15/16+ (`libstdc++`) | Clang 19/20+ (`libc++` / `libstdc++`) | MSVC 19.50+ / VS 2026 (`cl.exe` / `clang-cl`)  
**Architecture:** DRY Single Source of Truth (`agents/`, `playbook/`, `skill/`, `templates/`)

---

## 1. Mission & The 4 Hard Quality Gates

AI coding agents default to legacy C++98/11 idioms and introduce ~2x redundant loops and memory growth ([r/cpp 2026 study](https://www.reddit.com/r/cpp/comments/1vtecoh/aigenerated_c_passes_tests_it_also_uses_nearly_2x/)), while ~70% of critical C/C++ CVEs remain memory-safety defects ([Safeguard 2026](https://safeguard.sh/resources/blog/cpp-security-best-practices)). This playbook eliminates both through **4 mechanical gates**:

1. **Gate 1 — Zero-Legacy Hard Rejection:** Ban raw `new`/`delete`, `malloc`/`free`, `NULL`, `std::auto_ptr`, C arrays, `(T*, size_t)` pairs, `printf`/`sprintf`/`strcpy`, `std::endl`, C-style casts, `reinterpret_cast` type punning, raw `union`, unscoped `enum`, `#define` constants, `std::enable_if`, `typedef`, `std::bind`, CRTP, legacy `std::function`, `std::vector<bool>`, `std::regex` on untrusted input, bare `std::thread`, unnamed lock guards, `std::async`, `volatile` thread sync, `using namespace` in headers, `return std::move(local)`, catch-by-value, and `[&]` in async/coroutines. Enforced by `templates/cpp26-anti-pattern-gate.py`.
2. **Gate 2 — Forced Boy-Scout Modernization:** Never copy surrounding legacy style. Pin behavior with characterization tests, check all callers before changing signatures, and modernize every touched path to C++26/23.
3. **Gate 3 — Compiler-Agnostic & C++29 Anti-Hallucination:** Target GCC, Clang, and MSVC via `templates/CMakeHardening.cmake` and `<version>` `__cpp_*` feature-test macros. Never emit removed/C++29 features as C++26 (especially **P2786 Trivial Relocatability** which was removed from C++26, **P3687 Splice Template Arguments**, **Safety Profiles P3984**, **Safe C++ P3390**, `inspect`, labeled `break`, `0o` octals, `any_view`, `views::slice`, `optional::get_ptr()` — [Herb Sutter Nov 2026](https://herbsutter.com/2026/11/21/c26-is-done-again-trip-report-november-2026-iso-c-standards-meeting-buzios-brazil/), [WG21 P4197R0](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2026/p4197r0.html)).
4. **Gate 4 — Mechanical Verification:** `cpp26-anti-pattern-gate.py --json` → Hardened Build (`-Werror`/`/WX` + Hardened Stdlib) → `clang-tidy` → 4-Layer Tests (ASan/UBSan + TSan + Fuzzing).

---

## 2. Standards & Modules Governance

- **Tier 1 (Mandatory C++20/23 Baseline):** `concepts`, `requires`, `std::ranges`, `std::span`, `std::string_view`, `std::mdspan`, `std::expected`, `std::generator`, `std::move_only_function`, `std::print`/`std::format`, `std::jthread`, `std::flat_map`, deducing `this`, `<=>`, `std::out_ptr`, `std::to_underlying`, `std::byteswap`, `std::start_lifetime_as`.
- **Tier 2 (Active C++26 Upgrades):** Erroneous Behavior ([P2795](https://www.wholetomato.com/blog/c26-memory-safety-what-actually-ships-for-existing-code/)), Hardened Standard Library ([P3471](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2025/p3471r4.html)), `std::inplace_vector`, `std::hive`, `std::indirect`/`std::polymorphic`, `std::function_ref`, `std::copyable_function`, `= delete("reason")`, placeholder `_`, pack indexing `Ts...[N]`, `#embed`, `std::views::concat`, `std::string + std::string_view`, `<charconv>` bool checks, `<debugging>`, saturation arithmetic.
- **Tier 3 (Feature-Gated C++26 Systems):** Static Reflection (`^^T`, `[:...:]`, `template for` — note MSVC lacks public P2996 support in 2026, [Whole Tomato May 2026](https://www.wholetomato.com/blog/cpp26-reflection-large-codebases/)), Contracts (`pre`/`post`/`contract_assert`/`pre<std::contracts::controls::enforced>` P4451R2), `std::execution` (P2300), `std::simd`, `std::linalg`, `std::hazard_pointer`, `std::rcu`. Always guard with `__cpp_*` macros.
- **C++20/23/26 Modules (`import std;`) Policy:** Use Modules (`export module`) when building greenfield projects on Ninja + CMake 3.30+ / Xmake where all target compilers agree; otherwise default to strict self-contained headers (Core Guidelines SF.7/SF.8/SF.11) to avoid experimental CMake `import std;` UUID friction ([Mathieu Ropert Apr 2026](https://mropert.github.io/2026/04/13/modules_in_2026/)).

---

## 3. Closing the Rust Memory-Safety Gap

Detailed in `skill/modern-cpp26-universal/references/rust-gap-and-memory-safety.md`:
- **Spatial Safety:** `std::span`/`std::array`/`std::vector`/`std::inplace_vector`/`std::mdspan` + Hardened Stdlib (`-D_GLIBCXX_ASSERTIONS`, `-D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST`, `/D_MSVC_STL_HARDENING=1` — Google fleet: ~30% fewer segfaults at ~0.3% CPU cost).
- **Initialization & Temporal Safety:** Explicit init + C++26 Erroneous Behavior (P2795) + `[[clang::lifetimebound]]`/`[[msvc::lifetimebound]]` + owned coroutine params + `std::hive<T>` for pointer-stable containers + `std::jthread` declared **last** in classes.
- **Data-Race & Arithmetic Safety:** `Synchronized<T>` mutex-data coupling + `std::scoped_lock` + TSan + `<numeric>` saturation ops (`std::add_sat`, `std::saturate_cast`) + `std::cmp_less` + [MISRA C++:2023 (TC1:2026)](https://www.parasoft.com/blog/misra-cpp-2023-tc1-2026-changes/) discipline.

---

## 4. Hardware, Virtual Memory, Kernel, Networking & Storage Systems

- **CPU Cache & Virtual Memory (`references/hardware-and-kernel-optimization.md`):** SoA layout, largest-alignment-first struct packing, `alignas(std::hardware_destructive_interference_size)` against false sharing, `noexcept` moves, `std::bit_cast`/`std::start_lifetime_as`, zero TLB shootdowns (pre-map explicit 2MB/1GB Huge Pages, disable THP/KSM/auto-NUMA on low-latency nodes, tune `mimalloc`, ban writable file-backed `mmap` on hot paths — [Erik Rigtorp](https://rigtorp.se/virtual-memory/)), ban userspace spinlocks, SPSC ring buffers & memory-model-safe Seqlocks.
- **Networking & `io_uring` (`references/networking-and-io-uring.md`):** Respect `IORING_OP_SEND_ZC` 2-CQE ownership (`IORING_CQE_F_NOTIF` before buffer reuse), multishot recv + provided buffer rings, `SQPOLL` lifetime discipline, Seastar thread-per-core shared-nothing shards ([ScyllaDB Jul 2026](https://www.scylladb.com/2026/07/22/asymmetric-io_uring-backend-seastar/)), and AF_XDP vs DPDK.
- **Storage, Signals, Math & Security (`references/systems-storage-signals-and-security.md`):** 5-step crash-consistent file writes (`tmp` → CRC32C → `fsync(tmp)` → `rename` → **`fsync(parent_dir)`**), POSIX signals strictly via dedicated `sigwait`/`signalfd` `std::jthread`, bounded queues with backpressure, `steady_clock` for timeouts, zero global `-ffast-math`, per-thread FTZ/DAZ for DSP/audio subnormals, `explicit_bzero`/`SecureZeroMemory` + constant-time secret compare, coroutine symmetric transfer + HALO, and ThinLTO + PGO + BOLT + `-fvisibility=hidden` + `-fno-semantic-interposition`.

---

## 5. Modern Design Patterns, AX + DX & Modularity

- **Modern Design Patterns (`references/design-patterns.md`):** `std::variant`+`std::visit`, `std::polymorphic`/`std::indirect` & External Type Erasure, Deducing `this` (no CRTP), Callable Triad (`function_ref`/`move_only_function`/`copyable_function`), static `std::expected` factories, Archetype SoA ECS + deferred command queues, and `extern "C"` `noexcept` FFI boundaries.
- **AX + DX & Modular Code (`references/ax-dx-and-modular-architecture.md`):** 3-bucket AX errors (`Retryable`, `FixInput`, `EscalateHuman`) with stable codes & fix hints, non-interactive `--json`/`--dry-run`/`--schema` CLIs with semantic exit codes and zero stdout context pollution, fail-closed auth, DX-friendly strong types/designated initializers, and Vertical Slice / Modular Monolith CMake target isolation.

---

## 6. 4-Layer Testing, Profiling & 7-Phase Legacy Modernization

- **4-Layer Testing & Profiling (`references/testing-fuzzing-and-profiling.md`):** (1) Unit/Characterization (Catch2/GoogleTest/Boost.UT), (2) Property-Based (Google FuzzTest/RapidCheck), (3) Coverage-Guided Fuzzing (libFuzzer + ASan/UBSan), (4) Concurrency Stress (TSan) — paired with Google Benchmark (`DoNotOptimize`/`ClobberMemory`), Linux `perf stat`/Flamegraphs, and `pahole`.
- **7-Phase Modernization (`references/modernization-guide.md`):** Baseline → Build Health (`-std=c++26`/`/std:c++latest`) → Safety Net (ASan/UBSan + Characterization Tests) → `clang-tidy -fix` Idiom Passes → Ownership/Boundary Pass → Structural/C++26 Pass → Lock-In (`CMakeHardening.cmake`, `.clang-tidy`, `cpp26-anti-pattern-gate.py`, CycloneDX/SPDX SBOM).

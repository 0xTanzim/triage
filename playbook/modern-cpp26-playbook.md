# Modern C++26 Universal Engineering & Modernization Playbook

**Standards Target:** ISO C++26 (Primary, `-std=c++26`) | ISO C++23 (Fallback, `-std=c++23`) | C++29 Anti-Hallucination Guardrails  
**Scope:** Universal reference for Principal C++ Engineers & Autonomous AI Coding Agents (Claude Code, Cursor, Codex, OpenCode, Windsurf, Copilot).

---

## 1. Philosophy & Standards Governance

Modern C++26 eliminates entire classes of legacy vulnerabilities through value semantics, explicit ownership, bounds-carrying views, compile-time reflection, contracts, and hardened standard libraries—without sacrificing zero-overhead performance. This playbook synthesizes:
- [ISO C++26 Finalized Technical Work (Nov 2026 Búzios Trip Report)](https://herbsutter.com/2026/11/21/c26-is-done-again-trip-report-november-2026-iso-c-standards-meeting-buzios-brazil/)
- [C++ Core Guidelines](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines)
- [Trail of Bits Modern C++ Security Skill](https://github.com/trailofbits/skills/blob/main/plugins/modern-cpp/skills/modern-cpp/SKILL.md)
- [ECC C++ Coding Standards](https://github.com/affaan-m/ecc/blob/main/skills/cpp-coding-standards/SKILL.md)
- [Safeguard 2026 C++ Security Best Practices](https://safeguard.sh/resources/blog/cpp-security-best-practices)
- [Factory.ai C++ Modernization with clang-tidy](https://factory.com/articles/cpp-modernization-clang-tidy)

### Four-Tier Feature Governance
1. **Tier 1 — Mandatory Baseline (C++20/23):** `concepts`, `requires`, `std::ranges`, `std::span`, `std::string_view`, `std::mdspan`, `std::expected`, `std::print`/`std::format`, `std::jthread`, `std::flat_map`, deducing `this`, `<=>`, `std::out_ptr`.
2. **Tier 2 — Active C++26 Upgrades:** Erroneous Behavior ([P2795](https://www.wholetomato.com/blog/c26-memory-safety-what-actually-ships-for-existing-code/)), Hardened Standard Library ([P3471](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2025/p3471r4.html)), `std::inplace_vector`, `std::hive`, `std::indirect`/`std::polymorphic`, `std::function_ref`, `= delete("reason")`, placeholder `_`, pack indexing `Ts...[N]`, `#embed`, `std::views::concat`, `std::string + std::string_view`, `<charconv>` bool checks, `<debugging>`, saturation arithmetic.
3. **Tier 3 — Feature-Gated C++26 Systems:** Static Reflection (`^^T`, `[:...:]`, `template for`), Contracts (`pre`, `post`, `contract_assert`, `enforced` label P4451R2), `std::execution` (P2300 + P4453R1), `std::simd`, `std::linalg`, `std::hazard_pointer`, `std::rcu`. Always guard with `__cpp_*` macros.
4. **Tier 4 — C++29 Horizon (Strictly Banned in C++26 Code):** Safety Profiles (P3984), Safe C++ (P3390 — discontinued), labeled `break`/`continue` (P3568R4), `0o` octal literals (P0085R5), `std::ranges::any_view` (P3411R7), `views::slice` (P3216R6), `std::optional::get_ptr()` (P4189R0).

---

## 2. Architecture Pillars

### 2.1 Honest Memory Safety & Ownership
- **What C++26 Gives You for Free:** Recompiling as C++26 turns uninitialized local reads from UB into deterministic **Erroneous Behavior** (P2795), and enabling **Hardened Standard Library** (P3471) adds terminating bounds checks to `vector::operator[]`, `span`, `string`, and `optional::operator*` (cutting Google's fleet segfaults by ~30% at ~0.3% CPU cost — [Whole Tomato](https://www.wholetomato.com/blog/c26-memory-safety-what-actually-ships-for-existing-code/)).
- **What Remains Your Job:** Lifetime safety. `std::span` and `std::string_view` check **bounds**, never **lifetimes**. Enforce strict ownership trees (`std::unique_ptr` down, non-owning references/views across, `std::weak_ptr` for back-edges) and pass owned values into coroutines and threads.
- **Rule of Zero:** Never write custom destructors, copy constructors, or move operators in business-logic classes; compose RAII primitives instead.

### 2.2 Modern Design Patterns (Value-First, Zero-Overhead)
Replace classic GoF heap-heavy OOP hierarchies with modern C++23/26 patterns (detailed with code in `skill/modern-cpp26-universal/references/design-patterns.md`):
- **Closed Polymorphism:** `std::variant` + `overloaded` + `std::visit` instead of virtual Visitor.
- **Open Value Polymorphism:** `std::polymorphic<T>` / `std::indirect<T>` (C++26) or External Type Erasure instead of `shared_ptr<IBase>`.
- **Static Polymorphism:** Deducing `this` + `concepts` instead of CRTP.
- **Dependency Injection & Strategy:** `std::function_ref<Sig>` (non-owning sync) or concept-constrained templates instead of virtual interfaces.
- **ABI Stability:** Pimpl with `std::indirect<Impl>` (automatic deep copy, `const`-propagating) or `std::unique_ptr<Impl>`.
- **Construction:** Fallible static factory returning `std::expected<T, E>` (zero half-constructed objects or `init()` methods).
- **Data-Oriented Design:** Struct-of-Arrays (SoA) + `std::hive` + `std::simd` for high-throughput systems.

### 2.3 Error Handling & Design-by-Contract
- **Recoverable Domain Errors:** `[[nodiscard]] std::expected<T, E>` chained with `.and_then()`, `.transform()`, `.or_else()`.
- **Programmer Invariants:** C++26 Contracts (`pre`, `post`, `contract_assert`) with build-selectable semantics (`ignore`, `observe`, `enforce`, `quick-enforce`).
- **Non-Ignorable Security Checks:** `pre<std::contracts::controls::enforced>(...)` (C++26 P4451R2) or explicit validation returning `std::unexpected(...)`.

### 2.4 Concurrency, Locking & Custom Allocators
- **Locking:** Bind every `std::mutex` privately to its protected state; lock multiple mutexes exclusively via `std::scoped_lock`; never hold a lock across callbacks or I/O.
- **Structured Concurrency:** Prefer `std::jthread` + `std::stop_token` and `std::execution` Senders/Receivers (P2300) over raw `std::thread` and `std::async`.
- **Lock-Free Reclamation:** Use `std::rcu_domain` for read-heavy workloads and `std::hazard_pointer` for general lock-free structures—never hand-roll lock-free `delete`.
- **Allocators:** Stack / `std::inplace_vector<T, N>` → `std::pmr::monotonic_buffer_resource` (Arena) → Pool/Slab → `mimalloc`/`jemalloc`/`tcmalloc`. Isolate cross-thread atomics with `alignas(std::hardware_destructive_interference_size)`.

---

## 3. Anti-Slop Rules for AI Coding Agents

Based on 2026 empirical studies of 3.52M+ changes showing AI-generated C++ often passes tests while introducing **~2x redundant loops and memory growth** ([r/cpp 2026 Study](https://www.reddit.com/r/cpp/comments/1vtecoh/aigenerated_c_passes_tests_it_also_uses_nearly_2x/)):
1. **Single-Pass Pipelines:** Fuse filter/transform steps with `std::ranges` instead of allocating intermediate vectors.
2. **Minimal Surface Area:** Never generate speculative factories, unused virtual bases, or 3K-LoC boilerplate commits.
3. **Verified Headers Only:** Check compiler support before emitting C++26 headers; never invent standard APIs.
4. **High-Signal Comments:** Document invariants, lifetimes, and memory-ordering proofs—never narrate obvious syntax.

---

## 4. Legacy-to-Modern C++26 Modernization Roadmap

Follow this 7-phase sequence when modernizing C++98/11/14/17 codebases ([Modernize Software Nov 2026](https://modernizesoftware.com/resources/blog/legacy-cpp-modernization)):
1. **Baseline:** Inventory compilers, flags, third-party deps, and include depth.
2. **Build Health:** Compile cleanly on a modern compiler at `-std=c++23`/`-std=c++26` with warnings on before refactoring.
3. **Safety Net:** Add ASan/UBSan presets and Michael Feathers characterization tests on target modules.
4. **Mechanical Idiom Passes (`clang-tidy -fix`):** One idiom per commit (`nullptr`, `override`, `using`, remove `std::auto_ptr`, range-for).
5. **Ownership & Boundary Pass:** Classify owning vs observing pointers → `std::unique_ptr`, RAII handles, `std::span`/`std::string_view` at boundaries.
6. **Structural Pass:** Untangle headers, split God classes, adopt `std::expected`, `std::flat_map`, `std::jthread`, and Contracts incrementally.
7. **Lock It In:** Enforce `.clang-tidy`, hardened flags, CI sanitizers, and CycloneDX/SPDX SBOMs so code never regresses.

---

## 5. Compiler Hardening, Tooling & CI Gate

- **CMake:** Target-based (`target_compile_features(app PRIVATE cxx_std_26)`), `CMAKE_EXPORT_COMPILE_COMMANDS ON`, `CMakePresets.json`, pinned `vcpkg`/`Conan` manifests.
- **Hardening Flags:** `-Wall -Wextra -Wpedantic -Werror -Wconversion -Wsign-conversion -Wshadow -Wformat=2 -Werror=format-security -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fstack-clash-protection -fcf-protection=full -ftrivial-auto-var-init=zero -fPIE -pie -Wl,-z,relro,-z,now` plus `-D_GLIBCXX_ASSERTIONS` (GCC) or `-D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST` (Clang).
- **CI Sanitizers:** ASan + UBSan on all PRs; TSan on concurrency suites; MSan (Clang) on FFI/low-level paths; libFuzzer on parsers.
- **Agent Hook:** Run `templates/post-tool-use-cpp-check.sh` after every file edit so `clang-format` + `clang-tidy` diagnostics feed back to the AI agent automatically.

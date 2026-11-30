# Project Name Suggestions (Replacing `vitals`)

These names are chosen for a **zero-dependency, hand-rolled C/C++ diagnostic-first TUI system monitor**—short to type in a terminal (`2–6` chars), memorable, no generic "top/htop" clichés, and strong CLI ergonomics.

---

## Top Tier Recommendations

### 1. `syspulse` (CLI alias: `sp` or `pulse`)
- **Vibe:** Crisp, diagnostic, alive—fits the "Dark Cockpit" philosophy where everything stays calm until a pulse spikes.
- **Why it works:** Instantly communicates what the tool does without sounding like another `btop`/`htop` clone. Looks clean in the top-left header (`syspulse │ host │ ● NOMINAL`).

### 2. `kmon` (Kernel / System Monitor)
- **Vibe:** Ultra-fast, low-level, bare-metal C/C++ energy (`4` letters, effortless muscle memory).
- **Why it works:** Signals direct `/proc`, `/sys`, Netlink, and PSI awareness with zero bloat.

### 3. `triage` (CLI alias: `trg`)
- **Vibe:** Diagnostic-first, built for outages and high-load debugging.
- **Why it works:** Directly reflects the product's core differentiator—not just dumping numbers, but diagnosing *why* a machine is stalling (Memory Thrashing, Disk Stall, Thermal Throttling).

### 4. `coredump` / `coremon` / `cmon`
- **Vibe:** Hardware-aware, workstation & server-grade (`4` letters for `cmon`).
- **Why it works:** Great fit for high-core-count NUMA/CCD topology and thermal telemetry.

### 5. `watchd` / `ward`
- **Vibe:** Quiet sentinel watching the system in the background (`4` letters for `ward`).
- **Why it works:** Embodies the "Dark Cockpit" rule: silent when nominal, immediate signal when an anomaly occurs.

---

## Quick Decision Matrix

| Name | Length | CLI Feel | Best Positioning |
| :--- | :--- | :--- | :--- |
| **`triage`** | 6 chars | `triage` | Diagnostic-first incident & bottleneck monitor |
| **`kmon`** | 4 chars | `kmon` | Minimalist, zero-dependency Linux systems tool |
| **`ward`** | 4 chars | `ward` | Calm "Dark Cockpit" sentinel for workstations & servers |
| **`syspulse`** | 8 chars | `syspulse` | Modern developer & hardware telemetry suite |
| **`vex`** | 3 chars | `vex` | Ultra-short, sharp hacker/power-user aesthetic |

> **Recommendation:** If you want pure developer & incident-response identity, pick **`triage`** (or **`ward`** for 4-letter speed). All specs in this bundle use `<APP_NAME>` / `triage` as a placeholder—your AI agent can global-replace it once you pick your favorite.

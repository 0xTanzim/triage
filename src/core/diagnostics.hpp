#pragma once
// The diagnostic engine: turn a snapshot into one declarative health verdict
// with an evidence line, an offline explanation and a culprit. Pure: no I/O,
// no clock, no allocation beyond the strings it returns.
#include <optional>
#include <string>

#include "sampling/snapshot.hpp"

namespace vt {

enum class HealthLevel : std::uint8_t { Nominal, Warning, Critical, Unknown };

struct Diagnosis {
  HealthLevel level{HealthLevel::Nominal};
  std::string label;    // "● NOMINAL", "● MEMORY THRASHING", ...
  std::string summary;  // one line of measured evidence for the banner
  std::string reason;   // why, in words, for the explain drawer
  std::string action;   // the key that helps
  std::optional<Pid> culprit;
};

// Thresholds are part of the product contract; exported for the tests.
inline constexpr double kMemoryPressureThreshold = 25.0;  // PSI memory full avg10 %
inline constexpr double kSwapInThresholdBps = 20.0 * 1024.0 * 1024.0;  // 20 MiB/s
inline constexpr double kIoPressureThreshold = 30.0;       // PSI io full avg10 %
inline constexpr double kThermalCriticalRatio = 0.9;       // sensor >= 90% of crit

[[nodiscard]] Diagnosis diagnose(const Snapshot& snapshot);

}  // namespace vt

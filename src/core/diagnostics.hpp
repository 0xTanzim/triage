#pragma once



#include <optional>
#include <string>

#include "sampling/snapshot.hpp"

namespace vt {

enum class HealthLevel : std::uint8_t { Nominal, Warning, Critical, Unknown };

struct Diagnosis {
  HealthLevel level{HealthLevel::Nominal};
  std::string label;
  std::string summary;
  std::string reason;
  std::string action;
  std::optional<Pid> culprit;
};


inline constexpr double kMemoryPressureThreshold = 25.0;
inline constexpr double kSwapInThresholdBps = 20.0 * 1024.0 * 1024.0;
inline constexpr double kIoPressureThreshold = 30.0;
inline constexpr double kThermalCriticalRatio = 0.9;

[[nodiscard]] Diagnosis diagnose(const Snapshot& snapshot);

}

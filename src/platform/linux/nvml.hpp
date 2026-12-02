#pragma once
// Optional NVIDIA telemetry through the driver's own NVML library, loaded at
// runtime with dlopen. There is no build-time dependency and no header from
// the vendor: if the library is absent, every field simply stays absent.
#include <vector>

#include "domain/metric.hpp"
#include "domain/records.hpp"

namespace vt::linux_sources {

[[nodiscard]] Metric<std::vector<GpuInfo>> nvml_gpus(bool detailed = true);
[[nodiscard]] Metric<std::vector<GpuProcessSample>> nvml_gpu_processes();

}  // namespace vt::linux_sources

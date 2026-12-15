#pragma once



#include <vector>

#include "domain/metric.hpp"
#include "domain/records.hpp"

namespace vt::linux_sources {

[[nodiscard]] Metric<std::vector<GpuInfo>> nvml_gpus(bool detailed = true);
[[nodiscard]] Metric<std::vector<GpuProcessSample>> nvml_gpu_processes();

}

#include "platform/linux/nvml.hpp"

#include <dlfcn.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace vt::linux_sources {
namespace {

// Minimal ABI surface. It mirrors the stable C entry points documented by the
// NVIDIA driver; defining the structs locally avoids shipping or parsing a
// vendor header and keeps the zero-build-dependency rule intact.
using NvmlDevice = void*;
using NvmlReturn = int;

struct NvmlUtilization {
  unsigned int gpu;
  unsigned int memory;
};

struct NvmlMemory {
  unsigned long long total;
  unsigned long long free;
  unsigned long long used;
};

constexpr NvmlReturn kNvmlSuccess = 0;
constexpr unsigned int kNvmlTemperatureGpu = 0;

struct Library {
  void* handle{nullptr};

  ~Library() {
    if (handle != nullptr) ::dlclose(handle);
  }
};

template <class T>
T symbol(void* library, const char* name) {
  return reinterpret_cast<T>(::dlsym(library, name));
}

}  // namespace

Metric<std::vector<GpuInfo>> nvml_gpus() {
  constexpr SourceId kSource{"libnvidia-ml.so"};
  if (std::getenv("TRIAGE_DISABLE_NVML") != nullptr) {
    return Metric<std::vector<GpuInfo>>::absent(Availability::NotExposed, kSource);
  }

  // The vendor library maps roughly 20 MiB of code and data. Keeping it loaded
  // for the whole session would dominate the product's memory budget, so each
  // poll opens it, takes one immutable reading, and unloads it again. The last
  // good reading stays in the snapshot cache between polls.
  Library library;
  for (const char* name : {"libnvidia-ml.so.1", "libnvidia-ml.so"}) {
    library.handle = ::dlopen(name, RTLD_NOW | RTLD_LOCAL);
    if (library.handle != nullptr) break;
  }
  if (library.handle == nullptr) {
    return Metric<std::vector<GpuInfo>>::absent(Availability::NotExposed, kSource);
  }

  using InitFn = NvmlReturn (*)();
  using ShutdownFn = NvmlReturn (*)();
  using CountFn = NvmlReturn (*)(unsigned int*);
  using HandleFn = NvmlReturn (*)(unsigned int, NvmlDevice*);
  using NameFn = NvmlReturn (*)(NvmlDevice, char*, unsigned int);
  using UtilizationFn = NvmlReturn (*)(NvmlDevice, NvmlUtilization*);
  using MemoryFn = NvmlReturn (*)(NvmlDevice, NvmlMemory*);
  using TemperatureFn = NvmlReturn (*)(NvmlDevice, unsigned int, unsigned int*);
  using PowerFn = NvmlReturn (*)(NvmlDevice, unsigned int*);

  const auto init = symbol<InitFn>(library.handle, "nvmlInit_v2");
  const auto shutdown = symbol<ShutdownFn>(library.handle, "nvmlShutdown");
  const auto device_count = symbol<CountFn>(library.handle, "nvmlDeviceGetCount_v2");
  const auto handle_by_index = symbol<HandleFn>(library.handle, "nvmlDeviceGetHandleByIndex_v2");
  const auto device_name = symbol<NameFn>(library.handle, "nvmlDeviceGetName");
  const auto utilization = symbol<UtilizationFn>(library.handle, "nvmlDeviceGetUtilizationRates");
  const auto memory_info = symbol<MemoryFn>(library.handle, "nvmlDeviceGetMemoryInfo");
  const auto temperature = symbol<TemperatureFn>(library.handle, "nvmlDeviceGetTemperature");
  const auto power_usage = symbol<PowerFn>(library.handle, "nvmlDeviceGetPowerUsage");
  if (init == nullptr || device_count == nullptr || handle_by_index == nullptr) {
    return Metric<std::vector<GpuInfo>>::absent(Availability::NotExposed, kSource);
  }
  if (init() != kNvmlSuccess) {
    return Metric<std::vector<GpuInfo>>::absent(Availability::NotExposed, kSource);
  }

  unsigned int count = 0;
  std::vector<GpuInfo> out;
  if (device_count(&count) == kNvmlSuccess) {
    out.reserve(count);
    for (unsigned int index = 0; index < count; ++index) {
      NvmlDevice device = nullptr;
      if (handle_by_index(index, &device) != kNvmlSuccess || device == nullptr) continue;
      GpuInfo info;
      info.vendor = "NVIDIA";
      info.driver = "nvml";
      if (device_name != nullptr) {
        std::array<char, 96> name{};
        if (device_name(device, name.data(), static_cast<unsigned int>(name.size())) ==
                kNvmlSuccess &&
            name[0] != '\0') {
          info.model = name.data();
          info.model_known = true;
        }
      }
      if (utilization != nullptr) {
        NvmlUtilization sample{};
        if (utilization(device, &sample) == kNvmlSuccess) {
          info.util_percent = static_cast<double>(sample.gpu);
        }
      }
      if (memory_info != nullptr) {
        NvmlMemory memory{};
        if (memory_info(device, &memory) == kNvmlSuccess) {
          info.vram_used_mb = static_cast<double>(memory.used) / (1024.0 * 1024.0);
          info.vram_total_mb = static_cast<double>(memory.total) / (1024.0 * 1024.0);
        }
      }
      if (temperature != nullptr) {
        unsigned int celsius = 0;
        if (temperature(device, kNvmlTemperatureGpu, &celsius) == kNvmlSuccess) {
          info.temp_celsius = static_cast<double>(celsius);
        }
      }
      if (power_usage != nullptr) {
        unsigned int milliwatts = 0;
        if (power_usage(device, &milliwatts) == kNvmlSuccess) {
          info.power_watts = static_cast<double>(milliwatts) / 1000.0;
        }
      }
      out.push_back(std::move(info));
    }
  }
  if (shutdown != nullptr) shutdown();

  if (out.empty()) {
    return Metric<std::vector<GpuInfo>>::absent(Availability::NotExposed, kSource);
  }
  return Metric<std::vector<GpuInfo>>::ok(std::move(out), kSource);
}

}  // namespace vt::linux_sources

#include "platform/linux/nvml.hpp"

#include <dlfcn.h>
#include <unistd.h>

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

template <class T>
T symbol(void* library, const char* name) {
  return reinterpret_cast<T>(::dlsym(library, name));
}

// One library load for the whole process. The vendor library maps roughly
// 20 MiB and, when unloaded and reloaded, leaks an eventfd per cycle (observed
// on driver 580.196.07). It is therefore loaded once and deliberately never
// unloaded; a host that needs the smallest possible footprint can set
// TRIAGE_DISABLE_NVML=1 and keep the DRM/procfs identity-only path.
struct Session {
  void* handle{nullptr};
  void (*shutdown)(){nullptr};
  int (*device_count)(unsigned int*){nullptr};
  int (*handle_by_index)(unsigned int, NvmlDevice*){nullptr};
  int (*device_name)(NvmlDevice, char*, unsigned int){nullptr};
  int (*utilization)(NvmlDevice, NvmlUtilization*){nullptr};
  int (*memory_info)(NvmlDevice, NvmlMemory*){nullptr};
  int (*temperature)(NvmlDevice, unsigned int, unsigned int*){nullptr};
  int (*power_usage)(NvmlDevice, unsigned int*){nullptr};
  bool ready{false};
};

Session& session() {
  static Session loaded = [] {
    Session s;
    if (std::getenv("TRIAGE_DISABLE_NVML") != nullptr) return s;
    // A leftover vendor library on an Intel-only host must not map ~20 MiB
    // for nothing. The NVIDIA kernel interface creates this node when a GPU
    // is actually usable.
    if (::access("/dev/nvidiactl", F_OK) != 0) return s;
    for (const char* name : {"libnvidia-ml.so.1", "libnvidia-ml.so"}) {
      s.handle = ::dlopen(name, RTLD_NOW | RTLD_LOCAL);
      if (s.handle != nullptr) break;
    }
    if (s.handle == nullptr) return s;
    using InitFn = NvmlReturn (*)();
    const auto init = symbol<InitFn>(s.handle, "nvmlInit_v2");
    s.shutdown = symbol<void (*)()>(s.handle, "nvmlShutdown");
    s.device_count = symbol<int (*)(unsigned int*)>(s.handle, "nvmlDeviceGetCount_v2");
    s.handle_by_index =
        symbol<int (*)(unsigned int, NvmlDevice*)>(s.handle, "nvmlDeviceGetHandleByIndex_v2");
    s.device_name = symbol<int (*)(NvmlDevice, char*, unsigned int)>(s.handle,
                                                                     "nvmlDeviceGetName");
    s.utilization = symbol<int (*)(NvmlDevice, NvmlUtilization*)>(
        s.handle, "nvmlDeviceGetUtilizationRates");
    s.memory_info =
        symbol<int (*)(NvmlDevice, NvmlMemory*)>(s.handle, "nvmlDeviceGetMemoryInfo");
    s.temperature = symbol<int (*)(NvmlDevice, unsigned int, unsigned int*)>(
        s.handle, "nvmlDeviceGetTemperature");
    s.power_usage =
        symbol<int (*)(NvmlDevice, unsigned int*)>(s.handle, "nvmlDeviceGetPowerUsage");
    if (init == nullptr || s.device_count == nullptr || s.handle_by_index == nullptr) {
      return Session{};
    }
    if (init() != kNvmlSuccess) return Session{};
    s.ready = true;
    // Deliberately no shutdown/dlclose: unloading this library is what leaks
    // the vendor eventfd. The process exit reclaims both mappings and fds.
    return s;
  }();
  return loaded;
}

}  // namespace

Metric<std::vector<GpuInfo>> nvml_gpus() {
  static constexpr SourceId kSource{
      "libnvidia-ml.so (set TRIAGE_DISABLE_NVML=1 to skip the vendor library)"};
  Session& s = session();
  if (!s.ready) return Metric<std::vector<GpuInfo>>::absent(Availability::NotExposed, kSource);

  unsigned int count = 0;
  std::vector<GpuInfo> out;
  if (s.device_count(&count) == kNvmlSuccess) {
    out.reserve(count);
    for (unsigned int index = 0; index < count; ++index) {
      NvmlDevice device = nullptr;
      if (s.handle_by_index(index, &device) != kNvmlSuccess || device == nullptr) continue;
      GpuInfo info;
      info.vendor = "NVIDIA";
      info.driver = "nvml";
      if (s.device_name != nullptr) {
        std::array<char, 96> name{};
        if (s.device_name(device, name.data(), static_cast<unsigned int>(name.size())) ==
                kNvmlSuccess &&
            name[0] != '\0') {
          info.model = name.data();
          info.model_known = true;
        }
      }
      if (s.utilization != nullptr) {
        NvmlUtilization sample{};
        if (s.utilization(device, &sample) == kNvmlSuccess) {
          info.util_percent = static_cast<double>(sample.gpu);
        }
      }
      if (s.memory_info != nullptr) {
        NvmlMemory memory{};
        if (s.memory_info(device, &memory) == kNvmlSuccess) {
          info.vram_used_mb = static_cast<double>(memory.used) / (1024.0 * 1024.0);
          info.vram_total_mb = static_cast<double>(memory.total) / (1024.0 * 1024.0);
        }
      }
      if (s.temperature != nullptr) {
        unsigned int celsius = 0;
        if (s.temperature(device, kNvmlTemperatureGpu, &celsius) == kNvmlSuccess) {
          info.temp_celsius = static_cast<double>(celsius);
        }
      }
      if (s.power_usage != nullptr) {
        unsigned int milliwatts = 0;
        if (s.power_usage(device, &milliwatts) == kNvmlSuccess) {
          info.power_watts = static_cast<double>(milliwatts) / 1000.0;
        }
      }
      out.push_back(std::move(info));
    }
  }

  if (out.empty()) {
    return Metric<std::vector<GpuInfo>>::absent(Availability::NotExposed, kSource);
  }
  return Metric<std::vector<GpuInfo>>::ok(std::move(out), kSource);
}

}  // namespace vt::linux_sources

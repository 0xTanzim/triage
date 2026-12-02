#include "platform/linux/nvml.hpp"

#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <numeric>
#include <string>
#include <type_traits>
#include <unordered_map>

#include "compat/features.hpp"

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

struct NvmlPciInfo {
  std::array<char, 16> busIdLegacy;
  unsigned int domain;
  unsigned int bus;
  unsigned int device;
  unsigned int pciDeviceId;
  unsigned int pciSubSystemId;
  std::array<char, 32> busId;
};

struct NvmlProcessInfoV3 {
  unsigned int pid;
  unsigned long long usedGpuMemory;
  unsigned int gpuInstanceId;
  unsigned int computeInstanceId;
};

struct NvmlProcessInfoV1 {
  unsigned int pid;
  unsigned long long usedGpuMemory;
};

constexpr NvmlReturn kNvmlSuccess = 0;
constexpr NvmlReturn kNvmlInsufficientSize = 7;
constexpr unsigned int kNvmlTemperatureGpu = 0;
constexpr unsigned int kNvmlClockGraphics = 0;
constexpr unsigned int kNvmlClockMem = 2;

template <class T>
  requires(sizeof(T) == sizeof(void*) && std::is_trivially_copyable_v<T>)
T symbol(void* library, const char* name) {
  return std::bit_cast<T>(::dlsym(library, name));  // NOLINT(bugprone-bitwise-pointer-cast)
}

// One library load for the whole process. The vendor library maps roughly
// 20 MiB and, when unloaded and reloaded, leaks an eventfd per cycle (observed
// on driver 580.196.07). It is therefore loaded once and deliberately never
// unloaded; a host that needs the smallest possible footprint can set
// TRIAGE_DISABLE_NVML=1 and keep the DRM/procfs identity-only path.
struct CachedDevice {
  NvmlDevice handle{nullptr};
  std::string model;
  bool model_known{false};
  std::string pci_slot;
  std::optional<double> max_freq_mhz;
  std::optional<double> max_mem_freq_mhz;
  std::optional<double> power_limit_watts;
};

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
  int (*power_limit)(NvmlDevice, unsigned int*){nullptr};
  int (*enforced_power_limit)(NvmlDevice, unsigned int*){nullptr};
  int (*clock_info)(NvmlDevice, unsigned int, unsigned int*){nullptr};
  int (*max_clock_info)(NvmlDevice, unsigned int, unsigned int*){nullptr};
  int (*pstate)(NvmlDevice, unsigned int*){nullptr};
  int (*pcie_gen)(NvmlDevice, unsigned int*){nullptr};
  int (*pcie_width)(NvmlDevice, unsigned int*){nullptr};
  int (*enc_util)(NvmlDevice, unsigned int*, unsigned int*){nullptr};
  int (*dec_util)(NvmlDevice, unsigned int*, unsigned int*){nullptr};
  int (*throttle_reasons)(NvmlDevice, unsigned long long*){nullptr};
  int (*pci_info)(NvmlDevice, NvmlPciInfo*){nullptr};
  int (*gfx_procs_v3)(NvmlDevice, unsigned int*, NvmlProcessInfoV3*){nullptr};
  int (*gfx_procs_v1)(NvmlDevice, unsigned int*, NvmlProcessInfoV1*){nullptr};
  int (*comp_procs_v3)(NvmlDevice, unsigned int*, NvmlProcessInfoV3*){nullptr};
  int (*comp_procs_v1)(NvmlDevice, unsigned int*, NvmlProcessInfoV1*){nullptr};
  std::vector<CachedDevice> devices;
  bool ready{false};
};

std::string normalize_pci_bus_id(const char* raw);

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
    s.power_limit = symbol<int (*)(NvmlDevice, unsigned int*)>(
        s.handle, "nvmlDeviceGetPowerManagementLimit");
    s.enforced_power_limit = symbol<int (*)(NvmlDevice, unsigned int*)>(
        s.handle, "nvmlDeviceGetEnforcedPowerLimit");
    s.clock_info = symbol<int (*)(NvmlDevice, unsigned int, unsigned int*)>(
        s.handle, "nvmlDeviceGetClockInfo");
    s.max_clock_info = symbol<int (*)(NvmlDevice, unsigned int, unsigned int*)>(
        s.handle, "nvmlDeviceGetMaxClockInfo");
    s.pstate = symbol<int (*)(NvmlDevice, unsigned int*)>(
        s.handle, "nvmlDeviceGetPerformanceState");
    s.pcie_gen = symbol<int (*)(NvmlDevice, unsigned int*)>(
        s.handle, "nvmlDeviceGetCurrPcieLinkGeneration");
    s.pcie_width = symbol<int (*)(NvmlDevice, unsigned int*)>(
        s.handle, "nvmlDeviceGetCurrPcieLinkWidth");
    s.enc_util = symbol<int (*)(NvmlDevice, unsigned int*, unsigned int*)>(
        s.handle, "nvmlDeviceGetEncoderUtilization");
    s.dec_util = symbol<int (*)(NvmlDevice, unsigned int*, unsigned int*)>(
        s.handle, "nvmlDeviceGetDecoderUtilization");
    s.throttle_reasons = symbol<int (*)(NvmlDevice, unsigned long long*)>(
        s.handle, "nvmlDeviceGetCurrentClocksThrottleReasons");
    s.pci_info = symbol<int (*)(NvmlDevice, NvmlPciInfo*)>(
        s.handle, "nvmlDeviceGetPciInfo_v3");
    s.gfx_procs_v3 = symbol<int (*)(NvmlDevice, unsigned int*, NvmlProcessInfoV3*)>(
        s.handle, "nvmlDeviceGetGraphicsRunningProcesses_v3");
    if (s.gfx_procs_v3 == nullptr) {
      s.gfx_procs_v3 = symbol<int (*)(NvmlDevice, unsigned int*, NvmlProcessInfoV3*)>(
          s.handle, "nvmlDeviceGetGraphicsRunningProcesses_v2");
    }
    s.gfx_procs_v1 = symbol<int (*)(NvmlDevice, unsigned int*, NvmlProcessInfoV1*)>(
        s.handle, "nvmlDeviceGetGraphicsRunningProcesses");
    s.comp_procs_v3 = symbol<int (*)(NvmlDevice, unsigned int*, NvmlProcessInfoV3*)>(
        s.handle, "nvmlDeviceGetComputeRunningProcesses_v3");
    if (s.comp_procs_v3 == nullptr) {
      s.comp_procs_v3 = symbol<int (*)(NvmlDevice, unsigned int*, NvmlProcessInfoV3*)>(
          s.handle, "nvmlDeviceGetComputeRunningProcesses_v2");
    }
    s.comp_procs_v1 = symbol<int (*)(NvmlDevice, unsigned int*, NvmlProcessInfoV1*)>(
        s.handle, "nvmlDeviceGetComputeRunningProcesses");
    if (init == nullptr || s.device_count == nullptr || s.handle_by_index == nullptr) {
      ::dlclose(s.handle);
      return Session{};
    }
    if (init() != kNvmlSuccess) {
      ::dlclose(s.handle);
      return Session{};
    }
    s.ready = true;
    unsigned int count = 0;
    if (s.device_count(&count) == kNvmlSuccess) {
      s.devices.reserve(count);
      for (unsigned int index = 0; index < count; ++index) {
        NvmlDevice dev = nullptr;
        if (s.handle_by_index(index, &dev) != kNvmlSuccess || dev == nullptr) continue;
        CachedDevice cd;
        cd.handle = dev;
        if (s.device_name != nullptr) {
          std::array<char, 96> name{};
          if (s.device_name(dev, name.data(), static_cast<unsigned int>(name.size())) ==
                  kNvmlSuccess &&
              name[0] != '\0') {
            cd.model = name.data();
            cd.model_known = true;
          }
        }
        if (s.pci_info != nullptr) {
          NvmlPciInfo pci{};
          if (s.pci_info(dev, &pci) == kNvmlSuccess) {
            cd.pci_slot = normalize_pci_bus_id(pci.busId.data());
          }
        }
        if (s.max_clock_info != nullptr) {
          unsigned int mhz = 0;
          if (s.max_clock_info(dev, kNvmlClockGraphics, &mhz) == kNvmlSuccess && mhz > 0) {
            cd.max_freq_mhz = static_cast<double>(mhz);
          }
          if (s.max_clock_info(dev, kNvmlClockMem, &mhz) == kNvmlSuccess && mhz > 0) {
            cd.max_mem_freq_mhz = static_cast<double>(mhz);
          }
        }
        unsigned int limit_mw = 0;
        if ((s.power_limit != nullptr && s.power_limit(dev, &limit_mw) == kNvmlSuccess) ||
            (s.enforced_power_limit != nullptr &&
             s.enforced_power_limit(dev, &limit_mw) == kNvmlSuccess)) {
          if (limit_mw > 0) cd.power_limit_watts = static_cast<double>(limit_mw) / 1000.0;
        }
        s.devices.push_back(std::move(cd));
      }
    }
    // Deliberately no shutdown/dlclose: unloading this library is what leaks
    // the vendor eventfd. The process exit reclaims both mappings and fds.
    return s;
  }();
  return loaded;
}

std::string normalize_pci_bus_id(const char* raw) {
  std::string out(raw);
  // NVML emits "00000000:01:00.0" (8 hex domain digits) while sysfs uses "0000:01:00.0".
  if (out.size() >= 16 && out.rfind("0000", 0) == 0 && out[8] == ':') {
    out.erase(0, 4);
  }
  for (char& c : out) {
    if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

std::string format_throttle_reasons(unsigned long long mask) {
  if (mask == 0) return "none";
  if (mask == 0x1ULL) return "Idle";
  std::string out;
  const auto add = [&out](const char* label) {
    if (!out.empty()) out += ",";
    out += label;
  };
  if (mask & 0x4ULL) add("PowerCap");
  if (mask & 0x8ULL) add("HwThermal");
  if (mask & 0x20ULL) add("SwThermal");
  if (mask & 0x40ULL) add("HwSlowdown");
  if (mask & 0x80ULL) add("SyncBoost");
  if (out.empty()) return "Active";
  return out;
}

}  // namespace

Metric<std::vector<GpuInfo>> nvml_gpus(bool detailed) {
  static constexpr SourceId kSource{
      "libnvidia-ml.so (set TRIAGE_DISABLE_NVML=1 to skip the vendor library)"};
  Session& s = session();
  if (!s.ready) return Metric<std::vector<GpuInfo>>::absent(Availability::NotExposed, kSource);

  std::vector<GpuInfo> out;
  out.reserve(s.devices.size());
  for (const auto& cd : s.devices) {
    NvmlDevice device = cd.handle;
    GpuInfo info;
    info.vendor = "NVIDIA";
    info.driver = "nvml";
    info.model = cd.model;
    info.model_known = cd.model_known;
    info.pci_slot = cd.pci_slot;
    info.max_freq_mhz = cd.max_freq_mhz;
    info.max_mem_freq_mhz = cd.max_mem_freq_mhz;
    info.power_limit_watts = cd.power_limit_watts;
    if (s.utilization != nullptr) {
      NvmlUtilization sample{};
      if (s.utilization(device, &sample) == kNvmlSuccess) {
        info.util_percent = static_cast<double>(sample.gpu);
        info.mem_util_percent = static_cast<double>(sample.memory);
      }
    }
    if (detailed && s.enc_util != nullptr) {
      unsigned int util = 0;
      unsigned int period = 0;
      if (s.enc_util(device, &util, &period) == kNvmlSuccess) {
        info.enc_util_percent = static_cast<double>(util);
      }
    }
    if (detailed && s.dec_util != nullptr) {
      unsigned int util = 0;
      unsigned int period = 0;
      if (s.dec_util(device, &util, &period) == kNvmlSuccess) {
        info.dec_util_percent = static_cast<double>(util);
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
    if (detailed && s.clock_info != nullptr) {
      unsigned int mhz = 0;
      if (s.clock_info(device, kNvmlClockGraphics, &mhz) == kNvmlSuccess) {
        info.freq_mhz = static_cast<double>(mhz);
      }
      if (s.clock_info(device, kNvmlClockMem, &mhz) == kNvmlSuccess) {
        info.mem_freq_mhz = static_cast<double>(mhz);
      }
    }
    if (detailed && s.pstate != nullptr) {
      unsigned int state = 0;
      if (s.pstate(device, &state) == kNvmlSuccess && state <= 15) {
        info.pstate = static_cast<int>(state);
      }
    }
    if (detailed && s.pcie_gen != nullptr && s.pcie_width != nullptr) {
      unsigned int gen = 0;
      unsigned int width = 0;
      if (s.pcie_gen(device, &gen) == kNvmlSuccess &&
          s.pcie_width(device, &width) == kNvmlSuccess) {
        info.pcie_gen = static_cast<int>(gen);
        info.pcie_width = static_cast<int>(width);
      }
    }
    if (detailed && s.throttle_reasons != nullptr) {
      unsigned long long mask = 0;
      if (s.throttle_reasons(device, &mask) == kNvmlSuccess) {
        info.throttle_reason = format_throttle_reasons(mask);
      }
    }
    out.push_back(std::move(info));
  }

  if (out.empty()) {
    return Metric<std::vector<GpuInfo>>::absent(Availability::NotExposed, kSource);
  }
  return Metric<std::vector<GpuInfo>>::ok(std::move(out), kSource);
}

Metric<std::vector<GpuProcessSample>> nvml_gpu_processes() {
  static constexpr SourceId kSource{"libnvidia-ml.so"};
  Session& s = session();
  if (!s.ready) {
    return Metric<std::vector<GpuProcessSample>>::absent(Availability::NotExposed, kSource);
  }
  unsigned int count = 0;
  std::vector<GpuProcessSample> out;
  if (s.device_count(&count) != kNvmlSuccess) {
    return Metric<std::vector<GpuProcessSample>>::absent(Availability::TransientFailure, kSource);
  }
  for (unsigned int index = 0; index < count; ++index) {
    NvmlDevice device = nullptr;
    if (s.handle_by_index(index, &device) != kNvmlSuccess || device == nullptr) continue;
    std::string gpu_name = "NVIDIA";
    if (s.device_name != nullptr) {
      std::array<char, 96> name{};
      if (s.device_name(device, name.data(), static_cast<unsigned int>(name.size())) ==
              kNvmlSuccess &&
          name[0] != '\0') {
        gpu_name = name.data();
      }
    }
    std::string pci_slot;
    if (s.pci_info != nullptr) {
      NvmlPciInfo pci{};
      if (s.pci_info(device, &pci) == kNvmlSuccess) {
        pci_slot = normalize_pci_bus_id(pci.busId.data());
      }
    }

    std::unordered_map<int, std::size_t> by_pid;
    const auto collect_kind = [&](auto fn_v3, auto fn_v1, const char* kind_label) {
      auto merge = [&](unsigned int pid_raw, unsigned long long mem) {
        const int pid = static_cast<int>(pid_raw);
        if (pid <= 0) return;
        const auto it = by_pid.find(pid);
        if (it == by_pid.end()) {
          GpuProcessSample sample;
          sample.pid = Pid{pid};
          sample.gpu_name = gpu_name;
          sample.pci_slot = pci_slot;
          sample.type = kind_label;
          if (mem > 0 && mem != ~0ULL) sample.vram_bytes = static_cast<std::uint64_t>(mem);
          by_pid.emplace(pid, out.size());
          out.push_back(std::move(sample));
        } else {
          auto& existing = out[it->second];
          if (existing.type != kind_label && existing.type != "Gfx+Comp") {
            existing.type = "Gfx+Comp";
          }
          if (mem > 0 && mem != ~0ULL) {
            const auto prev = existing.vram_bytes.value_or(0);
            const auto add = static_cast<std::uint64_t>(mem);
            existing.vram_bytes =
                prev > std::numeric_limits<std::uint64_t>::max() - add
                    ? std::numeric_limits<std::uint64_t>::max()
                    : prev + add;
          }
        }
      };
      if (fn_v3 != nullptr) {
        unsigned int n = 32;
        std::vector<NvmlProcessInfoV3> buf(n);
        NvmlReturn rc = fn_v3(device, &n, buf.data());
        if (rc == kNvmlInsufficientSize && n > 0) {
          buf.resize(std::min<unsigned int>(n, 256));
          n = static_cast<unsigned int>(buf.size());
          rc = fn_v3(device, &n, buf.data());
        }
        if (rc == kNvmlSuccess) {
          for (unsigned int i = 0; i < std::min(n, static_cast<unsigned int>(buf.size())); ++i) {
            merge(buf[i].pid, buf[i].usedGpuMemory);
          }
        }
      } else if (fn_v1 != nullptr) {
        unsigned int n = 32;
        std::vector<NvmlProcessInfoV1> buf(n);
        NvmlReturn rc = fn_v1(device, &n, buf.data());
        if (rc == kNvmlInsufficientSize && n > 0) {
          buf.resize(std::min<unsigned int>(n, 256));
          n = static_cast<unsigned int>(buf.size());
          rc = fn_v1(device, &n, buf.data());
        }
        if (rc == kNvmlSuccess) {
          for (unsigned int i = 0; i < std::min(n, static_cast<unsigned int>(buf.size())); ++i) {
            merge(buf[i].pid, buf[i].usedGpuMemory);
          }
        }
      }
    };
    collect_kind(s.gfx_procs_v3, s.gfx_procs_v1, "Gfx");
    collect_kind(s.comp_procs_v3, s.comp_procs_v1, "Comp");
  }
  return Metric<std::vector<GpuProcessSample>>::ok(std::move(out), kSource);
}

}  // namespace vt::linux_sources

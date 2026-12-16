#include "sampling/footprint.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "sampling/snapshot.hpp"

namespace vt {
namespace {

constexpr std::size_t kSsoCapacity = 15;

std::size_t string_heap(const std::string& value) noexcept {
  return value.capacity() > kSsoCapacity ? value.capacity() + 1 : 0;
}

template <class T>
std::size_t array_bytes(const std::vector<T>& items) noexcept {
  return items.capacity() * sizeof(T);
}

template <class T, class PerItem>
std::size_t array_bytes(const std::vector<T>& items, PerItem&& per_item) noexcept {
  std::size_t total = array_bytes(items);
  for (const auto& item : items) total += per_item(item);
  return total;
}

template <class T, class PerItem>
std::size_t metric_bytes(const Metric<std::vector<T>>& metric, PerItem&& per_item) noexcept {
  if (!metric.available()) return 0;
  return array_bytes(*metric, per_item);
}

template <class T, class PerItem>
std::size_t metric_bytes(const Metric<std::shared_ptr<const std::vector<T>>>& metric,
                         PerItem&& per_item) noexcept {
  if (!metric.available() || !*metric) return 0;
  const std::shared_ptr<const std::vector<T>>& table = *metric;
  thread_local std::shared_ptr<const std::vector<T>> cached_table;
  thread_local std::size_t cached_bytes = 0;
  if (cached_table.get() == table.get()) return cached_bytes;
  cached_bytes = array_bytes(*table, per_item);
  cached_table = table;
  return cached_bytes;
}

std::size_t process_bytes(const ProcessSample& process) noexcept {
  std::size_t total = 0;
  total += string_heap(process.name);
  total += string_heap(process.user);
  total += string_heap(process.stop_command);
  total += array_bytes(process.ports, [](const std::string& tag) { return string_heap(tag); });
  return total;
}

std::size_t port_bytes(const PortSample& port) noexcept {
  std::size_t total = 0;
  for (const std::string* value : {&port.process, &port.user, &port.container,
                                   &port.bind_address, &port.app, &port.cwd, &port.cmdline,
                                   &port.parent, &port.service, &port.stop_command}) {
    total += string_heap(*value);
  }
  return total;
}

std::size_t connection_bytes(const ConnectionSample& connection) noexcept {
  return string_heap(connection.remote_ip) +
         string_heap(connection.process) + string_heap(connection.app) +
         string_heap(connection.user);
}

std::size_t device_bytes(const DeviceSample& device) noexcept {
  return string_heap(device.name) + string_heap(device.model) +
         string_heap(device.type) + string_heap(device.parent) + string_heap(device.smart);
}

std::size_t gpu_bytes(const GpuInfo& gpu) noexcept {
  return string_heap(gpu.vendor) + string_heap(gpu.device_id) +
         string_heap(gpu.driver) + string_heap(gpu.model) + string_heap(gpu.pci_slot) +
         string_heap(gpu.power_state) + string_heap(gpu.memory_label);
}

std::size_t gpu_process_bytes(const GpuProcessSample& process) noexcept {
  return string_heap(process.name) + string_heap(process.gpu_name) +
         string_heap(process.pci_slot) + string_heap(process.type);
}

std::size_t temp_bytes(const TempReading& temp) noexcept {
  return string_heap(temp.label) + string_heap(temp.category) +
         string_heap(temp.key) + string_heap(temp.raw_name);
}

std::size_t fan_bytes(const FanReading& fan) noexcept {
  return string_heap(fan.label) + string_heap(fan.category);
}

std::size_t sensor_bytes(const SensorSet& sensors) noexcept {
  std::size_t total = sizeof(SensorSet);
  total += array_bytes(sensors.temps, temp_bytes);
  total += array_bytes(sensors.fans, fan_bytes);
  total += array_bytes(sensors.power_rails,
                       [](const PowerRailReading& rail) {
                         return string_heap(rail.name);
                       });
  if (sensors.battery.has_value()) {
    total += string_heap(sensors.battery->name) +
             string_heap(sensors.battery->model) + string_heap(sensors.battery->state);
  }
  if (sensors.cpu_policy.has_value()) {
    total += string_heap(sensors.cpu_policy->governor) +
             string_heap(sensors.cpu_policy->epp);
  }
  return total;
}

}

std::size_t footprint_bytes(const Snapshot& snapshot) noexcept {
  std::size_t total = sizeof(Snapshot);
  if (snapshot.processes.available() && *snapshot.processes) {
    const ProcessSummary& summary = **snapshot.processes;
    total += sizeof(ProcessSummary) + array_bytes(summary.all, process_bytes);
  }
  total += metric_bytes(snapshot.disks, [](const DiskSample&) { return std::size_t{0}; });
  total += metric_bytes(snapshot.devices, device_bytes);
  total += metric_bytes(snapshot.net, [](const NetSample&) { return std::size_t{0}; });
  total += metric_bytes(snapshot.ports, port_bytes);
  total += metric_bytes(snapshot.connections, connection_bytes);
  total += metric_bytes(snapshot.gpus, gpu_bytes);
  total += metric_bytes(snapshot.gpu_processes, gpu_process_bytes);
  if (snapshot.sensors.available()) total += sensor_bytes(*snapshot.sensors);
  total += array_bytes(snapshot.dns_servers,
                       [](const std::string& server) { return string_heap(server); });
  total += array_bytes(snapshot.failing,
                       [](const FailingSection& section) {
                         return string_heap(section.name);
                       });
  return total;
}

}

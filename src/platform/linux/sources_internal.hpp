#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "domain/metric.hpp"
#include "domain/records.hpp"
#include "domain/result.hpp"
#include "domain/samples.hpp"

namespace vt::linux_sources::detail {

template <class T>
Metric<T> metric_from(Result<T> r, SourceId id) {
  if (r.has_value()) return Metric<T>::ok(std::move(*r), id);
  const SourceId src = r.error().source.path.empty() ? id : r.error().source;
  return Metric<T>::absent(r.error().why, src);
}

std::string join_path(std::string_view a, std::string_view b);
std::vector<std::string> list_dir(std::string_view path);
bool exists(std::string_view path);
std::optional<std::string> read_text(std::string_view path);
std::optional<std::uint64_t> read_u64(std::string_view path);
std::string read_trimmed(std::string_view path);
std::string pci_device_name(std::string_view vendor_id, std::string_view device_id);
std::string vendor_name(std::string_view id);
std::string sensor_category(std::string_view chip, std::string_view label);
BatteryReading read_battery(std::string_view base, std::string_view name);
Metric<std::vector<TcpSocket>> read_socket_table();
Metric<SocketSummary> read_socket_table_summary(bool include_active);

}  // namespace vt::linux_sources::detail

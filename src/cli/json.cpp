#include "cli/json.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>

#include "cli/options.hpp"
#include "domain/format.hpp"
#include "domain/text.hpp"

namespace vt {
namespace {

class Json {
 public:
  std::string out;

  void key(std::string_view k) {
    before();
    out.push_back('"');
    out.append(json_escape(k));
    out.append("\":");
    expect_value_ = true;
  }

  void begin_object() {
    before();
    out.push_back('{');
    has_element_.push_back(false);
  }
  void end_object() {
    out.push_back('}');
    has_element_.pop_back();
  }
  void begin_array() {
    before();
    out.push_back('[');
    has_element_.push_back(false);
  }
  void end_array() {
    out.push_back(']');
    has_element_.pop_back();
  }

  void str(std::string_view v) {
    before();
    out.push_back('"');
    out.append(json_escape(v));
    out.push_back('"');
  }
  void number(std::uint64_t v) {
    before();
    char buffer[32]{};
    const auto result = std::to_chars(buffer, buffer + sizeof buffer, v);
    out.append(buffer, result.ptr);
  }
  void number(std::int64_t v) {
    before();
    char buffer[32]{};
    const auto result = std::to_chars(buffer, buffer + sizeof buffer, v);
    out.append(buffer, result.ptr);
  }
  void number(double v) {
    before();
    if (!std::isfinite(v)) {
      out.append("null");
      return;
    }
    out.append(std::format("{:.2f}", v));
  }
  void boolean(bool v) {
    before();
    out.append(v ? "true" : "false");
  }
  void null() {
    before();
    out.append("null");
  }

 private:
  void before() {
    if (expect_value_) {
      expect_value_ = false;
      return;
    }
    if (!has_element_.empty()) {
      if (has_element_.back()) out.push_back(',');
      has_element_.back() = true;
    }
  }

  std::vector<bool> has_element_;
  bool expect_value_{false};
};

template <class T, class F>
void write_metric(Json& j, std::string_view name, const Metric<T>& metric, F&& write_value) {
  j.key(name);
  j.begin_object();
  j.key("available");
  j.boolean(metric.available());
  if (metric.available()) {
    j.key("value");
    write_value(j, *metric);
  } else {
    j.key("reason");
    j.str(to_string(metric.why()));
    j.key("source");
    j.str(metric.source().path.empty() ? "unknown" : metric.source().path);
  }
  j.end_object();
}

void write_optional_number(Json& j, const std::optional<double>& v) {
  if (v.has_value()) j.number(*v);
  else j.null();
}

bool wanted(const std::vector<std::string>& sections, std::string_view name) {
  if (sections.empty()) return true;
  return std::find(sections.begin(), sections.end(), name) != sections.end();
}

void write_system(Json& j, const SystemInfo& s) {
  j.key("hostname"); j.str(s.hostname);
  j.key("os"); j.str(s.os_name);
  j.key("os_version"); j.str(s.os_version);
  j.key("kernel"); j.str(s.kernel);
  j.key("arch"); j.str(s.arch);
  j.key("uptime_seconds");
  if (s.uptime_seconds.has_value()) j.number(*s.uptime_seconds); else j.null();
  j.key("boot_time");
  if (s.boot_time.has_value()) j.str(format_iso8601(*s.boot_time)); else j.null();
}

void write_cpu(Json& j, const CpuSample& c) {
  j.key("model"); j.str(c.model);
  // Null, not zero, when the platform does not expose physical topology.
  j.key("physical_cores");
  if (c.physical_cores.has_value()) {
    j.number(static_cast<std::uint64_t>(*c.physical_cores));
  } else {
    j.null();
  }
  j.key("logical_cores"); j.number(static_cast<std::uint64_t>(c.logical_cores));
  j.key("total_percent"); write_optional_number(j, c.total_percent);
  j.key("per_core_percent"); j.begin_array();
  for (const auto& core : c.cores) write_optional_number(j, core.percent);
  j.end_array();
  j.key("core_indices"); j.begin_array();
  for (const auto& core : c.cores) j.number(static_cast<std::int64_t>(core.index));
  j.end_array();
  j.key("per_core_mhz"); j.begin_array();
  for (const auto& core : c.cores) write_optional_number(j, core.mhz);
  j.end_array();
  j.key("frequency");
  j.begin_object();
  j.key("available"); j.boolean(c.frequency_source != FrequencySource::None);
  j.key("reason");
  if (c.frequency_source == FrequencySource::None) {
    j.str(to_string(c.frequency_why.value_or(Availability::NotExposed)));
  } else {
    j.null();
  }
  j.key("source");
  switch (c.frequency_source) {
    case FrequencySource::Sysfs: j.str("cpufreq"); break;
    case FrequencySource::CpuInfo: j.str("cpuinfo"); break;
    case FrequencySource::None: j.null(); break;
  }
  j.key("average_mhz"); write_optional_number(j, c.total_mhz);
  j.end_object();
  j.key("topology");
  j.begin_object();
  j.key("sockets");
  if (c.sockets.has_value()) j.number(static_cast<std::uint64_t>(*c.sockets));
  else j.null();
  j.key("numa_nodes");
  if (c.numa_nodes.has_value()) j.number(static_cast<std::uint64_t>(*c.numa_nodes));
  else j.null();
  j.key("cpuset_known"); j.boolean(c.cpuset_known);
  j.key("cpuset"); j.begin_array();
  if (c.cpuset_known) {
    for (const auto& core : c.cores) {
      if (core.in_cpuset) j.number(static_cast<std::int64_t>(core.index));
    }
  }
  j.end_array();
  j.end_object();
  j.key("load_1"); write_optional_number(j, c.load1);
  j.key("load_5"); write_optional_number(j, c.load5);
  j.key("load_15"); write_optional_number(j, c.load15);
  j.key("context_switches_per_sec"); write_optional_number(j, c.context_switches_per_sec);
  j.key("procs_running"); j.number(c.procs_running);
}

void write_memory(Json& j, const MemSample& m) {
  j.key("total_bytes"); j.number(m.total.v);
  j.key("used_bytes"); j.number(m.used.v);
  j.key("available_bytes"); j.number(m.available.v);
  j.key("cached_bytes"); j.number(m.cached.v);
  j.key("buffers_bytes"); j.number(m.buffers.v);
  j.key("swap_total_bytes"); j.number(m.swap_total.v);
  j.key("swap_used_bytes"); j.number(m.swap_used.v);
  j.key("used_percent"); j.number(m.used_percent);
}

void write_disks(Json& j, const std::vector<DiskSample>& disks) {
  j.begin_array();
  for (const auto& d : disks) {
    j.begin_object();
    j.key("mount_point"); j.str(d.mount_point);
    j.key("device"); j.str(d.device);
    j.key("fstype"); j.str(d.fstype);
    j.key("total_bytes"); j.number(d.total.v);
    j.key("used_bytes"); j.number(d.used.v);
    j.key("available_bytes"); j.number(d.available.v);
    j.key("use_percent"); j.number(d.use_percent);
    j.key("read_only"); j.boolean(d.read_only);
    j.key("read_bps"); write_optional_number(j, d.read_bps);
    j.key("write_bps"); write_optional_number(j, d.write_bps);
    j.end_object();
  }
  j.end_array();
}

void write_network(Json& j, const std::vector<NetSample>& net) {
  j.begin_array();
  for (const auto& n : net) {
    j.begin_object();
    j.key("name"); j.str(n.name);
    j.key("state"); j.str(n.state);
    j.key("ipv4"); j.str(n.ipv4);
    j.key("ipv6"); j.str(n.ipv6);
    j.key("mac"); j.str(n.mac);
    j.key("rx_bps"); write_optional_number(j, n.rx_bps);
    j.key("tx_bps"); write_optional_number(j, n.tx_bps);
    j.key("rx_errs"); j.number(n.rx_errs);
    j.key("tx_errs"); j.number(n.tx_errs);
    j.end_object();
  }
  j.end_array();
}

void write_process_list(Json& j, const std::vector<ProcessSample>& list) {
  j.begin_array();
  for (const auto& p : list) {
    j.begin_object();
    j.key("pid"); j.number(static_cast<std::int64_t>(p.pid.v));
    j.key("name"); j.str(sanitize_for_display(p.name));
    j.key("user"); j.str(p.user);
    j.key("state"); j.str(p.state);
    j.key("cpu_percent"); write_optional_number(j, p.cpu_percent);
    j.key("rss_bytes"); j.number(p.rss.v);
    j.key("threads"); j.number(p.threads);
    j.end_object();
  }
  j.end_array();
}

void write_processes(Json& j, const ProcessSummary& p) {
  j.key("total"); j.number(p.total);
  j.key("running"); j.number(p.running);
  j.key("sleeping"); j.number(p.sleeping);
  j.key("zombie"); j.number(p.zombie);
  j.key("stopped"); j.number(p.stopped);
  j.key("dropped"); j.number(p.dropped);
  j.key("top_cpu"); write_process_list(j, p.top_cpu);
  j.key("top_mem"); write_process_list(j, p.top_mem);
}

void write_gpus(Json& j, const std::vector<GpuInfo>& gpus) {
  j.begin_array();
  for (const auto& g : gpus) {
    j.begin_object();
    j.key("vendor"); j.str(g.vendor);
    j.key("device_id"); j.str(g.device_id);
    j.key("driver"); j.str(g.driver);
    j.key("model");
    if (g.model_known) j.str(g.model); else j.null();
    j.end_object();
  }
  j.end_array();
}

void write_sensors(Json& j, const SensorSet& s) {
  j.key("temperatures"); j.begin_array();
  for (const auto& t : s.temps) {
    j.begin_object();
    j.key("label"); j.str(t.label);
    j.key("celsius"); j.number(t.celsius);
    j.end_object();
  }
  j.end_array();
  j.key("fans"); j.begin_array();
  for (const auto& f : s.fans) {
    j.begin_object();
    j.key("label"); j.str(f.label);
    j.key("rpm"); j.number(f.rpm);
    j.end_object();
  }
  j.end_array();
  j.key("battery");
  if (!s.battery.has_value()) {
    j.null();
  } else {
    j.begin_object();
    j.key("name"); j.str(s.battery->name);
    j.key("percent");
    if (s.battery->percent.has_value()) j.number(static_cast<std::int64_t>(*s.battery->percent));
    else j.null();
    j.key("state"); j.str(s.battery->state);
    j.key("seconds_left");
    if (s.battery->seconds_left.has_value())
      j.number(static_cast<std::uint64_t>(*s.battery->seconds_left));
    else
      j.null();
    j.end_object();
  }
}

void write_environment(Json& j, const EnvironmentInfo& e) {
  j.key("container"); j.boolean(e.container);
  j.key("wsl"); j.boolean(e.wsl);
  j.key("virtual_machine"); j.boolean(e.virtual_machine);
  j.key("detail"); j.str(e.detail);
  j.key("cgroup_memory_limit");
  if (e.cgroup_memory_limit.has_value()) j.number(*e.cgroup_memory_limit); else j.null();
  j.key("cgroup_cpu_limit");
  if (e.cgroup_cpu_limit.has_value()) j.number(*e.cgroup_cpu_limit); else j.null();
}

}  // namespace

std::string json_escape(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 8);
  std::size_t i = 0;
  while (i < text.size()) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    switch (c) {
      case '"': out.append("\\\""); ++i; continue;
      case '\\': out.append("\\\\"); ++i; continue;
      case '\b': out.append("\\b"); ++i; continue;
      case '\f': out.append("\\f"); ++i; continue;
      case '\n': out.append("\\n"); ++i; continue;
      case '\r': out.append("\\r"); ++i; continue;
      case '\t': out.append("\\t"); ++i; continue;
      default: break;
    }
    if (c < 0x20) {
      out.append(std::format("\\u{:04x}", static_cast<unsigned>(c)));
      ++i;
      continue;
    }
    const Utf8Unit unit = decode_at(text, i);
    if (!unit.valid) {
      out.append("\uFFFD");
      ++i;
      continue;
    }
    out.append(text.substr(i, unit.bytes));
    i += unit.bytes;
  }
  return out;
}

std::string snapshot_to_json(const Snapshot& s, const std::vector<std::string>& sections) {
  Json j;
  j.begin_object();
  j.key("schema_version");
  j.number(std::uint64_t{1});
  j.key("sampled_at");
  j.str(format_iso8601(s.wall));
  j.key("window_ms");
  j.number(static_cast<std::uint64_t>(s.window.count()));

  if (wanted(sections, kSectionSystem)) {
    write_metric(j, kSectionSystem, s.system,
                 [](Json& out, const SystemInfo& v) {
                   out.begin_object();
                   write_system(out, v);
                   out.end_object();
                 });
  }
  if (wanted(sections, kSectionCpu)) {
    write_metric(j, kSectionCpu, s.cpu, [](Json& out, const CpuSample& v) {
      out.begin_object();
      write_cpu(out, v);
      out.end_object();
    });
  }
  if (wanted(sections, kSectionMemory)) {
    write_metric(j, kSectionMemory, s.mem, [](Json& out, const MemSample& v) {
      out.begin_object();
      write_memory(out, v);
      out.end_object();
    });
  }
  if (wanted(sections, kSectionDisks)) {
    write_metric(j, kSectionDisks, s.disks, [](Json& out, const std::vector<DiskSample>& v) {
      write_disks(out, v);
    });
  }
  if (wanted(sections, kSectionNetwork)) {
    write_metric(j, kSectionNetwork, s.net, [](Json& out, const std::vector<NetSample>& v) {
      write_network(out, v);
    });
  }
  if (wanted(sections, kSectionProcesses)) {
    write_metric(j, kSectionProcesses, s.processes, [](Json& out, const ProcessSummary& v) {
      out.begin_object();
      write_processes(out, v);
      out.end_object();
    });
  }
  if (wanted(sections, kSectionGpu)) {
    write_metric(j, kSectionGpu, s.gpus,
                 [](Json& out, const std::vector<GpuInfo>& v) {
                   write_gpus(out, v);
                 });
  }
  if (wanted(sections, kSectionSensors)) {
    write_metric(j, kSectionSensors, s.sensors,
                 [](Json& out, const SensorSet& v) {
                   out.begin_object();
                   write_sensors(out, v);
                   out.end_object();
                 });
  }
  if (wanted(sections, kSectionEnvironment)) {
    write_metric(j, kSectionEnvironment, s.environment,
                 [](Json& out, const EnvironmentInfo& v) {
                   out.begin_object();
                   write_environment(out, v);
                   out.end_object();
                 });
  }
  j.end_object();
  return std::move(j.out);
}

}  // namespace vt

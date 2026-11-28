#include <string>

#include "cli/info.hpp"
#include "fake_snapshot.hpp"
#include "harness.hpp"

using namespace vt;

namespace {
Capabilities plain_caps() {
  Capabilities caps;
  caps.is_tty = false;
  caps.color = ColorDepth::None;
  caps.utf8 = true;
  return caps;
}
}  // namespace

VT_TEST(info_human_contains_every_available_section) {
  InfoRenderOptions options;
  const std::string text = render_info(fake_snapshot(), options, plain_caps());
  VT_CHECK(text.find("testhost") != std::string::npos);
  VT_CHECK(text.find("TestCPU") != std::string::npos);
  VT_CHECK(text.find("4.0 GiB / 16.0 GiB") != std::string::npos);
  VT_CHECK(text.find("eth0") != std::string::npos);
  VT_CHECK(text.find("100 total") != std::string::npos);
  VT_CHECK(text.find("bare metal") != std::string::npos);
}

VT_TEST(info_sanitises_untrusted_system_names) {
  Snapshot snapshot = fake_snapshot();
  auto disks = *snapshot.disks;
  disks[0].mount_point = "/mnt\x1b[2Jcleared";
  snapshot.disks = Metric<std::vector<DiskSample>>::ok(std::move(disks), SourceId{"test"});
  auto ifaces = *snapshot.net;
  ifaces[0].name = "eth\x1b[31m0";
  snapshot.net = Metric<std::vector<NetSample>>::ok(std::move(ifaces), SourceId{"test"});
  linux_sources::SensorSet sensors;
  sensors.temps.push_back({"pkg\x1b[0m", 40.0});
  snapshot.sensors =
      Metric<linux_sources::SensorSet>::ok(std::move(sensors), SourceId{"/sys/class/hwmon"});

  InfoRenderOptions options;
  options.no_color = true;
  const auto text = render_info(snapshot, options, plain_caps());
  VT_CHECK(text.find('\x1b') == std::string::npos);
}

VT_TEST(info_unavailable_sections_render_dash_not_zero) {
  InfoRenderOptions options;
  options.plain = true;
  const std::string text = render_info(fake_snapshot(), options, plain_caps());
  VT_CHECK(text.find("gpu        -") != std::string::npos);
  VT_CHECK(text.find("sensors    -") != std::string::npos);
}

VT_TEST(info_explain_names_reason_and_source) {
  InfoRenderOptions options;
  options.plain = true;
  options.explain = true;
  const std::string text = render_info(fake_snapshot(), options, plain_caps());
  VT_CHECK(text.find("[not exposed: /sys/class/hwmon]") != std::string::npos);
  VT_CHECK(text.find("[not exposed: /sys/class/drm]") != std::string::npos);
}

VT_TEST(info_plain_contains_no_escape_bytes) {
  InfoRenderOptions options;
  options.plain = true;
  const std::string text = render_info(fake_snapshot(), options, plain_caps());
  VT_CHECK(text.find('\x1b') == std::string::npos);
}

VT_TEST(info_section_filter_limits_output) {
  InfoRenderOptions options;
  options.sections = {"cpu"};
  const std::string text = render_info(fake_snapshot(), options, plain_caps());
  VT_CHECK(text.find("TestCPU") != std::string::npos);
  VT_CHECK(text.find("memory") == std::string::npos);
  VT_CHECK(text.find("eth0") == std::string::npos);
}

VT_TEST(info_process_names_are_sanitised) {
  Snapshot s = fake_snapshot();
  ProcessSummary procs = *s.processes;
  procs.top_cpu[0].name = "evil\x1b[31m";
  s.processes = Metric<ProcessSummary>::ok(std::move(procs), SourceId{"test"});
  InfoRenderOptions options;
  options.plain = true;
  const std::string text = render_info(s, options, plain_caps());
  VT_CHECK(text.find('\x1b') == std::string::npos);
  VT_CHECK(text.find("evil?[31m") != std::string::npos);
}

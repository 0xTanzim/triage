// The JSON contract: the document the tool prints must be parseable by a
// strict parser, for every combination of present and absent sections and for
// hostile strings. A tiny validator lives here so the check needs no
// third-party library.
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "cli/json.hpp"
#include "cli/options.hpp"
#include "fake_snapshot.hpp"
#include "harness.hpp"

using namespace vt;

namespace {

class JsonParser {
 public:
  explicit JsonParser(std::string_view text) : text_(text) {}

  bool document() {
    skip_ws();
    if (!value()) return false;
    skip_ws();
    return pos_ == text_.size();
  }

  [[nodiscard]] std::size_t position() const { return pos_; }

 private:
  void skip_ws() {
    while (pos_ < text_.size() &&
           (text_[pos_] == ' ' || text_[pos_] == '\n' || text_[pos_] == '\r' ||
            text_[pos_] == '\t')) {
      ++pos_;
    }
  }

  bool literal(std::string_view word) {
    if (text_.substr(pos_, word.size()) != word) return false;
    pos_ += word.size();
    return true;
  }

  bool value() {
    if (pos_ >= text_.size()) return false;
    switch (text_[pos_]) {
      case '{': return object();
      case '[': return array();
      case '"': return string();
      case 't': return literal("true");
      case 'f': return literal("false");
      case 'n': return literal("null");
      default: return number();
    }
  }

  bool object() {
    ++pos_;  // {
    skip_ws();
    if (pos_ < text_.size() && text_[pos_] == '}') {
      ++pos_;
      return true;
    }
    while (true) {
      skip_ws();
      if (!string()) return false;
      skip_ws();
      if (pos_ >= text_.size() || text_[pos_] != ':') return false;
      ++pos_;
      skip_ws();
      if (!value()) return false;
      skip_ws();
      if (pos_ >= text_.size()) return false;
      if (text_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (text_[pos_] == '}') {
        ++pos_;
        return true;
      }
      return false;
    }
  }

  bool array() {
    ++pos_;  // [
    skip_ws();
    if (pos_ < text_.size() && text_[pos_] == ']') {
      ++pos_;
      return true;
    }
    while (true) {
      skip_ws();
      if (!value()) return false;
      skip_ws();
      if (pos_ >= text_.size()) return false;
      if (text_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (text_[pos_] == ']') {
        ++pos_;
        return true;
      }
      return false;
    }
  }

  bool string() {
    if (pos_ >= text_.size() || text_[pos_] != '"') return false;
    ++pos_;
    while (pos_ < text_.size()) {
      const char c = text_[pos_];
      if (c == '"') {
        ++pos_;
        return true;
      }
      if (static_cast<unsigned char>(c) < 0x20) return false;  // raw control character
      if (c == '\\') {
        ++pos_;
        if (pos_ >= text_.size()) return false;
        const char e = text_[pos_];
        if (e == '"' || e == '\\' || e == '/' || e == 'b' || e == 'f' || e == 'n' ||
            e == 'r' || e == 't') {
          ++pos_;
          continue;
        }
        if (e == 'u') {
          if (pos_ + 4 >= text_.size()) return false;
          for (std::size_t i = 1; i <= 4; ++i) {
            if (hex(text_[pos_ + i]) < 0) return false;
          }
          pos_ += 5;
          continue;
        }
        return false;
      }
      ++pos_;
    }
    return false;
  }

  bool number() {
    const std::size_t start = pos_;
    if (pos_ < text_.size() && text_[pos_] == '-') ++pos_;
    if (pos_ >= text_.size() || !digit(text_[pos_])) return false;
    if (text_[pos_] == '0') {
      ++pos_;
    } else {
      while (pos_ < text_.size() && digit(text_[pos_])) ++pos_;
    }
    if (pos_ < text_.size() && text_[pos_] == '.') {
      ++pos_;
      if (pos_ >= text_.size() || !digit(text_[pos_])) return false;
      while (pos_ < text_.size() && digit(text_[pos_])) ++pos_;
    }
    if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
      ++pos_;
      if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) ++pos_;
      if (pos_ >= text_.size() || !digit(text_[pos_])) return false;
      while (pos_ < text_.size() && digit(text_[pos_])) ++pos_;
    }
    return pos_ > start;
  }

  static bool digit(char c) { return c >= '0' && c <= '9'; }
  static int hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  }

  std::string_view text_;
  std::size_t pos_{0};
};

bool parses(std::string_view document) {
  JsonParser parser(document);
  const bool ok = parser.document();
  if (!ok) {
    std::fprintf(stderr, "  invalid JSON at byte %zu\n", parser.position());
    if (parser.position() < document.size()) {
      const auto from = parser.position() > 40 ? parser.position() - 40 : 0;
      std::fprintf(stderr, "  ...%s...\n",
                   std::string(document.substr(from, 100)).c_str());
    }
  }
  return ok;
}

Snapshot full_snapshot() {
  Snapshot snapshot = fake_snapshot();
  SensorSet sensors;
  sensors.temps.push_back({"cpu", 42.5});
  sensors.fans.push_back({"fan1", 1200});
  sensors.battery = BatteryReading{"BAT0", 88, "Discharging", 5400};
  snapshot.sensors = Metric<SensorSet>::ok(std::move(sensors), SourceId{"test"});

  GpuInfo gpu;
  gpu.vendor = "Intel";
  gpu.driver = "i915";
  gpu.device_id = "0x3e9b";
  snapshot.gpus = Metric<std::vector<GpuInfo>>::ok({gpu}, SourceId{"test"});

  EnvironmentInfo env;
  env.container = false;
  env.detail = "bare metal";
  snapshot.environment =
      Metric<EnvironmentInfo>::ok(std::move(env), SourceId{"test"});
  return snapshot;
}

}  // namespace

VT_TEST(json_document_with_every_section_parses) {
  VT_CHECK(parses(snapshot_to_json(full_snapshot(), {})));
}

VT_TEST(json_document_with_every_section_absent_parses) {
  VT_CHECK(parses(snapshot_to_json(Snapshot{}, {})));
}

VT_TEST(json_document_parses_for_each_single_section) {
  const auto snapshot = full_snapshot();
  for (const auto& section : known_sections()) {
    VT_CHECK(parses(snapshot_to_json(snapshot, {std::string(section)})));
  }
}

VT_TEST(json_escapes_hostile_strings_and_stays_parseable) {
  Snapshot snapshot = full_snapshot();
  SystemInfo system = *snapshot.system;
  system.hostname = "host\u001b[2J\"\\\t\nname";
  system.os_name = "bad \xff\xfe utf8";
  snapshot.system = Metric<SystemInfo>::ok(std::move(system), SourceId{"test"});

  ProcessSummary processes = *snapshot.processes;
  processes.all.clear();
  processes.top_cpu.front().name = "evil\u001b]0;pwned\u0007name";
  processes.top_cpu.front().user = "user\"\\\\";
  snapshot.processes = Metric<ProcessSummary>::ok(std::move(processes), SourceId{"test"});

  const auto document = snapshot_to_json(snapshot, {});
  VT_CHECK(parses(document));
  VT_CHECK(document.find("\\u001b") != std::string::npos);
  VT_CHECK(document.find('\x07') == std::string::npos);
}

VT_TEST(json_never_emits_nan_or_infinity) {
  Snapshot snapshot = full_snapshot();
  CpuSample cpu = *snapshot.cpu;
  cpu.total_percent = std::nullopt;
  cpu.cores = {CoreSample{0, std::nullopt, std::nullopt, std::nullopt, std::nullopt,
                          std::nullopt, true}};
  snapshot.cpu = Metric<CpuSample>::ok(std::move(cpu), SourceId{"test"});
  const auto document = snapshot_to_json(snapshot, {});
  VT_CHECK(parses(document));
  VT_CHECK(document.find(":nan") == std::string::npos);
  VT_CHECK(document.find(":inf") == std::string::npos);
  VT_CHECK(document.find(":-inf") == std::string::npos);
}

VT_TEST(json_cpu_indices_frequency_and_topology_are_additive) {
  const auto document = snapshot_to_json(fake_snapshot(), {});
  VT_CHECK(parses(document));
  VT_CHECK(document.find("\"per_core_percent\":[10.00,20.00,0.00,20.00]") !=
           std::string::npos);
  VT_CHECK(document.find("\"core_indices\":[0,1,2,3]") != std::string::npos);
  VT_CHECK(document.find("\"per_core_mhz\":[2400.00,2400.00,2400.00,2400.00]") !=
           std::string::npos);
  VT_CHECK(document.find("\"frequency\":{\"available\":true,\"reason\":null,"
                         "\"source\":\"cpuinfo\"") != std::string::npos);
  VT_CHECK(document.find("\"topology\":{\"sockets\":1,\"numa_nodes\":null,"
                         "\"cpuset_known\":false,\"cpuset\":[]}") != std::string::npos);
}

VT_TEST(json_physical_cores_is_null_when_topology_is_unknown) {
  Snapshot snapshot = fake_snapshot();
  CpuSample cpu = *snapshot.cpu;
  cpu.physical_cores = std::nullopt;
  cpu.sockets = std::nullopt;
  cpu.numa_nodes = std::nullopt;
  snapshot.cpu = Metric<CpuSample>::ok(std::move(cpu), SourceId{"test"});
  const auto document = snapshot_to_json(snapshot, {});
  VT_CHECK(parses(document));
  VT_CHECK(document.find("\"physical_cores\":null") != std::string::npos);
  VT_CHECK(document.find("\"physical_cores\":0") == std::string::npos);
  VT_CHECK(document.find("\"sockets\":null") != std::string::npos);
}

VT_TEST(json_cpuset_and_unavailable_frequency_are_explicit) {
  FakeMachine machine;
  machine.cores = 4;
  machine.frequency = false;
  machine.cpuset_known = true;
  machine.allowed_cpus = {0, 2};
  Snapshot snapshot = fake_machine(machine);
  const auto document = snapshot_to_json(snapshot, {});
  VT_CHECK(parses(document));
  VT_CHECK(document.find("\"cpuset_known\":true,\"cpuset\":[0,2]") != std::string::npos);
  VT_CHECK(document.find("\"frequency\":{\"available\":false,"
                         "\"reason\":\"not exposed\",\"source\":null") != std::string::npos);
  VT_CHECK(document.find("\"per_core_mhz\":[null,null,null,null]") != std::string::npos);
}

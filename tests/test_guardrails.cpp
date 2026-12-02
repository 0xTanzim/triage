// Guardrails: mechanical checks that a policy is actually enforced, proven by
// the fact that this test fails on a planted violation.
#include <algorithm>
#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "fixtures.hpp"
#include "harness.hpp"

namespace {

std::vector<std::string> all_sources() {
  std::vector<std::string> out;
  const std::filesystem::path root = VT_SOURCE_DIR;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
    if (entry.is_regular_file()) out.push_back(entry.path().string());
  }
  return out;
}

std::string relative(const std::string& absolute) {
  return absolute.substr(std::string(VT_SOURCE_DIR).size() + 1);
}

bool contains(std::string_view haystack, std::string_view needle) {
  return haystack.find(needle) != std::string_view::npos;
}

}  // namespace

VT_TEST(parsers_are_pure_no_io_no_throw) {
  const std::vector<std::string> forbidden = {
      "fopen",    "ifstream", "ofstream", "::open(", "popen",   "system(",
      "throw ",   "<fcntl.h>", "<unistd.h>", "<sys/",  "<dirent.h>", "<dlfcn.h>"};
  int inspected = 0;
  for (const auto& file : all_sources()) {
    const auto rel = relative(file);
    if (rel.rfind("parsers/", 0) != 0 && rel.rfind("domain/", 0) != 0 &&
        rel.rfind("core/", 0) != 0 && rel.rfind("render/", 0) != 0) {
      continue;
    }
    ++inspected;
    const std::string text = read_source_file(rel);
    for (const auto& token : forbidden) {
      if (token == "throw " && rel.rfind("render/", 0) == 0) continue;
      if (contains(text, token)) {
        VT_FAIL_AT("purity violation: " + token + " in " + rel, __FILE__, __LINE__);
      }
    }
  }
  VT_CHECK(inspected >= 10);
}

VT_TEST(escape_sequences_only_exist_in_the_terminal_layer) {
  int inspected = 0;
  for (const auto& file : all_sources()) {
    const auto rel = relative(file);
    if (rel.rfind("terminal/", 0) == 0) continue;  // the one module allowed to emit escapes
    ++inspected;
    const std::string text = read_source_file(rel);
    for (const std::string_view token : {"\\x1b", "\\033", "\\e["}) {
      if (contains(text, token)) {
        VT_FAIL_AT("escape literal " + std::string(token) + " outside terminal/ in " + rel,
                   __FILE__, __LINE__);
      }
    }
  }
  VT_CHECK(inspected > 10);
}

VT_TEST(no_process_signalling_or_privileged_operations) {
  const std::vector<std::string> forbidden = {
      "kill(",   "raise(", "setpriority", "setuid(", "setgid(",
      "mount(",  "umount(", "socket(",     "connect(", "execve("};
  int inspected = 0;
  for (const auto& file : all_sources()) {
    const auto rel = relative(file);
    // v2's single mutating surface: a user-confirmed signal to one selected
    // process. It is confined to app/signal.cpp, which verifies (pid,
    // starttime) and refuses PID 1/2 and the monitor itself. Every other
    // privileged operation stays forbidden everywhere.
    if (rel == "app/signal.cpp") continue;
    ++inspected;
    const std::string text = read_source_file(rel);
    for (const auto& token : forbidden) {
      if (token == "throw " && rel.rfind("render/", 0) == 0) continue;
      if (contains(text, token)) {
        VT_FAIL_AT("read-only guarantee violated: " + token + " in " + rel, __FILE__,
                   __LINE__);
      }
    }
  }
  VT_CHECK(inspected > 10);
}

VT_TEST(no_command_line_or_environment_reading) {
  int inspected = 0;
  for (const auto& file : all_sources()) {
    const auto rel = relative(file);
    ++inspected;
    const std::string text = read_source_file(rel);
    for (const std::string_view token : {"/cmdline", "/environ"}) {
      // The inspect drawer shows the selected process's own command line on
      // explicit request. That one read is confined to the /proc source
      // adapter; environment variables remain forbidden everywhere.
      if (token == "/cmdline" && rel == "platform/linux/sources_proc.cpp") continue;
      if (contains(text, token)) {
        VT_FAIL_AT("privacy boundary violated: " + std::string(token) + " in " + rel,
                   __FILE__, __LINE__);
      }
    }
  }
  VT_CHECK(inspected > 10);
}

VT_TEST(no_manual_byte_order_decoding_exists) {
  // Every input is text (procfs, sysfs) or a kernel-native struct read through
  // its own accessors, so no byte-order conversion exists in the tree. If one
  // appeared, endianness would become a correctness variable.
  const std::vector<std::string> forbidden = {"htons(", "ntohs(", "htonl(", "ntohl(",
                                              "be64toh", "le64toh", "__builtin_bswap"};
  int inspected = 0;
  for (const auto& file : all_sources()) {
    const auto rel = relative(file);
    if (rel.rfind("tests/", 0) == 0) continue;
    const std::string text = read_source_file(rel);
    ++inspected;
    for (const auto& needle : forbidden) {
      if (contains(text, needle)) {
        VT_FAIL_AT("byte-order conversion: " + needle + " in " + rel, __FILE__, __LINE__);
      }
    }
  }
  VT_CHECK(inspected > 10);
}

VT_TEST(include_direction_respects_layer_order) {
  // The dependency direction is policy, not style: a layer may include its own
  // directory and lower-numbered layers only. compat is a header-only feature
  // seam any layer may include. A new legitimate edge is added by editing this
  // table with a comment justifying it — never by weakening the scan.
  static constexpr std::array<std::string_view, 11> kLayerOrder{
      "compat", "domain", "parsers", "platform", "sampling",
      "core", "render", "terminal", "input", "app", "cli",
  };
  const auto layer_of = [](std::string_view dir) -> int {
    for (std::size_t i = 0; i < kLayerOrder.size(); ++i) {
      if (kLayerOrder[i] == dir) {
        constexpr std::array<int, 11> kLevels{0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 8};
        return kLevels[i];
      }
    }
    return -1;
  };

  int inspected = 0;
  int edges = 0;
  for (const auto& file : all_sources()) {
    const auto rel = relative(file);
    const auto slash = rel.find('/');
    if (slash == std::string::npos) continue;
    const std::string_view source_dir = std::string_view(rel).substr(0, slash);
    const int source_layer = layer_of(source_dir);
    if (source_layer < 0) continue;  // not a layered source file
    ++inspected;
    const std::string text = read_source_file(rel);
    std::size_t start = 0;
    while (start < text.size()) {
      const auto eol = text.find('\n', start);
      std::string_view line = std::string_view(text).substr(
          start, eol == std::string::npos ? text.size() - start : eol - start);
      start = eol == std::string::npos ? text.size() : eol + 1;
      // A commented-out include is not an edge; strip full-line comments and
      // block-comment continuation lines.
      const auto first = line.find_first_not_of(" \t");
      if (first == std::string_view::npos) continue;
      line.remove_prefix(first);
      if (line.rfind("//", 0) == 0 || line.rfind("*", 0) == 0 || line.rfind("/*", 0) == 0) {
        continue;
      }
      const auto pos = line.find("#include \"");
      if (pos == std::string_view::npos) continue;
      const auto open = line.find('"', pos);
      const auto close = line.find('"', open + 1);
      if (open == std::string_view::npos || close == std::string_view::npos) continue;
      const std::string_view target = line.substr(open + 1, close - open - 1);
      const auto target_slash = target.find('/');
      if (target_slash == std::string_view::npos) continue;  // same-directory include
      const std::string_view target_dir = target.substr(0, target_slash);
      const int target_layer = layer_of(target_dir);
      if (target_layer < 0) continue;  // outside the layer system
      ++edges;
      if (target == "platform/linux/nvml.hpp" && source_dir == "sampling") {
        VT_FAIL_AT("layer violation: " + rel + " includes internal " + std::string(target),
                   __FILE__, __LINE__);
      }
      const bool upward = target_layer > source_layer;
      const bool parallel = target_layer == source_layer && target_dir != source_dir &&
                            target_dir != "compat";
      if (upward || parallel) {
        VT_FAIL_AT("layer violation: " + rel + " includes " + std::string(target) +
                       " (" + std::string(source_dir) + " -> " + std::string(target_dir) + ")",
                   __FILE__, __LINE__);
      }
    }
  }
  VT_CHECK(inspected >= 20);
  VT_CHECK(edges > 20);  // the scan must genuinely cover the include graph
}

VT_TEST(zero_legacy_cpp26_gate_enforced_across_src) {
  int inspected = 0;
  for (const auto& file : all_sources()) {
    const auto rel = relative(file);
    if (rel.rfind("tests/", 0) == 0) continue;
    ++inspected;
    const std::string text = read_source_file(rel);
    for (const std::string_view banned :
         {"std::endl", "reinterpret_cast", "std::auto_ptr", "std::bind("}) {
      if (contains(text, banned)) {
        VT_FAIL_AT("Gate 1 violation: " + std::string(banned) + " in " + rel, __FILE__, __LINE__);
      }
    }
    if (rel.size() > 4 && rel.substr(rel.size() - 4) == ".hpp" &&
        contains(text, "using namespace ")) {
      VT_FAIL_AT("SF.7 violation: using namespace in header " + rel, __FILE__, __LINE__);
    }
  }
  VT_CHECK(inspected >= 30);
}

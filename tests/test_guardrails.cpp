// Guardrails: mechanical checks that a policy is actually enforced, proven by
// the fact that this test fails on a planted violation.
#include <algorithm>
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
  const std::vector<std::string> forbidden = {"fopen",  "ifstream", "ofstream", "::open(",
                                              "popen",  "system(",  "throw "};
  int inspected = 0;
  for (const auto& file : all_sources()) {
    const auto rel = relative(file);
    if (rel.rfind("parsers/", 0) != 0) continue;
    ++inspected;
    const std::string text = read_source_file(rel);
    for (const auto& token : forbidden) {
      if (contains(text, token)) {
        VT_FAIL_AT("parser impurity: " + token + " in " + rel, __FILE__, __LINE__);
      }
    }
  }
  VT_CHECK(inspected >= 2);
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
    ++inspected;
    const std::string text = read_source_file(rel);
    for (const auto& token : forbidden) {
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

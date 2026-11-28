#pragma once
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#ifndef VT_FIXTURE_DIR
#define VT_FIXTURE_DIR "tests/fixtures"
#endif

#ifndef VT_SOURCE_DIR
#define VT_SOURCE_DIR "src"
#endif

inline std::string read_fixture(std::string_view name) {
  std::ifstream in(std::string(VT_FIXTURE_DIR) + "/" + std::string(name),
                   std::ios::binary);
  if (!in) throw std::runtime_error("fixture missing: " + std::string(name));
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

inline std::string read_source_file(std::string_view relative) {
  std::ifstream in(std::string(VT_SOURCE_DIR) + "/" + std::string(relative),
                   std::ios::binary);
  if (!in) throw std::runtime_error("source missing: " + std::string(relative));
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

inline std::vector<std::string> list_source_files(std::string_view subdir) {
  std::vector<std::string> out;
  const std::filesystem::path root = std::filesystem::path(VT_SOURCE_DIR) / subdir;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
    if (entry.is_regular_file()) out.push_back(entry.path().string());
  }
  return out;
}

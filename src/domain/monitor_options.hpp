#pragma once


#include <cstdint>
#include <string>

namespace vt {

struct MonitorOptions {
  std::int64_t interval_ms{1000};
  std::size_t history_cap{30};
  std::string theme{"dark"};
  bool mouse{true};
  bool no_color{false};
  bool ascii{false};
  bool no_gpu{false};
};

}

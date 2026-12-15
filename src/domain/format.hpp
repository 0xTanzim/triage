#pragma once


#include <chrono>
#include <string>
#include <string_view>

namespace vt {

std::string format_duration(std::chrono::seconds s);
std::string format_clock(std::chrono::system_clock::time_point tp);


inline constexpr std::string_view kDash = "\u2014";

}

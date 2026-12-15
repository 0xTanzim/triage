#pragma once


#include <string>
#include <string_view>

#include "render/frame.hpp"
#include "render/theme.hpp"
#include "terminal/capabilities.hpp"

namespace vt {

std::string encode_style(const Theme& theme, const Capabilities& caps, Style style);
std::string render_frame(const Frame& frame, const Frame* previous, const Capabilities& caps,
                         const Theme& theme);
void render_frame_into(const Frame& frame, const Frame* previous, const Capabilities& caps,
                       const Theme& theme, std::string& out);




std::string synchronized_output(std::string_view frame_bytes);
void synchronized_output_into(std::string_view frame_bytes, std::string& out);



bool write_all(int fd, std::string_view data);



bool copy_to_clipboard(int fd, std::string_view text);

}

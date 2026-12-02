#pragma once
// Encoding and diffing. The driver writes only what changed, and never writes
// the bottom-right cell (which would trigger autowrap and scroll).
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

// Wrap one flush in DEC Mode 2026 synchronized output. Terminals that do not
// implement the mode ignore the sequence; those that do present the frame
// atomically instead of tearing.
std::string synchronized_output(std::string_view frame_bytes);
void synchronized_output_into(std::string_view frame_bytes, std::string& out);

// Returns false on EPIPE or another write failure; retries EINTR and partial
// writes. Intended for the frame writer and the terminal guard.
bool write_all(int fd, std::string_view data);

// Explicit user-requested copy (managed-service stop command). Emits OSC 52
// with a base64 payload; terminals that disable clipboard writes ignore it.
bool copy_to_clipboard(int fd, std::string_view text);

}  // namespace vt

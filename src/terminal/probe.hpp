#pragma once
#include <string>

namespace vt {

void begin_mouse_probe(int out_fd);
bool await_mouse_probe(int in_fd, int timeout_ms = 50, std::string* leftover = nullptr);

}

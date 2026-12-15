#pragma once
namespace vt {



bool probe_mouse(int in_fd, int out_fd, int timeout_ms = 50);



void begin_mouse_probe(int out_fd);
bool await_mouse_probe(int in_fd, int timeout_ms = 50);

}

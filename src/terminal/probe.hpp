#pragma once
namespace vt {

// Sends a DECRQM query for SGR mouse mode 1006 and waits briefly for a reply.
// A terminal that does not answer is treated as not supporting mouse.
bool probe_mouse(int in_fd, int out_fd, int timeout_ms = 50);

// Deferred form: send the query now, await the reply later. Lets the caller
// paint its first frame before a silent terminal can spend the timeout.
void begin_mouse_probe(int out_fd);
bool await_mouse_probe(int in_fd, int timeout_ms = 50);

}  // namespace vt

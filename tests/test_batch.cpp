// The batch output contract: one plain-text sample per tick exactly matching
// `info --plain`, one compact JSON document per line with --json, and never
// an escape sequence — checked here against the same fake snapshot, so the
// equality is byte-level rather than structural.
#include <string>

#include "cli/batch.hpp"
#include "cli/info.hpp"
#include "fake_snapshot.hpp"
#include "harness.hpp"
#include "terminal/capabilities.hpp"

using namespace vt;

namespace {

// The exact non-tty, colourless capabilities batch rendering uses.
Capabilities batch_caps() {
  Capabilities caps;
  caps.is_tty = false;
  caps.color = ColorDepth::None;
  caps.utf8 = true;
  return caps;
}

}  // namespace

VT_TEST(batch_text_sample_matches_info_plain) {
  const Snapshot snapshot = fake_snapshot();
  InfoRenderOptions plain;
  plain.plain = true;
  const std::string expected = render_info(snapshot, plain, batch_caps());
  const std::string sample = batch_sample_text(snapshot, {});
  // The divider is the first line; the rest is byte-identical to info --plain.
  VT_CHECK(sample.rfind("--- ", 0) == 0);
  VT_CHECK(sample.find(" ---\n") != std::string::npos);
  const auto body = sample.substr(sample.find('\n') + 1);
  VT_CHECK_EQ(body, expected);
}

VT_TEST(batch_text_sample_honours_the_section_list) {
  const Snapshot snapshot = fake_snapshot();
  InfoRenderOptions plain;
  plain.plain = true;
  plain.sections = {"cpu", "network"};
  const std::string expected = render_info(snapshot, plain, batch_caps());
  const std::string sample = batch_sample_text(snapshot, {"cpu", "network"});
  const auto body = sample.substr(sample.find('\n') + 1);
  VT_CHECK_EQ(body, expected);
  VT_CHECK(body.find("eth0") != std::string::npos);
  VT_CHECK(body.find("swap") == std::string::npos);  // memory not requested
}

VT_TEST(batch_json_sample_is_one_line_with_sampled_at) {
  const std::string line = batch_sample_json(fake_snapshot(), {});
  VT_CHECK_EQ(line.back(), '\n');
  VT_CHECK_EQ(line.front(), '{');
  VT_CHECK(line.find("\"sampled_at\"") != std::string::npos);
  // One document per line: no interior newline anywhere.
  VT_CHECK(line.find('\n') == line.size() - 1);
}

VT_TEST(batch_output_never_contains_escapes) {
  const Snapshot snapshot = fake_snapshot();
  const std::string text = batch_sample_text(snapshot, {});
  const std::string json = batch_sample_json(snapshot, {});
  for (const char c : text) {
    VT_CHECK(static_cast<unsigned char>(c) >= 0x20 || c == '\n');
  }
  for (const char c : json) {
    VT_CHECK(static_cast<unsigned char>(c) >= 0x20 || c == '\n');
  }
  VT_CHECK(text.find("\x1b") == std::string::npos);
  VT_CHECK(json.find("\x1b") == std::string::npos);
}

VT_TEST(batch_divider_carries_an_iso_time) {
  const std::string sample = batch_sample_text(fake_snapshot(), {});
  // --- YYYY-MM-DDTHH:MM:SS(+ZZ:ZZ|Z) ---\n : the divider is machine-parseable
  // and honest about when each sample was taken.
  const auto divider_end = sample.find(" ---\n");
  VT_CHECK(divider_end != std::string::npos);
  const std::string divider = sample.substr(0, divider_end);
  VT_CHECK(divider.size() >= std::string{"--- "}.size() + 19);
  VT_CHECK(divider.find('T') != std::string::npos);
}

#include <string>

#include "domain/text.hpp"
#include "harness.hpp"

using namespace vt;

VT_TEST(ascii_width) {
  VT_CHECK_EQ(display_width("hello"), 5);
  VT_CHECK_EQ(display_width(""), 0);
}

VT_TEST(utf8_width_basic) {
  VT_CHECK_EQ(display_width("h\u00e9llo"), 5);
  VT_CHECK_EQ(display_width("\u6f22\u5b57"), 4);
  VT_CHECK_EQ(display_width("e\u0301"), 1);
  VT_CHECK_EQ(display_width("\U0001F642"), 2);
}

VT_TEST(invalid_utf8_is_replaced) {
  const std::string bad{"a\xFFz"};
  VT_CHECK_EQ(sanitize_for_display(bad), std::string("a?z"));
}

VT_TEST(escape_sequences_become_inert) {
  const std::string hostile{"evil\x1b[31mred"};
  const std::string clean = sanitize_for_display(hostile);
  VT_CHECK_EQ(clean, std::string("evil?[31mred"));
  VT_CHECK(clean.find('\x1b') == std::string::npos);
}

VT_TEST(control_characters_are_replaced) {
  VT_CHECK_EQ(sanitize_for_display(std::string_view{"a\nb\tc\0d", 7}), std::string("a?b?c?d"));
}

VT_TEST(bidi_and_format_controls_are_replaced) {
  VT_CHECK_EQ(sanitize_for_display("a\u202eb\u2066c\u200fd\ufeffe\u00adf"),
              std::string("a?b?c?d?e?f"));
  VT_CHECK_EQ(sanitize_for_display("a\u200db"), std::string("a\u200db"));
}

VT_TEST(truncation_respects_cells) {
  VT_CHECK_EQ(truncate_to_width("abcdef", 4), std::string("abc\u2026"));
  VT_CHECK_EQ(display_width(truncate_to_width("abcdef", 4)), 4);
  VT_CHECK_EQ(truncate_to_width("abc", 10), std::string("abc"));
  VT_CHECK_EQ(truncate_to_width("\u6f22\u5b57\u6f22", 3), std::string("\u6f22\u2026"));
  VT_CHECK_EQ(display_width(truncate_to_width("\u6f22\u5b57\u6f22", 3)), 3);
}

VT_TEST(truncation_with_ascii_ellipsis) {
  VT_CHECK_EQ(truncate_to_width("abcdef", 4, "..."), std::string("a..."));
  VT_CHECK_EQ(display_width(truncate_to_width("abcdef", 4, "...")), 4);
}

VT_TEST(width_of_sanitized_output_matches_cells) {
  const std::string hostile{"\x1b[1m\u6f22\x1b[0m"};
  const std::string clean = sanitize_for_display(hostile);

  VT_CHECK_EQ(clean, std::string("?[1m\u6f22?[0m"));
  VT_CHECK_EQ(display_width(clean), 10);
}

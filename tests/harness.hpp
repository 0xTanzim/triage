#pragma once
// Minimal test harness. Zero third-party dependencies by project policy.
#include <exception>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace vt::test {

struct Failure : std::exception {
  std::string message;
  explicit Failure(std::string m) : message(std::move(m)) {}
  const char* what() const noexcept override { return message.c_str(); }
};

struct Case {
  std::string_view name;
  void (*fn)();
};

inline std::vector<Case>& registry() {
  static std::vector<Case> cases;
  return cases;
}

struct Registrar {
  Registrar(std::string_view name, void (*fn)()) { registry().push_back({name, fn}); }
};

inline int run_all(int argc, char** argv) {
  std::string_view filter = argc > 1 ? argv[1] : std::string_view{};
  if (registry().empty()) {
    std::cerr << "harness: no tests registered — refusing to report success\n";
    return 2;
  }
  int passed = 0;
  int failed = 0;
  for (const auto& c : registry()) {
    if (!filter.empty() && c.name.find(filter) == std::string_view::npos) continue;
    try {
      c.fn();
      ++passed;
    } catch (const Failure& f) {
      ++failed;
      std::cerr << "FAIL " << c.name << "\n  " << f.message << "\n";
    } catch (const std::exception& e) {
      ++failed;
      std::cerr << "FAIL " << c.name << "\n  unexpected exception: " << e.what() << "\n";
    } catch (...) {
      ++failed;
      std::cerr << "FAIL " << c.name << "\n  unknown exception\n";
    }
  }
  std::cout << passed << " passed, " << failed << " failed, " << registry().size() << " registered\n";
  return failed == 0 ? 0 : 1;
}

}  // namespace vt::test

#define VT_DETAIL_CAT2(a, b) a##b
#define VT_DETAIL_CAT(a, b) VT_DETAIL_CAT2(a, b)

#define VT_TEST(name)                                                      \
  static void name();                                                      \
  static ::vt::test::Registrar VT_DETAIL_CAT(vt_reg_, name){#name, &name}; \
  static void name()

#define VT_FAIL_AT(expr, file, line)                                       \
  throw ::vt::test::Failure(std::string(file) + ":" + std::to_string(line) + \
                            ": check failed: " + (expr))

#define VT_CHECK(expr)                                                     \
  do {                                                                     \
    if (!(expr)) VT_FAIL_AT(#expr, __FILE__, __LINE__);                    \
  } while (0)

#define VT_CHECK_EQ(a, b)                                                  \
  do {                                                                     \
    auto&& vt_a = (a);                                                     \
    auto&& vt_b = (b);                                                     \
    if (!(vt_a == vt_b)) {                                                 \
      std::ostringstream vt_o;                                             \
      vt_o << #a " == " #b " (left=" << vt_a << ", right=" << vt_b << ")"; \
      VT_FAIL_AT(vt_o.str(), __FILE__, __LINE__);                          \
    }                                                                      \
  } while (0)

#define VT_CHECK_NEAR(a, b, eps) VT_CHECK(std::abs((a) - (b)) <= (eps))

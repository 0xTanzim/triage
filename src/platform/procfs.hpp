#pragma once


#include <dirent.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "domain/result.hpp"
#include "domain/samples.hpp"
#include "platform/fd.hpp"


namespace vt::platform {

struct DirCloser {
  void operator()(DIR* d) const noexcept {
    if (d != nullptr) ::closedir(d);
  }
};
using UniqueDir = std::unique_ptr<DIR, DirCloser>;

[[nodiscard]] UniqueFd open_proc_dir();



}

#pragma once
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

namespace vt {

// Offset bump allocator over retained blocks for one worker's per-tick
// scratch. Pointers stay valid until reset() (block growth never moves
// live allocations); reset() rewinds every block and keeps the capacity.
class BumpArena {
 public:
  void* allocate(std::size_t bytes, std::size_t alignment) {
    if (alignment == 0 || alignment > kMaxAlignment ||
        (alignment & (alignment - 1)) != 0) {
      throw std::bad_alloc{};
    }
    while (true) {
      if (blocks_.empty()) add_block(kInitialBlockBytes);
      Block& block = blocks_[current_];
      const std::size_t begin = round_up(block.used, alignment);
      if (begin <= block.size && bytes <= block.size - begin) {
        void* ptr = block.base + begin;
        block.used = begin + bytes;
        return ptr;
      }
      if (current_ + 1 < blocks_.size()) {
        ++current_;
        continue;
      }
      add_block(std::max(kInitialBlockBytes, round_up(bytes, alignment)));
    }
  }

  template <class T>
  T* allocate_array(std::size_t count) {
    static_assert(std::is_trivially_destructible_v<T>);
    if (count > std::numeric_limits<std::size_t>::max() / sizeof(T)) {
      throw std::bad_alloc{};
    }
    T* ptr = static_cast<T*>(allocate(count * sizeof(T), alignof(T)));
    for (std::size_t i = 0; i < count; ++i) new (ptr + i) T;
    return ptr;
  }

  void reset() noexcept {
    for (auto& block : blocks_) block.used = 0;
    current_ = 0;
  }

  [[nodiscard]] std::size_t capacity() const noexcept {
    std::size_t total = 0;
    for (const auto& block : blocks_) total += block.size;
    return total;
  }
  [[nodiscard]] std::size_t block_count() const noexcept { return blocks_.size(); }

 private:
  static constexpr std::size_t kInitialBlockBytes = 64 * 1024;
  static constexpr std::size_t kMaxAlignment = 64;

  struct Block {
    std::unique_ptr<std::byte[]> storage;
    std::byte* base{nullptr};
    std::size_t size{0};
    std::size_t used{0};
  };

  static std::size_t round_up(std::size_t value, std::size_t alignment) {
    const std::size_t mask = alignment - 1;
    if (value > std::numeric_limits<std::size_t>::max() - mask) {
      throw std::bad_alloc{};
    }
    return (value + mask) & ~mask;
  }

  void add_block(std::size_t bytes) {
    if (bytes > std::numeric_limits<std::size_t>::max() - kMaxAlignment) {
      throw std::bad_alloc{};
    }
    Block block;
    block.storage = std::make_unique<std::byte[]>(bytes + kMaxAlignment);
    void* raw = block.storage.get();
    std::size_t space = bytes + kMaxAlignment;
    void* aligned = std::align(kMaxAlignment, bytes, raw, space);
    if (aligned == nullptr) throw std::bad_alloc{};
    block.base = static_cast<std::byte*>(aligned);
    block.size = bytes;
    block.used = 0;
    blocks_.push_back(std::move(block));
    current_ = blocks_.size() - 1;
  }

  std::vector<Block> blocks_;
  std::size_t current_{0};
};

}  // namespace vt

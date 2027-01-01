#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ardor {

// Moves the messages of the audio driver to the control thread. The driver can
// report from the audio thread, so post() never waits and never allocates.
class DeviceLog {
public:
  static constexpr std::size_t kCapacity = 16;
  static constexpr std::size_t kMaxLength = 200;

  void post(std::string_view message) noexcept;
  // Control thread only. Gives the messages in sequence and removes them.
  std::vector<std::string> take();

private:
  struct Message {
    std::array<char, kMaxLength> text{};
    std::size_t length = 0;
    std::atomic<bool> ready{false};
  };

  static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
  static_assert(std::atomic<bool>::is_always_lock_free);
  std::array<Message, kCapacity> messages_{};
  std::atomic<std::uint64_t> reserved_{0};
  std::atomic<std::uint64_t> consumed_{0};
  std::atomic<std::uint64_t> lost_{0};
};

} // namespace ardor

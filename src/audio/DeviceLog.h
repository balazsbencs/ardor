#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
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
  };

  std::mutex mutex_;
  std::array<Message, kCapacity> messages_{};
  std::size_t count_ = 0;
  std::atomic<std::uint64_t> lost_{0};
};

} // namespace ardor

#include "audio/DeviceLog.h"

#include <algorithm>
#include <utility>

namespace ardor {

void DeviceLog::post(std::string_view message) noexcept
{
  while (!message.empty() && (message.back() == '\n' || message.back() == '\r')) message.remove_suffix(1);
  const std::unique_lock lock(mutex_, std::try_to_lock);
  if (!lock || count_ == kCapacity) {
    lost_.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  auto& slot = messages_[count_++];
  slot.length = std::min(message.size(), kMaxLength);
  std::copy_n(message.data(), slot.length, slot.text.data());
}

std::vector<std::string> DeviceLog::take()
{
  std::array<Message, kCapacity> messages;
  std::size_t count = 0;
  {
    // Keep this section short: post() drops its message if it cannot lock.
    const std::lock_guard lock(mutex_);
    if (count_ > 0) std::copy_n(messages_.begin(), count_, messages.begin());
    count = std::exchange(count_, 0);
  }
  std::vector<std::string> result;
  for (std::size_t i = 0; i < count; ++i) result.emplace_back(messages[i].text.data(), messages[i].length);
  if (const auto lost = lost_.exchange(0, std::memory_order_relaxed); lost > 0) {
    result.push_back(std::to_string(lost) + " more driver messages were lost");
  }
  return result;
}

} // namespace ardor

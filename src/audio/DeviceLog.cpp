#include "audio/DeviceLog.h"

#include <algorithm>

namespace ardor {

void DeviceLog::post(std::string_view message) noexcept
{
  // Multiple driver threads can report at once. Make one reservation
  // attempt, dropping the message rather than spinning on another writer.
  auto index = reserved_.load(std::memory_order_relaxed);
  if (index - consumed_.load(std::memory_order_acquire) >= kCapacity
      || !reserved_.compare_exchange_strong(index, index + 1, std::memory_order_relaxed)) {
    lost_.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  auto& slot = messages_[index % kCapacity];
  message = message.substr(0, kMaxLength);
  while (!message.empty() && (message.back() == '\n' || message.back() == '\r')) message.remove_suffix(1);
  slot.length = message.size();
  std::copy_n(message.data(), slot.length, slot.text.data());
  slot.ready.store(true, std::memory_order_release);
}

std::vector<std::string> DeviceLog::take()
{
  std::vector<std::string> result;
  auto index = consumed_.load(std::memory_order_relaxed);
  for (std::size_t i = 0; i < kCapacity; ++i) {
    auto& slot = messages_[index % kCapacity];
    // Preserve reservation order if an earlier writer is still copying.
    if (!slot.ready.load(std::memory_order_acquire)) break;
    result.emplace_back(slot.text.data(), slot.length);
    slot.ready.store(false, std::memory_order_relaxed);
    consumed_.store(++index, std::memory_order_release);
  }
  if (const auto lost = lost_.exchange(0, std::memory_order_relaxed); lost > 0) {
    result.push_back(std::to_string(lost) + " more driver messages were lost");
  }
  return result;
}

} // namespace ardor

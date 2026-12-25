#include "audio/DeviceLog.h"

#include <atomic>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

namespace {

void require(bool condition, const char* message)
{
  if (!condition) throw std::runtime_error(message);
}

void keepsSequenceAndLimits()
{
  ardor::DeviceLog log;
  require(log.take().empty(), "a new log is empty");
  log.post("first\n");
  log.post(std::string(500, 'x'));
  const auto messages = log.take();
  require(messages.size() == 2 && messages[0] == "first", "the messages must stay in sequence");
  require(messages[1].size() == ardor::DeviceLog::kMaxLength, "a long message has a limit");
  require(log.take().empty(), "take must remove the messages");
}

void countsLostMessages()
{
  ardor::DeviceLog log;
  for (std::size_t i = 0; i < ardor::DeviceLog::kCapacity + 3; ++i) log.post("late");
  const auto messages = log.take();
  require(messages.size() == ardor::DeviceLog::kCapacity + 1
            && messages.back() == "3 more driver messages were lost", "the log must count lost messages");
  require(log.take().empty(), "the count must start again");
}

void concurrentDriverMessages()
{
  ardor::DeviceLog log;
  std::atomic<int> done{0};
  const auto post = [&](const char* text) {
    for (int i = 0; i < 20000; ++i) log.post(text);
    ++done;
  };
  std::thread first(post, "first driver");
  std::thread second(post, "second driver");
  int accounted = 0;
  const auto drain = [&] {
    for (const auto& message : log.take()) {
      if (message.ends_with(" more driver messages were lost")) {
        accounted += std::stoi(message);
      } else {
        require(message == "first driver" || message == "second driver", "incomplete driver message");
        ++accounted;
      }
    }
  };
  while (done.load() != 2) drain();
  first.join();
  second.join();
  drain();
  require(accounted == 40000, "each message must be delivered or counted as lost");
}

} // namespace

int main()
{
  try {
    keepsSequenceAndLimits();
    countsLostMessages();
    concurrentDriverMessages();
  } catch (const std::exception& failure) {
    std::cerr << failure.what() << "\n";
    return 1;
  }
  return 0;
}

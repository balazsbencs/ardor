#pragma once

#include "preset/RuntimeState.h"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>

namespace ardor {

// Finds the seconds that belong in the event log.
class EventCounters {
public:
  // Returns true for the first call, for a new problem, and for a change of the
  // bypass.
  bool changed(const RuntimeTelemetry& telemetry);

private:
  std::optional<RuntimeTelemetry> previous_;
};

// Keeps the messages of the pedal after a crash or a power cycle. The init
// script sends stderr to /dev/null, so the messages were lost.
//
// The log is active only if stderr goes to /dev/null. On a development computer
// the messages stay in the terminal.
class EventLog {
public:
  static constexpr std::size_t kMaxBytes = 512 * 1024;

  explicit EventLog(std::filesystem::path file, std::size_t maxBytes = kMaxBytes);
  ~EventLog();
  EventLog(const EventLog&) = delete;
  EventLog& operator=(const EventLog&) = delete;

  bool active() const noexcept;
  // Moves a full file to "<file>.1" and starts a new file. Do not call this
  // from the audio thread.
  void rotateIfFull();

private:
  class LineStamper;

  bool redirect();

  std::filesystem::path file_;
  std::size_t maxBytes_;
  bool active_ = false;
  std::unique_ptr<LineStamper> stamper_;
};

} // namespace ardor

#pragma once

#include <chrono>
#include <filesystem>
#include <future>
#include <optional>

namespace ardor {

// The state that the player expects back after a power cycle.
struct SessionState {
  int bank = 0;
  int slot = 0;
  int masterVolume = 80;
  // No slot is reserved. Even bank zero, slot zero can be the failed preset.
  bool dryStart = false;

  bool operator==(const SessionState&) const = default;
};

// The pedal must not start louder than this, whatever the last volume was. An
// amplifier can have a different gain at the next power-up.
inline constexpr int kMaxStartupVolume = 80;

// Returns nothing if the file is missing, damaged or out of range.
std::optional<SessionState> loadSession(const std::filesystem::path& file);
// Replaces the file atomically and syncs it. Throws std::runtime_error.
void saveSession(const std::filesystem::path& file, const SessionState& state);

// Writes a change after a quiet period, so that a turn of the volume encoder or
// a fast series of preset changes gives one write to the SD card. The write runs
// on its own thread: an SD card can block for a long time, and the control thread
// must still answer to the footswitches.
class SessionRecorder {
public:
  using Clock = std::chrono::steady_clock;
  static constexpr std::chrono::seconds kQuietPeriod{2};

  // stored is the content of the file now, if there is one. The pedal starts with
  // its volume limited to kMaxStartupVolume, so that limit alone gives no write.
  SessionRecorder(std::filesystem::path file, std::optional<SessionState> stored);

  ~SessionRecorder();

  // Call these functions from one thread.
  void observe(const SessionState& state, Clock::time_point now);
  // Waits for an active write.
  void wait();
  // Writes a pending change before it returns, for example before the exit.
  void flush();

private:
  void startWrite();

  std::filesystem::path file_;
  std::optional<SessionState> stored_;
  std::optional<SessionState> pending_;
  Clock::time_point changedAt_{};
  std::future<void> write_;
};

} // namespace ardor

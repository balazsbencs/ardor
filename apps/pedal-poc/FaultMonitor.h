#pragma once

#include "preset/RuntimeState.h"

#include <chrono>
#include <cstdint>
#include <vector>

namespace ardor {

enum class FaultAction {
  None,
  Reload,       // Build the chain again.
  StayBypassed, // The fault came back too often. The faulty block stays bypassed.
};

// Decides what to do after a DSP fault. The audio engine already passes the
// input of a faulty block, so the player has a signal in each case.
class FaultMonitor {
public:
  using Clock = std::chrono::steady_clock;
  static constexpr int kMaxReloads = 3;
  static constexpr std::chrono::seconds kWindow{60};

  // Call this one time each second with the number and the counters of the live
  // engine.
  FaultAction observe(std::uint64_t engine, std::uint64_t nonFiniteBlocks,
                      std::uint64_t backendFaults, Clock::time_point now);
  // Multiple faults while blocked share a single pending rebuild.
  void reloadSubmitted(Clock::time_point now);
  // Another preset gets the full number of reloads.
  void presetChanged();

private:
  CounterDelta nonFiniteBlocks_;
  CounterDelta backendFaults_;
  std::vector<Clock::time_point> reloads_;
};

} // namespace ardor

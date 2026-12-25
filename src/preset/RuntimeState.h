#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace ardor {

struct RuntimeTelemetry {
  uint64_t callbacks = 0;
  uint64_t overBudget = 0;
  double overBudgetPercent = 0.0;
  uint64_t callbackGaps = 0;
  double maxMs = 0.0;
  double averageMs = 0.0;
  double recentAverageMs = 0.0;
  double budgetMs = 0.0;
  double bufferFreePercent = 0.0;
  bool bypassed = false;
  uint64_t parallelWaitOverBudget = 0;
  uint64_t parallelUnderflows = 0;
  uint64_t parallelSubmissionMisses = 0;
  uint64_t pog3Recoveries = 0;
  bool pog3Bypassed = false;
  bool parallelWorkersReady = true;
  uint64_t nonFiniteBlocks = 0;
  uint64_t blockSizeMismatches = 0;
};

RuntimeTelemetry makeRuntimeTelemetry(uint64_t callbacks, uint64_t overBudget, uint64_t callbackGaps,
                                      double maxMs, double averageMs, double budgetMs, bool bypassed,
                                      uint64_t parallelWaitOverBudget = 0,
                                      uint64_t nonFiniteBlocks = 0,
                                      uint64_t blockSizeMismatches = 0,
                                      double recentAverageMs = -1.0,
                                      uint64_t parallelUnderflows = 0,
                                      uint64_t parallelSubmissionMisses = 0,
                                      bool parallelWorkersReady = true);
double recentCallbackAverageMs(uint64_t previousCallbacks, double previousTotalProcessingMs,
                               uint64_t currentCallbacks, double currentTotalProcessingMs,
                               double fallbackAverageMs);
double audioBufferFreePercent(double processingMs, double budgetMs);
std::string formatRuntimeTelemetry(const RuntimeTelemetry& telemetry);
bool writeRuntimeTelemetrySnapshot(const std::filesystem::path& path,
                                   const RuntimeTelemetry& telemetry,
                                   std::string& error);

// Gives the increase of a counter that belongs to a replaceable object. A new
// object starts at zero. source is a number that no other object has. An address
// is not sufficient, because a new object can get the address of a deleted one.
class CounterDelta {
public:
  uint64_t observe(uint64_t source, uint64_t count);

private:
  uint64_t source_ = 0;
  uint64_t previous_ = 0;
};

class RuntimeState {
public:
  // missedWorkerBlocks is the number of blocks in this period that a parallel
  // worker did not complete on time. The callback itself is not late for them.
  void observeRealtimeStats(uint64_t previousCallbacks,
                            uint64_t currentCallbacks,
                            uint64_t previousOverBudget,
                            uint64_t currentOverBudget,
                            uint64_t missedWorkerBlocks = 0);
  void clearEffectsBypass();
  void changePreset();
  bool effectsBypassed() const;

private:
  bool effectsBypassed_ = false;
  int consecutiveBadSeconds_ = 0;
  int consecutiveStableSeconds_ = 0;
};

} // namespace ardor

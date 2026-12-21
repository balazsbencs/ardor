#pragma once

#include "audio/MiniaudioBackend.h"
#include "dsp/PedalEngine.h"
#include "preset/RuntimeState.h"

#include <chrono>
#include <filesystem>

namespace ardor {

void publishRuntimeTelemetry(const std::filesystem::path& path,
                             const RuntimeTelemetry& telemetry);

void clearAudioReadyFile(const std::filesystem::path& path);
void writeAudioReadyFile(const std::filesystem::path& path);
void waitForFirstAudioCallback(const MiniaudioBackend& backend);
void recordBootTiming(const char* stage, std::chrono::steady_clock::time_point processStart);

const char* replaceResultName(EngineReplaceResult result);

enum class DeviceRecoveryResult {
  NotNeeded,
  Waiting,
  Restarted,
  Failed,
};

class DeviceRecoveryController {
public:
  bool pending() const { return pending_; }

  DeviceRecoveryResult service(MiniaudioBackend& backend,
                               PedalEngine& engine,
                               const RealtimeOptions& options);

private:
  static constexpr int kMaxAttempts = 3;
  bool pending_ = false;
  int attempts_ = 0;
  std::chrono::steady_clock::time_point nextAttempt_{};
};

} // namespace ardor

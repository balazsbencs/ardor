#include "DeviceRuntimeHelpers.h"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <system_error>
#include <thread>

namespace ardor {

void publishRuntimeTelemetry(const std::filesystem::path& path,
                             const RuntimeTelemetry& telemetry)
{
  if (path.empty()) return;
  std::string error;
  if (writeRuntimeTelemetrySnapshot(path, telemetry, error)) return;
  static bool warningPrinted = false;
  if (!warningPrinted) {
    std::cerr << "Runtime telemetry export disabled: " << error << "\n";
    warningPrinted = true;
  }
}

void clearAudioReadyFile(const std::filesystem::path& path)
{
  if (path.empty()) return;
  std::error_code ec;
  std::filesystem::remove(path, ec);
}

void writeAudioReadyFile(const std::filesystem::path& path)
{
  if (path.empty()) return;
  std::error_code ec;
  if (!path.parent_path().empty()) {
    std::filesystem::create_directories(path.parent_path(), ec);
  }
  auto temporary = path;
  temporary += ".tmp";
  {
    std::ofstream output(temporary, std::ios::trunc);
    if (!output) return;
    output << "ready\n";
    output.flush();
    if (!output) return;
  }
  std::filesystem::rename(temporary, path, ec);
  if (ec) {
    std::filesystem::remove(temporary, ec);
  }
}

bool waitForFirstAudioCallback(const MiniaudioBackend& backend)
{
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (backend.callbackCount() == 0 && !backend.deviceStopped()
         && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return backend.callbackCount() > 0 && !backend.deviceStopped();
}

bool protectFromOutOfMemoryKiller(const std::filesystem::path& scoreFile)
{
  // -1000 disables the killer for this process. A leak in the engine could then
  // stop the complete system, so keep the engine as the last choice.
  constexpr int kScore = -900;
  std::fstream file(scoreFile, std::ios::in | std::ios::out);
  if (!file) return false;
  file << kScore << std::flush;
  return static_cast<bool>(file);
}

void recordBootTiming(const char* stage, std::chrono::steady_clock::time_point processStart)
{
  const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
    std::chrono::steady_clock::now() - processStart).count();
#if defined(__linux__)
  const char* logPath = std::getenv("ARDOR_BOOT_TIMING_LOG");
  if (!logPath || !*logPath) logPath = "/run/ardor-boot-timing.log";
  std::ifstream uptimeFile("/proc/uptime");
  std::string uptime;
  if (uptimeFile >> uptime) {
    std::ofstream out(logPath, std::ios::app);
    if (out) {
      out << uptime << " " << stage << " (+" << elapsedMs << "ms)\n";
    }
  }
#endif
  if (std::getenv("ARDOR_BOOT_TIMING") != nullptr) {
    std::cerr << "[boot] " << stage << " +" << elapsedMs << "ms\n";
  }
}

const char* replaceResultName(EngineReplaceResult result)
{
  switch (result) {
  case EngineReplaceResult::Activated:
    return "activated";
  case EngineReplaceResult::Busy:
    return "another replacement is already pending";
  case EngineReplaceResult::DeviceStopped:
    return "the audio device stopped";
  case EngineReplaceResult::TimedOut:
    return "the audio callback did not acknowledge the replacement within 2 seconds";
  }
  return "unknown replacement result";
}

DeviceRecoveryResult DeviceRecoveryController::service(MiniaudioBackend& backend,
                                                       PedalEngine& engine,
                                                       const RealtimeOptions& options)
{
  if (!backend.deviceStopped()) {
    return DeviceRecoveryResult::NotNeeded;
  }

  const auto now = std::chrono::steady_clock::now();
  if (!pending_) {
    pending_ = true;
    attempts_ = 0;
    nextAttempt_ = now;
  }
  if (now < nextAttempt_) {
    return DeviceRecoveryResult::Waiting;
  }

  backend.stop();
  ++attempts_;
  std::cerr << "Attempting audio-device restart " << attempts_ << "/" << kMaxAttempts << "\n";
  if (backend.start(engine, options)) {
    pending_ = false;
    return DeviceRecoveryResult::Restarted;
  }
  if (attempts_ == kMaxAttempts) {
    pending_ = false;
    return DeviceRecoveryResult::Failed;
  }

  const auto delay = std::chrono::milliseconds(100 * (1 << (attempts_ - 1)));
  nextAttempt_ = now + delay;
  return DeviceRecoveryResult::Waiting;
}

} // namespace ardor

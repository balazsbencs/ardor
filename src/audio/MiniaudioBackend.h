#pragma once

#include "dsp/PedalEngine.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ardor {

struct MiniaudioBackendState;

enum class OutputChannel {
  Both,
  Left,
  Right
};

struct RealtimeOptions {
  uint32_t sampleRate = 48000;
  uint32_t blockSize = 64;
  bool alsaExclusive = false;
  int captureDeviceIndex = -1;
  int playbackDeviceIndex = -1;
  uint32_t inputChannel = 0;
  OutputChannel outputChannel = OutputChannel::Both;
  // Linux production runs require the callback to report SCHED_FIFO/70.
  // Development callers may explicitly opt out when they lack CAP_SYS_NICE.
  bool requireRealtimeScheduler = false;
  // The Pi product must not hide converter latency behind a requested client
  // rate. Development callers may explicitly permit a converted device.
  bool requireNativeSampleRate = false;
  // Optional Linux CPU affinity. The Buildroot image assigns the audio
  // callback and parallel-rig worker to separate Pi cores.
  int audioCpu = -1;
  // Desktop selection resolves these identifiers again at device-open time.
  // A missing selected device fails; it must never fall back to a microphone.
  std::string captureDeviceId;
  std::string playbackDeviceId;
};

struct AudioDeviceDescription {
  std::string id;
  std::string name;
};

struct AudioDeviceList {
  std::vector<AudioDeviceDescription> capture;
  std::vector<AudioDeviceDescription> playback;
};

bool enumerateAudioDevices(AudioDeviceList& devices, std::string& error);

struct RealtimeStats {
  uint64_t callbacks = 0;
  uint64_t overBudget = 0;
  // Distinct from overBudget: a gap between successive callback starts wider
  // than 1.5x the expected quantum period means the device failed to wake
  // this thread on schedule, not that this callback's own work ran long.
  uint64_t callbackGaps = 0;
  // Monotonic processing time lets the control thread derive a recent
  // one-second average without reading or resetting audio-thread counters.
  double totalProcessingMs = 0.0;
  double averageMs = 0.0;
  double maxMs = 0.0;
  double budgetMs = 0.0;
  bool schedulerCaptured = false;
  int schedulerPolicy = -1;
  int schedulerPriority = -1;
  int schedulerSetupError = 0;
  int affinitySetupError = 0;
};

enum class EngineReplaceResult {
  Activated,
  Busy,
  DeviceStopped,
  TimedOut,
};

uint32_t captureChannelCountForInput(uint32_t inputChannel);
bool hasRequiredRealtimeScheduler(const RealtimeStats& stats);

class MiniaudioBackend {
public:
  MiniaudioBackend();
  ~MiniaudioBackend();

  bool start(PedalEngine& engine, const RealtimeOptions& options);
  const std::string& lastError() const { return lastError_; }
  // Single control-thread producer. nullopt means pending. Keep both
  // engines alive until pollReplacement returns a result or stop completes.
  std::optional<EngineReplaceResult> beginReplacement(PedalEngine& engine);
  std::optional<EngineReplaceResult> pollReplacement();
  // Synchronous convenience for stopped-session workflows.
  EngineReplaceResult replaceEngine(PedalEngine& engine);
  void stop();
  uint64_t callbackCount() const;
  uint64_t overBudgetCallbackCount() const;
  uint64_t callbackGapCount() const;
  bool deviceStopped() const;
  RealtimeStats stats() const;
  // The longest callback since the last call. maxMs in stats() never decreases.
  double takeRecentMaxMs();
  // Warnings and errors of the audio driver since the last call.
  std::vector<std::string> takeDeviceMessages();
  // Host-level mute is applied after DSP while capture remains available to
  // the tuner. The callback ramps it over 10 ms to avoid a click.
  void setOutputMuted(bool muted);
  // Copies raw mono capture samples from the callback's SPSC monitor ring.
  std::size_t readCapturedInput(float* output, std::size_t capacity);
  void discardCapturedInput();

private:
  struct DriverLog;
  std::unique_ptr<DriverLog> driverLog_; // must live longer than state_
  std::unique_ptr<MiniaudioBackendState> state_;
  bool desiredOutputMuted_ = false; // control thread only; survives device recovery
  std::string lastError_;
};

} // namespace ardor

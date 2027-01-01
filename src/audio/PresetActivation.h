#pragma once

#include "audio/EngineLoader.h"
#include "audio/MiniaudioBackend.h"
#include "audio/WdwRoutingBuilder.h"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace ardor {

// The committed selection describes the engine currently audible to the user.
// It is deliberately updated only after the backend accepts the prepared engine.
struct ActivePresetSelection {
  int bank = 0;
  int slot = 0;
};

enum class PresetActivationStatus {
  Activated,
  LooperLocked,
  LooperNotPaused,
  PreparationFailed,
  BackendRejected,
};

struct PresetActivationOutcome {
  PresetActivationStatus status = PresetActivationStatus::PreparationFailed;
  EngineReplaceResult replacementResult = EngineReplaceResult::DeviceStopped;
  std::string error;

  bool activated() const noexcept { return status == PresetActivationStatus::Activated; }
};

using EngineReplaceCallback = std::function<EngineReplaceResult(PedalEngine&)>;

// Prepares and activates an in-memory draft without changing the committed
// bank/slot selection. This is the on-device live-preview path.
PresetActivationOutcome prepareAndActivateDraft(
  std::unique_ptr<PedalEngine>& liveEngine,
  const Preset& draft,
  const std::filesystem::path& dataRoot,
  const EngineLoadOptions& options,
  float masterVolume,
  const EngineReplaceCallback& replaceEngine);

// WDW counterpart to prepareAndActivateDraft.  Lane plans are already
// explicit at this boundary; the preset/UI schema can be added later without
// changing the stopped-audio activation contract.
PresetActivationOutcome prepareAndActivateWdwDraft(
  std::unique_ptr<PedalEngine>& liveEngine,
  const ChainPlan& dryPlan,
  const ChainPlan& wetPlan,
  const WdwRoutingBuildOptions& options,
  float masterVolume,
  const EngineReplaceCallback& replaceEngine,
  WdwRoutingBuildReport* report = nullptr);

struct PreparedPresetEngine {
  std::unique_ptr<PedalEngine> engine;
  std::string error;

  bool ready() const noexcept { return static_cast<bool>(engine); }
};

// Off-audio-thread preset preparation (NAM parsing/prewarm, IR convolution
// plans, worker creation). Safe to call on a background worker thread.
PreparedPresetEngine preparePresetEngine(
  const Preset& targetPreset,
  const std::filesystem::path& dataRoot,
  const EngineLoadOptions& options);

// Activates an already-prepared PedalEngine on the control thread. When
// `retiredEngine` is provided, the previous liveEngine is moved there instead
// of being destroyed synchronously on the caller thread.
PresetActivationOutcome activatePreparedPreset(
  std::unique_ptr<PedalEngine>& liveEngine,
  ActivePresetSelection& activeSelection,
  std::unique_ptr<PedalEngine> preparedEngine,
  ActivePresetSelection targetSelection,
  float masterVolume,
  const EngineReplaceCallback& replaceEngine,
  std::unique_ptr<PedalEngine>* retiredEngine = nullptr);

// Builds a complete replacement while liveEngine remains audible, then asks the
// backend to activate it. Preparation or backend failure leaves both liveEngine
// and activeSelection unchanged. DeviceStopped is returned to the caller so it
// can requeue the requested slot after its normal device-recovery path.
PresetActivationOutcome prepareAndActivatePreset(
  std::unique_ptr<PedalEngine>& liveEngine,
  ActivePresetSelection& activeSelection,
  const Preset& targetPreset,
  ActivePresetSelection targetSelection,
  const std::filesystem::path& dataRoot,
  const EngineLoadOptions& options,
  float masterVolume,
  const EngineReplaceCallback& replaceEngine);

struct AsyncPresetRequest {
  ActivePresetSelection selection;
  std::filesystem::path dataRoot;
  EngineLoadOptions options;
  std::string applyId;
  std::string sceneId;
  std::string revision;
  std::optional<Preset> presetOverride;
};

struct AsyncPresetPreparationResult {
  std::uint64_t token = 0;
  ActivePresetSelection selection;
  std::string applyId;
  std::string sceneId;
  std::string revision;
  std::string loadedRevision;
  Preset preset;
  std::unique_ptr<PedalEngine> engine;
  std::string error;
  bool superseded = false;
  bool loadFailed = false;
  bool prewarmed = false;
};

// Dedicated background worker for preset loading, NAM/IR preparation, and
// off-thread destruction of retired engines. Coalesces rapid switch requests
// (latest-wins) so the touchscreen, footswitches, MIDI, and expression loop
// stay responsive while heavy captures parse and prewarm.
class AsyncPresetPreparer {
public:
  AsyncPresetPreparer();
  ~AsyncPresetPreparer();
  AsyncPresetPreparer(const AsyncPresetPreparer&) = delete;
  AsyncPresetPreparer& operator=(const AsyncPresetPreparer&) = delete;

  std::uint64_t submit(AsyncPresetRequest request,
                       std::vector<AsyncPresetRequest>* superseded = nullptr);
  // Zero means player work is still outstanding, including unpolled results.
  std::uint64_t trySubmitRecovery(AsyncPresetRequest request);
  // Prepare unused slots only while no foreground work is queued.
  void prewarmBank(ActivePresetSelection active, const std::filesystem::path& dataRoot,
                   const EngineLoadOptions& options);
  void cancelPending(std::vector<AsyncPresetRequest>* superseded = nullptr);
  std::optional<AsyncPresetPreparationResult> pollResult();
  void retireEngine(std::unique_ptr<PedalEngine> engine);
  bool busy() const;

private:
  struct QueuedRequest {
    std::uint64_t token = 0;
    AsyncPresetRequest request;
  };

  void workerLoop();

  mutable std::mutex mutex_;
  std::condition_variable cv_;
  bool stop_ = false;
  bool inFlight_ = false;
  std::uint64_t latestToken_ = 0;
  std::optional<QueuedRequest> pending_;
  std::deque<AsyncPresetRequest> warmQueue_;
  std::deque<AsyncPresetPreparationResult> completed_;
  std::vector<std::unique_ptr<PedalEngine>> retired_;
  std::thread worker_;
};

// Recalls a saved loop as one prepared unit: stored preset, preallocated loop
// memory, and decoded track audio. The current engine remains audible unless
// the complete candidate is accepted by the backend. The current session must
// already be paused so Save/Load never silently interrupts a performance.
PresetActivationOutcome prepareAndActivateLoopSession(
  std::unique_ptr<PedalEngine>& liveEngine,
  const Preset& storedPreset,
  const LooperPausedSessionView& storedSession,
  const std::filesystem::path& dataRoot,
  const EngineLoadOptions& options,
  std::size_t looperMemoryBudgetBytes,
  float masterVolume,
  const EngineReplaceCallback& replaceEngine);

} // namespace ardor

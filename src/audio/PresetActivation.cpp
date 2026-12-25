#include "audio/PresetActivation.h"
#include "preset/PresetStore.h"
#include "dsp/PreparedAssetCache.h"

#include <array>

#include <algorithm>
#include <cmath>
#include <exception>
#include <utility>

namespace ardor {

PresetActivationOutcome prepareAndActivateDraft(
  std::unique_ptr<PedalEngine>& liveEngine,
  const Preset& draft,
  const std::filesystem::path& dataRoot,
  const EngineLoadOptions& options,
  float masterVolume,
  const EngineReplaceCallback& replaceEngine)
{
  PresetActivationOutcome outcome;
  if (liveEngine && liveEngine->looperSessionOpen()) {
    outcome.status = PresetActivationStatus::LooperLocked;
    outcome.error = "close the loop session before changing presets";
    return outcome;
  }
  auto nextEngine = std::make_unique<PedalEngine>();
  try {
    if (!prepareFreshPreset(*nextEngine, draft, dataRoot, options, outcome.error)) {
      outcome.status = PresetActivationStatus::PreparationFailed;
      return outcome;
    }
  } catch (const std::exception& exception) {
    outcome.error = exception.what();
    outcome.status = PresetActivationStatus::PreparationFailed;
    return outcome;
  }

  nextEngine->setMasterVolume(std::isfinite(masterVolume) ? std::max(0.0f, masterVolume) : 1.0f);
  outcome.replacementResult = replaceEngine(*nextEngine);
  if (outcome.replacementResult != EngineReplaceResult::Activated) {
    outcome.status = PresetActivationStatus::BackendRejected;
    return outcome;
  }

  liveEngine = std::move(nextEngine);
  outcome.status = PresetActivationStatus::Activated;
  return outcome;
}

PresetActivationOutcome prepareAndActivateWdwDraft(
  std::unique_ptr<PedalEngine>& liveEngine,
  const ChainPlan& dryPlan,
  const ChainPlan& wetPlan,
  const WdwRoutingBuildOptions& options,
  float masterVolume,
  const EngineReplaceCallback& replaceEngine,
  WdwRoutingBuildReport* report)
{
  PresetActivationOutcome outcome;
  if (liveEngine && liveEngine->looperSessionOpen()) {
    outcome.status = PresetActivationStatus::LooperLocked;
    outcome.error = "close the loop session before changing presets";
    return outcome;
  }

  auto nextEngine = std::make_unique<PedalEngine>();
  WdwRoutingBuildReport localReport;
  try {
    if (!prepareFreshWdwRouting(*nextEngine, dryPlan, wetPlan, options, localReport, outcome.error)) {
      outcome.status = PresetActivationStatus::PreparationFailed;
      return outcome;
    }
  } catch (const std::exception& exception) {
    outcome.error = exception.what();
    outcome.status = PresetActivationStatus::PreparationFailed;
    return outcome;
  }
  if (report) *report = localReport;

  nextEngine->setMasterVolume(
    std::isfinite(masterVolume) ? std::max(0.0f, masterVolume) : 1.0f);
  outcome.replacementResult = replaceEngine(*nextEngine);
  if (outcome.replacementResult != EngineReplaceResult::Activated) {
    outcome.status = PresetActivationStatus::BackendRejected;
    return outcome;
  }

  liveEngine = std::move(nextEngine);
  outcome.status = PresetActivationStatus::Activated;
  return outcome;
}

PreparedPresetEngine preparePresetEngine(
  const Preset& targetPreset,
  const std::filesystem::path& dataRoot,
  const EngineLoadOptions& options)
{
  PreparedPresetEngine prepared;
  auto nextEngine = std::make_unique<PedalEngine>();
  try {
    if (!prepareFreshPreset(*nextEngine, targetPreset, dataRoot, options, prepared.error)) {
      return prepared;
    }
  } catch (const std::exception& exception) {
    prepared.error = exception.what();
    return prepared;
  }
  prepared.engine = std::move(nextEngine);
  return prepared;
}

PresetActivationOutcome activatePreparedPreset(
  std::unique_ptr<PedalEngine>& liveEngine,
  ActivePresetSelection& activeSelection,
  std::unique_ptr<PedalEngine> preparedEngine,
  ActivePresetSelection targetSelection,
  float masterVolume,
  const EngineReplaceCallback& replaceEngine,
  std::unique_ptr<PedalEngine>* retiredEngine)
{
  PresetActivationOutcome outcome;
  if (liveEngine && liveEngine->looperSessionOpen()) {
    outcome.status = PresetActivationStatus::LooperLocked;
    outcome.error = "close the loop session before changing presets";
    if (retiredEngine) *retiredEngine = std::move(preparedEngine);
    return outcome;
  }
  if (!preparedEngine) {
    outcome.status = PresetActivationStatus::PreparationFailed;
    outcome.error = "prepared engine is missing";
    return outcome;
  }

  preparedEngine->setMasterVolume(
    std::isfinite(masterVolume) ? std::max(0.0f, masterVolume) : 1.0f);
  outcome.replacementResult = replaceEngine(*preparedEngine);
  if (outcome.replacementResult != EngineReplaceResult::Activated) {
    outcome.status = PresetActivationStatus::BackendRejected;
    if (retiredEngine) *retiredEngine = std::move(preparedEngine);
    return outcome;
  }

  if (retiredEngine) {
    *retiredEngine = std::move(liveEngine);
  }
  liveEngine = std::move(preparedEngine);
  activeSelection = targetSelection;
  outcome.status = PresetActivationStatus::Activated;
  return outcome;
}

PresetActivationOutcome prepareAndActivatePreset(
  std::unique_ptr<PedalEngine>& liveEngine,
  ActivePresetSelection& activeSelection,
  const Preset& targetPreset,
  ActivePresetSelection targetSelection,
  const std::filesystem::path& dataRoot,
  const EngineLoadOptions& options,
  float masterVolume,
  const EngineReplaceCallback& replaceEngine)
{
  PresetActivationOutcome outcome;
  if (liveEngine && liveEngine->looperSessionOpen()) {
    outcome.status = PresetActivationStatus::LooperLocked;
    outcome.error = "close the loop session before changing presets";
    return outcome;
  }
  auto prepared = preparePresetEngine(targetPreset, dataRoot, options);
  if (!prepared.ready()) {
    outcome.status = PresetActivationStatus::PreparationFailed;
    outcome.error = std::move(prepared.error);
    return outcome;
  }
  return activatePreparedPreset(liveEngine, activeSelection, std::move(prepared.engine),
                                targetSelection, masterVolume, replaceEngine);
}

namespace {

// Record every file used by the same chain plans as the loader, including
// the implicit wah table and the nested dual-amp, dual-rig and WDW lanes.
struct BankKey {
  int bank;
  std::filesystem::path root;
  EngineLoadOptions options;
  nlohmann::json preset;
  std::vector<AssetVersion> assets;
  bool operator==(const BankKey&) const = default;
};

std::optional<BankKey> bankKey(const AsyncPresetRequest& request, const Preset& preset)
{
  const auto& root = request.dataRoot;
  BankKey key{request.selection.bank, std::filesystem::canonical(root), request.options,
              toJson(preset), {}};
  const auto record = [&](const std::filesystem::path& path) {
    if (path.empty()) return true;
    auto version = assetVersion(path);
    if (!version) return false;
    const auto relative = version->path.lexically_relative(key.root);
    if (relative.empty() || *relative.begin() == "..") return false;
    key.assets.push_back(std::move(*version));
    return true;
  };
  const auto visit = [&](auto&& self, const std::vector<ChainBlockPlan>& blocks) -> bool {
    for (const auto& block : blocks) {
      if (block.status == ChainBlockStatus::Disabled) continue;
      if (block.status != ChainBlockStatus::Ready) return false;
      // Assetless blocks have dataRoot / "" as their plan path.
      if ((block.type == "nam" || block.type == "namPedal" || block.type == "cab"
           || block.type == "irreverb" || block.type == "wah") && !record(block.assetPath))
        return false;
      for (const auto& lane : block.dualAmpLanes)
        if (!record(lane.modelPath) || !record(lane.cabPath)) return false;
      for (const auto& lane : block.lanes)
        if (!self(self, lane)) return false;
    }
    return true;
  };
  if (preset.wdw) {
    for (const auto* lane : {&preset.wdw->dry, &preset.wdw->wet}) {
      auto plan = buildChainPlanForBlocks(preset.global, lane->blocks, root, preset.midiBindings,
                                          preset.sceneSet ? &*preset.sceneSet : nullptr);
      if (!visit(visit, plan.blocks)) return {};
    }
  } else if (!visit(visit, buildChainPlan(preset, root).blocks)) return {};
  return key;
}

} // namespace

void AsyncPresetPreparer::prewarmBank(ActivePresetSelection active,
                                      const std::filesystem::path& dataRoot,
                                      const EngineLoadOptions& options)
{
  {
    std::lock_guard lock(mutex_);
    warmQueue_.clear();
    for (int slot = 0; slot < 4; ++slot) {
      if (slot != active.slot) warmQueue_.push_back({{active.bank, slot}, dataRoot, options});
    }
  }
  cv_.notify_one();
}

AsyncPresetPreparer::AsyncPresetPreparer()
  : worker_([this] { workerLoop(); })
{
}

AsyncPresetPreparer::~AsyncPresetPreparer()
{
  std::vector<std::unique_ptr<PedalEngine>> leftovers;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stop_ = true;
    pending_.reset();
    for (auto& result : completed_) {
      if (result.engine) leftovers.push_back(std::move(result.engine));
    }
    completed_.clear();
  }
  cv_.notify_one();
  if (worker_.joinable()) {
    worker_.join();
  }
  leftovers.clear();
}

std::uint64_t AsyncPresetPreparer::submit(AsyncPresetRequest request,
                                          std::vector<AsyncPresetRequest>* superseded)
{
  std::uint64_t token = 0;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    token = ++latestToken_;
    if (pending_.has_value()) {
      if (superseded) superseded->push_back(std::move(pending_->request));
      pending_.reset();
    }
    for (auto& item : completed_) {
      if (!item.superseded) {
        item.superseded = true;
        if (item.engine) {
          retired_.push_back(std::move(item.engine));
        }
        if (superseded && !item.applyId.empty()) {
          AsyncPresetRequest replaced;
          replaced.selection = item.selection;
          replaced.applyId = item.applyId;
          replaced.sceneId = item.sceneId;
          replaced.revision = item.revision;
          superseded->push_back(std::move(replaced));
          item.applyId.clear();
        }
      }
    }
    pending_ = QueuedRequest{token, std::move(request)};
  }
  cv_.notify_one();
  return token;
}

std::uint64_t AsyncPresetPreparer::trySubmitRecovery(AsyncPresetRequest request)
{
  std::lock_guard lock(mutex_);
  if (inFlight_ || pending_ || !completed_.empty() || !warmQueue_.empty()) return 0;
  pending_ = QueuedRequest{++latestToken_, std::move(request)};
  cv_.notify_one();
  return latestToken_;
}

void AsyncPresetPreparer::cancelPending(std::vector<AsyncPresetRequest>* superseded)
{
  {
    std::lock_guard<std::mutex> lock(mutex_);
    ++latestToken_;
    if (pending_.has_value()) {
      if (superseded) superseded->push_back(std::move(pending_->request));
      pending_.reset();
    }
    for (auto& item : completed_) {
      if (!item.superseded) {
        item.superseded = true;
        if (item.engine) {
          retired_.push_back(std::move(item.engine));
        }
        if (superseded && !item.applyId.empty()) {
          AsyncPresetRequest replaced;
          replaced.selection = item.selection;
          replaced.applyId = item.applyId;
          replaced.sceneId = item.sceneId;
          replaced.revision = item.revision;
          superseded->push_back(std::move(replaced));
          item.applyId.clear();
        }
      }
    }
  }
  cv_.notify_one();
}

std::optional<AsyncPresetPreparationResult> AsyncPresetPreparer::pollResult()
{
  std::lock_guard<std::mutex> lock(mutex_);
  while (!completed_.empty()) {
    auto item = std::move(completed_.front());
    completed_.pop_front();
    // Skip superseded entries that have no applyId to report back.
    if (item.superseded && item.applyId.empty()) {
      continue;
    }
    return item;
  }
  return std::nullopt;
}

void AsyncPresetPreparer::retireEngine(std::unique_ptr<PedalEngine> engine)
{
  if (!engine) return;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    retired_.push_back(std::move(engine));
  }
  cv_.notify_one();
}

bool AsyncPresetPreparer::busy() const
{
  std::lock_guard<std::mutex> lock(mutex_);
  return inFlight_ || pending_.has_value() || !warmQueue_.empty();
}

void AsyncPresetPreparer::workerLoop()
{
  // Worker-only ownership. A hit consumes a pristine engine. Never recycle
  // a retired program with live edits, looper state or delay history.
  struct Slot {
    std::optional<BankKey> key;
    std::unique_ptr<PedalEngine> engine;
  };
  std::array<Slot, 4> bank;
  for (;;) {
    std::vector<std::unique_ptr<PedalEngine>> toDestroy;
    std::optional<QueuedRequest> current;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      cv_.wait(lock, [this] {
        return stop_ || pending_ || !retired_.empty() || !warmQueue_.empty();
      });
      if (!retired_.empty()) {
        toDestroy.swap(retired_);
      }
      if (!stop_ && pending_.has_value()) {
        current = std::move(pending_);
        pending_.reset();
        inFlight_ = true;
      } else if (!stop_ && !warmQueue_.empty()) {
        current = QueuedRequest{0, std::move(warmQueue_.front())};
        warmQueue_.pop_front();
        inFlight_ = true;
      } else if (stop_) {
        // Destroy any remaining retired engines outside the lock before exiting.
        lock.unlock();
        toDestroy.clear();
        return;
      }
    }
    // Destroy retired engines outside the lock so submit()/pollResult() never block.
    toDestroy.clear();

    if (!current.has_value()) {
      continue;
    }

    AsyncPresetPreparationResult result;
    result.token = current->token;
    result.selection = current->request.selection;
    result.applyId = current->request.applyId;
    result.sceneId = current->request.sceneId;
    result.revision = current->request.revision;

    const bool warming = current->token == 0;
    const bool fromStore = !current->request.presetOverride;
    bool loadedOk = false;
    Preset activationPreset;
    try {
      if (current->request.presetOverride.has_value()) {
        result.preset = std::move(*current->request.presetOverride);
      } else {
        PresetStore store(current->request.dataRoot);
        result.preset = store.loadOrEmpty({result.selection.bank, result.selection.slot},
                                          &result.loadedRevision);
        if (!current->request.revision.empty()
            && result.loadedRevision != current->request.revision) {
          throw std::runtime_error("Preset changed before Apply. Reload it and try again.");
        }
      }
      activationPreset = result.preset;
      if (!current->request.sceneId.empty()) {
        if (!activationPreset.sceneSet
            || std::none_of(activationPreset.sceneSet->scenes.begin(),
                            activationPreset.sceneSet->scenes.end(),
                            [&](const auto& scene) {
                              return scene.id == current->request.sceneId;
                            })) {
          throw std::runtime_error("Scene does not exist in this preset revision.");
        }
        activationPreset.sceneSet->defaultSceneId = current->request.sceneId;
      }
      loadedOk = true;
    } catch (const std::exception& exception) {
      result.loadFailed = true;
      result.error = exception.what();
    }

    bool alreadySuperseded = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      alreadySuperseded = stop_ || (warming ? pending_.has_value() : current->token != latestToken_);
    }

    if (loadedOk && !alreadySuperseded) {
      const auto& request = current->request;
      const auto index = static_cast<std::size_t>(result.selection.slot);
      auto* slot = fromStore && index < bank.size() ? &bank[index] : nullptr;
      try {
        auto key = slot && (warming || slot->engine) ? bankKey(request, activationPreset) : std::nullopt;
        if (key && slot->engine && slot->key == key) {
          if (!warming) {
            result.engine = std::move(slot->engine);
            result.prewarmed = true;
          }
        } else {
          if (slot) *slot = {};
          if (!warming || key) {
            auto prepared = preparePresetEngine(activationPreset, request.dataRoot, request.options);
            if (!warming) {
              result.engine = std::move(prepared.engine);
              result.error = std::move(prepared.error);
            } else if (prepared.ready() && bankKey(request, activationPreset) == key) {
              *slot = {std::move(key), std::move(prepared.engine)};
            }
          }
        }
      } catch (const std::exception& exception) {
        result.error = exception.what();
      }
    }

    std::unique_ptr<PedalEngine> discardedEngine;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      inFlight_ = false;
      if (warming) continue;
      if (stop_) {
        discardedEngine = std::move(result.engine);
      } else if (current->token != latestToken_) {
        result.superseded = true;
        discardedEngine = std::move(result.engine);
        if (!result.applyId.empty()) {
          completed_.push_back(std::move(result));
        }
      } else {
        completed_.push_back(std::move(result));
      }
    }
    discardedEngine.reset();
  }
}

PresetActivationOutcome prepareAndActivateLoopSession(
  std::unique_ptr<PedalEngine>& liveEngine,
  const Preset& storedPreset,
  const LooperPausedSessionView& storedSession,
  const std::filesystem::path& dataRoot,
  const EngineLoadOptions& options,
  std::size_t looperMemoryBudgetBytes,
  float masterVolume,
  const EngineReplaceCallback& replaceEngine)
{
  PresetActivationOutcome outcome;
  if (!liveEngine || !liveEngine->pausedLooperSessionView().has_value()) {
    outcome.status = PresetActivationStatus::LooperNotPaused;
    outcome.error = "stop all tracks before loading a loop";
    return outcome;
  }

  auto nextEngine = std::make_unique<PedalEngine>();
  try {
    if (!prepareFreshPreset(*nextEngine, storedPreset, dataRoot, options, outcome.error)
        || !nextEngine->prepareLooper(looperMemoryBudgetBytes, outcome.error)
        || !nextEngine->restorePausedLooperSession(storedSession, outcome.error)) {
      outcome.status = PresetActivationStatus::PreparationFailed;
      return outcome;
    }
  } catch (const std::exception& exception) {
    outcome.error = exception.what();
    outcome.status = PresetActivationStatus::PreparationFailed;
    return outcome;
  }
  nextEngine->setMasterVolume(
    std::isfinite(masterVolume) ? std::max(0.0f, masterVolume) : 1.0f);
  outcome.replacementResult = replaceEngine(*nextEngine);
  if (outcome.replacementResult != EngineReplaceResult::Activated) {
    outcome.status = PresetActivationStatus::BackendRejected;
    return outcome;
  }

  liveEngine = std::move(nextEngine);
  outcome.status = PresetActivationStatus::Activated;
  return outcome;
}

} // namespace ardor

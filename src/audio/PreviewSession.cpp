#include "audio/PreviewSession.h"
#include "preset/PresetStore.h"
#include "preset/ScenePlan.h"
#include <random>
#include <sstream>

namespace ardor {
namespace {
std::string identity()
{
  std::random_device random;
  std::ostringstream result;
  result << std::hex;
  for (int i = 0; i < 4; ++i) result << random();
  return result.str();
}
using Json = nlohmann::json;
Json failure(const std::string& code, const std::string& message)
{
  return {{"type", "error"}, {"code", code}, {"message", message}};
}
}

PreviewSession::PreviewSession(const std::filesystem::path& root, const EngineLoadOptions& options,
                               const std::filesystem::path& runtimeDir)
  : root_(root), options_(options), socket_(root, runtimeDir), activationId_(identity()) {}

void PreviewSession::restore()
{
  if (!active_) return;
  std::string error;
  if (!catalog_->apply(*engine_, audibleSound_, baseSound_, scene_, error, &baseline_)) {
    // All values were admitted on the same prepared engine. A busy scene
    // mailbox can be retried on the next management tick.
    ended_ = error;
    return;
  }
  active_ = false;
}

void PreviewSession::interrupt(const std::string& reason)
{
  restore();
  ended_ = reason;
  socket_.closeClient(reason);
}

void PreviewSession::poll(PedalEngine& engine, Preset& preset, std::string& revision,
                          int bank, int slot, std::size_t scene, const std::string& blocked,
                          const std::vector<PresetSceneTarget>& performance)
{
  if (engine_ != &engine) {
    // The old engine has already been retired. Never restore into its replacement.
    active_ = false;
    socket_.closeClient();
    engine_ = &engine;
    activationId_ = identity();
    ended_.clear();
  } else if (active_ && (scene_ != scene || !blocked.empty())) {
    interrupt(blocked.empty() ? "The audible scene changed" : blocked);
  }
  if (!active_ && scene_ != scene) scene_ = scene;
  if (!active_ && !ended_.empty()) catalog_.reset();
  performance_ = performance;
  socket_.poll([&](const Json& request) {
    try {
      return handle(request, preset, revision, bank, slot, blocked);
    } catch (const std::exception& error) {
      restore();
      return failure("invalid_preview", error.what());
    }
  }, [&] { restore(); });
  // An unsuccessful restoration must remain owned and be retried.
  if (active_ && !ended_.empty()) restore();
}

std::vector<PresetSceneTarget> PreviewSession::performanceTargets() const
{
  auto result = performance_;
  const auto find = [&](const auto& self, const std::vector<PresetBlock>& blocks,
                        const std::string& id) -> const PresetBlock* {
    for (const auto& block : blocks) {
      if (block.id == id) return &block;
      for (const auto& lane : block.lanes)
        if (const auto* child = self(self, lane, id)) return child;
    }
    return nullptr;
  };
  for (auto& target : result) {
    const auto* block = find(find, audibleSound_.blocks, target.blockId);
    if (!block && audibleSound_.wdw) {
      block = find(find, audibleSound_.wdw->dry.blocks, target.blockId);
      if (!block) block = find(find, audibleSound_.wdw->wet.blocks, target.blockId);
    }
    if (!block) continue;
    if (target.target == PresetSceneTargetType::BlockEnabled) target.value = block->enabled;
    else if (block->params.contains(target.parameter)) target.value = block->params.at(target.parameter);
  }
  return result;
}

Preset PreviewSession::soundFor(const Preset& draft) const
{
  Preset authored = baseline_, candidate = draft;
  std::string error;
  if (baseline_.sceneSet) {
    if (!flattenPresetScene(baseline_, scene_, authored, error)
        || !flattenPresetScene(draft, scene_, candidate, error)) throw std::runtime_error(error);
  }
  const auto changes = Json::diff(catalog_->normalize(authored), catalog_->normalize(candidate));
  return presetFromJson(catalog_->normalize(baseSound_).patch(changes));
}

Json PreviewSession::handle(const Json& request, Preset& preset, std::string& revision,
                            int bank, int slot, const std::string& blocked)
{
  const auto type = request.at("type").get<std::string>();
  if (type == "hello") {
    return {{"type", "ready"}, {"activationId", activationId_}, {"bank", bank}, {"slot", slot},
            {"revision", revision}, {"scene", scene_}, {"blocked", blocked}};
  }
  if (type == "begin") {
    if (active_) return failure("preview_busy", "A preview session is already active");
    if (!blocked.empty()) return failure("preview_blocked", blocked);
    if (request.value("activationId", "") != activationId_
        || request.value("revision", "") != revision
        || request.value("bank", -1) != bank || request.value("slot", -1) != slot)
      return failure("stale_activation", "Load this saved preset on the pedal before previewing");
    std::string storedRevision;
    const auto stored = PresetStore(root_).load({bank, slot}, &storedRevision);
    if (storedRevision != revision || toJson(stored) != toJson(preset))
      return failure("preset_changed", "Reload the saved preset before starting preview");
    catalog_ = std::make_unique<PreviewPreset>(preset, root_);
    baseline_ = presetFromJson(catalog_->normalize(preset));
    audible_ = baseline_;
    baseSound_ = baseline_;
    std::string flattenError;
    if (baseline_.sceneSet && !flattenPresetScene(baseline_, scene_, baseSound_, flattenError))
      return failure("invalid_scene", flattenError);
    // MIDI/expression targets are already audible when preview starts. Preserve
    // them until the draft explicitly changes that value.
    const auto applyPerformance = [&](const auto& self, std::vector<PresetBlock>& blocks,
                                      const PresetSceneTarget& target) -> void {
      for (auto& block : blocks) {
        if (block.id == target.blockId) {
          if (target.target == PresetSceneTargetType::BlockEnabled) block.enabled = target.value.get<bool>();
          else block.params[target.parameter] = target.value;
        }
        for (auto& lane : block.lanes) self(self, lane, target);
      }
    };
    for (const auto& target : performance_) {
      applyPerformance(applyPerformance, baseSound_.blocks, target);
      if (baseSound_.wdw) {
        applyPerformance(applyPerformance, baseSound_.wdw->dry.blocks, target);
        applyPerformance(applyPerformance, baseSound_.wdw->wet.blocks, target);
      }
    }
    audibleSound_ = baseSound_;
    sessionId_ = identity();
    sequence_ = 0;
    lastRequest_ = nullptr;
    ended_.clear();
    active_ = true;
    return {{"type", "started"}, {"sessionId", sessionId_}, {"activationId", activationId_},
            {"sequence", 0}, {"controls", catalog_->controls()}};
  }
  if (!active_ || request.value("sessionId", "") != sessionId_
      || request.value("activationId", "") != activationId_)
    return failure("preview_ended", "The preview session ended. Start a new preview.");
  if (type == "heartbeat") return {{"type", "alive"}, {"sequence", sequence_}};
  if (type == "stop") {
    restore();
    if (active_) return failure("restore_pending", "Waiting to restore preview targets");
    return {{"type", "stopped"}};
  }
  if (type == "update") {
    const auto sequence = request.at("sequence").get<std::uint64_t>();
    if (sequence == sequence_ && request == lastRequest_)
      return {{"type", "applied"}, {"sequence", sequence_}};
    if (sequence <= sequence_ || sequence > 9007199254740991ULL)
      return failure("stale_sequence", "Preview updates must have increasing sequence numbers");
    const auto candidate = presetFromJson(request.at("preset"));
    const auto normalized = catalog_->normalize(candidate);
    std::string error;
    if (!catalog_->validate(catalog_->normalize(baseline_), normalized, error))
      return failure("unsupported_change", error);
    const auto next = presetFromJson(normalized);
    const auto nextSound = soundFor(next);
    if (!catalog_->apply(*engine_, audibleSound_, nextSound, scene_, error, &baseline_)) {
      // Roll back any setters already published by this batch.
      std::string rollbackError;
      catalog_->apply(*engine_, nextSound, audibleSound_, scene_, rollbackError, &baseline_);
      return failure("preview_rejected", error);
    }
    audible_ = next;
    audibleSound_ = nextSound;
    sequence_ = sequence;
    lastRequest_ = request;
    return {{"type", "applied"}, {"sequence", sequence_}};
  }
  if (type == "checkpoint") {
    if (request.at("sequence").get<std::uint64_t>() != sequence_)
      return failure("stale_sequence", "Wait for the final preview update before saving");
    std::string savedRevision;
    auto saved = PresetStore(root_).load({bank, slot}, &savedRevision);
    if (savedRevision != request.value("revision", "")
        || catalog_->normalize(saved) != catalog_->normalize(audible_))
      return failure("checkpoint_conflict", "The saved document differs from the audible preview");
    std::string error;
    if (saved.sceneSet && !publishPresetSceneBank(*engine_, saved, options_, error))
      return failure("checkpoint_rejected", error);
    preset = std::move(saved);
    revision = savedRevision;
    baseline_ = audible_;
    baseSound_ = audibleSound_;
    return {{"type", "checkpointed"}, {"revision", revision}, {"sequence", sequence_}};
  }
  return failure("unknown_message", "Unknown preview operation");
}
} // namespace ardor

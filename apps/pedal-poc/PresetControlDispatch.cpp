#include "PresetControlDispatch.h"

#include "equalizer/EqParameters.h"

#include <algorithm>
#include <iterator>

namespace ardor {

const PresetBlock* findPresetBlock(const std::vector<PresetBlock>& blocks, std::string_view id)
{
  for (const auto& block : blocks) {
    if (block.id == id) return &block;
    for (const auto& lane : block.lanes) {
      if (const auto* nested = findPresetBlock(lane, id)) return nested;
    }
  }
  return nullptr;
}

PresetBlock* findPresetBlock(std::vector<PresetBlock>& blocks, std::string_view id)
{
  for (auto& block : blocks) {
    if (block.id == id) return &block;
    for (auto& lane : block.lanes) {
      if (auto* nested = findPresetBlock(lane, id)) return nested;
    }
  }
  return nullptr;
}

const PresetBlock* findPresetBlock(const Preset& preset, std::string_view id)
{
  if (const auto* block = findPresetBlock(preset.blocks, id)) return block;
  if (!preset.wdw) return nullptr;
  if (const auto* block = findPresetBlock(preset.wdw->dry.blocks, id)) return block;
  return findPresetBlock(preset.wdw->wet.blocks, id);
}

PresetBlock* findPresetBlock(Preset& preset, std::string_view id)
{
  if (auto* block = findPresetBlock(preset.blocks, id)) return block;
  if (!preset.wdw) return nullptr;
  if (auto* block = findPresetBlock(preset.wdw->dry.blocks, id)) return block;
  return findPresetBlock(preset.wdw->wet.blocks, id);
}

bool applyPresetParameterValue(
  PedalEngine& engine, const Preset& preset,
  const std::string& blockId, const std::string& parameter, float value,
  bool requireEnabled)
{
  const auto* block = findPresetBlock(preset, blockId);
  if (block == nullptr || (requireEnabled && !block->enabled)) return false;
  if (block->type == "mod" || block->type == "delay" || block->type == "reverb") {
    return engine.setDaisyParameter(block->id, parameter, value);
  }
  if (block->type == "eq" && isConsoleEqMode(block->params)) {
    return engine.setConsoleEqParameter(block->id, parameter, value);
  }
  if (block->type == "dynamics") {
    const auto mode = block->params.value("mode", std::string{});
    if (mode == "compressor") {
      return engine.setCompressorParameter(block->id, parameter, value);
    }
    if (mode == "noise_gate") {
      return engine.setNoiseGateParameter(block->id, parameter, value);
    }
    if (mode == "transient_shaper") {
      return engine.setTransientShaperParameter(block->id, parameter, value);
    }
    return false;
  }
  if (block->type == "wah") {
    if (parameter == "position" || parameter == "level") {
      return engine.setWahParameter(block->id, parameter, value);
    }
    return false;
  }
  if (block->type == "distortion") {
    return engine.setDistortionParameter(block->id, parameter, value);
  }
  if (block->type == "stereo") {
    return engine.setStereoWidenerParameter(block->id, parameter, value);
  }
  if (block->type == "irreverb") {
    return engine.setIrReverbParameter(block->id, parameter, value);
  }
  if (block->type == "cab") {
    return engine.setCabParameter(block->id, parameter, value);
  }
  if (block->type == "nam" || block->type == "namPedal") {
    return engine.setNamBlockParameter(block->id, parameter, value);
  }
  return false;
}

bool applyExpressionPosition(PedalEngine& engine, const Preset& preset, float position)
{
  if (!preset.expression.has_value()) return true;
  const auto& assignment = *preset.expression;
  return applyPresetParameterValue(
    engine, preset, assignment.blockId, assignment.parameter,
    expressionValueAt(assignment, position), true);
}

bool applyPresetMidiValue(
  PedalEngine& engine, const Preset& preset, const PresetMidiValue& mapped)
{
  const auto& action = mapped.action;
  const auto* block = findPresetBlock(preset, action.blockId);
  if (block == nullptr) return false;
  if (action.target == PresetMidiTargetType::BlockEnabled) {
    return engine.setBlockEnabled(block->id, mapped.value >= 0.5f);
  }
  // Parameter mappings intentionally remain live even when a scene has just
  // bypassed the block; the new target is ready when that block is enabled.
  return applyPresetParameterValue(
    engine, preset, action.blockId, action.parameter, mapped.value, false);
}

std::optional<std::size_t> sceneTargetIndex(
  const Preset& preset, const std::string& blockId, const std::string& parameter,
  PresetSceneTargetType type)
{
  if (!preset.sceneSet) return std::nullopt;
  const auto& targets = preset.sceneSet->scenes[0].targets;
  const auto found = std::find_if(targets.begin(), targets.end(), [&](const auto& target) {
    return target.target == type && target.blockId == blockId
      && (type == PresetSceneTargetType::BlockEnabled
          || target.parameter == parameter);
  });
  if (found == targets.end()) return std::nullopt;
  return static_cast<std::size_t>(std::distance(targets.begin(), found));
}

std::optional<float> sceneParameterValue(
  const PresetScene& scene, const std::string& blockId, const std::string& parameter)
{
  const auto found = std::find_if(scene.targets.begin(), scene.targets.end(),
    [&](const auto& target) {
      return target.target == PresetSceneTargetType::Parameter
        && target.blockId == blockId && target.parameter == parameter;
    });
  if (found == scene.targets.end() || !found->value.is_number()) return std::nullopt;
  return found->value.get<float>();
}

} // namespace ardor

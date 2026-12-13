#pragma once

#include "control/Midi.h"
#include "dsp/PedalEngine.h"
#include "preset/Preset.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ardor {

const PresetBlock* findPresetBlock(const std::vector<PresetBlock>& blocks, std::string_view id);
PresetBlock* findPresetBlock(std::vector<PresetBlock>& blocks, std::string_view id);
const PresetBlock* findPresetBlock(const Preset& preset, std::string_view id);
PresetBlock* findPresetBlock(Preset& preset, std::string_view id);

bool applyPresetParameterValue(
  PedalEngine& engine, const Preset& preset,
  const std::string& blockId, const std::string& parameter, float value,
  bool requireEnabled);

bool applyExpressionPosition(PedalEngine& engine, const Preset& preset, float position);

bool applyPresetMidiValue(
  PedalEngine& engine, const Preset& preset, const PresetMidiValue& mapped);

std::optional<std::size_t> sceneTargetIndex(
  const Preset& preset, const std::string& blockId, const std::string& parameter,
  PresetSceneTargetType type);

std::optional<float> sceneParameterValue(
  const PresetScene& scene, const std::string& blockId, const std::string& parameter);

} // namespace ardor

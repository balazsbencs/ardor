#include "ui/ParameterControls.h"

#include "daisyfx/DaisyFxCatalog.h"
#include "equalizer/ConsoleEqProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ardor {

namespace {

constexpr std::size_t kControlsPerPage = 6;

std::string formatPlain(float value)
{
  char buffer[24]{};
  std::snprintf(buffer, sizeof(buffer), "%.2f", value);
  return buffer;
}

std::string formatDb(float value)
{
  return std::to_string(static_cast<int>(std::lround(value))) + " dB";
}

std::string formatConsoleDb(float value)
{
  char buffer[24]{};
  std::snprintf(buffer, sizeof(buffer), "%+.1f dB", value);
  return buffer;
}

std::string formatPercent(float value)
{
  return std::to_string(static_cast<int>(std::lround(value * 100.0f))) + "%";
}

// Attack and sustain run either side of zero, so the sign carries meaning and
// has to be shown.
std::string formatSignedPercent(float value)
{
  const int rounded = static_cast<int>(std::lround(value));
  return (rounded > 0 ? "+" : "") + std::to_string(rounded) + "%";
}

std::string formatPan(float value)
{
  if (std::fabs(value) < 0.01f) return "C";
  const int percent = static_cast<int>(std::lround(std::fabs(value) * 100.0f));
  return std::string{value < 0.0f ? "L " : "R "} + std::to_string(percent);
}

std::string formatMilliseconds(float value)
{
  if (std::fabs(value) < 10.0f) {
    char buffer[24]{};
    std::snprintf(buffer, sizeof(buffer), "%.1f ms", value);
    return buffer;
  }
  return std::to_string(static_cast<int>(std::lround(value))) + " ms";
}

std::string formatHertz(float value)
{
  return std::to_string(static_cast<int>(std::lround(value))) + " Hz";
}

std::string formatRatio(float value)
{
  char buffer[24]{};
  if (std::fabs(value - std::round(value)) < 0.01f) {
    std::snprintf(buffer, sizeof(buffer), "%.0f:1", value);
  } else {
    std::snprintf(buffer, sizeof(buffer), "%.1f:1", value);
  }
  return buffer;
}

ParameterControl control(std::string key, std::string label, float minimum, float maximum, float step,
                         float value, std::string (*format)(float))
{
  value = std::clamp(value, minimum, maximum);
  return {std::move(key), std::move(label), minimum, maximum, step, value, format(value)};
}

ParameterControl choiceControl(std::string key, std::string label, std::vector<std::string> choices,
                               std::size_t selected, ParameterControlKind kind)
{
  selected = std::min(selected, choices.size() - 1);
  return {std::move(key), std::move(label), 0.0f, static_cast<float>(choices.size() - 1), 1.0f,
          static_cast<float>(selected), choices[selected], kind, std::move(choices)};
}

std::vector<ParameterControl> controlsForBlock(const UiBlock& block);

// Writes a scene's authored values for `block` into its params, the way the
// engine would hear them in that scene.
void applySceneTargets(const PresetScene& scene, UiBlock& block)
{
  for (const auto& target : scene.targets) {
    if (target.target == PresetSceneTargetType::Parameter && target.blockId == block.id) {
      block.params[target.parameter] = target.value;
    } else if (target.target == PresetSceneTargetType::WdwLane && block.type == "dualRig") {
      const std::string prefix = target.lane == "dry" ? "dry" : "wet";
      const std::string key = target.parameter == "enabled" ? prefix + "Enabled"
        : target.parameter == "levelDb" ? prefix + "LevelDb"
        : target.parameter == "pan" ? "dryPan" : "wetWidth";
      block.params[key] = target.value;
    }
  }
}

std::vector<ParameterControl> controlsFor(const UiState& state)
{
  if (state.paramTarget == UiParamTarget::Globals) {
    const auto& global = state.bank.presets[state.activePreset].global;
    return {
      control("inputGainDb", "Input", -60.0f, 12.0f, 1.0f, global.inputGainDb, formatDb),
      control("outputGainDb", "Output", -60.0f, 12.0f, 1.0f, global.outputGainDb, formatDb),
    };
  }

  const auto* selected = selectedUiBlock(state);
  if (!selected) return {};
  auto displayed = *selected;
  for (const auto& asset : state.assets) {
    if (asset.path == selected->assetPath) { displayed.modelParameterSpecs = asset.modelParameterSpecs; displayed.modelSlimmable = asset.modelSlimmable; }
  }
  return controlsForBlock(displayed);
}

std::vector<ParameterControl> controlsForBlock(const UiBlock& block)
{
  if (block.type == "nam" || block.type == "namPedal") {
    bool useNano = false;
    const auto explicitPreference = block.params.find("useNano");
    const auto legacyQuality = block.params.find("quality");
    if (explicitPreference != block.params.end() && explicitPreference->is_boolean()) {
      useNano = explicitPreference->get<bool>();
    } else if (legacyQuality != block.params.end() && legacyQuality->is_number()) {
      useNano = legacyQuality->get<float>() == 0.0f;
    }
    const auto inputMode = block.params.value("inputMode", std::string{"sum"});
    const std::size_t inputModeIndex = inputMode == "left" ? 1 : inputMode == "right" ? 2 : 0;
    const auto outputMode = block.params.value("outputMode", std::string{"normalized"});
    const std::size_t outputModeIndex = outputMode == "raw" ? 1 : outputMode == "calibrated" ? 2 : 0;
    const auto numericParam = [&](const char* key, float fallback) {
      const auto it = block.params.find(key);
      return (it != block.params.end() && it->is_number() && std::isfinite(it->get<float>()))
        ? it->get<float>() : fallback;
    };
    std::vector<ParameterControl> result{
      control("inputGainDb", "Input", -24.0f, 24.0f, 1.0f,
              numericParam("inputGainDb", 0.0f), formatDb),
      control("outputGainDb", "Output", -60.0f, 12.0f, 1.0f,
              numericParam("outputGainDb", 0.0f), formatDb),
      choiceControl("outputMode", "Output mode", {"Normalized", "Raw", "Calibrated"},
                    outputModeIndex, ParameterControlKind::Choice),
      choiceControl("inputMode", "Input source", {"L+R Average", "Left / Mono", "Right"},
                    inputModeIndex, ParameterControlKind::Choice),
      choiceControl("useNano", "Model size", {"Standard", "Nano"}, useNano ? 1 : 0,
                    ParameterControlKind::Toggle),
    };
    if (!block.modelSlimmable && (block.type == "namPedal" || !block.modelParameterSpecs.empty())) result.pop_back();
    auto values = block.params.value("modelParameters", nlohmann::json::object());
    if (!values.is_object()) values = nlohmann::json::object();
    for (const auto& spec : block.modelParameterSpecs) {
      const auto name = spec.at("name").get<std::string>();
      const float value = values.value(name, spec.at("default").get<float>());
      const auto key = "model:" + name;
      if (spec.value("type", std::string{"continuous"}) == "switch") {
        auto item = choiceControl(key, name, spec.at("enum_names").get<std::vector<std::string>>(),
          static_cast<std::size_t>(std::max(0.0f, value)), ParameterControlKind::NormalizedChoice);
        for (std::size_t i = 0; i < item.choices.size(); ++i) item.choiceValues.push_back(static_cast<float>(i));
        result.push_back(std::move(item));
      } else {
        const float low = spec.at("min").get<float>(), high = spec.at("max").get<float>();
        result.push_back(control(key, name, low, high, (high-low)/100.0f, value, formatPlain));
      }
    }
    return result;
  }

  if (block.type == "cab") {
    return {
      control("levelDb", "Level", -60.0f, 12.0f, 1.0f, block.params.value("levelDb", 0.0f), formatDb),
      control("mix", "Mix", 0.0f, 1.0f, 0.05f, block.params.value("mix", 1.0f), formatPercent),
    };
  }

  if (block.type == "wah") {
    return {
      control("position", "Position", 0.0f, 1.0f, 0.01f,
              block.params.value("position", 0.0f), formatPercent),
      control("level", "Level", -24.0f, 24.0f, 1.0f,
              block.params.value("level", 0.0f), formatDb),
    };
  }

  if (block.type == "dualAmp") {
    const auto inputMode = block.params.value("inputMode", std::string{"sum"});
    const std::size_t inputModeIndex = inputMode == "left" ? 1 : inputMode == "right" ? 2 : 0;
    return {
      choiceControl("inputMode", "Input source", {"L+R Average", "Left / Mono", "Right"},
                    inputModeIndex, ParameterControlKind::Choice),
      choiceControl("leftUseNano", "Left nano", {"Off", "On"},
                    block.params.value("leftUseNano", false) ? 1 : 0, ParameterControlKind::Toggle),
      control("leftCabLevelDb", "Left cab level", -60.0f, 12.0f, 1.0f,
              block.params.value("leftCabLevelDb", 0.0f), formatDb),
      control("leftCabMix", "Left cab mix", 0.0f, 1.0f, 0.05f,
              block.params.value("leftCabMix", 1.0f), formatPercent),
      choiceControl("leftPolarityInvert", "Invert left", {"Off", "On"},
                    block.params.value("leftPolarityInvert", false) ? 1 : 0,
                    ParameterControlKind::Toggle),
      choiceControl("rightUseNano", "Right nano", {"Off", "On"},
                    block.params.value("rightUseNano", false) ? 1 : 0, ParameterControlKind::Toggle),
      control("rightCabLevelDb", "Right cab level", -60.0f, 12.0f, 1.0f,
              block.params.value("rightCabLevelDb", 0.0f), formatDb),
      control("rightCabMix", "Right cab mix", 0.0f, 1.0f, 0.05f,
              block.params.value("rightCabMix", 1.0f), formatPercent),
      choiceControl("rightPolarityInvert", "Invert right", {"Off", "On"},
                    block.params.value("rightPolarityInvert", false) ? 1 : 0,
                    ParameterControlKind::Toggle),
    };
  }

  if (block.type == "dualRig") {
    if (block.params.value("routing", std::string{}) == "wdw") {
      return {
        choiceControl("dryEnabled", "Dry lane", {"Off", "On"},
                      block.params.value("dryEnabled", true) ? 1 : 0, ParameterControlKind::Toggle),
        control("dryLevelDb", "Dry level", -60.0f, 12.0f, 1.0f,
                block.params.value("dryLevelDb", 0.0f), formatDb),
        control("dryPan", "Dry pan", -1.0f, 1.0f, 0.05f,
                block.params.value("dryPan", 0.0f), formatPan),
        choiceControl("wetEnabled", "Wet lane", {"Off", "On"},
                      block.params.value("wetEnabled", true) ? 1 : 0, ParameterControlKind::Toggle),
        control("wetLevelDb", "Wet level", -60.0f, 12.0f, 1.0f,
                block.params.value("wetLevelDb", 0.0f), formatDb),
        control("wetWidth", "Wet width", 0.0f, 1.0f, 0.05f,
                block.params.value("wetWidth", 1.0f), formatPercent),
      };
    }
    const auto inputMode = block.params.value("inputMode", std::string{"sum"});
    const std::size_t inputModeIndex = inputMode == "left" ? 1 : inputMode == "right" ? 2 : 0;
    return {
      choiceControl("inputMode", "Input source", {"L+R Average", "Left / Mono", "Right"},
                    inputModeIndex, ParameterControlKind::Choice),
      choiceControl("join", "Join", {"Stereo", "Mono Sum"},
                    block.params.value("join", std::string{"stereo"}) == "monoSum" ? 1 : 0,
                    ParameterControlKind::Choice),
      control("leftLevelDb", "Left lane level", -60.0f, 12.0f, 1.0f,
              block.params.value("leftLevelDb", 0.0f), formatDb),
      choiceControl("leftPolarityInvert", "Invert left", {"Off", "On"},
                    block.params.value("leftPolarityInvert", false) ? 1 : 0,
                    ParameterControlKind::Toggle),
      control("rightLevelDb", "Right lane level", -60.0f, 12.0f, 1.0f,
              block.params.value("rightLevelDb", 0.0f), formatDb),
      choiceControl("rightPolarityInvert", "Invert right", {"Off", "On"},
                    block.params.value("rightPolarityInvert", false) ? 1 : 0,
                    ParameterControlKind::Toggle),
    };
  }

  if (block.type == "dynamics" && block.params.value("mode", "") == "compressor") {
    const auto number = [&](const char* key, float fallback) { return block.params.value(key, fallback); };
    const auto detector = block.params.value("detector", std::string{"peak"});
    return {
      control("threshold_db", "Threshold", -60.0f, 0.0f, 1.0f, number("threshold_db", -24.0f), formatDb),
      control("ratio", "Ratio", 1.0f, 20.0f, 0.5f, number("ratio", 4.0f), formatRatio),
      control("attack_ms", "Attack", 0.1f, 200.0f, 1.0f, number("attack_ms", 10.0f), formatMilliseconds),
      control("release_ms", "Release", 10.0f, 2000.0f, 10.0f, number("release_ms", 150.0f), formatMilliseconds),
      control("knee_db", "Knee", 0.0f, 24.0f, 1.0f, number("knee_db", 6.0f), formatDb),
      control("makeup_db", "Makeup", 0.0f, 24.0f, 1.0f, number("makeup_db", 0.0f), formatDb),
      control("input_gain_db", "Input", -24.0f, 24.0f, 1.0f, number("input_gain_db", 0.0f), formatDb),
      control("mix", "Mix", 0.0f, 1.0f, 0.05f, number("mix", 1.0f), formatPercent),
      control("sidechain_hpf_hz", "Sidechain HPF", 20.0f, 500.0f, 10.0f,
              number("sidechain_hpf_hz", 80.0f), formatHertz),
      choiceControl("detector", "Detector", {"Peak", "RMS"}, detector == "rms" ? 1 : 0,
                    ParameterControlKind::Choice),
      choiceControl("auto_makeup", "Auto Makeup", {"Off", "On"},
                    block.params.value("auto_makeup", false) ? 1 : 0, ParameterControlKind::Toggle),
    };
  }

  if (block.type == "dynamics" && block.params.value("mode", "") == "noise_gate") {
    const auto number = [&](const char* key, float fallback) { return block.params.value(key, fallback); };
    return {
      control("threshold_db", "Threshold", -80.0f, 0.0f, 1.0f,
              number("threshold_db", -55.0f), formatDb),
      control("reduction_db", "Reduction", 0.0f, 96.0f, 1.0f,
              number("reduction_db", 80.0f), formatDb),
      control("attack_ms", "Attack", 0.1f, 50.0f, 0.5f,
              number("attack_ms", 2.0f), formatMilliseconds),
      control("hold_ms", "Hold", 0.0f, 500.0f, 5.0f,
              number("hold_ms", 50.0f), formatMilliseconds),
      control("release_ms", "Release", 10.0f, 2000.0f, 10.0f,
              number("release_ms", 150.0f), formatMilliseconds),
      control("hysteresis_db", "Hysteresis", 0.0f, 18.0f, 1.0f,
              number("hysteresis_db", 6.0f), formatDb),
      control("sidechain_hpf_hz", "Sidechain HPF", 20.0f, 500.0f, 10.0f,
              number("sidechain_hpf_hz", 80.0f), formatHertz),
    };
  }

  if (block.type == "dynamics" && block.params.value("mode", "") == "transient_shaper") {
    const auto number = [&](const char* key, float fallback) { return block.params.value(key, fallback); };
    return {
      control("attack", "Attack", -100.0f, 100.0f, 1.0f, number("attack", 0.0f), formatSignedPercent),
      control("sustain", "Sustain", -100.0f, 100.0f, 1.0f, number("sustain", 0.0f), formatSignedPercent),
      control("mix", "Mix", 0.0f, 1.0f, 0.05f, number("mix", 1.0f), formatPercent),
      control("output_db", "Output", -24.0f, 24.0f, 0.5f, number("output_db", 0.0f), formatDb),
    };
  }

  if (block.type == "distortion" && block.params.value("mode", "") == "rat") {
    const auto number = [&](const char* key, float fallback) { return block.params.value(key, fallback); };
    return {
      control("distortion", "Distortion", 0.0f, 1.0f, 0.01f, number("distortion", 0.5f), formatPercent),
      control("filter", "Filter", 0.0f, 1.0f, 0.01f, number("filter", 0.5f), formatPercent),
      control("volume", "Volume", 0.0f, 1.0f, 0.01f, number("volume", 0.7f), formatPercent),
    };
  }

  if (block.type == "distortion" && block.params.value("mode", "") == "big_cheese") {
    const auto number = [&](const char* key, float fallback) { return block.params.value(key, fallback); };
    return {
      control("fuzz", "Fuzz", 0.0f, 1.0f, 0.01f, number("fuzz", 0.7f), formatPercent),
      control("tone", "Tone", 0.0f, 1.0f, 0.01f, number("tone", 0.5f), formatPercent),
      control("volume", "Volume", 0.0f, 1.0f, 0.01f, number("volume", 0.7f), formatPercent),
    };
  }

  if (block.type == "distortion" && block.params.value("mode", "") == "tape") {
    const auto number = [&](const char* key, float fallback) { return block.params.value(key, fallback); };
    const auto speed = block.params.value("speed", std::string{"15"});
    return {
      control("drive", "Drive", -12.0f, 24.0f, 0.5f, number("drive", 0.0f), formatDb),
      control("saturation", "Saturation", 0.0f, 1.0f, 0.01f, number("saturation", 0.5f), formatPercent),
      control("bias", "Bias", 0.0f, 1.0f, 0.01f, number("bias", 0.5f), formatPercent),
      choiceControl("speed", "Tape speed", {"15 ips", "30 ips"}, speed == "30" ? 1 : 0,
                    ParameterControlKind::Choice),
      control("head_bump", "Head Bump", 0.0f, 1.0f, 0.01f, number("head_bump", 0.5f), formatPercent),
      control("flutter", "Flutter", 0.0f, 1.0f, 0.01f, number("flutter", 0.0f), formatPercent),
      control("hiss_db", "Hiss", -120.0f, -60.0f, 1.0f, number("hiss_db", -120.0f), formatDb),
      control("mix", "Mix", 0.0f, 1.0f, 0.01f, number("mix", 1.0f), formatPercent),
      control("output_db", "Output", -24.0f, 24.0f, 0.5f, number("output_db", 0.0f), formatDb),
    };
  }

  if (block.type == "stereo") {
    const auto number = [&](const char* key, float fallback) { return block.params.value(key, fallback); };
    return {
      control("width", "Width", 0.0f, 2.0f, 0.05f, number("width", 1.0f), formatPercent),
      control("delayMs", "Side delay", 0.0f, 30.0f, 0.5f, number("delayMs", 0.0f), formatMilliseconds),
      control("bassMonoHz", "Bass mono", 0.0f, 500.0f, 10.0f, number("bassMonoHz", 0.0f), formatHertz),
      control("levelDb", "Level", -24.0f, 12.0f, 1.0f, number("levelDb", 0.0f), formatDb),
    };
  }

  if (block.type == "irreverb") {
    const auto number = [&](const char* key, float fallback) { return block.params.value(key, fallback); };
    return {
      control("mix", "Mix", 0.0f, 1.0f, 0.05f, number("mix", 0.35f), formatPercent),
      control("levelDb", "Level", -60.0f, 12.0f, 1.0f, number("levelDb", 0.0f), formatDb),
      control("reverbTimeRatio", "Reverb time", 0.25f, 1.0f, 0.01f, number("reverbTimeRatio", 1.0f), formatPercent),
      control("preDelayMs", "Pre-delay", 0.0f, 500.0f, 1.0f, number("preDelayMs", 0.0f), formatMilliseconds),
      control("lowCutHz", "Low cut", 20.0f, 2000.0f, 10.0f, number("lowCutHz", 20.0f), formatHertz),
      control("highCutHz", "High cut", 500.0f, 20000.0f, 100.0f, number("highCutHz", 20000.0f), formatHertz),
    };
  }

  if (block.type == "eq" && isConsoleEqMode(block.params)) {
    std::vector<ParameterControl> result;
    for (const auto& c : kConsoleEqControls) {
      const auto stored = block.params.find(c.key);
      const float value = std::clamp(stored != block.params.end() && stored->is_number()
        ? stored->get<float>() : c.defaultValue, c.minimum, c.maximum);
      if (c.choices.empty()) {
        result.push_back(control(std::string(c.key), std::string(c.label), c.minimum, c.maximum,
          c.step, value, c.key == "mix" || c.key == "saturation" ? formatPercent : formatConsoleDb));
      } else {
        std::vector<std::string> labels;
        std::vector<float> values;
        for (const auto label : c.choices) {
          labels.emplace_back(label);
          values.push_back(static_cast<float>(values.size()));
        }
        auto choice = choiceControl(std::string(c.key), std::string(c.label), std::move(labels),
          static_cast<std::size_t>(std::lround(value)), ParameterControlKind::NormalizedChoice);
        choice.choiceValues = std::move(values);
        result.push_back(std::move(choice));
      }
    }
    return result;
  }

  const auto* descriptor = findDaisyFxDescriptor(block.type, block.params.value("mode", ""));
  if (descriptor == nullptr) {
    return {};
  }

  std::vector<ParameterControl> controls;
  controls.reserve(descriptor->params.size());
  for (const auto& param : descriptor->params) {
    const float value = std::clamp(block.params.value(param.key, param.defaultValue), 0.0f, 1.0f);
    const auto spec = daisyFxParamControlSpec(*descriptor, param);
    if (!spec.choiceValues.empty()) {
      const auto selected = static_cast<std::size_t>(std::distance(spec.choiceValues.begin(),
        std::min_element(spec.choiceValues.begin(), spec.choiceValues.end(), [value](float left, float right) {
          return std::fabs(left - value) < std::fabs(right - value);
        })));
      std::vector<std::string> choices;
      choices.reserve(spec.choiceValues.size());
      for (const float choiceValue : spec.choiceValues) {
        choices.push_back(formatDaisyFxParamValue(*descriptor, param, choiceValue));
      }
      controls.push_back({param.key, param.label, 0.0f,
                          static_cast<float>(choices.size() - 1), 1.0f,
                          static_cast<float>(selected), choices[selected],
                          ParameterControlKind::NormalizedChoice, std::move(choices), spec.choiceValues});
    } else {
      controls.push_back({param.key, param.label, 0.0f, 1.0f, spec.step, value,
                          formatDaisyFxParamValue(*descriptor, param, value)});
    }
  }
  return controls;
}

} // namespace

std::vector<ParameterControl> parameterPage(const UiState& state, std::size_t page)
{
  UiState displayedState = state;
  const auto& set = state.bank.presets[state.activePreset].sceneSet;
  if (set && state.editingScene < set->scenes.size()) {
    auto& displayedPreset = displayedState.bank.presets[displayedState.activePreset];
    auto* displayedBlock = displayedState.paramTarget == UiParamTarget::Block
      ? selectedUiBlock(displayedState) : nullptr;
    const auto& scene = set->scenes[state.editingScene];
    for (const auto& target : scene.targets) {
      if (target.target == PresetSceneTargetType::InputGainDb
          && displayedState.paramTarget == UiParamTarget::Globals && target.value.is_number()) {
        displayedPreset.global.inputGainDb = target.value.get<float>();
      }
    }
    if (displayedBlock) applySceneTargets(scene, *displayedBlock);
  }
  auto controls = controlsFor(displayedState);
  for (auto& item : controls) item.sceneScope = selectedParameterSceneScope(state, item.key);
  const std::size_t first = page * kControlsPerPage;
  if (first >= controls.size()) {
    return {};
  }
  const std::size_t last = std::min(first + kControlsPerPage, controls.size());
  return {controls.begin() + static_cast<std::ptrdiff_t>(first),
          controls.begin() + static_cast<std::ptrdiff_t>(last)};
}

std::vector<ParameterControl> blockSummaryControls(const UiBlock& block, std::size_t count)
{
  const auto controls = controlsForBlock(block);
  std::vector<ParameterControl> summary;
  summary.reserve(std::min(count, controls.size()));
  for (const auto& item : controls) {
    if (summary.size() >= count) break;
    if (item.kind == ParameterControlKind::Continuous) summary.push_back(item);
  }
  return summary;
}

std::vector<ParameterControl> blockSummaryControls(const UiState& state, const UiBlock& block,
                                                   std::size_t count)
{
  UiBlock displayed = block;
  for (const auto& asset : state.assets) {
    if (asset.path == block.assetPath) { displayed.modelParameterSpecs = asset.modelParameterSpecs; displayed.modelSlimmable = asset.modelSlimmable; }
  }
  const auto& set = state.bank.presets[state.activePreset].sceneSet;
  if (!set || state.editingScene >= set->scenes.size()) return blockSummaryControls(displayed, count);
  applySceneTargets(set->scenes[state.editingScene], displayed);
  return blockSummaryControls(displayed, count);
}

std::size_t parameterPageCount(const UiState& state)
{
  const auto count = controlsFor(state).size();
  return (count + kControlsPerPage - 1) / kControlsPerPage;
}

bool applyParameterDelta(UiState& state, const ParameterControl& control, int delta)
{
  if (delta == 0) {
    return false;
  }

  if (state.paramTarget == UiParamTarget::Globals) {
    const float value = control.value + control.step * static_cast<float>(delta);
    const auto& global = state.bank.presets[state.activePreset].global;
    if (control.key == "inputGainDb") {
      if (control.sceneScope == UiSceneScope::ThisScene) {
        const float next = std::clamp(value, control.minimum, control.maximum);
        if (next == control.value) return false;
        setActiveInputGainDb(state, next);
        return true;
      }
      const float before = global.inputGainDb;
      setActiveInputGainDb(state, value);
      return global.inputGainDb != before;
    }
    if (control.key == "outputGainDb") {
      const float before = global.outputGainDb;
      setActiveOutputGainDb(state, value);
      return global.outputGainDb != before;
    }
    return false;
  }

  const auto* selectedBlock = selectedUiBlock(state);
  if (!selectedBlock) return false;
  if (control.key.starts_with("model:")) {
    const float next = std::clamp(control.value + control.step * delta, control.minimum, control.maximum);
    if (next == control.value) return false;
    return setSelectedBlockParam(state, control.key, next);
  }
  if (control.kind != ParameterControlKind::Continuous) {
    const auto selected = static_cast<std::size_t>(std::clamp(
      static_cast<int>(std::lround(control.value)) + delta, 0,
      static_cast<int>(control.choices.size() - 1)));
    if (control.kind == ParameterControlKind::NormalizedChoice) {
      if (control.sceneScope == UiSceneScope::ThisScene) {
        if (static_cast<std::size_t>(std::lround(control.value)) == selected) return false;
        setSelectedBlockParam(state, control.key, control.choiceValues[selected]);
        return true;
      }
      const float before = selectedBlock->params.value(control.key, 0.0f);
      setSelectedBlockParam(state, control.key, control.choiceValues[selected]);
      return selectedUiBlock(state)->params.value(control.key, 0.0f) != before;
    }
    if (control.kind == ParameterControlKind::Toggle) {
      if (control.sceneScope == UiSceneScope::ThisScene) {
        if ((control.value != 0.0f) == (selected != 0)) return false;
        setSelectedBlockParamValue(state, control.key, selected != 0);
        return true;
      }
      const bool before = selectedBlock->params.value(control.key, false);
      setSelectedBlockParamValue(state, control.key, selected != 0);
      return selectedUiBlock(state)->params.value(control.key, false) != before;
    }
    const std::string before = selectedBlock->params.value(control.key, std::string{});
    if (control.key == "inputMode") {
      constexpr const char* kInputModes[] = {"sum", "left", "right"};
      setSelectedBlockParamValue(state, control.key, kInputModes[std::min<std::size_t>(selected, 2)]);
    } else if (control.key == "outputMode") {
      constexpr const char* kOutputModes[] = {"normalized", "raw", "calibrated"};
      setSelectedBlockParamValue(state, control.key, kOutputModes[std::min<std::size_t>(selected, 2)]);
    } else if (control.key == "join") {
      setSelectedBlockParamValue(state, control.key, selected == 0 ? "stereo" : "monoSum");
    } else if (control.key == "speed") {
      setSelectedBlockParamValue(state, control.key, selected == 0 ? "15" : "30");
    } else {
      // Every remaining string choice is the compressor's detector. A new one
      // added without its own branch would silently store "peak" here.
      setSelectedBlockParamValue(state, control.key, selected == 0 ? "peak" : "rms");
    }
    return selectedUiBlock(state)->params.value(control.key, std::string{}) != before;
  }
  const float value = control.value + control.step * static_cast<float>(delta);
  if (control.sceneScope == UiSceneScope::ThisScene) {
    const float next = std::clamp(value, control.minimum, control.maximum);
    if (next == control.value) return false;
    setSelectedBlockParam(state, control.key, next);
    return true;
  }
  const float before = selectedBlock->params.value(control.key, control.value);
  setSelectedBlockParam(state, control.key, value);
  return selectedUiBlock(state)->params.value(control.key, control.value) != before;
}

} // namespace ardor

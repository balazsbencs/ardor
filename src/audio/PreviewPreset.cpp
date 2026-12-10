#include "audio/PreviewPreset.h"

#include "daisyfx/DaisyFxCatalog.h"
#include "equalizer/EqParameters.h"
#include "preset/NamMetadata.h"
#include "preset/ScenePlan.h"

#include <cmath>
#include <fstream>
#include <functional>

namespace ardor {
namespace {
using Json = nlohmann::json;
std::string escape(std::string text)
{
  std::string result;
  for (const char c : text) result += c == '~' ? "~0" : c == '/' ? "~1" : std::string(1, c);
  return result;
}
void visitBlocks(const Json& document, const std::string& path,
                 const std::function<void(const Json&, const std::string&)>& visit)
{
  if (!document.contains(Json::json_pointer(path))) return;
  const auto& blocks = document.at(Json::json_pointer(path));
  for (std::size_t i = 0; i < blocks.size(); ++i) {
    const auto current = path + "/" + std::to_string(i);
    visit(blocks[i], current);
    if (blocks[i].contains("lanes")) {
      visitBlocks(document, current + "/lanes/left/blocks", visit);
      visitBlocks(document, current + "/lanes/right/blocks", visit);
    }
  }
}
void visitAll(const Json& document, const std::function<void(const Json&, const std::string&)>& visit)
{
  visitBlocks(document, "/blocks", visit);
  visitBlocks(document, "/wdw/dry/blocks", visit);
  visitBlocks(document, "/wdw/wet/blocks", visit);
}

const PresetBlock* findBlock(const Preset& preset, const std::string& id)
{
  const auto find = [&](const auto& self, const std::vector<PresetBlock>& blocks) -> const PresetBlock* {
    for (const auto& block : blocks) {
      if (block.id == id) return &block;
      for (const auto& lane : block.lanes)
        if (const auto* child = self(self, lane)) return child;
    }
    return nullptr;
  };
  if (const auto* block = find(find, preset.blocks)) return block;
  if (!preset.wdw) return nullptr;
  if (const auto* block = find(find, preset.wdw->dry.blocks)) return block;
  return find(find, preset.wdw->wet.blocks);
}

bool setParameter(PedalEngine& engine, const PreviewControl& control, float value)
{
  const auto& id = control.blockId;
  const auto& key = control.parameter;
  if (id.empty()) {
    if (key == "inputGainDb") engine.setInputGain(std::pow(10.0f, value / 20));
    else engine.setOutputGain(std::pow(10.0f, value / 20));
    return true;
  }
  if (key.starts_with("model:")) return engine.setNamParameter(id, key.substr(6), value);
  return engine.setNamBlockParameter(id, key, value)
    || engine.setDaisyParameter(id, key, value)
    || engine.setConsoleEqParameter(id, key, value)
    || engine.setCompressorParameter(id, key, value)
    || engine.setNoiseGateParameter(id, key, value)
    || engine.setTransientShaperParameter(id, key, value)
    || engine.setWahParameter(id, key, value)
    || engine.setDistortionParameter(id, key, value)
    || engine.setStereoWidenerParameter(id, key, value)
    || engine.setIrReverbParameter(id, key, value)
    || engine.setCabParameter(id, key, value);
}
}

PreviewPreset::PreviewPreset(const Preset& baseline, const std::filesystem::path& dataRoot)
{
  defaults_ = toJson(baseline);
  const auto add = [&](const std::string& path, PreviewControl control, const Json& value) {
    controls_[path] = std::move(control);
    defaults_[Json::json_pointer(path)] = value;
  };
  add("/global/inputGainDb", {"", "inputGainDb", -60, 24}, baseline.global.inputGainDb);
  add("/global/outputGainDb", {"", "outputGainDb", -60, 12}, baseline.global.outputGainDb);
  const auto captured = captureSceneTargets(baseline);
  visitAll(toJson(baseline), [&](const Json& json, const std::string& path) {
    const auto* found = findBlock(baseline, json.at("id").get<std::string>());
    if (!found) return;
    const auto& block = *found;
    if (block.enabled && isParametricEqMode(block.params)) {
      const auto eq = parametricEqParamsToJson(parametricEqParamsFromJson(block.params));
      for (std::size_t band = 0; band < kParametricEqBandCount; ++band) {
        const auto prefix = path + "/params/bands/" + std::to_string(band);
        add(prefix + "/frequency_hz", {block.id, "eq", kEqMinimumFrequencyHz, kEqMaximumFrequencyHz}, eq["bands"][band]["frequency_hz"]);
        add(prefix + "/q", {block.id, "eq", kEqMinimumQ, kEqMaximumQ}, eq["bands"][band]["q"]);
        add(prefix + "/gain_db", {block.id, "eq", kEqMinimumGainDb, kEqMaximumGainDb}, eq["bands"][band]["gain_db"]);
      }
      for (const auto& filter : {"high_pass", "low_pass"}) {
        const auto prefix = path + "/params/" + filter;
        add(prefix + "/frequency_hz", {block.id, "eq", kEqMinimumFrequencyHz, kEqMaximumFrequencyHz}, eq[filter]["frequency_hz"]);
        add(prefix + "/q", {block.id, "eq", kEqMinimumQ, kEqMaximumQ}, eq[filter]["q"]);
      }
    }
    // Disabled processors may have been omitted during preparation.
    if (!block.enabled || block.type == "dualRig") return;
    if (const auto* effect = findDaisyFxDescriptor(block.type, block.params.value("mode", ""))) {
      for (const auto& parameter : effect->params) {
        const auto bounds = sceneParameterBounds(block, parameter.key);
        if (bounds) add(path + "/params/" + escape(parameter.key),
          {block.id, parameter.key, (*bounds)[0], (*bounds)[1]},
          block.params.value(parameter.key, Json(parameter.defaultValue)));
      }
    }
    for (const auto& target : captured) {
      if (target.target != PresetSceneTargetType::Parameter || target.blockId != block.id) continue;
      const auto bounds = sceneParameterBounds(block, target.parameter);
      if (bounds) add(path + "/params/" + escape(target.parameter),
        {block.id, target.parameter, (*bounds)[0], (*bounds)[1]}, target.value);
    }
    if (block.type == "nam" || block.type == "namPedal") {
      add(path + "/params/inputGainDb", {block.id, "inputGainDb", -24, 24},
          block.params.value("inputGainDb", Json(0.0)));
      add(path + "/params/outputGainDb", {block.id, "outputGainDb", -60, 12},
          block.params.value("outputGainDb", Json(0.0)));
      // Read only the already-selected model, once per session on the control thread.
      if (block.asset.empty() || !isValidBlockAssetPath(block.asset)) return;
      std::ifstream input(dataRoot / block.asset);
      Json model;
      if (!(input >> model)) return;
      for (const auto& spec : namParameterSpecs(model)) {
        const auto name = spec.at("name").get<std::string>();
        const auto key = path + "/params/modelParameters/" + escape(name);
        const auto values = block.params.value("modelParameters", Json::object());
        add(key, {block.id, "model:" + name, spec.at("min"), spec.at("max"),
                  spec.value("type", "") == "switch"}, values.value(name, spec.at("default")));
      }
    }
  });
  // Existing numeric scene ownership may change its values, but never its addresses.
  if (baseline.sceneSet) {
    for (std::size_t s = 0; s < 4; ++s) {
      const auto& scene = baseline.sceneSet->scenes[s];
      for (std::size_t t = 0; t < scene.targets.size(); ++t) {
        const auto& target = scene.targets[t];
        if (!target.value.is_number()) continue;
        for (const auto& [path, control] : std::map(controls_)) {
          if ((target.target == PresetSceneTargetType::InputGainDb && control.blockId.empty()
                && control.parameter == "inputGainDb")
              || (target.target == PresetSceneTargetType::Parameter
                && control.blockId == target.blockId && control.parameter == target.parameter)) {
            add("/sceneSet/scenes/" + std::to_string(s) + "/targets/" + std::to_string(t) + "/value",
                control, target.value);
            break;
          }
        }
      }
    }
  }
}

Json PreviewPreset::normalize(const Preset& preset) const
{
  auto result = toJson(preset);
  // Fill missing scalar defaults only while their owning block still has the same ID/type/asset.
  visitAll(defaults_, [&](const Json& block, const std::string& path) {
    const Json::json_pointer pointer(path);
    if (!result.contains(pointer)) return;
    const auto& candidate = result.at(pointer);
    if (candidate.value("id", "") != block.value("id", "")
        || candidate.value("type", "") != block.value("type", "")
        || candidate.value("asset", "") != block.value("asset", "")) return;
    for (const auto& [key, control] : controls_) {
      if (!key.starts_with(path + "/params/")) continue;
      const Json::json_pointer parameter(key);
      if (!result.contains(parameter)) result[parameter] = defaults_.at(parameter);
    }
  });
  return result;
}

bool PreviewPreset::validate(const Json& baseline, const Json& candidate, std::string& error) const
{
  for (const auto& change : Json::diff(baseline, candidate)) {
    const auto path = change.at("path").get<std::string>();
    if (path == "/name" && change.value("op", "") == "replace") continue;
    const auto found = controls_.find(path);
    if (found == controls_.end() || change.value("op", "") != "replace" || !change.at("value").is_number()) {
      error = "This change requires Save and load: " + path;
      return false;
    }
    const float value = change.at("value").get<float>();
    const auto& control = found->second;
    if (!std::isfinite(value) || value < control.minimum || value > control.maximum
        || (control.integral && value != std::round(value))) {
      error = "Preview parameter is outside its supported range: " + path;
      return false;
    }
  }
  return true;
}

bool PreviewPreset::apply(PedalEngine& engine, const Preset& from, const Preset& to,
                          std::size_t scene, std::string& error, const Preset* sceneAddresses) const
{
  Preset before = from, after = to;
  if (from.sceneSet && !flattenPresetScene(from, scene, before, error)) return false;
  if (to.sceneSet && !flattenPresetScene(to, scene, after, error)) return false;
  const auto a = normalize(before), b = normalize(after);
  visitAll(b, [&](const Json& block, const std::string& path) {
    if (!isParametricEqMode(block.value("params", Json::object()))) return;
    const Json::json_pointer params(path + "/params");
    if (a.at(params) == b.at(params)) return;
    const auto id = block.at("id").get<std::string>();
    const auto eq = parametricEqParamsFromJson(b.at(params));
    for (std::size_t band = 0; band < kParametricEqBandCount; ++band) {
      if (!engine.setParametricEqBand(id, band, eq.bands[band])) {
        error = "The engine rejected EQ preview"; return;
      }
    }
    engine.setParametricEqPassFilter(id, EqPassFilterKind::HighPass, eq.highPass);
    engine.setParametricEqPassFilter(id, EqPassFilterKind::LowPass, eq.lowPass);
  });
  if (!error.empty()) return false;
  // Scene overrides use the existing bounded realtime target mailbox.
  for (const auto& [path, control] : controls_) {
    if (path.starts_with("/sceneSet/") || control.parameter == "eq") continue;
    const Json::json_pointer pointer(path);
    if (!a.contains(pointer) || !b.contains(pointer) || a.at(pointer) == b.at(pointer)) continue;
    const float value = b.at(pointer).get<float>();
    bool applied = false;
    const auto* addressPreset = sceneAddresses ? sceneAddresses : &to;
    if (addressPreset->sceneSet) {
      const auto& targets = addressPreset->sceneSet->scenes[0].targets;
      for (std::size_t i = 0; i < targets.size(); ++i) {
        const auto& target = targets[i];
        if ((target.target == PresetSceneTargetType::InputGainDb && control.blockId.empty()
              && control.parameter == "inputGainDb")
            || (target.target == PresetSceneTargetType::Parameter
              && control.blockId == target.blockId && control.parameter == target.parameter)) {
          applied = engine.tryOverrideSceneTarget(i, value);
          if (!applied) { error = "Scene target queue is busy"; return false; }
          break;
        }
      }
    }
    if (!applied && !setParameter(engine, control, value)) {
      error = "The engine rejected preview target " + path;
      return false;
    }
  }
  return true;
}

Json PreviewPreset::controls() const
{
  auto result = Json::array();
  for (const auto& [path, control] : controls_)
    result.push_back({{"path", path}, {"min", control.minimum}, {"max", control.maximum},
                      {"integral", control.integral}});
  return result;
}
} // namespace ardor

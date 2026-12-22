#include "preset/RuntimeState.h"
#include "preset/ChainPlan.h"
#include "audio/EngineLoader.h"
#include "preset/PresetStore.h"
#include "preset/Preset.h"

#include <optional>
#include <array>
#include <filesystem>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const std::string& message)
{
  if (!condition) {
    throw std::runtime_error(message);
  }
}

} // namespace

int main()
{
  try {
    const auto json = nlohmann::json::parse(R"({
      "version": 1,
      "name": "Clean Lead",
      "routing": "serial",
      "global": {
        "inputGainDb": -12.0,
        "outputGainDb": -6.0,
        "safetyLimitDb": -1.0
      },
      "blocks": [
        {
          "id": "block-1",
          "type": "nam",
          "enabled": true,
          "asset": "models/clean.nam",
          "params": { "levelDb": 0.0 }
        },
        {
          "id": "block-2",
          "type": "cab",
          "enabled": false,
          "asset": "irs/open-back.wav",
          "params": { "mix": 1.0, "levelDb": -3.0 }
        }
      ]
    })");

    const ardor::Preset preset = ardor::presetFromJson(json);
    require(preset.version == 1, "preset version");
    require(preset.name == "Clean Lead", "preset name");
    require(preset.routing == "serial", "preset routing");
    require(preset.global.inputGainDb == -12.0f, "input gain");
    require(preset.global.outputGainDb == -6.0f, "output gain");
    require(preset.global.safetyLimitDb == -1.0f, "safety limit");
    require(preset.blocks.size() == 2, "block count");
    require(preset.blocks[0].id == "block-1", "block id");
    require(preset.blocks[0].type == "nam", "block type");
    require(preset.blocks[0].enabled, "block enabled");
    require(preset.blocks[0].asset == "models/clean.nam", "block asset");
    require(preset.blocks[1].type == "cab", "second block type");
    require(!preset.blocks[1].enabled, "disabled block");
    require(preset.blocks[1].params.at("mix").get<float>() == 1.0f, "block param");
    auto expressionJson = json;
    expressionJson["expression"] = {
      {"blockId", "block-2"},
      {"parameter", "mix"},
      {"minimum", 0.2},
      {"maximum", 1.0},
      {"inverted", false},
    };
    const auto expressionPreset = ardor::presetFromJson(expressionJson);
    require(expressionPreset.expression && expressionPreset.expression->blockId == "block-2"
              && expressionPreset.expression->parameter == "mix",
            "expression assignment target");
    require(std::fabs(ardor::expressionValueAt(*expressionPreset.expression, 0.5f) - 0.6f) < 1.0e-6f,
            "expression assignment range mapping");
    auto invertedExpression = *expressionPreset.expression;
    invertedExpression.inverted = true;
    require(std::fabs(ardor::expressionValueAt(invertedExpression, 0.25f) - 0.8f) < 1.0e-6f,
            "inverted expression mapping");

    auto midiJson = json;
    midiJson["blocks"][1]["type"] = "delay";
    midiJson["blocks"][1]["asset"] = "";
    midiJson["blocks"][1]["params"] = {{"mode", "tape"}, {"mix", 0.5}};
    midiJson["midiMappings"] = nlohmann::json::array({
      {
        {"channel", 0}, {"controlChange", 11}, {"mode", "continuous"},
        {"actions", nlohmann::json::array({nlohmann::json{
          {"target", "parameter"}, {"blockId", "block-2"}, {"parameter", "mix"},
          {"value1", 0.2}, {"value2", 0.8},
        }})},
      },
      {
        {"channel", 0}, {"controlChange", 64}, {"mode", "toggle"},
        {"actions", nlohmann::json::array({
          {{"target", "blockEnabled"}, {"blockId", "block-1"}, {"value1", 0}, {"value2", 1}},
          {{"target", "blockEnabled"}, {"blockId", "block-2"}, {"value1", 1}, {"value2", 0}},
        })},
      },
    });
    const auto midiPreset = ardor::presetFromJson(midiJson);
    require(midiPreset.midiBindings.size() == 2
              && midiPreset.midiBindings[1].actions.size() == 2
              && midiPreset.midiBindings[1].mode == ardor::PresetMidiBindingMode::Toggle,
            "MIDI mappings and multi-action scenes parse");
    require(std::fabs(ardor::midiActionValueAt(
              midiPreset.midiBindings[0].actions[0], 64) - 0.5023622f) < 0.0001f,
            "MIDI action range mapping");
    const auto midiRoundTrip = ardor::presetFromJson(ardor::toJson(midiPreset));
    require(midiRoundTrip.midiBindings.size() == 2
              && midiRoundTrip.midiBindings[0].actions[0].parameter == "mix",
            "MIDI mappings round trip");
    const auto midiPlan = ardor::buildChainPlan(midiPreset, {});
    require(midiPlan.blocks[1].status == ardor::ChainBlockStatus::Ready
              && !midiPlan.blocks[1].enabled,
            "scene-targeted disabled blocks should be prepared for live enable");

    bool rejectedOverlappingMidi = false;
    try {
      auto invalid = midiJson;
      invalid["midiMappings"][1]["controlChange"] = 11;
      (void)ardor::presetFromJson(invalid);
    } catch (const std::invalid_argument&) {
      rejectedOverlappingMidi = true;
    }
    require(rejectedOverlappingMidi, "reject overlapping MIDI bindings");

    auto scenesJson = midiJson;
    scenesJson["version"] = 4;
    scenesJson["sceneSet"] = {
      {"defaultSceneId", "scene-1"},
      {"openIn", "scenes"},
      {"scenes", nlohmann::json::array()},
    };
    for (int index = 0; index < 4; ++index) {
      scenesJson["sceneSet"]["scenes"].push_back({
        {"id", "scene-" + std::to_string(index + 1)},
        {"name", index == 0 ? "Verse" : "Scene " + std::to_string(index + 1)},
        {"enterTimeMs", index == 1 ? 500 : 0},
        {"outputTrimDb", index == 2 ? 2.0 : 0.0},
        {"targets", nlohmann::json::array({
          {{"target", "inputGainDb"}, {"value", -3.0 + index}},
          {{"target", "blockEnabled"}, {"blockId", "block-2"}, {"value", index != 0}},
          {{"target", "parameter"}, {"blockId", "block-2"},
           {"parameter", "mix"}, {"value", 0.1 + index * 0.1}},
        })},
      });
    }
    scenesJson["sceneMidiMappings"] = nlohmann::json::array({
      {{"channel", 0}, {"controlChange", 70}, {"action", "selectScene"},
       {"sceneId", "scene-2"}},
      {{"channel", 0}, {"controlChange", 71}, {"action", "sceneNumber"}},
      {{"channel", 0}, {"controlChange", 72}, {"action", "showPresets"}},
      {{"channel", 0}, {"controlChange", 73}, {"action", "showScenes"}},
    });
    const auto scenesPreset = ardor::presetFromJson(scenesJson);
    require(scenesPreset.version == 4 && scenesPreset.sceneSet,
            "version 4 scene set parses");
    require(scenesPreset.blocks[1].sceneBypass == ardor::PresetSceneBypassPolicy::LetRing,
            "qualified version 4 delay defaults to let ring");
    auto cutScenesPreset = scenesPreset;
    cutScenesPreset.blocks[1].sceneBypass = ardor::PresetSceneBypassPolicy::Cut;
    const auto cutScenesRoundTrip = ardor::presetFromJson(ardor::toJson(cutScenesPreset));
    require(cutScenesRoundTrip.blocks[1].sceneBypass == ardor::PresetSceneBypassPolicy::Cut,
            "explicit version 4 Cut policy round trips without reverting to Let ring");
    require(scenesPreset.sceneSet->defaultSceneId == "scene-1"
              && scenesPreset.sceneSet->scenes[1].enterTimeMs == 500
              && scenesPreset.sceneSet->scenes[2].outputTrimDb == 2.0f,
            "scene settings parse");
    require(scenesPreset.sceneSet->scenes[3].targets.size() == 3
              && scenesPreset.sceneSet->scenes[3].targets[1].value.get<bool>(),
            "scene targets retain typed values");
    const auto scenesRoundTrip = ardor::presetFromJson(ardor::toJson(scenesPreset));
    require(scenesRoundTrip.sceneSet
              && scenesRoundTrip.sceneSet->scenes[0].name == "Verse"
              && scenesRoundTrip.sceneSet->openIn == ardor::PresetSceneOpenMode::Scenes
              && scenesRoundTrip.sceneMidiBindings.size() == 4
              && scenesRoundTrip.sceneMidiBindings[0].sceneId == "scene-2",
            "scene set and named MIDI actions round trip");
    ardor::Preset flattenedScene;
    std::string flattenError;
    require(ardor::flattenPresetScene(scenesPreset, 2, flattenedScene, flattenError),
            flattenError);
    require(flattenedScene.version == 1 && !flattenedScene.sceneSet
              && flattenedScene.sceneMidiBindings.empty(),
            "flatten should remove scene-only data and choose the compatible serial version");
    require(flattenedScene.midiBindings.size() == scenesPreset.midiBindings.size()
              && std::fabs(flattenedScene.global.inputGainDb - -1.0f) < 1.0e-6f
              && std::fabs(flattenedScene.global.outputGainDb - -4.0f) < 1.0e-6f
              && flattenedScene.blocks[1].enabled
              && std::fabs(flattenedScene.blocks[1].params.at("mix").get<float>() - 0.3f) < 1.0e-6f,
            "flatten should resolve the selected sound while preserving compatible MIDI");
    require(flattenedScene.blocks[1].sceneBypass == ardor::PresetSceneBypassPolicy::Cut,
            "legacy flatten should clear scene-only tail policy");
    const auto flattenedJson = ardor::toJson(flattenedScene);
    require(!flattenedJson.contains("sceneSet")
              && !flattenedJson.contains("sceneMidiMappings")
              && !flattenedJson["blocks"][1].contains("sceneBypass"),
            "flattened serialization must contain no version-4 scene fields");
    auto overflowingFlatten = scenesPreset;
    overflowingFlatten.global.outputGainDb = 12.0f;
    require(!ardor::flattenPresetScene(
              overflowingFlatten, 2, flattenedScene, flattenError)
              && flattenError.find("output range") != std::string::npos,
            "flatten must reject a scene trim that cannot fit output gain");
    bool rejectedSceneMidiOverlap = false;
    try {
      auto invalid = scenesJson;
      invalid["sceneMidiMappings"][0]["controlChange"] = 11;
      (void)ardor::presetFromJson(invalid);
    } catch (const std::invalid_argument&) {
      rejectedSceneMidiOverlap = true;
    }
    require(rejectedSceneMidiOverlap,
            "named scene MIDI must not overlap parameter MIDI");
    bool rejectedMissingMidiScene = false;
    try {
      auto invalid = scenesJson;
      invalid["sceneMidiMappings"][0]["sceneId"] = "missing";
      (void)ardor::presetFromJson(invalid);
    } catch (const std::invalid_argument&) {
      rejectedMissingMidiScene = true;
    }
    require(rejectedMissingMidiScene,
            "named scene MIDI must reference a stable scene ID");
    auto sceneOnlyJson = scenesJson;
    sceneOnlyJson.erase("midiMappings");
    const auto sceneOnlyPlan = ardor::buildChainPlan(ardor::presetFromJson(sceneOnlyJson), {});
    require(sceneOnlyPlan.blocks[1].status == ardor::ChainBlockStatus::Ready,
            "scene-targeted disabled blocks should be prepared for live enable");

    auto letRingJson = scenesJson;
    letRingJson["blocks"][1]["type"] = "irreverb";
    letRingJson["blocks"][1]["asset"] = "irs/hall.wav";
    letRingJson["blocks"][1]["params"] = {{"mix", 0.5}};
    letRingJson["blocks"][1]["sceneBypass"] = "letRing";
    const auto letRingPreset = ardor::presetFromJson(letRingJson);
    require(letRingPreset.blocks[1].sceneBypass == ardor::PresetSceneBypassPolicy::LetRing,
            "IR reverb let-ring policy parses");
    const auto letRingRoundTrip = ardor::toJson(letRingPreset);
    require(letRingRoundTrip["blocks"][1]["sceneBypass"] == "letRing",
            "IR reverb let-ring policy round trips");
    require(ardor::buildChainPlan(letRingPreset, {}).blocks[1].sceneLetRing,
            "chain plan retains IR reverb let-ring policy");

    auto delayLetRingJson = scenesJson;
    delayLetRingJson["blocks"][1]["sceneBypass"] = "letRing";
    require(ardor::presetFromJson(delayLetRingJson).blocks[1].sceneBypass
              == ardor::PresetSceneBypassPolicy::LetRing,
            "hosted delay accepts let ring after wet-path separation");

    bool rejectedUnsupportedLetRing = false;
    try {
      auto invalid = scenesJson;
      invalid["blocks"][1]["type"] = "mod";
      invalid["blocks"][1]["sceneBypass"] = "letRing";
      (void)ardor::presetFromJson(invalid);
    } catch (const std::invalid_argument&) {
      rejectedUnsupportedLetRing = true;
    }
    require(rejectedUnsupportedLetRing, "let ring remains unavailable for modulation blocks");

    bool rejectedLegacyLetRing = false;
    try {
      auto invalid = letRingJson;
      invalid["version"] = 1;
      invalid.erase("sceneSet");
      (void)ardor::presetFromJson(invalid);
    } catch (const std::invalid_argument&) {
      rejectedLegacyLetRing = true;
    }
    require(rejectedLegacyLetRing, "let ring requires preset version 4");

    bool rejectedMissingSceneSet = false;
    try {
      auto invalid = scenesJson;
      invalid.erase("sceneSet");
      (void)ardor::presetFromJson(invalid);
    } catch (const std::invalid_argument&) {
      rejectedMissingSceneSet = true;
    }
    require(rejectedMissingSceneSet, "version 4 requires scene set");

    bool rejectedSceneTargetMismatch = false;
    try {
      auto invalid = scenesJson;
      invalid["sceneSet"]["scenes"][3]["targets"].erase(2);
      (void)ardor::presetFromJson(invalid);
    } catch (const std::invalid_argument&) {
      rejectedSceneTargetMismatch = true;
    }
    require(rejectedSceneTargetMismatch, "all scenes require identical target addresses");

    bool rejectedSceneDefault = false;
    try {
      auto invalid = scenesJson;
      invalid["sceneSet"]["defaultSceneId"] = "missing";
      (void)ardor::presetFromJson(invalid);
    } catch (const std::invalid_argument&) {
      rejectedSceneDefault = true;
    }
    require(rejectedSceneDefault, "default scene must exist");

    bool rejectedSceneValueType = false;
    try {
      auto invalid = scenesJson;
      invalid["sceneSet"]["scenes"][0]["targets"][1]["value"] = 1;
      (void)ardor::presetFromJson(invalid);
    } catch (const std::invalid_argument&) {
      rejectedSceneValueType = true;
    }
    require(rejectedSceneValueType, "scene enabled target requires boolean value");

    const auto legacyEffectsJson = nlohmann::json::parse(R"({
      "version": 1,
      "name": "Legacy placeholders",
      "routing": "serial",
      "global": {},
      "blocks": [
        {"id":"old-delay", "type":"time", "enabled":true, "asset":"", "params":{}},
        {"id":"old-chorus", "type":"modulation", "enabled":true, "asset":"", "params":{}},
        {"id":"old-compressor", "type":"dynamics", "enabled":true, "asset":"", "params":{}}
      ]
    })");
    const auto migratedEffects = ardor::presetFromJson(legacyEffectsJson);
    require(migratedEffects.blocks[0].type == "delay"
              && migratedEffects.blocks[0].params.value("mode", "") == "tape",
            "legacy time placeholder should migrate to tape delay");
    require(migratedEffects.blocks[1].type == "mod"
              && migratedEffects.blocks[1].params.value("mode", "") == "chorus",
            "legacy modulation placeholder should migrate to chorus");
    require(migratedEffects.blocks[2].type == "dynamics"
              && migratedEffects.blocks[2].params.value("mode", "") == "compressor",
            "legacy dynamics placeholder should migrate to compressor");
    const auto migratedPlan = ardor::buildChainPlan(migratedEffects, {});
    require(migratedPlan.runnableBlockCount == 3, "all migrated placeholders should be runnable");

    bool rejectedParallel = false;
    try {
      (void)ardor::presetFromJson(nlohmann::json::parse(R"({
        "version": 1,
        "name": "Parallel Fail",
        "routing": "parallel",
        "global": {},
        "blocks": []
      })"));
    } catch (const std::invalid_argument&) {
      rejectedParallel = true;
    }
    require(rejectedParallel, "reject non-serial preset");

    ardor::Preset badWrite = preset;
    badWrite.routing = "parallel";
    bool rejectedWrite = false;
    try {
      (void)ardor::toJson(badWrite);
    } catch (const std::invalid_argument&) {
      rejectedWrite = true;
    }
    require(rejectedWrite, "reject non-serial write");

    const ardor::Preset roundTrip = ardor::presetFromJson(ardor::toJson(preset));
    require(roundTrip.blocks.size() == 2, "round trip block count");
    require(roundTrip.blocks[1].id == "block-2", "round trip block id");
    require(roundTrip.blocks[1].params.at("levelDb").get<float>() == -3.0f, "round trip block param");
    const auto expressionRoundTrip = ardor::presetFromJson(ardor::toJson(expressionPreset));
    require(expressionRoundTrip.expression && expressionRoundTrip.expression->blockId == "block-2",
            "expression assignment round trip");

    bool rejectedMissingExpressionBlock = false;
    try {
      auto invalid = expressionJson;
      invalid["expression"]["blockId"] = "missing-block";
      (void)ardor::presetFromJson(invalid);
    } catch (const std::invalid_argument&) {
      rejectedMissingExpressionBlock = true;
    }
    require(rejectedMissingExpressionBlock, "reject expression assignment to missing block");

    bool rejectedExpressionRange = false;
    try {
      auto invalid = expressionJson;
      invalid["expression"]["minimum"] = 1.0;
      invalid["expression"]["maximum"] = 0.0;
      (void)ardor::presetFromJson(invalid);
    } catch (const std::invalid_argument&) {
      rejectedExpressionRange = true;
    }
    require(rejectedExpressionRange, "reject inverted expression range");

    bool rejectedAbsoluteAsset = false;
    try {
      auto invalid = json;
      invalid["blocks"][0]["asset"] = "/tmp/clean.nam";
      (void)ardor::presetFromJson(invalid);
    } catch (const std::invalid_argument&) {
      rejectedAbsoluteAsset = true;
    }
    require(rejectedAbsoluteAsset, "reject absolute asset path");

    bool rejectedTraversalAsset = false;
    try {
      auto invalid = json;
      invalid["blocks"][0]["asset"] = "../models/clean.nam";
      (void)ardor::presetFromJson(invalid);
    } catch (const std::invalid_argument&) {
      rejectedTraversalAsset = true;
    }
    require(rejectedTraversalAsset, "reject traversal asset path");

    auto dualJson = json;
    dualJson["blocks"] = nlohmann::json::array({{
      {"id", "dual"}, {"type", "dualAmp"}, {"enabled", true}, {"asset", ""},
      {"params", {
        {"leftNamAsset", "models/left.nam"}, {"leftIrAsset", "irs/left.wav"},
        {"rightNamAsset", "models/right.nam"}, {"rightIrAsset", "irs/right.wav"},
      }},
    }});
    const auto dualPreset = ardor::presetFromJson(dualJson);
    require(dualPreset.blocks[0].params.value("rightIrAsset", "") == "irs/right.wav",
            "dual amp nested assets parse");
    bool rejectedDualTraversal = false;
    try {
      dualJson["blocks"][0]["params"]["rightIrAsset"] = "../escape.wav";
      (void)ardor::presetFromJson(dualJson);
    } catch (const std::invalid_argument&) {
      rejectedDualTraversal = true;
    }
    require(rejectedDualTraversal, "reject dual amp traversal asset");

    const auto dualRigJson = nlohmann::json::parse(R"({
      "version": 2,
      "name": "Two independent rigs",
      "routing": "serial",
      "global": {},
      "blocks": [{
        "id": "rig",
        "type": "dualRig",
        "enabled": true,
        "asset": "",
        "params": {
          "inputMode": "sum",
          "leftLevelDb": 0.0,
          "rightLevelDb": -3.0,
          "leftPolarityInvert": false,
          "rightPolarityInvert": true
        },
        "lanes": {
          "left": {
            "blocks": [
              {"id":"left-nam","type":"nam","enabled":true,"asset":"models/left.nam","params":{}},
              {"id":"left-cab","type":"cab","enabled":true,"asset":"irs/left.wav","params":{}},
              {"id":"left-chorus","type":"mod","enabled":true,"asset":"","params":{"mode":"chorus"}}
            ]
          },
          "right": {
            "blocks": [
              {"id":"right-nam","type":"nam","enabled":true,"asset":"models/right.nam","params":{}},
              {"id":"right-cab","type":"cab","enabled":true,"asset":"irs/right.wav","params":{}},
              {"id":"right-delay","type":"delay","enabled":true,"asset":"","params":{"mode":"digital"}}
            ]
          }
        }
      }]
    })");
    const auto dualRigPreset = ardor::presetFromJson(dualRigJson);
    require(dualRigPreset.version == 2, "dual rig requires preset version 2");
    require(dualRigPreset.blocks.size() == 1 && dualRigPreset.blocks[0].type == "dualRig",
            "dual rig top-level block parses");
    require(dualRigPreset.blocks[0].lanes[0].size() == 3
              && dualRigPreset.blocks[0].lanes[1].size() == 3,
            "dual rig preserves two child chains");
    require(dualRigPreset.blocks[0].lanes[0][0].asset == "models/left.nam"
              && dualRigPreset.blocks[0].lanes[1][2].params.value("mode", "") == "digital",
            "dual rig child assets and parameters parse");
    const auto dualRigRoundTrip = ardor::presetFromJson(ardor::toJson(dualRigPreset));
    require(dualRigRoundTrip.blocks[0].lanes[0][2].id == "left-chorus"
              && dualRigRoundTrip.blocks[0].lanes[1][1].asset == "irs/right.wav",
            "dual rig child chains round trip");

    bool rejectedNestedDualRig = false;
    try {
      auto nested = dualRigJson;
      nested["blocks"][0]["lanes"]["left"]["blocks"][0] = nested["blocks"][0];
      (void)ardor::presetFromJson(nested);
    } catch (const std::invalid_argument&) {
      rejectedNestedDualRig = true;
    }
    require(rejectedNestedDualRig, "reject nested dual rig split regions");

    const auto wdwJson = nlohmann::json::parse(R"({
      "version": 3,
      "name": "Wet Dry Wet",
      "routing": "wdw",
      "global": {"inputGainDb": -3.0, "outputGainDb": -1.0, "safetyLimitDb": -1.0},
      "blocks": [],
      "wdw": {
        "dry": {
          "levelDb": -2.0, "pan": -0.25, "enabled": true,
          "blocks": [
            {"id":"dry-nam","type":"nam","enabled":true,"asset":"models/dry.nam","params":{}},
            {"id":"dry-cab","type":"cab","enabled":true,"asset":"irs/dry.wav","params":{"mix":1.0}}
          ]
        },
        "wet": {
          "levelDb": -6.0, "width": 0.7, "enabled": true,
          "blocks": [
            {"id":"wet-nam","type":"nam","enabled":true,"asset":"models/wet.nam","params":{}},
            {"id":"wet-cab","type":"cab","enabled":true,"asset":"irs/wet.wav","params":{"mix":1.0}},
            {"id":"wet-delay","type":"delay","enabled":true,"asset":"","params":{"mode":"digital"}}
          ]
        }
      }
    })");
    const auto wdwPreset = ardor::presetFromJson(wdwJson);
    require(wdwPreset.version == 3 && wdwPreset.routing == "wdw" && wdwPreset.wdw,
            "WDW preset parses its version and routing");
    require(wdwPreset.blocks.empty() && wdwPreset.wdw->dry.blocks.size() == 2
              && wdwPreset.wdw->wet.blocks.size() == 3,
            "WDW preset preserves complete dry and wet lanes");
    require(wdwPreset.wdw->dry.pan == -0.25f && wdwPreset.wdw->wet.width == 0.7f,
            "WDW lane mix controls parse");
    auto wdwExpressionJson = wdwJson;
    wdwExpressionJson["expression"] = {
      {"blockId", "wet-delay"}, {"parameter", "mix"},
      {"minimum", 0.0}, {"maximum", 1.0}, {"inverted", false},
    };
    const auto wdwExpression = ardor::presetFromJson(wdwExpressionJson);
    require(wdwExpression.expression && wdwExpression.expression->blockId == "wet-delay",
            "WDW expression can target a lane block");
    auto wdwMidiJson = wdwJson;
    wdwMidiJson["wdw"]["wet"]["blocks"][2]["enabled"] = false;
    wdwMidiJson["midiMappings"] = nlohmann::json::array({{
      {"channel", 0}, {"controlChange", 22}, {"mode", "toggle"},
      {"actions", nlohmann::json::array({nlohmann::json{
        {"target", "blockEnabled"}, {"blockId", "wet-delay"},
        {"value1", 0}, {"value2", 1},
      }})},
    }});
    const auto wdwMidi = ardor::presetFromJson(wdwMidiJson);
    const auto wdwMidiPlan = ardor::buildChainPlanForBlocks(
      wdwMidi.global, wdwMidi.wdw->wet.blocks, {}, wdwMidi.midiBindings);
    require(wdwMidiPlan.blocks[2].status == ardor::ChainBlockStatus::Ready
              && !wdwMidiPlan.blocks[2].enabled,
            "WDW MIDI block targets should prepare disabled lane blocks");
    const auto wdwRoundTrip = ardor::presetFromJson(ardor::toJson(wdwPreset));
    require(wdwRoundTrip.wdw && wdwRoundTrip.wdw->dry.blocks[1].id == "dry-cab"
              && wdwRoundTrip.wdw->wet.blocks[2].params.value("mode", "") == "digital",
            "WDW lanes round trip");
    const auto wdwSerialized = ardor::toJson(wdwPreset);
    require(!wdwSerialized["wdw"]["dry"].contains("width")
              && !wdwSerialized["wdw"]["wet"].contains("pan"),
            "WDW serialization keeps dry pan and wet width semantics explicit");
    bool rejectedWdwTopLevelBlocks = false;
    try {
      auto invalid = wdwJson;
      invalid["blocks"] = nlohmann::json::array({json["blocks"][0]});
      (void)ardor::presetFromJson(invalid);
    } catch (const std::invalid_argument&) {
      rejectedWdwTopLevelBlocks = true;
    }
    require(rejectedWdwTopLevelBlocks, "reject top-level blocks in WDW preset");

    bool rejectedAbsoluteWrite = false;
    try {
      auto invalid = preset;
      invalid.blocks[0].asset = "/tmp/clean.nam";
      (void)ardor::toJson(invalid);
    } catch (const std::invalid_argument&) {
      rejectedAbsoluteWrite = true;
    }
    require(rejectedAbsoluteWrite, "reject absolute asset on write");

    const auto root = std::filesystem::temp_directory_path() / ("ardor-preset-smoke-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::remove_all(root);
    ardor::PresetStore store(root);
    const ardor::PresetSlot slot{2, 3};

    const auto empty = store.loadOrEmpty(slot);
    require(empty.name == "Empty 4", "missing preset should load as an empty slot");
    require(empty.blocks.empty(), "missing preset should have an empty effect chain");
    require(!std::filesystem::exists(store.pathFor(slot)), "loading an empty slot should not save it implicitly");

    ardor::Preset saved;
    saved.name = "Bank 2 Slot 3";
    saved.blocks.push_back({"block-a", "nam", true, "models/a.nam", nlohmann::json::object()});
    store.save(slot, saved);
    require(std::filesystem::exists(root / "presets/bank-002/preset-3.json"), "saved preset exists");
#ifndef _WIN32
    const auto lockPath = root / "presets/bank-002/preset-3.json.lock";
    using std::filesystem::perms;
    require((std::filesystem::status(lockPath).permissions() & (perms::group_all | perms::others_all))
              == perms::none,
            "preset lock is private to its owner");
#endif

    ardor::PresetSession session;
    session.load(store, slot);
    require(!session.isDirty(), "clean after load");
    session.working().name = "Edited";
    require(session.isDirty(), "dirty after edit");
    session.discard();
    require(session.working().name == "Bank 2 Slot 3", "discard restores saved name");
    require(!session.isDirty(), "clean after discard");
    session.working().name = "Saved Edit";
    session.save();
    require(!session.isDirty(), "clean after save");
    require(store.load(slot).name == "Saved Edit", "saved edit persisted");

    ardor::Preset diskChanged = saved;
    diskChanged.name = "Disk Changed";
    store.save(slot, diskChanged);
    session.working().name = "Stale Edit";
    require(session.isDirty(), "dirty before discard reload");
    session.discard();
    require(session.working().name == "Disk Changed", "discard reloads disk change");
    require(!session.isDirty(), "clean after reload");

    const ardor::PresetSlot sceneSourceSlot{2, 2};
    const ardor::PresetSlot sceneCopySlot{2, 1};
    store.save(sceneSourceSlot, scenesPreset);
    const auto sceneCopy = store.load(sceneSourceSlot);
    store.save(sceneCopySlot, sceneCopy);
    require(ardor::toJson(store.load(sceneCopySlot)) == ardor::toJson(scenesPreset),
            "copying a stored preset between slots must preserve complete scene data");

    // Corrupt preset: garbage bytes → load must throw
    {
      const auto corruptPath = store.pathFor(slot);
      {
        std::ofstream out(corruptPath, std::ios::trunc);
        out << "this is not json {{{{";
      }
      bool threw = false;
      try {
        store.load(slot);
      } catch (const std::exception&) {
        threw = true;
      }
      require(threw, "load should throw on corrupt preset");

      // Stale .tmp from interrupted save: save should remove it
      const auto tmpPath = corruptPath.parent_path() / (corruptPath.filename().string() + ".tmp");
      {
        std::ofstream(tmpPath, std::ios::trunc) << "stale content";
      }
      require(std::filesystem::exists(tmpPath), "stale tmp exists before save");
      ardor::Preset recover;
      recover.name = "Recovered";
      store.save(slot, recover);
      require(!std::filesystem::exists(tmpPath), "save removes stale tmp");
      require(store.load(slot).name == "Recovered", "load succeeds after recovery save");
    }

    const auto dataRoot = std::filesystem::temp_directory_path() / ("ardor-chain-smoke-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::remove_all(dataRoot);
    std::filesystem::create_directories(dataRoot / "models");
    std::filesystem::create_directories(dataRoot / "irs");
    std::filesystem::create_directories(dataRoot / "assets/wah");
    std::ofstream(dataRoot / "models/ok.nam").put('\n');
    std::ofstream(dataRoot / "irs/ok.wav").put('\n');
    std::ofstream(dataRoot / "assets/wah/gcb95.wahtable").put('\n');

    ardor::Preset wahPlanPreset;
    wahPlanPreset.name = "Wah";
    wahPlanPreset.blocks.push_back({"wah-1", "wah", true, "",
                                    {{"mode", "gcb95"}, {"position", 0.0f}, {"level", 0.0f}}, {}});
    const auto wahPlan = ardor::buildChainPlan(wahPlanPreset, dataRoot);
    require(wahPlan.blocks.size() == 1
              && wahPlan.blocks[0].status == ardor::ChainBlockStatus::Ready,
            "GCB-95 wah should plan as a runnable built-in block");
    require(wahPlan.blocks[0].assetPath == dataRoot / "assets/wah/gcb95.wahtable",
            "wah should resolve its packaged circuit table");
    wahPlanPreset.blocks[0].params["mode"] = "unknown";
    require(ardor::buildChainPlan(wahPlanPreset, dataRoot).blocks[0].status
              == ardor::ChainBlockStatus::Unsupported,
            "unknown wah modes should remain unsupported");

    // The widener has no asset of any kind. Holding it to the asset rule that
    // the model and cabinet blocks follow kept it out of every chain.
    ardor::Preset widenerPlanPreset;
    widenerPlanPreset.name = "Widener";
    widenerPlanPreset.blocks.push_back({"stereo-1", "stereo", true, "",
                                        {{"width", 1.0f}}, {}});
    const auto widenerPlan = ardor::buildChainPlan(widenerPlanPreset, dataRoot);
    require(widenerPlan.blocks.size() == 1
              && widenerPlan.blocks[0].status == ardor::ChainBlockStatus::Ready,
            "the stereo widener should plan as runnable without an asset");
    require(widenerPlan.runnableBlockCount == 1,
            "the stereo widener should count towards the runnable blocks");

    ardor::Preset chainPreset;
    chainPreset.global.inputGainDb = -6.0f;
    chainPreset.global.outputGainDb = -3.0f;
    chainPreset.global.safetyLimitDb = -2.0f;
    chainPreset.blocks.push_back({"ready", "nam", true, "models/ok.nam", nlohmann::json::object()});
    chainPreset.blocks[0].params = nlohmann::json{{"levelDb", -1.0f}};
    chainPreset.blocks.push_back({"disabled", "cab", false, "irs/missing.wav", nlohmann::json::object()});
    chainPreset.blocks.push_back({"empty", "cab", true, "", nlohmann::json::object()});
    chainPreset.blocks.push_back({"missing", "cab", true, "irs/missing.wav", nlohmann::json::object()});
    chainPreset.blocks.push_back({"escape", "nam", true, "../outside.nam", nlohmann::json::object()});
    chainPreset.blocks.push_back({"trem", "mod", true, "", nlohmann::json{{"mode", "vintage_trem"}}});
    chainPreset.blocks.push_back({"bad-mod", "mod", true, "", nlohmann::json{{"mode", "bogus"}}});
    chainPreset.blocks.push_back({"future", "delay", true, "", nlohmann::json::object()});
    chainPreset.blocks.push_back({"compressor", "dynamics", true, "", nlohmann::json{{"mode", "compressor"}}});
    chainPreset.blocks.push_back({"noise-gate", "dynamics", true, "", nlohmann::json{{"mode", "noise_gate"}}});
    chainPreset.blocks.push_back({"cab-ready", "cab", true, "irs/ok.wav", nlohmann::json{{"mix", 1.0f}}});

    const ardor::ChainPlan plan = ardor::buildChainPlan(chainPreset, dataRoot);
    require(plan.blocks.size() == 11, "chain plan block count");
    require(std::fabs(plan.inputGain - ardor::dbToGain(-6.0f)) < 0.0001f, "chain input gain");
    require(std::fabs(plan.outputGain - ardor::dbToGain(-3.0f)) < 0.0001f, "chain output gain");
    require(std::fabs(plan.safetyLimit - ardor::dbToGain(-2.0f)) < 0.0001f, "chain safety limit");
    require(plan.blocks[0].status == ardor::ChainBlockStatus::Ready, "ready block");
    require(plan.blocks[0].assetPath == dataRoot / "models/ok.nam", "resolved nam asset");
    require(plan.blocks[0].params.at("levelDb").get<float>() == -1.0f, "chain params copied");
    require(plan.blocks[1].status == ardor::ChainBlockStatus::Disabled, "disabled block");
    require(plan.blocks[2].status == ardor::ChainBlockStatus::MissingAsset, "empty asset");
    require(plan.blocks[3].status == ardor::ChainBlockStatus::MissingAsset, "missing asset");
    require(plan.blocks[4].status == ardor::ChainBlockStatus::MissingAsset, "escaped asset");
    require(plan.blocks[5].status == ardor::ChainBlockStatus::Ready, "daisy mod block");
    require(plan.blocks[6].status == ardor::ChainBlockStatus::Unsupported, "unsupported daisy mode");
    require(plan.blocks[7].status == ardor::ChainBlockStatus::Unsupported, "unsupported block");
    require(plan.blocks[8].status == ardor::ChainBlockStatus::Ready, "compressor block");
    require(plan.blocks[9].status == ardor::ChainBlockStatus::Ready, "noise gate block");
    require(plan.blocks.back().assetPath == dataRoot / "irs/ok.wav", "resolved cab asset");
    require(plan.runnableBlockCount == 5, "runnable block count");

    auto rigPlanPreset = dualRigPreset;
    for (auto& lane : rigPlanPreset.blocks[0].lanes) {
      lane[0].asset = "models/ok.nam";
      lane[1].asset = "irs/ok.wav";
    }
    const auto rigPlan = ardor::buildChainPlan(rigPlanPreset, dataRoot);
    require(rigPlan.blocks[0].status == ardor::ChainBlockStatus::Ready,
            "dual rig parent plan is runnable");
    require(rigPlan.blocks[0].lanes[0].size() == 3
              && rigPlan.blocks[0].lanes[1][0].assetPath == dataRoot / "models/ok.nam",
            "dual rig child plans resolve assets recursively");
    require(rigPlan.runnableBlockCount == 7,
            "dual rig runnable count includes the split and both child chains");
    rigPlanPreset.blocks[0].enabled = false;
    require(ardor::buildChainPlan(rigPlanPreset, dataRoot).runnableBlockCount == 0,
            "disabled dual rig excludes its child chains from runnable count");

    ardor::PresetStore preflightStore(dataRoot);
    ardor::Preset preflightReady;
    preflightReady.name = "Preflight ready";
    preflightReady.blocks.push_back({"trem", "mod", true, "", {{"mode", "vintage_trem"}}});
    preflightStore.save({0, 0}, preflightReady);
    std::string preflightError;
    require(ardor::preflightPresetSlot(preflightStore, {0, 0}, dataRoot, {48000, 64, 8192}, preflightError),
            "side-effect-free preset preflight should accept a valid plan");

    ardor::Preset preflightBadCab;
    preflightBadCab.name = "Preflight invalid cabinet";
    preflightBadCab.blocks.push_back({"cab", "cab", true, "irs/ok.wav", nlohmann::json::object()});
    preflightStore.save({0, 1}, preflightBadCab);
    require(!ardor::preflightPresetSlot(preflightStore, {0, 1}, dataRoot, {48000, 64, 8192}, preflightError),
            "preflight must reject a bad cabinet before a live-engine swap");
    require(preflightError.find("failed to load IR") != std::string::npos,
            "preflight cabinet error should explain the rejection");

    ardor::Preset duplicateDaisy;
    duplicateDaisy.name = "Duplicate Daisy";
    duplicateDaisy.blocks.push_back({"mod-a", "mod", true, "", {{"mode", "vintage_trem"}}});
    duplicateDaisy.blocks.push_back({"mod-b", "mod", true, "", {{"mode", "phaser"}}});
    ardor::PedalEngine duplicateDaisyEngine;
    std::string duplicateDaisyError;
    require(ardor::applyPreset(duplicateDaisyEngine, duplicateDaisy, dataRoot, {48000, 64, 8192}, duplicateDaisyError),
            "multiple Daisy blocks in one category should have independent state");
    std::array<float, 64> duplicateInput{};
    std::array<float, 64> duplicateLeft{};
    std::array<float, 64> duplicateRight{};
    duplicateInput[0] = 0.5f;
    duplicateDaisyEngine.processBlock(duplicateInput.data(), duplicateLeft.data(), duplicateRight.data(), duplicateLeft.size());
    for (const float sample : duplicateLeft) {
      require(std::isfinite(sample), "duplicate Daisy chain left output must be finite");
    }
    for (const float sample : duplicateRight) {
      require(std::isfinite(sample), "duplicate Daisy chain right output must be finite");
    }

    ardor::Preset noiseGatePreset;
    noiseGatePreset.name = "Noise Gate";
    noiseGatePreset.blocks.push_back({"gate", "dynamics", true, "", {
      {"mode", "noise_gate"}, {"threshold_db", -20.0f}, {"reduction_db", 80.0f},
      {"attack_ms", 1.0f}, {"hold_ms", 0.0f}, {"release_ms", 50.0f},
      {"hysteresis_db", 6.0f}, {"sidechain_hpf_hz", 80.0f},
    }});
    ardor::PedalEngine noiseGateEngine;
    std::string noiseGateError;
    require(ardor::applyPreset(
              noiseGateEngine, noiseGatePreset, dataRoot, {48000, 64, 8192}, noiseGateError),
            "noise gate preset should load through the prepared runtime path");
    std::array<float, 64> gateInput{};
    std::array<float, 64> gateLeft{};
    std::array<float, 64> gateRight{};
    gateInput.fill(0.001f);
    for (int block = 0; block < 1000; ++block) {
      noiseGateEngine.processBlock(
        gateInput.data(), gateLeft.data(), gateRight.data(), gateInput.size());
    }
    require(std::fabs(gateLeft.back()) < 1.0e-6f,
            "prepared noise gate runtime should attenuate quiet input");

    std::filesystem::remove_all(dataRoot);
    std::filesystem::remove_all(root);

    ardor::RuntimeState runtime;
    require(!runtime.effectsBypassed(), "runtime starts enabled");
    runtime.observeRealtimeStats(0, 100, 0, 1);
    runtime.observeRealtimeStats(100, 200, 1, 2);
    runtime.observeRealtimeStats(200, 300, 2, 3);
    require(!runtime.effectsBypassed(), "single over-budget callbacks should not bypass");
    runtime.observeRealtimeStats(300, 400, 3, 10);
    runtime.observeRealtimeStats(400, 500, 10, 17);
    require(!runtime.effectsBypassed(), "second high-rate second should not bypass");
    runtime.observeRealtimeStats(500, 600, 17, 24);
    require(runtime.effectsBypassed(), "third high-rate second bypasses effects");
    runtime.observeRealtimeStats(600, 700, 24, 24);
    runtime.observeRealtimeStats(700, 800, 24, 24);
    runtime.observeRealtimeStats(800, 900, 24, 24);
    require(runtime.effectsBypassed(), "stable seconds must not automatically retry a latched overload bypass");
    runtime.clearEffectsBypass();
    require(!runtime.effectsBypassed(), "explicit recovery clears bypass");
    runtime.changePreset();
    require(!runtime.effectsBypassed(), "preset change clears bypass");

    // A late WDW worker gives no late callback, but the player hears each missed
    // block. The same limit of 5% for 3 s applies. The pipeline holds a block at
    // times in normal use: 14 of 20000 blocks in the test on the pedal.
    for (int second = 0; second < 10; ++second) {
      runtime.observeRealtimeStats(0, 750, 0, 0, 37);
    }
    require(!runtime.effectsBypassed(), "a few missed worker blocks should not bypass");
    runtime.observeRealtimeStats(0, 750, 0, 0, 38);
    runtime.observeRealtimeStats(0, 750, 0, 0, 38);
    runtime.observeRealtimeStats(0, 750, 0, 0, 0);
    runtime.observeRealtimeStats(0, 750, 0, 0, 750);
    runtime.observeRealtimeStats(0, 750, 0, 0, 750);
    require(!runtime.effectsBypassed(), "a stable second should start the count again");
    runtime.observeRealtimeStats(0, 750, 0, 0, 750);
    require(runtime.effectsBypassed(), "three seconds of missed worker blocks bypass effects");
    runtime.changePreset();
    runtime.observeRealtimeStats(750, 750, 0, 0, 5);
    runtime.observeRealtimeStats(750, 750, 0, 0, 5);
    runtime.observeRealtimeStats(750, 750, 0, 0, 5);
    require(!runtime.effectsBypassed(), "a stopped device is not an overload");

    // The counters belong to an engine, and a preset change replaces the engine.
    // A plain subtraction would then give a very large number.
    ardor::CounterDelta missed;
    constexpr uint64_t firstEngine = 1;
    constexpr uint64_t secondEngine = 2;
    require(missed.observe(firstEngine, 4) == 4, "the first count is the full count");
    require(missed.observe(firstEngine, 9) == 5, "the difference in one engine");
    require(missed.observe(secondEngine, 11) == 11, "a new engine starts at zero");
    require(missed.observe(secondEngine, 11) == 0, "no change gives zero");
    require(missed.observe(secondEngine, 2) == 2, "a counter that starts again is a new count");

    // A new engine can get the memory address of a deleted engine.
    std::optional<ardor::PedalEngine> engine;
    ardor::CounterDelta faults;
    engine.emplace();
    require(faults.observe(engine->instanceId(), 1) == 1, "a fault of the first engine");
    engine.emplace();
    require(faults.observe(engine->instanceId(), 1) == 1, "a fault of a new engine at the same address");

    const auto telemetry = ardor::makeRuntimeTelemetry(100, 5, 1, 0.8, 0.2, 1.33, true,
                                                       3, 2, 1, 0.4);
    require(telemetry.callbacks == 100, "telemetry callbacks");
    require(telemetry.overBudget == 5, "telemetry over budget");
    require(std::fabs(telemetry.overBudgetPercent - 5.0) < 0.0001, "telemetry over percent");
    require(telemetry.callbackGaps == 1, "telemetry callback gaps");
    require(telemetry.bypassed, "telemetry bypassed");
    require(std::fabs(telemetry.recentAverageMs - 0.4) < 0.0001,
            "telemetry stores recent callback average");
    require(std::fabs(telemetry.bufferFreePercent - 69.9248) < 0.001,
            "telemetry calculates recent callback headroom");
    require(std::fabs(ardor::recentCallbackAverageMs(100, 40.0, 200, 90.0, 0.2) - 0.5)
              < 0.0001,
            "recent callback average uses only the current sample window");
    const auto line = ardor::formatRuntimeTelemetry(telemetry);
    require(line.find("callbacks=100") != std::string::npos, "formatted callbacks");
    require(line.find("over%=5.00") != std::string::npos, "formatted over percent");
    require(line.find("gaps=1") != std::string::npos, "formatted callback gaps");
    require(line.find("recent_avg=0.40ms") != std::string::npos, "formatted recent average");
    require(line.find("buffer_free=69.92%") != std::string::npos, "formatted buffer headroom");
    require(line.find("bypassed=1") != std::string::npos, "formatted bypass");
    require(line.find("worker_over=3") != std::string::npos, "formatted worker overruns");
    require(line.find("nonfinite=2") != std::string::npos, "formatted non-finite blocks");
    require(line.find("block_mismatch=1") != std::string::npos, "formatted block mismatch");

    const auto telemetryRoot = std::filesystem::temp_directory_path()
      / ("ardor-telemetry-smoke-"
         + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(telemetryRoot);
    const auto telemetryPath = telemetryRoot / "runtime.telemetry";
    std::string telemetryError;
    require(ardor::writeRuntimeTelemetrySnapshot(telemetryPath, telemetry, telemetryError),
            telemetryError);
    std::ifstream telemetryInput(telemetryPath);
    std::string telemetrySnapshot;
    std::getline(telemetryInput, telemetrySnapshot);
    require(telemetrySnapshot == line, "telemetry snapshot matches formatted runtime state");
    require(!std::filesystem::exists(telemetryPath.string() + ".tmp"),
            "telemetry snapshot publish leaves no temporary file");
    std::filesystem::remove_all(telemetryRoot);

    return 0;
  } catch (const std::exception& error) {
    std::cerr << "preset_smoke failed: " << error.what() << '\n';
    return 1;
  }
}

#include "preset/PresetStore.h"
#include "preset/RuntimeState.h"
#include "preset/ScenePlan.h"
#include "ui/ParameterControls.h"
#include "ui/UiModel.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <unordered_set>

namespace {

int require(bool condition)
{
  return condition ? 0 : 1;
}

int require(bool ok, const std::string& message)
{
  if (!ok) {
    std::cerr << message << "\n";
    return 1;
  }
  return 0;
}

void completePreview(ardor::UiState& state)
{
  if (ardor::pendingStructuralPreview(state)) ardor::completeStructuralPreview(state);
}

} // namespace

int main()
{
  auto state = ardor::makeDemoUiState();
  if (require(state.bank.presets.size() == 4, "expected four presets")) return 1;
  if (require(state.bank.name == "Bank 000 - Core Sounds", "expected demo bank name")) return 1;
  if (require(state.activePreset == 0, "expected first preset active")) return 1;
  if (require(state.mode == ardor::UiMode::Preset, "expected preset mode")) return 1;
  if (require(state.masterVolume == 82, "expected demo master volume")) return 1;

  auto tunerState = ardor::makeDemoUiState();
  ardor::enterTunerMode(tunerState);
  if (require(tunerState.mode == ardor::UiMode::Tuner, "tuner mode should be active")) return 1;
  ardor::updateTunerTelemetry(tunerState, {true, 82.4f, -2.1f, 0.95f, "E", 2});
  if (require(tunerState.tuner.signalDetected && tunerState.tuner.note == "E"
                && tunerState.tuner.octave == 2,
              "tuner telemetry should update")) return 1;
  ardor::enterPresetMode(tunerState);
  if (require(tunerState.mode == ardor::UiMode::Preset, "tuner should return to preset mode")) return 1;

  auto looperState = ardor::makeDemoUiState();
  ardor::enterLooperMode(looperState, "Ambient Lead", 128ULL * 1024ULL * 1024ULL);
  if (require(looperState.mode == ardor::UiMode::Looper
                && looperState.looper.lockedPresetName == "Ambient Lead",
              "looper mode should retain the locked preset identity")) return 1;
  ardor::LooperTelemetry loopTelemetry;
  loopTelemetry.revision = 1;
  loopTelemetry.contentRevision = 1;
  loopTelemetry.sessionState = ardor::LooperSessionState::Running;
  loopTelemetry.masterFrames = 480000;
  loopTelemetry.playheadFrame = 240000;
  loopTelemetry.tracks[0].state = ardor::LooperTrackState::Playing;
  loopTelemetry.tracks[0].audible = true;
  const auto looperRevision = looperState.revisions.looper;
  ardor::updateLooperUi(looperState, loopTelemetry, 2, 0.5f);
  if (require(looperState.looper.selectedTrack == 2
                && looperState.looper.telemetry.masterFrames == 480000
                && looperState.looper.clearHoldProgress == 0.5f
                && looperState.revisions.looper > looperRevision,
              "looper telemetry should update its dedicated retained-view revision")) return 1;
  if (require(looperState.looper.modified,
              "new loop content should be marked modified independently of playhead telemetry")) return 1;
  ardor::markLooperSaved(looperState);
  loopTelemetry.revision = 2;
  ardor::updateLooperUi(looperState, loopTelemetry, 2);
  if (require(!looperState.looper.modified,
              "playhead-only telemetry should not dirty a saved loop")) return 1;
  loopTelemetry.revision = 3;
  loopTelemetry.contentRevision = 2;
  ardor::updateLooperUi(looperState, loopTelemetry, 2);
  if (require(looperState.looper.modified,
              "an audio or mix mutation should dirty a saved loop")) return 1;
  ardor::markLooperSaved(looperState);
  ardor::markLooperUnsaved(looperState);
  loopTelemetry.revision = 4;
  loopTelemetry.contentRevision = 3;
  ardor::updateLooperUi(looperState, loopTelemetry, 2);
  if (require(looperState.looper.modified,
              "deleting the durable snapshot should stay unsaved across later mutations")) return 1;

  auto catalogState = ardor::makeDemoUiState();
  std::unordered_set<std::string> assetRows;
  std::size_t tapeDelayCount = 0;
  for (const auto& asset : catalogState.assets) {
    // The browser prints the name and the subtitle side by side, so those two
    // together are what has to be unique. Cabinet and reverb impulse responses
    // are separate asset rows and may use the same filename without sharing a
    // storage path.
    if (require(assetRows.insert(asset.name + "\x1f" + asset.subtitle).second,
                "effect browser rows should be unique")) return 1;
    if (asset.name == "Tape Delay") {
      ++tapeDelayCount;
      if (require(asset.type == "delay" && asset.blockType == "delay" && asset.mode == "tape",
                  "Tape Delay should resolve to the working Daisy effect and delay category")) return 1;
    }
    if (asset.name == "Room Reverb") {
      if (require(asset.type == "reverb" && asset.blockType == "reverb",
                  "Room Reverb should resolve to the dedicated reverb category")) return 1;
    }
    if (asset.name == "Compressor" || asset.name == "Noise Gate"
        || asset.name == "Transient Shaper" || asset.name == "Five Band EQ"
        || asset.name == "GCB-95 Wah" || asset.name == "Stereo Widener") {
      if (require(asset.type == "utility",
                  "dynamics, EQ, wah and the widener should resolve to the Utility category")) return 1;
    }
    if (asset.path.empty()) {
      // A mode is only required where one block type carries several
      // implementations; the stereo widener is the whole of its block type.
      if (require(!asset.blockType.empty(),
                  "built-in assets should have concrete implementation metadata")) return 1;
    }
  }
  if (require(tapeDelayCount == 1, "Tape Delay should appear exactly once")) return 1;

  // Every category the browser offers has to survive the filter. A new family
  // that the filter does not know falls back to "all", so its button does
  // nothing and the family looks broken.
  for (const auto& asset : catalogState.assets) {
    auto filterState = ardor::makeDemoUiState();
    ardor::setCategoryFilter(filterState, asset.type);
    if (require(filterState.categoryFilter == asset.type,
                "the browser filter should accept the " + asset.type + " category")) return 1;
  }
  const auto wahAsset = std::find_if(catalogState.assets.begin(), catalogState.assets.end(),
    [](const auto& asset) { return asset.blockType == "wah" && asset.mode == "gcb95"; });
  if (require(wahAsset != catalogState.assets.end(), "GCB-95 Wah should appear in the effect browser")) return 1;

  // Every block the engine can run has to be reachable from the pedal itself,
  // not only from the manager. Adding each one must also produce a parameter
  // page, or it would sit in a chain with nothing to adjust.
  const std::array<std::pair<const char*, const char*>, 7> browsableBlocks{{
    {"dynamics", "transient_shaper"},
    {"distortion", "rat"},
    {"distortion", "big_cheese"},
    {"distortion", "tape"},
    {"stereo", ""},
    {"irreverb", ""},
    {"mod", "harmonizer"},
  }};
  for (const auto& [blockType, mode] : browsableBlocks) {
    const auto found = std::find_if(catalogState.assets.begin(), catalogState.assets.end(),
      [blockType = blockType, mode = mode](const auto& asset) {
        return asset.blockType == blockType && asset.mode == mode;
      });
    if (require(found != catalogState.assets.end(),
                std::string{blockType} + "/" + mode + " should appear in the effect browser")) return 1;

    auto addState = ardor::makeDemoUiState();
    const auto assetIndex = static_cast<std::size_t>(
      std::distance(catalogState.assets.begin(), found));
    ardor::selectPreset(addState, 0);
    ardor::appendAssetBlock(addState, assetIndex);
    const auto& addedBlocks = addState.bank.presets[addState.activePreset].blocks;
    if (require(!addedBlocks.empty() && addedBlocks.back().type == blockType,
                std::string{blockType} + "/" + mode + " should add a block of its own type")) return 1;
    if (require(ardor::parameterPageCount(addState) > 0,
                std::string{blockType} + "/" + mode + " should expose working controls")) return 1;
    if (std::string{blockType} == "irreverb") {
      const auto& block = addedBlocks.back();
      if (require(block.params.value("reverbTimeRatio", 0.0f) == 1.0f,
                  "new IR reverbs must preserve the original decay by default")) return 1;
      bool foundTime = false;
      for (std::size_t page = 0; page < ardor::parameterPageCount(addState); ++page) {
        for (const auto& control : ardor::parameterPage(addState, page)) {
          if (control.key != "reverbTimeRatio") continue;
          foundTime = control.label == "Reverb time" && control.minimum == 0.25f
            && control.maximum == 1.0f && control.formatted == "100%"
            && control.sceneScope == ardor::UiSceneScope::Unavailable;
          ardor::applyParameterDelta(addState, control, -50);
        }
      }
      if (require(foundTime && addState.bank.presets[addState.activePreset].blocks.back()
                    .params.value("reverbTimeRatio", 0.0f) == 0.5f,
                  "pedal reverb time control must edit the shared stored ratio")) return 1;
    }
  }

  // Tape speed is the only string choice outside the compressor's detector, and
  // the commit path picks the stored value by key. Left without its own branch
  // it silently wrote "peak" into the block, which nothing would have crashed
  // on. Turn the control and check what actually landed in the preset.
  {
    auto speedState = ardor::makeDemoUiState();
    const auto tapeAsset = std::find_if(catalogState.assets.begin(), catalogState.assets.end(),
      [](const auto& asset) { return asset.blockType == "distortion" && asset.mode == "tape"; });
    if (require(tapeAsset != catalogState.assets.end(), "Tape Machine should be browsable")) return 1;
    ardor::selectPreset(speedState, 0);
    ardor::appendAssetBlock(speedState, static_cast<std::size_t>(
      std::distance(catalogState.assets.begin(), tapeAsset)));
    // Adding a block queues a structural preview, and a parameter edit is
    // refused while one is pending. Settle it first.
    completePreview(speedState);

    auto& tapeBlock = speedState.bank.presets[speedState.activePreset].blocks.back();
    if (require(tapeBlock.params.value("speed", std::string{}) == "15",
                "a new tape block should default to 15 ips")) return 1;
    if (require(tapeBlock.params.value("flutter", 1.0f) == 0.0f,
                "a new tape block should ship with the transport inert")) return 1;

    const auto pages = ardor::parameterPage(speedState, 0);
    const auto speedControl = std::find_if(pages.begin(), pages.end(),
      [](const auto& control) { return control.key == "speed"; });
    if (require(speedControl != pages.end(), "tape speed should appear as a control")) return 1;
    ardor::applyParameterDelta(speedState, *speedControl, 1);
    completePreview(speedState);
    const auto& moved = speedState.bank.presets[speedState.activePreset].blocks.back();
    if (require(moved.params.value("speed", std::string{}) == "30",
                "turning tape speed up should store 30, not a compressor detector")) return 1;
  }

  ardor::selectPreset(catalogState, 2);
  ardor::selectBlock(catalogState, 1);
  if (require(ardor::parameterPageCount(catalogState) > 0,
              "demo Chorus should expose working controls")) return 1;
  ardor::selectBlock(catalogState, 2);
  if (require(ardor::parameterPageCount(catalogState) > 0,
              "demo Tape Delay should expose working controls")) return 1;

  auto revisionState = ardor::makeDemoUiState();
  const auto initialRevisions = revisionState.revisions;
  ardor::setUiStatus(revisionState, "Ready");
  if (require(revisionState.revisions.status == initialRevisions.status + 1
                && revisionState.revisions.chain == initialRevisions.chain,
              "status changes should invalidate only the status region")) return 1;
  auto revisionTelemetry = revisionState.telemetry;
  revisionTelemetry.callbacks = 1;
  ardor::updateRealtimeTelemetry(revisionState, revisionTelemetry);
  if (require(revisionState.revisions.telemetry == initialRevisions.telemetry,
              "non-visible telemetry should not invalidate LVGL")) return 1;
  revisionTelemetry.overBudget = 1;
  ardor::updateRealtimeTelemetry(revisionState, revisionTelemetry);
  if (require(revisionState.revisions.telemetry == initialRevisions.telemetry + 1,
              "visible telemetry should invalidate its retained label")) return 1;
  ardor::setMasterVolume(revisionState, 25);
  if (require(revisionState.revisions.header == initialRevisions.header + 1,
              "master volume should invalidate the header region")) return 1;

  auto previewState = ardor::makeDemoUiState();
  const auto previewBlocks = previewState.bank.presets[previewState.activePreset].blocks;
  ardor::appendAssetBlock(previewState, 0);
  if (require(ardor::pendingStructuralPreview(previewState),
              "structural edit should create a pending preview")) return 1;
  const auto pendingCount = previewState.bank.presets[previewState.activePreset].blocks.size();
  ardor::appendAssetBlock(previewState, 1);
  if (require(previewState.bank.presets[previewState.activePreset].blocks.size() == pendingCount,
              "pending preview should reject conflicting structural edits")) return 1;
  ardor::failStructuralPreview(previewState, "test failure");
  if (require(ardor::previewIsSynchronized(previewState)
                && previewState.bank.presets[previewState.activePreset].blocks.size() == previewBlocks.size()
                && previewState.bank.presets[previewState.activePreset].blocks[0].id == previewBlocks[0].id
                && !previewState.dirty,
              "failed preview should restore the previous draft and dirty state")) return 1;

  auto failedSecondEditState = ardor::makeDemoUiState();
  const auto originalBlockCount =
    failedSecondEditState.bank.presets[failedSecondEditState.activePreset].blocks.size();
  ardor::appendAssetBlock(failedSecondEditState, 0);
  completePreview(failedSecondEditState);
  if (require(failedSecondEditState.blockEditUndo.has_value()
                && failedSecondEditState.blockEditUndo->blocks.size() == originalBlockCount,
              "successful structural edit should retain its prior Undo snapshot")) return 1;
  const auto blocksBeforeFailedEdit =
    failedSecondEditState.bank.presets[failedSecondEditState.activePreset].blocks.size();
  ardor::appendAssetBlock(failedSecondEditState, 1);
  if (require(ardor::pendingStructuralPreview(failedSecondEditState),
              "second structural edit should remain pending until completion")) return 1;
  ardor::failStructuralPreview(failedSecondEditState, "second edit failed");
  if (require(failedSecondEditState.bank.presets[failedSecondEditState.activePreset].blocks.size()
                  == blocksBeforeFailedEdit
                && failedSecondEditState.blockEditUndo.has_value()
                && failedSecondEditState.blockEditUndo->blocks.size() == originalBlockCount,
              "failed structural edit should restore the previous Undo history")) return 1;
  if (require(ardor::undoLastBlockEdit(failedSecondEditState)
                && failedSecondEditState.bank.presets[failedSecondEditState.activePreset].blocks.size()
                     == originalBlockCount,
              "Undo after a failed edit should still undo the preceding successful edit")) return 1;
  completePreview(failedSecondEditState);

  previewState.dirty = true;
  if (require(!ardor::requestPresetNavigation(previewState, {0, 1})
                && previewState.navigationPrompt.has_value(),
              "dirty preset navigation should require a decision")) return 1;
  if (require(!ardor::confirmNavigation(previewState, ardor::UiNavigationDecision::Cancel).has_value()
                && !previewState.navigationPrompt.has_value(),
              "cancel should retain the current draft")) return 1;
  (void)ardor::requestPresetNavigation(previewState, {0, 1});
  const auto discardedTarget = ardor::confirmNavigation(previewState, ardor::UiNavigationDecision::Discard);
  if (require(discardedTarget.has_value() && discardedTarget->preset == 1,
              "discard should release the selected destination for activation")) return 1;

  const int masterVolume = state.masterVolume;
  ardor::setActiveInputGainDb(state, 1.0f);
  if (require(state.masterVolume == masterVolume, "preset parameter edits should not change master volume")) return 1;
  if (require(ardor::previewIsSynchronized(state), "global gain is a live edit")) return 1;
  state.dirty = false;

  if (require(ardor::consumePendingSlotRequest(state) == -1, "initial pending slot should be empty")) return 1;
  if (require(ardor::consumePendingSlotRequest(state) == -1, "consume is idempotent when empty")) return 1;
  ardor::selectPreset(state, 2);
  if (require(ardor::consumePendingSlotRequest(state) == 2, "select should post pending slot")) return 1;
  if (require(ardor::consumePendingSlotRequest(state) == -1, "consume clears the request")) return 1;
  if (require(state.activePreset == 2, "preset selection failed")) return 1;
  if (require(state.mode == ardor::UiMode::Preset, "preset selection should return to preset mode")) return 1;
  if (require(!state.blockDrawerOpen, "preset selection should close block drawer")) return 1;
  if (require(!state.paramDrawerOpen, "preset selection should close parameter drawer")) return 1;

  ardor::enterEditMode(state);
  ardor::synchronizePresetSelection(state, 2);
  if (require(state.mode == ardor::UiMode::Preset, "synchronized selection should update the visible mode")) return 1;
  if (require(ardor::consumePendingSlotRequest(state) == -1,
              "synchronized selection must not queue a redundant preset switch")) return 1;

  ardor::selectPreset(state, 99);
  if (require(state.activePreset == 2, "invalid preset selection should be ignored")) return 1;

  ardor::enterEditMode(state);
  if (require(state.mode == ardor::UiMode::Edit, "edit mode should be active")) return 1;
  ardor::openBlockDrawer(state);
  if (require(state.blockDrawerOpen, "block drawer should open")) return 1;
  ardor::setCategoryFilter(state, "modulation");
  if (require(state.categoryFilter == "modulation", "category filter failed")) return 1;
  ardor::setCategoryFilter(state, "delay");
  if (require(state.categoryFilter == "delay", "delay category filter failed")) return 1;
  ardor::setCategoryFilter(state, "reverb");
  if (require(state.categoryFilter == "reverb", "reverb category filter failed")) return 1;
  ardor::setCategoryFilter(state, "utility");
  if (require(state.categoryFilter == "utility", "utility category filter failed")) return 1;
  ardor::closeBlockDrawer(state);
  if (require(!state.blockDrawerOpen, "block drawer close failed")) return 1;
  ardor::setCategoryFilter(state, "bogus");
  if (require(state.categoryFilter == "all", "bad filter should fall back to all")) return 1;

  auto splitState = ardor::makeDemoUiState();
  ardor::Preset emptySplitPreset;
  emptySplitPreset.name = "Split Test";
  ardor::replaceActivePreset(splitState, emptySplitPreset);
  ardor::enterEditMode(splitState);
  const auto splitAsset = std::find_if(splitState.assets.begin(), splitState.assets.end(),
                                       [](const ardor::UiAsset& asset) {
                                         return asset.blockType == "dualRig";
                                       });
  const auto chorusAsset = std::find_if(splitState.assets.begin(), splitState.assets.end(),
                                        [](const ardor::UiAsset& asset) {
                                          return asset.blockType == "mod" && asset.mode == "chorus";
                                        });
  if (require(splitAsset != splitState.assets.end() && chorusAsset != splitState.assets.end(),
              "effect browser should expose Split and lane effects")) return 1;
  const auto splitAssetIndex = static_cast<std::size_t>(
    std::distance(splitState.assets.begin(), splitAsset));
  const auto chorusAssetIndex = static_cast<std::size_t>(
    std::distance(splitState.assets.begin(), chorusAsset));
  ardor::openBlockDrawerAt(splitState, 0);
  ardor::insertAssetBlock(splitState, splitAssetIndex, splitState.blockInsertIndex);
  if (require(splitState.bank.presets[splitState.activePreset].version == 2
                && splitState.bank.presets[splitState.activePreset].blocks.size() == 1
                && splitState.bank.presets[splitState.activePreset].blocks[0].type == "dualRig"
                && splitState.bank.presets[splitState.activePreset].blocks[0].lanes[0].empty()
                && splitState.bank.presets[splitState.activePreset].blocks[0].lanes[1].empty(),
              "Split insertion should create a version-2 region with two empty lanes")) return 1;
  completePreview(splitState);
  ardor::openLaneBlockDrawer(splitState, 0, 1, 0);
  if (require(splitState.blockInsertRig == 0 && splitState.blockInsertLane == 1
                && splitState.blockInsertIndex == 0,
              "right-lane plus should retain its exact insertion target")) return 1;
  ardor::insertLaneAssetBlock(splitState, chorusAssetIndex, 0, 1, 0);
  if (require(splitState.bank.presets[splitState.activePreset].blocks[0].lanes[1].size() == 1
                && splitState.bank.presets[splitState.activePreset].blocks[0].lanes[1][0].type == "mod"
                && splitState.bank.presets[splitState.activePreset].blocks[0].lanes[1][0].params.value("mode", "") == "chorus",
              "lane insertion should append the selected effect to only the targeted rail")) return 1;
  completePreview(splitState);
  if (require(ardor::moveLaneBlock(splitState, 0, 1, 0, 0, 0),
              "lane effects should move between Left and Right")) return 1;
  if (require(splitState.bank.presets[splitState.activePreset].blocks[0].lanes[0].size() == 1
                && splitState.bank.presets[splitState.activePreset].blocks[0].lanes[1].empty()
                && splitState.bank.presets[splitState.activePreset].blocks[0].lanes[0][0].params.value("mode", "") == "chorus",
              "cross-lane moves should preserve effect data and lane order")) return 1;
  completePreview(splitState);
  ardor::selectLaneBlock(splitState, 0, 0, 0);
  const auto* selectedLaneEffect = ardor::selectedUiBlock(splitState);
  if (require(selectedLaneEffect && selectedLaneEffect->type == "mod"
                && splitState.paramDrawerOpen
                && ardor::parameterPageCount(splitState) > 0,
              "lane selection should target the nested effect parameter model")) return 1;
  ardor::setSelectedBlockEnabled(splitState, false);
  if (require(!splitState.bank.presets[splitState.activePreset].blocks[0].lanes[0][0].enabled
                && splitState.bank.presets[splitState.activePreset].blocks[0].enabled,
              "lane bypass should affect the selected child without bypassing the Split")) return 1;
  completePreview(splitState);
  if (require(ardor::deleteSelectedBlock(splitState)
                && splitState.bank.presets[splitState.activePreset].blocks[0].lanes[0].empty()
                && splitState.bank.presets[splitState.activePreset].blocks.size() == 1,
              "deleting a selected lane effect should preserve its Dual Rig container")) return 1;
  completePreview(splitState);
  const auto splitBlockCount = splitState.bank.presets[splitState.activePreset].blocks.size();
  ardor::insertAssetBlock(splitState, splitAssetIndex, splitBlockCount);
  if (require(splitState.bank.presets[splitState.activePreset].blocks.size() == splitBlockCount
                && splitState.statusIsError,
              "a preset should reject a second active Split region")) return 1;

  ardor::Preset sceneUiPreset;
  sceneUiPreset.version = 4;
  sceneUiPreset.name = "Scene Round Trip";
  sceneUiPreset.sceneSet = ardor::PresetSceneSet{};
  sceneUiPreset.sceneSet->defaultSceneId = "scene-1";
  for (std::size_t index = 0; index < sceneUiPreset.sceneSet->scenes.size(); ++index) {
    auto& scene = sceneUiPreset.sceneSet->scenes[index];
    scene.id = "scene-" + std::to_string(index + 1);
    scene.name = "Scene " + std::to_string(index + 1);
    scene.enterTimeMs = index == 1 ? 500 : 0;
  }
  sceneUiPreset.sceneMidiBindings.push_back({
    0, 70, ardor::PresetSceneMidiActionType::SelectScene, "scene-2",
  });
  auto sceneUiState = ardor::makeDemoUiState();
  ardor::replaceActivePreset(sceneUiState, sceneUiPreset);
  const auto preservedScenePreset = ardor::activePresetToPreset(sceneUiState);
  if (require(preservedScenePreset.version == 4 && preservedScenePreset.sceneSet
                && preservedScenePreset.sceneSet->defaultSceneId == "scene-1"
                && preservedScenePreset.sceneSet->scenes[1].enterTimeMs == 500
                && preservedScenePreset.sceneMidiBindings.size() == 1
                && preservedScenePreset.sceneMidiBindings[0].sceneId == "scene-2",
              "touchscreen load/save must preserve scenes and named MIDI actions")) return 1;
  ardor::enterScenesMode(sceneUiState);
  ardor::updateSceneTelemetry(sceneUiState, {7, 6, 1.5f, true, true, true, false, "busy"});
  if (require(sceneUiState.mode == ardor::UiMode::Scenes
                && sceneUiState.scenes.currentScene == 3
                && sceneUiState.scenes.destinationScene == 3
                && sceneUiState.scenes.progress == 1.0f,
              "scene UI telemetry should clamp indexes and transition progress")) return 1;

  auto sceneAuthorState = ardor::makeDemoUiState();
  ardor::enterEditMode(sceneAuthorState);
  if (require(ardor::enableScenes(sceneAuthorState)
                && sceneAuthorState.bank.presets[0].sceneSet
                && !sceneAuthorState.bank.presets[0].sceneSet->scenes[0].targets.empty()
                && sceneAuthorState.pendingPreview.has_value(),
              "enabling scenes should capture the current sound into four prepared drafts")) return 1;
  ardor::completeStructuralPreview(sceneAuthorState);
  ardor::ScenePlan authoredPlan;
  std::string authoredPlanError;
  if (require(ardor::buildScenePlan(ardor::activePresetToPreset(sceneAuthorState),
                                    authoredPlan, authoredPlanError),
              "newly captured scenes should always form a valid realtime plan")) return 1;
  if (require(ardor::selectEditingScene(sceneAuthorState, 2)
                && ardor::renameEditingScene(sceneAuthorState, "Solo")
                && ardor::setEditingSceneEnterTime(sceneAuthorState, 700)
                && ardor::setEditingSceneTrim(sceneAuthorState, 2.5f)
                && ardor::makeEditingSceneDefault(sceneAuthorState),
              "scene settings should edit the selected authored scene")) return 1;
  auto& authoredSet = *sceneAuthorState.bank.presets[0].sceneSet;
  const auto destinationId = authoredSet.scenes[1].id;
  const auto destinationName = authoredSet.scenes[1].name;
  if (require(ardor::copyScene(sceneAuthorState, 2, 1)
                && authoredSet.scenes[1].id == destinationId
                && authoredSet.scenes[1].name == destinationName
                && authoredSet.scenes[1].enterTimeMs == 700
                && authoredSet.scenes[1].outputTrimDb == 2.5f,
              "copy should replace sound and timing while preserving destination identity")) return 1;
  if (require(ardor::requestSceneOperation(sceneAuthorState, ardor::UiSceneOperation::Swap, 2, 0)
                && sceneAuthorState.sceneOperation.operation == ardor::UiSceneOperation::Swap,
              "copy and swap actions should support a reviewable confirmation prompt")) return 1;
  ardor::cancelSceneOperation(sceneAuthorState);
  if (require(sceneAuthorState.sceneOperation.operation == ardor::UiSceneOperation::None,
              "canceling a scene operation should leave authored scenes unchanged")) return 1;
  const auto soloId = authoredSet.scenes[2].id;
  if (require(ardor::swapScenes(sceneAuthorState, 2, 3)
                && authoredSet.scenes[3].id == soloId
                && authoredSet.defaultSceneId == soloId
                && sceneAuthorState.editingScene == 3,
              "swapping slots should move identity, default, and the editing focus together")) return 1;
  if (require(ardor::undoLastBlockEdit(sceneAuthorState)
                && sceneAuthorState.bank.presets[0].sceneSet->scenes[2].id == soloId
                && sceneAuthorState.editingScene == 2,
              "scene slot changes should use the existing one-step preset undo")) return 1;
  ardor::completeStructuralPreview(sceneAuthorState);
  if (require(ardor::setSceneOpenMode(sceneAuthorState, ardor::PresetSceneOpenMode::Presets)
                && sceneAuthorState.bank.presets[0].sceneSet->openIn
                     == ardor::PresetSceneOpenMode::Presets,
              "scene authoring should expose the preset-wide Open in setting")) return 1;

  const float keptTrim = sceneAuthorState.bank.presets[0].sceneSet->scenes[2].outputTrimDb;
  const float baseOutput = sceneAuthorState.bank.presets[0].global.outputGainDb;
  if (require(ardor::disableScenes(sceneAuthorState, 2)
                && !sceneAuthorState.bank.presets[0].sceneSet
                && sceneAuthorState.bank.presets[0].sceneMidiBindings.empty()
                && sceneAuthorState.bank.presets[0].global.outputGainDb == baseOutput + keptTrim,
              "disabling scenes should retain the chosen sound and fold its trim into output")) return 1;
  ardor::completeStructuralPreview(sceneAuthorState);
  if (require(ardor::undoLastBlockEdit(sceneAuthorState)
                && sceneAuthorState.bank.presets[0].sceneSet.has_value(),
              "disabling scenes should remain undoable until save")) return 1;

  auto sceneScopeState = ardor::makeDemoUiState();
  ardor::selectPreset(sceneScopeState, 2);
  ardor::enterEditMode(sceneScopeState);
  ardor::selectBlock(sceneScopeState, 1);
  if (require(ardor::enableScenes(sceneScopeState),
              "scene scope test should enable scenes for a modulation preset")) return 1;
  ardor::completeStructuralPreview(sceneScopeState);
  const auto scopedControls = ardor::parameterPage(sceneScopeState, 0);
  const auto scopedControl = std::find_if(scopedControls.begin(), scopedControls.end(),
    [](const auto& control) { return control.sceneScope == ardor::UiSceneScope::ThisScene; });
  if (require(scopedControl != scopedControls.end(),
              "eligible parameter controls should start owned by each scene")) return 1;
  const auto scopedIndex = ardor::selectedParameterSceneTargetIndex(
    sceneScopeState, scopedControl->key);
  if (require(scopedIndex.has_value(),
              "a scene-owned control should resolve to its prepared target index")) return 1;
  const auto otherSceneValue = sceneScopeState.bank.presets[2].sceneSet
    ->scenes[1].targets[*scopedIndex].value;
  if (require(ardor::applyParameterDelta(sceneScopeState, *scopedControl, 1)
                && sceneScopeState.bank.presets[2].sceneSet
                     ->scenes[0].targets[*scopedIndex].value != otherSceneValue
                && sceneScopeState.bank.presets[2].sceneSet
                     ->scenes[1].targets[*scopedIndex].value == otherSceneValue,
              "editing This scene should change only the selected scene definition")) return 1;
  {
    // Chain-card summaries follow the scene being edited, exactly like the
    // parameter drawer does.
    const auto& sceneBlock = sceneScopeState.bank.presets[2].blocks[1];
    std::vector<float> sceneValues;
    for (const std::size_t scene : {std::size_t{0}, std::size_t{1}}) {
      sceneScopeState.editingScene = scene;
      std::vector<ardor::ParameterControl> page;
      for (std::size_t index = 0; index < ardor::parameterPageCount(sceneScopeState); ++index) {
        const auto controls = ardor::parameterPage(sceneScopeState, index);
        page.insert(page.end(), controls.begin(), controls.end());
      }
      const auto summary = ardor::blockSummaryControls(sceneScopeState, sceneBlock, 6);
      bool matches = !summary.empty();
      for (const auto& item : summary) {
        const auto shown = std::find_if(page.begin(), page.end(),
          [&](const auto& control) { return control.key == item.key; });
        matches = matches && shown != page.end() && shown->formatted == item.formatted;
      }
      if (require(matches, "scene-aware summaries should match the drawer for each scene")) return 1;
      const auto scoped = std::find_if(summary.begin(), summary.end(),
        [&](const auto& item) { return item.key == scopedControl->key; });
      if (scoped != summary.end()) sceneValues.push_back(scoped->value);
    }
    if (require(sceneValues.size() != 2 || sceneValues[0] != sceneValues[1],
                "a scene-owned value should differ between the edited scenes")) return 1;
    sceneScopeState.editingScene = 0;
  }
  if (require(ardor::setSelectedParameterSceneScope(
                  sceneScopeState, scopedControl->key, ardor::UiSceneScope::Shared)
                && sceneScopeState.pendingPreview.has_value()
                && ardor::selectedParameterSceneScope(sceneScopeState, scopedControl->key)
                     == ardor::UiSceneScope::Shared,
              "making a control Shared should remove it from all scene target lists")) return 1;
  ardor::completeStructuralPreview(sceneScopeState);
  if (require(ardor::undoLastBlockEdit(sceneScopeState)
                && ardor::selectedParameterSceneScope(sceneScopeState, scopedControl->key)
                     == ardor::UiSceneScope::ThisScene,
              "scene ownership changes should be one undoable authored edit")) return 1;
  ardor::completeStructuralPreview(sceneScopeState);
  sceneScopeState.scenes.transitioning = true;
  if (require(!ardor::requestCurrentSoundCapture(sceneScopeState)
                && sceneScopeState.statusIsError,
              "current-sound capture should be disabled during a transition")) return 1;
  sceneScopeState.scenes.transitioning = false;
  const auto captureCount = sceneScopeState.bank.presets[2].sceneSet->scenes[0].targets.size();
  std::vector<float> capturedValues(captureCount, 0.25f);
  if (require(ardor::requestCurrentSoundCapture(sceneScopeState)
                && ardor::completeCurrentSoundCapture(sceneScopeState, capturedValues)
                && sceneScopeState.bank.presets[2].sceneSet->scenes[0]
                     .targets[*scopedIndex].value.get<float>() == 0.25f
                && sceneScopeState.bank.presets[2].sceneSet->scenes[1]
                     .targets[*scopedIndex].value == otherSceneValue,
              "capture should replace only the selected scene's settled owned values")) return 1;

  {
    auto reordered = sceneScopeState;
    auto& targets = reordered.bank.presets[2].sceneSet->scenes[1].targets;
    std::reverse(targets.begin(), targets.end());
    ardor::selectEditingScene(reordered, 1);
    const auto runtimeIndex = ardor::selectedParameterRuntimeTargetIndex(reordered, scopedControl->key);
    if (require(runtimeIndex == scopedIndex,
                "native preview should address a reordered target by identity")) return 1;
    if (require(ardor::setSelectedParameterSceneScope(
                  reordered, scopedControl->key, ardor::UiSceneScope::Shared),
                "scope change should work in a reordered scene")) return 1;
    const auto encoded = ardor::toJson(ardor::activePresetToPreset(reordered));
    if (require(ardor::presetFromJson(encoded).sceneSet.has_value(),
                "sharing a reordered scene target must leave the preset saveable")) return 1;
  }

  auto sceneDeleteState = sceneScopeState;
  const auto beforeSceneDelete = ardor::activePresetToPreset(sceneDeleteState);
  const auto deletedSceneBlockId = beforeSceneDelete.blocks[1].id;
  if (require(ardor::deleteSelectedBlock(sceneDeleteState),
              "deleting a scene-owned block should succeed")) return 1;
  const auto afterSceneDelete = ardor::activePresetToPreset(sceneDeleteState);
  for (const auto& scene : afterSceneDelete.sceneSet->scenes) {
    if (require(std::none_of(scene.targets.begin(), scene.targets.end(),
                            [&](const auto& target) { return target.blockId == deletedSceneBlockId; }),
                "deleting a block should remove its targets from every scene")) return 1;
  }
  const auto roundTripped = ardor::presetFromJson(ardor::toJson(afterSceneDelete));
  if (require(ardor::samePreset(afterSceneDelete, roundTripped),
              "a scene preset should round-trip after block deletion")) return 1;
  ardor::completeStructuralPreview(sceneDeleteState);
  if (require(ardor::undoLastBlockEdit(sceneDeleteState)
                && ardor::samePreset(beforeSceneDelete, ardor::activePresetToPreset(sceneDeleteState)),
              "undo should restore the deleted block and its scene targets together")) return 1;

  ardor::Preset wdwPreset;
  wdwPreset.version = 3;
  wdwPreset.routing = "wdw";
  wdwPreset.name = "WDW Touch Test";
  wdwPreset.wdw = ardor::WdwRouting{};
  wdwPreset.wdw->dry.levelDb = -2.0f;
  wdwPreset.wdw->dry.pan = -0.35f;
  wdwPreset.wdw->wet.levelDb = -4.0f;
  wdwPreset.wdw->wet.width = 0.8f;
  wdwPreset.wdw->dry.blocks.push_back({"wdw-dry-nam", "nam", true,
                                       "models/clean.nam", nlohmann::json::object()});
  wdwPreset.wdw->dry.blocks.push_back({"wdw-dry-cab", "cab", true,
                                       "irs/open-back.wav", nlohmann::json::object()});
  wdwPreset.wdw->wet.blocks.push_back({"wdw-wet-nam", "nam", true,
                                       "models/crunch.nam", nlohmann::json::object()});
  wdwPreset.wdw->wet.blocks.push_back({"wdw-wet-cab", "cab", true,
                                       "irs/vintage.wav", nlohmann::json::object()});
  wdwPreset.wdw->wet.blocks.push_back({"wdw-wet-delay", "delay", true, "",
                                       {{"mode", "digital"}}});
  auto wdwState = ardor::makeDemoUiState();
  ardor::replaceActivePreset(wdwState, wdwPreset);
  if (require(wdwState.bank.presets[wdwState.activePreset].routing == "wdw"
                && wdwState.bank.presets[wdwState.activePreset].blocks[0].assetName
                  == "Dry 2 blocks  /  Wet 3 blocks",
              "WDW UI state should retain its route and lane summary")) return 1;
  const auto wdwControls = ardor::parameterPage(wdwState, 0);
  if (require(wdwControls.size() == 6 && wdwControls[2].key == "dryPan"
                && wdwControls[5].key == "wetWidth",
              "WDW UI state should expose lane mix controls")) return 1;
  ardor::setSelectedBlockParam(wdwState, "dryPan", 1.4f);
  completePreview(wdwState);
  ardor::setSelectedBlockParamValue(wdwState, "wetEnabled", false);
  const auto savedWdw = ardor::activePresetToPreset(wdwState);
  if (require(savedWdw.version == 3 && savedWdw.routing == "wdw" && savedWdw.wdw
                && savedWdw.wdw->dry.blocks[1].id == "wdw-dry-cab"
                && savedWdw.wdw->dry.pan == 1.0f
                && !savedWdw.wdw->wet.enabled,
              "WDW UI load/save should preserve lane blocks and mix state")) return 1;

  auto wdwMidiState = ardor::makeDemoUiState();
  ardor::replaceActivePreset(wdwMidiState, wdwPreset);
  ardor::selectBlock(wdwMidiState, 0);
  if (require(!ardor::beginMidiLearnForBlockEnabled(wdwMidiState)
                && wdwMidiState.midiLearn.stage == ardor::UiMidiLearnStage::None
                && wdwMidiState.statusIsError,
              "MIDI Learn should reject the synthetic WDW routing container")) return 1;

  auto wdwDeleteState = ardor::makeDemoUiState();
  ardor::replaceActivePreset(wdwDeleteState, wdwPreset);
  ardor::selectLaneBlock(wdwDeleteState, 0, 0, 0);
  if (require(ardor::deleteSelectedBlock(wdwDeleteState),
              "WDW should allow deleting the last NAM while drafting")) return 1;
  if (require(wdwDeleteState.bank.presets[wdwDeleteState.activePreset].blocks[0].lanes[0].size() == 1
                && wdwDeleteState.bank.presets[wdwDeleteState.activePreset].blocks[0].lanes[0][0].type == "cab"
                && !wdwDeleteState.statusIsError,
              "deleting the last WDW NAM should leave an editable draft")) return 1;

  auto wdwSceneDeleteState = ardor::makeDemoUiState();
  ardor::replaceActivePreset(wdwSceneDeleteState, wdwPreset);
  if (require(ardor::enableScenes(wdwSceneDeleteState),
              "WDW deletion test should enable scenes")) return 1;
  ardor::completeStructuralPreview(wdwSceneDeleteState);
  auto wdwScenes = ardor::activePresetToPreset(wdwSceneDeleteState);
  wdwScenes.wdw->wet.blocks.back().sceneBypass = ardor::PresetSceneBypassPolicy::LetRing;
  ardor::replaceActivePreset(wdwSceneDeleteState, ardor::presetFromJson(ardor::toJson(wdwScenes)));
  const auto beforeWdwSceneDelete = ardor::activePresetToPreset(wdwSceneDeleteState);
  if (require(beforeWdwSceneDelete.wdw->wet.blocks.back().sceneBypass
                == ardor::PresetSceneBypassPolicy::LetRing,
              "an existing tail policy should survive an edit")) return 1;
  ardor::selectLaneBlock(wdwSceneDeleteState, 0, 1, 2);
  if (require(ardor::deleteSelectedBlock(wdwSceneDeleteState),
              "deleting a WDW effect should keep the remaining scene targets valid")) return 1;
  const auto afterWetDelete = ardor::activePresetToPreset(wdwSceneDeleteState);
  ardor::presetFromJson(ardor::toJson(afterWetDelete));
  if (require(afterWetDelete.sceneSet->scenes[0].targets.size()
                < beforeWdwSceneDelete.sceneSet->scenes[0].targets.size(),
              "deleting a WDW effect should remove its scene targets")) return 1;
  ardor::completeStructuralPreview(wdwSceneDeleteState);
  ardor::selectBlock(wdwSceneDeleteState, 0);
  if (require(ardor::deleteSelectedBlock(wdwSceneDeleteState),
              "deleting the WDW routing container should succeed")) return 1;
  const auto serialScenes = ardor::presetFromJson(ardor::toJson(ardor::activePresetToPreset(wdwSceneDeleteState)));
  if (require(serialScenes.routing == "serial" && !serialScenes.wdw
                && serialScenes.sceneSet->scenes[0].targets.size() == 1
                && serialScenes.sceneSet->scenes[0].targets[0].target == ardor::PresetSceneTargetType::InputGainDb,
              "deleting WDW routing should preserve scene input gain and remove lane targets")) return 1;

  auto pendingWdwDeleteState = ardor::makeDemoUiState();
  ardor::replaceActivePreset(pendingWdwDeleteState, wdwPreset);
  ardor::selectLaneBlock(pendingWdwDeleteState, 0, 0, 0);
  pendingWdwDeleteState.pendingPreview = ardor::UiPreviewTransaction{
    ardor::captureUiPreviewSnapshot(pendingWdwDeleteState), "test pending apply"};
  if (require(!ardor::deleteSelectedBlock(pendingWdwDeleteState)
                && pendingWdwDeleteState.bank.presets[pendingWdwDeleteState.activePreset]
                    .blocks[0].lanes[0].size() == 2
                && pendingWdwDeleteState.statusIsError
                && pendingWdwDeleteState.statusMessage == "Effect chain is still applying",
              "WDW delete during a pending preview should explain why the edit is deferred")) return 1;

  auto wdwInsertState = ardor::makeDemoUiState();
  ardor::Preset emptyWdwInsertPreset;
  emptyWdwInsertPreset.name = "WDW Insert Test";
  ardor::replaceActivePreset(wdwInsertState, emptyWdwInsertPreset);
  ardor::enterEditMode(wdwInsertState);
  const auto wdwAsset = std::find_if(wdwInsertState.assets.begin(), wdwInsertState.assets.end(),
                                     [](const ardor::UiAsset& asset) {
                                       return asset.blockType == "dualRig" && asset.mode == "wdw";
                                     });
  const auto wdwDelayAsset = std::find_if(wdwInsertState.assets.begin(), wdwInsertState.assets.end(),
                                       [](const ardor::UiAsset& asset) {
                                         return asset.blockType == "delay";
                                       });
  if (require(wdwAsset != wdwInsertState.assets.end() && wdwDelayAsset != wdwInsertState.assets.end(),
              "effect browser should expose the WDW route and delay assets")) return 1;
  const auto wdwAssetIndex = static_cast<std::size_t>(
    std::distance(wdwInsertState.assets.begin(), wdwAsset));
  const auto delayAssetIndex = static_cast<std::size_t>(
    std::distance(wdwInsertState.assets.begin(), wdwDelayAsset));
  ardor::insertAssetBlock(wdwInsertState, wdwAssetIndex, 0);
  const auto cleanNamAsset = std::find_if(wdwInsertState.assets.begin(), wdwInsertState.assets.end(),
                                          [](const ardor::UiAsset& asset) {
                                            return asset.path == "models/clean.nam";
                                          });
  const auto crunchNamAsset = std::find_if(wdwInsertState.assets.begin(), wdwInsertState.assets.end(),
                                           [](const ardor::UiAsset& asset) {
                                             return asset.path == "models/crunch.nam";
                                           });
  const auto openCabAsset = std::find_if(wdwInsertState.assets.begin(), wdwInsertState.assets.end(),
                                         [](const ardor::UiAsset& asset) {
                                           return asset.path == "irs/open-back.wav";
                                         });
  const auto vintageCabAsset = std::find_if(wdwInsertState.assets.begin(), wdwInsertState.assets.end(),
                                            [](const ardor::UiAsset& asset) {
                                              return asset.path == "irs/vintage.wav";
                                            });
  if (require(cleanNamAsset != wdwInsertState.assets.end()
                && crunchNamAsset != wdwInsertState.assets.end()
                && openCabAsset != wdwInsertState.assets.end()
                && vintageCabAsset != wdwInsertState.assets.end(),
              "WDW insertion should expose installed NAM and cab assets")) return 1;
  if (require(wdwInsertState.bank.presets[wdwInsertState.activePreset].routing == "wdw"
                && wdwInsertState.bank.presets[wdwInsertState.activePreset].version == 3
                && wdwInsertState.bank.presets[wdwInsertState.activePreset].blocks[0].lanes[0].empty()
                && wdwInsertState.bank.presets[wdwInsertState.activePreset].blocks[0].lanes[1].empty()
                && !ardor::pendingStructuralPreview(wdwInsertState),
              "WDW insertion should create an editable empty draft without previewing")) return 1;

  auto wdwTopologyUndoState = ardor::makeDemoUiState();
  ardor::replaceActivePreset(wdwTopologyUndoState, emptyWdwInsertPreset);
  ardor::enterEditMode(wdwTopologyUndoState);
  const auto wdwTopologyAsset = std::find_if(
    wdwTopologyUndoState.assets.begin(), wdwTopologyUndoState.assets.end(),
    [](const ardor::UiAsset& asset) {
      return asset.blockType == "dualRig" && asset.mode == "wdw";
    });
  if (require(wdwTopologyAsset != wdwTopologyUndoState.assets.end(),
              "topology Undo test needs the WDW asset")) return 1;
  ardor::insertAssetBlock(wdwTopologyUndoState, static_cast<std::size_t>(
    std::distance(wdwTopologyUndoState.assets.begin(), wdwTopologyAsset)), 0);
  if (require(wdwTopologyUndoState.bank.presets[wdwTopologyUndoState.activePreset].routing == "wdw"
                && wdwTopologyUndoState.bank.presets[wdwTopologyUndoState.activePreset].version == 3,
              "WDW insertion should update the draft topology")) return 1;
  if (require(ardor::undoLastBlockEdit(wdwTopologyUndoState)
                && wdwTopologyUndoState.bank.presets[wdwTopologyUndoState.activePreset].routing == "serial"
                && wdwTopologyUndoState.bank.presets[wdwTopologyUndoState.activePreset].version == 1
                && !wdwTopologyUndoState.bank.presets[wdwTopologyUndoState.activePreset].wdw
                && wdwTopologyUndoState.bank.presets[wdwTopologyUndoState.activePreset].blocks.empty()
                && ardor::pendingStructuralPreview(wdwTopologyUndoState),
              "Undo should restore the complete pre-WDW topology")) return 1;
  completePreview(wdwTopologyUndoState);

  const auto cleanNamIndex = static_cast<std::size_t>(
    std::distance(wdwInsertState.assets.begin(), cleanNamAsset));
  const auto crunchNamIndex = static_cast<std::size_t>(
    std::distance(wdwInsertState.assets.begin(), crunchNamAsset));
  const auto openCabIndex = static_cast<std::size_t>(
    std::distance(wdwInsertState.assets.begin(), openCabAsset));
  const auto vintageCabIndex = static_cast<std::size_t>(
    std::distance(wdwInsertState.assets.begin(), vintageCabAsset));
  ardor::insertLaneAssetBlock(wdwInsertState, cleanNamIndex, 0, 0, 0);
  ardor::insertLaneAssetBlock(wdwInsertState, openCabIndex, 0, 0, 1);
  ardor::insertLaneAssetBlock(wdwInsertState, crunchNamIndex, 0, 1, 0);
  if (require(wdwInsertState.bank.presets[wdwInsertState.activePreset].blocks[0].lanes[0].size() == 2
                && wdwInsertState.bank.presets[wdwInsertState.activePreset].blocks[0].lanes[1].size() == 1
                && ardor::pendingStructuralPreview(wdwInsertState),
              "both WDW NAM lanes should activate without separate cabs")) return 1;
  completePreview(wdwInsertState);
  ardor::insertLaneAssetBlock(wdwInsertState, vintageCabIndex, 0, 1, 1);
  if (require(wdwInsertState.bank.presets[wdwInsertState.activePreset].blocks[0].lanes[1].size() == 2
                && ardor::pendingStructuralPreview(wdwInsertState),
              "the final WDW NAM/cab pair should queue a live preview")) return 1;
  completePreview(wdwInsertState);
  ardor::openLaneBlockDrawer(wdwInsertState, 0, 0, 2);
  ardor::insertLaneAssetBlock(wdwInsertState, delayAssetIndex, 0, 0, 2);
  if (require(wdwInsertState.bank.presets[wdwInsertState.activePreset].blocks[0].lanes[0].size() == 2
                && wdwInsertState.statusIsError,
              "WDW dry lane should reject time-based effects")) return 1;
  ardor::insertLaneAssetBlock(wdwInsertState, delayAssetIndex, 0, 1, 2);
  if (require(wdwInsertState.bank.presets[wdwInsertState.activePreset].blocks[0].lanes[1].size() == 3
                && ardor::pendingStructuralPreview(wdwInsertState),
              "WDW wet lane should accept time-based effects")) return 1;
  completePreview(wdwInsertState);
  if (require(!ardor::moveLaneBlock(wdwInsertState, 0, 1, 2, 0, 2)
                && wdwInsertState.statusIsError,
              "WDW time-based blocks should not move onto the Dry lane")) return 1;

  ardor::selectBlock(state, 0);
  if (require(state.paramDrawerOpen, "block selection should open parameter drawer")) return 1;
  ardor::openBlockDrawer(state);
  if (require(state.blockDrawerOpen && !state.paramDrawerOpen,
              "opening Blocks should close the parameter drawer")) return 1;
  ardor::selectBlock(state, 0);
  if (require(!state.blockDrawerOpen && state.paramDrawerOpen,
              "selecting a block should close Blocks and open parameters")) return 1;
  if (require(state.selectedBlock == 0, "selected block index failed")) return 1;
  ardor::closeParamDrawer(state);
  if (require(!state.paramDrawerOpen, "parameter drawer close failed")) return 1;

  auto tremAsset = std::find_if(state.assets.begin(), state.assets.end(), [](const ardor::UiAsset& asset) {
    return asset.name == "Vintage Trem";
  });
  if (require(tremAsset != state.assets.end(), "daisy effect should be in asset list")) return 1;
  const auto tremIndex = static_cast<std::size_t>(std::distance(state.assets.begin(), tremAsset));
  ardor::selectPreset(state, 0);
  (void)ardor::consumePendingSlotRequest(state);
  const auto beforeTremAdd = state.bank.presets[state.activePreset].blocks.size();
  ardor::appendAssetBlock(state, tremIndex);
  const auto& trem = state.bank.presets[state.activePreset].blocks.back();
  if (require(state.bank.presets[state.activePreset].blocks.size() == beforeTremAdd + 1, "daisy asset should append block")) return 1;
  if (require(trem.type == "mod", "daisy block should use catalog block type")) return 1;
  if (require(trem.assetPath.empty(), "daisy block should not use asset path")) return 1;
  if (require(trem.params.value("mode", "") == "vintage_trem", "daisy block should use catalog mode")) return 1;
  if (require(trem.params.contains("depth"), "daisy block should include default params")) return 1;
  if (require(state.paramDrawerOpen && !state.blockDrawerOpen,
              "daisy add should transition directly into its parameter editor")) return 1;
  if (require(ardor::pendingStructuralPreview(state),
              "adding a block should queue a prepared preview")) return 1;

  completePreview(state);
  ardor::appendAssetBlock(state, tremIndex);
  if (require(state.bank.presets[state.activePreset].blocks.size() == beforeTremAdd + 2,
              "UI should allow multiple Daisy blocks in the same category")) return 1;

  ardor::selectBlock(state, state.bank.presets[state.activePreset].blocks.size() - 1);
  ardor::setSelectedBlockParam(state, "depth", 0.25f);
  if (require(ardor::pendingStructuralPreview(state),
              "second structural edit should queue a preview")) return 1;
  const auto tremPreset = ardor::activePresetToPreset(state);
  if (require(tremPreset.blocks.back().type == "mod", "daisy block should save as mod")) return 1;
  if (require(tremPreset.blocks.back().asset.empty(), "daisy block should save empty asset")) return 1;
  if (require(tremPreset.blocks.back().params.value("depth", 0.0f) == 0.25f, "daisy params should save")) return 1;
  ardor::closeParamDrawer(state);

  completePreview(state);

  auto delayAsset = std::find_if(state.assets.begin(), state.assets.end(), [](const ardor::UiAsset& asset) {
    return asset.name == "Digital Delay";
  });
  auto reverbAsset = std::find_if(state.assets.begin(), state.assets.end(), [](const ardor::UiAsset& asset) {
    return asset.name == "Room Reverb";
  });
  if (require(delayAsset != state.assets.end(), "digital delay should be in asset list")) return 1;
  if (require(reverbAsset != state.assets.end(), "room reverb should be in asset list")) return 1;

  auto compressorAsset = std::find_if(state.assets.begin(), state.assets.end(), [](const ardor::UiAsset& asset) {
    return asset.name == "Compressor";
  });
  if (require(compressorAsset != state.assets.end(), "compressor should be in asset list")) return 1;
  ardor::appendAssetBlock(state, static_cast<std::size_t>(std::distance(state.assets.begin(), compressorAsset)));
  const auto& compressor = state.bank.presets[state.activePreset].blocks.back();
  if (require(compressor.type == "dynamics", "compressor block should use dynamics type")) return 1;
  if (require(compressor.params.value("mode", "") == "compressor", "compressor block should set compressor mode")) return 1;
  if (require(compressor.params.contains("threshold_db") && compressor.params.contains("auto_makeup"),
              "compressor should include complete defaults")) return 1;
  ardor::selectBlock(state, state.bank.presets[state.activePreset].blocks.size() - 1);
  if (require(ardor::parameterPageCount(state) == 2, "compressor controls should paginate")) return 1;
  const auto compressorControls = ardor::parameterPage(state, 0);
  if (require(compressorControls.size() == 6 && compressorControls[0].label == "Threshold"
              && compressorControls[1].label == "Ratio", "compressor controls should have meaningful labels")) return 1;
  ardor::closeParamDrawer(state);

  completePreview(state);

  auto noiseGateAsset = std::find_if(state.assets.begin(), state.assets.end(), [](const ardor::UiAsset& asset) {
    return asset.name == "Noise Gate";
  });
  if (require(noiseGateAsset != state.assets.end(), "noise gate should be in asset list")) return 1;
  ardor::appendAssetBlock(state, static_cast<std::size_t>(std::distance(state.assets.begin(), noiseGateAsset)));
  const auto& noiseGate = state.bank.presets[state.activePreset].blocks.back();
  if (require(noiseGate.type == "dynamics"
                && noiseGate.params.value("mode", "") == "noise_gate",
              "noise gate should use the supported dynamics mode")) return 1;
  if (require(noiseGate.params.contains("threshold_db")
                && noiseGate.params.contains("reduction_db")
                && noiseGate.params.contains("hysteresis_db"),
              "noise gate should include complete defaults")) return 1;
  if (require(ardor::parameterPageCount(state) == 2
                && ardor::parameterPage(state, 0).size() == 6
                && ardor::parameterPage(state, 1).size() == 1,
              "seven noise gate controls should paginate across two pages")) return 1;
  ardor::setSelectedBlockParam(state, "threshold_db", -100.0f);
  ardor::setSelectedBlockParam(state, "reduction_db", 120.0f);
  if (require(noiseGate.params.value("threshold_db", 0.0f) == -80.0f
                && noiseGate.params.value("reduction_db", 0.0f) == 96.0f,
              "noise gate setters should clamp to their supported ranges")) return 1;
  ardor::closeParamDrawer(state);
  completePreview(state);

  const auto beforeAdd = state.bank.presets[state.activePreset].blocks.size();
  const auto crunchAsset = std::find_if(state.assets.begin(), state.assets.end(),
    [](const auto& asset) { return asset.path == "models/crunch.nam"; });
  if (require(crunchAsset != state.assets.end(), "demo crunch model should be browsable")) return 1;
  ardor::appendAssetBlock(state, static_cast<std::size_t>(std::distance(state.assets.begin(), crunchAsset)));
  const auto& added = state.bank.presets[state.activePreset].blocks.back();
  if (require(state.bank.presets[state.activePreset].blocks.size() == beforeAdd + 1, "asset should append block")) return 1;
  if (require(added.assetName == "British Crunch", "added block should use asset name")) return 1;
  if (require(added.assetPath == "models/crunch.nam", "added block should use asset path")) return 1;
  if (require(state.dirty, "adding block should dirty preset")) return 1;
  if (require(state.selectedBlock == beforeAdd, "added block should be selected")) return 1;
  if (require(state.paramDrawerOpen && !state.blockDrawerOpen,
              "added block should open its parameter drawer exclusively")) return 1;

  completePreview(state);

  const auto beforeInsert = state.bank.presets[state.activePreset].blocks.size();
  const auto cleanAsset = std::find_if(state.assets.begin(), state.assets.end(),
    [](const auto& asset) { return asset.path == "models/clean.nam"; });
  if (require(cleanAsset != state.assets.end(), "demo clean model should be browsable")) return 1;
  ardor::insertAssetBlock(state, static_cast<std::size_t>(std::distance(state.assets.begin(), cleanAsset)), 1);
  const auto& inserted = state.bank.presets[state.activePreset].blocks[1];
  if (require(state.bank.presets[state.activePreset].blocks.size() == beforeInsert + 1, "asset should insert block")) return 1;
  if (require(inserted.assetName == "Clean Twin", "inserted block should use asset name")) return 1;
  if (require(inserted.assetPath == "models/clean.nam", "inserted block should use asset path")) return 1;
  if (require(state.selectedBlock == 1, "inserted block should be selected")) return 1;
  if (require(state.dirty, "inserting block should dirty preset")) return 1;
  if (require(state.paramDrawerOpen && !state.blockDrawerOpen,
              "inserted block should open its parameter drawer exclusively")) return 1;

  completePreview(state);

  const auto firstBeforeMove = state.bank.presets[state.activePreset].blocks[0].id;
  const auto secondBeforeMove = state.bank.presets[state.activePreset].blocks[1].id;
  const bool dirtyBeforeMove = state.dirty;
  ardor::moveBlock(state, 0, 1);
  if (require(state.bank.presets[state.activePreset].blocks[0].id == secondBeforeMove, "target block should move forward")) return 1;
  if (require(state.bank.presets[state.activePreset].blocks[1].id == firstBeforeMove, "source block should land at target")) return 1;
  if (require(state.selectedBlock == 1, "moved block should stay selected")) return 1;
  if (require(state.dirty, "moving block should dirty preset")) return 1;
  completePreview(state);
  if (require(state.blockEditUndo.has_value() && ardor::undoLastBlockEdit(state),
              "moving a block should expose a one-step undo")) return 1;
  if (require(state.bank.presets[state.activePreset].blocks[0].id == firstBeforeMove
                && state.bank.presets[state.activePreset].blocks[1].id == secondBeforeMove
                && state.dirty == dirtyBeforeMove,
              "undo should restore block order and edit state")) return 1;
  completePreview(state);
  ardor::moveBlock(state, 0, 1);

  completePreview(state);

  const ardor::Preset savedPreset = ardor::activePresetToPreset(state);
  if (require(savedPreset.name == state.bank.presets[state.activePreset].name, "ui preset name maps to preset")) return 1;
  if (require(savedPreset.routing == "serial", "ui preset routing is serial")) return 1;
  if (require(savedPreset.blocks.size() == state.bank.presets[state.activePreset].blocks.size(), "ui blocks map to preset blocks")) return 1;
  if (require(savedPreset.blocks[0].asset == state.bank.presets[state.activePreset].blocks[0].assetPath, "ui block asset maps")) return 1;

  ardor::Preset replacement;
  replacement.name = "Loaded From Disk";
  replacement.blocks.push_back({"loaded-1", "cab", true, "irs/loaded.wav", nlohmann::json::object()});
  ardor::replaceActivePreset(state, replacement);
  if (require(state.bank.presets[state.activePreset].name == "Loaded From Disk", "preset load updates ui name")) return 1;
  if (require(state.bank.presets[state.activePreset].blocks.size() == 1, "preset load updates ui block count")) return 1;
  if (require(state.bank.presets[state.activePreset].blocks[0].assetPath == "irs/loaded.wav", "preset load updates asset path")) return 1;
  if (require(!state.dirty, "loading preset clears dirty flag")) return 1;
  if (require(ardor::previewIsSynchronized(state), "loading a prepared preset synchronizes preview state")) return 1;

  replacement.global.inputGainDb = -6.0f;
  replacement.global.outputGainDb = -3.0f;
  replacement.global.safetyLimitDb = -1.5f;
  replacement.blocks[0].params = {{"levelDb", -4.0f}, {"mix", 0.75f}};
  ardor::replaceActivePreset(state, replacement);
  if (require(state.bank.presets[state.activePreset].global.inputGainDb == -6.0f, "input global should load")) return 1;
  if (require(state.bank.presets[state.activePreset].global.outputGainDb == -3.0f, "output global should load")) return 1;
  if (require(state.bank.presets[state.activePreset].global.safetyLimitDb == -1.5f, "safety global should load")) return 1;
  if (require(state.bank.presets[state.activePreset].blocks[0].params.value("levelDb", 0.0f) == -4.0f,
              "block params should load")) return 1;
  ardor::selectBlock(state, 0);
  const auto cabControls = ardor::parameterPage(state, 0);
  const auto mixControl = std::find_if(cabControls.begin(), cabControls.end(),
    [](const ardor::ParameterControl& control) { return control.key == "mix"; });
  if (require(mixControl != cabControls.end()
                && ardor::toggleExpressionAssignment(state, *mixControl),
              "numeric block parameters should accept expression assignment")) return 1;
  const auto expressionPreset = ardor::activePresetToPreset(state);
  if (require(expressionPreset.expression
                && expressionPreset.expression->blockId == "loaded-1"
                && expressionPreset.expression->parameter == "mix"
                && expressionPreset.expression->minimum == 0.0f
                && expressionPreset.expression->maximum == 1.0f,
              "expression assignment should round-trip with the preset")) return 1;
  if (require(ardor::toggleExpressionAssignment(state, *mixControl)
                && !state.bank.presets[state.activePreset].expression,
              "tapping the assigned expression parameter should clear it")) return 1;
  if (require(ardor::beginMidiLearn(state, *mixControl),
              "numeric block parameter should start MIDI Learn")) return 1;
  ardor::observeMidiLearnControlChange(state, 0, 11, 0);
  ardor::observeMidiLearnControlChange(state, 0, 11, 64);
  ardor::observeMidiLearnControlChange(state, 0, 11, 127);
  if (require(ardor::commitMidiLearn(state)
                && state.bank.presets[state.activePreset].midiBindings.size() == 1
                && state.bank.presets[state.activePreset].midiBindings[0].mode
                     == ardor::PresetMidiBindingMode::Continuous,
              "wiggling a learned CC should create a continuous mapping")) return 1;

  for (const char* namType : {"nam", "namPedal"}) {
    auto namAssignState = ardor::makeDemoUiState();
    ardor::Preset namAssignPreset;
    namAssignPreset.version = 2;
    namAssignPreset.name = "NAM Assign";
    namAssignPreset.blocks.push_back({"nam-1", namType, true, "models/amp.nam", nlohmann::json::object()});
    ardor::replaceActivePreset(namAssignState, namAssignPreset);
    ardor::selectBlock(namAssignState, 0);
    const auto controls = ardor::parameterPage(namAssignState, 0);
    const auto findCtrl = [&](const char* key) {
      return std::find_if(controls.begin(), controls.end(),
                          [&](const ardor::ParameterControl& c) { return c.key == key; });
    };
    const auto inGain = findCtrl("inputGainDb");
    const auto outGain = findCtrl("outputGainDb");
    const auto outMode = findCtrl("outputMode");
    if (require(inGain != controls.end() && outGain != controls.end() && outMode != controls.end(),
                "NAM block should expose inputGainDb, outputGainDb, and outputMode")) return 1;
    if (require(ardor::toggleExpressionAssignment(namAssignState, *inGain)
                  && namAssignState.bank.presets[namAssignState.activePreset].expression
                  && namAssignState.bank.presets[namAssignState.activePreset].expression->parameter == "inputGainDb",
                "NAM inputGainDb should accept expression assignment")) return 1;
    if (require(ardor::toggleExpressionAssignment(namAssignState, *outGain)
                  && namAssignState.bank.presets[namAssignState.activePreset].expression
                  && namAssignState.bank.presets[namAssignState.activePreset].expression->parameter == "outputGainDb",
                "NAM outputGainDb should accept expression assignment")) return 1;
    if (require(ardor::beginMidiLearn(namAssignState, *inGain)
                  && namAssignState.midiLearn.stage == ardor::UiMidiLearnStage::Waiting,
                "NAM inputGainDb should start MIDI Learn")) return 1;
    if (require(ardor::beginMidiLearn(namAssignState, *outGain)
                  && namAssignState.midiLearn.stage == ardor::UiMidiLearnStage::Waiting,
                "NAM outputGainDb should start MIDI Learn")) return 1;
    if (require(!ardor::toggleExpressionAssignment(namAssignState, *outMode),
                "NAM outputMode choice must not accept expression assignment")) return 1;
  }
  if (require(ardor::beginMidiLearn(state, *mixControl),
              "existing MIDI mapping should be editable by relearning")) return 1;
  ardor::observeMidiLearnControlChange(state, 0, 64, 127);
  ardor::showAdvancedMidiLearn(state);
  ardor::setMidiLearnMode(state, ardor::PresetMidiBindingMode::Toggle);
  ardor::setMidiLearnEndpoint(state, 0, 0.25f);
  ardor::setMidiLearnEndpoint(state, 1, 0.75f);
  if (require(ardor::commitMidiLearn(state)
                && state.bank.presets[state.activePreset].midiBindings[0].controlChange == 64
                && state.bank.presets[state.activePreset].midiBindings[0].actions[0].value1 == 0.25f
                && state.bank.presets[state.activePreset].midiBindings[0].actions[0].value2 == 0.75f,
              "advanced MIDI Learn should store two explicit scene values")) return 1;
  if (require(ardor::beginMidiLearnForBlockEnabled(state),
              "block bypass should support MIDI Learn")) return 1;
  ardor::observeMidiLearnControlChange(state, 0, 64, 127);
  if (require(ardor::commitMidiLearn(state)
                && state.bank.presets[state.activePreset].midiBindings[0].actions.size() == 2,
              "relearning one footswitch should assemble a multi-action scene")) return 1;
  const auto midiPreset = ardor::activePresetToPreset(state);
  if (require(midiPreset.midiBindings.size() == 1
                && midiPreset.midiBindings[0].actions.size() == 2,
              "MIDI mappings should round-trip through the on-device UI model")) return 1;
  completePreview(state);
  ardor::selectGlobalParams(state);
  if (require(state.paramTarget == ardor::UiParamTarget::Globals, "global param drawer target")) return 1;
  if (require(state.paramDrawerOpen, "global params should open drawer")) return 1;

  ardor::setActiveInputGainDb(state, 20.0f);
  ardor::setActiveOutputGainDb(state, -80.0f);
  if (require(state.bank.presets[state.activePreset].global.inputGainDb == 12.0f, "input gain should clamp high")) return 1;
  if (require(state.bank.presets[state.activePreset].global.outputGainDb == -60.0f, "output gain should clamp low")) return 1;
  if (require(state.bank.presets[state.activePreset].global.safetyLimitDb == -1.5f, "safety limit round-trips but has no UI setter")) return 1;
  if (require(state.dirty, "global edit should dirty preset")) return 1;

  state.dirty = false;
  ardor::setSelectedBlockParam(state, "mix", 0.25f);
  if (require(ardor::previewIsSynchronized(state), "cab mix is a live edit")) return 1;
  const auto editedPreset = ardor::activePresetToPreset(state);
  if (require(editedPreset.global.inputGainDb == 12.0f, "saved input global should round-trip")) return 1;
  if (require(editedPreset.blocks[0].params.value("mix", 0.0f) == 0.25f, "saved block params should round-trip")) return 1;
  if (require(state.dirty, "block param edit should dirty preset")) return 1;

  ardor::setSelectedBlockParam(state, "levelDb", -2.0f);
  ardor::setSelectedBlockParam(state, "mix", 0.5f);
  const auto cabParamPreset = ardor::activePresetToPreset(state);
  if (require(cabParamPreset.blocks[0].params.value("levelDb", 0.0f) == -2.0f, "cab level should save")) return 1;
  if (require(cabParamPreset.blocks[0].params.value("mix", 0.0f) == 0.5f, "cab mix should save")) return 1;

  ardor::insertAssetBlock(state, 0, 0);
  completePreview(state);
  ardor::insertAssetBlock(state, 0, 0);
  completePreview(state);
  if (require(state.bank.presets[state.activePreset].blocks[0].id != state.bank.presets[state.activePreset].blocks[1].id,
              "inserted block ids should be unique")) return 1;
  if (require(state.bank.presets[state.activePreset].blocks[0].id != state.bank.presets[state.activePreset].blocks[2].id,
              "inserted ids should not collide with loaded ids")) return 1;

  while (state.bank.presets[state.activePreset].blocks.size() < ardor::kMaxEffectBlocks) {
    ardor::appendAssetBlock(state, 0);
    completePreview(state);
  }
  const auto fullChainSize = state.bank.presets[state.activePreset].blocks.size();
  ardor::appendAssetBlock(state, 0);
  if (require(state.bank.presets[state.activePreset].blocks.size() == fullChainSize,
              "effect chain should not exceed ten blocks")) return 1;

  ardor::enterPresetMode(state);
  if (require(state.mode == ardor::UiMode::Preset, "preset mode should be active")) return 1;
  if (require(!state.blockDrawerOpen && !state.paramDrawerOpen, "preset mode should close drawers")) return 1;

  const auto root = std::filesystem::temp_directory_path() / "ardor-ui-model-smoke";
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(root / "models");
  std::filesystem::create_directories(root / "irs");
  std::filesystem::create_directories(root / "reverb-irs");
  {
    std::ofstream(root / "models/clean.nam").put('\n');
    std::ofstream(root / "irs/open.wav").put('\n');
    std::ofstream(root / "reverb-irs/room.wav").put('\n');
  }

  ardor::PresetStore store(root);
  store.save({1, 0}, beforeSceneDelete);
  store.save({1, 0}, afterSceneDelete);
  if (require(ardor::samePreset(store.load({1, 0}), afterSceneDelete),
              "saving after a block deletion should leave the scene preset reloadable")) return 1;
  ardor::Preset diskPreset;
  diskPreset.name = "Disk Clean";
  diskPreset.blocks.push_back({"amp-1", "nam", true, "models/clean.nam", nlohmann::json::object()});
  store.save({0, 0}, diskPreset);
  auto missingModelPreset = diskPreset;
  missingModelPreset.name = "Needs Model";
  missingModelPreset.blocks[0].asset = "models/not-installed.nam";
  store.save({0, 2}, missingModelPreset);

  auto diskState = ardor::makeDemoUiState();
  ardor::loadAssetsFromDataRoot(diskState, root);
  if (require(diskState.assets.size() >= 3, "data root assets should load")) return 1;
  if (require(diskState.assets.front().type == "drive",
              "algorithm modules should precede file-backed assets")) return 1;
  const auto modelAsset = std::find_if(diskState.assets.begin(), diskState.assets.end(),
    [](const auto& asset) { return asset.path == "models/clean.nam"; });
  const auto cabinetAsset = std::find_if(diskState.assets.begin(), diskState.assets.end(),
    [](const auto& asset) { return asset.path == "irs/open.wav"; });
  const auto diskReverbAsset = std::find_if(diskState.assets.begin(), diskState.assets.end(),
    [](const auto& asset) { return asset.path == "reverb-irs/room.wav"; });
  if (require(modelAsset != diskState.assets.end() && modelAsset->name == "clean",
              "model asset should use file stem")) return 1;
  if (require(cabinetAsset != diskState.assets.end() && cabinetAsset->type == "cabs",
              "cabinet IR should use the cabinet category")) return 1;
  if (require(diskReverbAsset != diskState.assets.end() && diskReverbAsset->type == "reverb"
                && diskReverbAsset->blockType == "irreverb",
              "reverb IR should use the convolution reverb category")) return 1;

  ardor::loadBankFromStore(diskState, store, 0);
  if (require(diskState.bank.name == "Bank 000", "disk bank name")) return 1;
  if (require(diskState.bank.presets[0].name == "Disk Clean", "bank slot should load preset")) return 1;
  if (require(diskState.bank.presets[1].name == "Empty 2", "missing slot should become empty")) return 1;
  if (require(!ardor::presetHasUnavailableAssets(diskState, 0)
                && ardor::presetHasUnavailableAssets(diskState, 2),
              "missing NAM assets should mark only the affected preset unavailable")) return 1;
  diskState.bank.presets[2].blocks[0].enabled = false;
  if (require(!ardor::presetHasUnavailableAssets(diskState, 2),
              "a bypassed missing asset should not prevent preset activation")) return 1;

  ardor::appendAssetBlock(diskState, 1);
  completePreview(diskState);
  std::string ioError;
  if (require(ardor::saveActivePresetToStore(diskState, store, 0, ioError), "active preset save should succeed")) return 1;
  if (require(!diskState.dirty, "saving should clear dirty flag")) return 1;
  if (require(ardor::previewIsSynchronized(diskState), "save should not require an engine reload")) return 1;
  const auto saved = store.load({0, 0});
  if (require(saved.blocks.size() == 2, "saved preset should include edited chain")) return 1;
  const auto blockedRoot = root / "not-a-directory";
  std::ofstream(blockedRoot).put('\n');
  ardor::PresetStore blockedStore(blockedRoot);
  auto failedSaveState = ardor::makeDemoUiState();
  failedSaveState.dirty = true;
  std::string failedSaveError;
  if (require(!ardor::saveActivePresetToStore(failedSaveState, blockedStore, 0, failedSaveError)
                && failedSaveState.dirty && !failedSaveError.empty(),
              "failed Save should preserve a dirty, retryable draft")) return 1;
  std::filesystem::remove_all(root);

  ardor::RuntimeTelemetry telemetry = ardor::makeRuntimeTelemetry(1000, 2, 1, 0.9, 0.3, 1.33, true);
  ardor::updateRealtimeTelemetry(diskState, telemetry);
  if (require(diskState.telemetry.callbacks == 1000, "ui telemetry callbacks")) return 1;
  if (require(diskState.telemetry.callbackGaps == 1, "ui telemetry callback gaps")) return 1;
  if (require(diskState.effectsBypassed, "ui bypass follows telemetry")) return 1;
  const auto telemetryRevision = diskState.revisions.telemetry;
  ardor::updateClipDebugTelemetry(diskState, {true, true, "ir:cab", 0.5f, 10, 12});
  if (require(diskState.clipDebug.overloaded && diskState.clipDebug.firstStage == "ir:cab",
              "ui stores clip-debug summary")) return 1;
  if (require(diskState.revisions.telemetry == telemetryRevision + 1,
              "clip-debug changes invalidate telemetry")) return 1;
  ardor::setUiStatus(diskState, "Saved preset");
  if (require(diskState.statusMessage == "Saved preset" && !diskState.statusIsError,
              "success status should persist")) return 1;
  ardor::setUiStatus(diskState, "Preset load failed", true);
  if (require(diskState.statusMessage == "Preset load failed" && diskState.statusIsError,
              "error status should persist")) return 1;

  auto migrationState = ardor::makeDemoUiState();
  ardor::Preset legacyEffects;
  legacyEffects.name = "Legacy Effects";
  legacyEffects.blocks.push_back({"legacy-shimmer", "reverb", true, "", {{"mode", "shimmer"}}});
  legacyEffects.blocks.push_back({"legacy-compressor", "dynamics", true, "", {{"mode", "compressor"}}});
  legacyEffects.blocks.push_back({"legacy-gate", "dynamics", true, "", {{"mode", "noise_gate"}}});
  ardor::replaceActivePreset(migrationState, legacyEffects);
  const auto& migratedShimmer = migrationState.bank.presets[migrationState.activePreset].blocks[0].params;
  const auto& migratedCompressor = migrationState.bank.presets[migrationState.activePreset].blocks[1].params;
  const auto& migratedGate = migrationState.bank.presets[migrationState.activePreset].blocks[2].params;
  if (require(migratedShimmer.contains("decay") && migratedShimmer.contains("param2"),
              "legacy Daisy block should receive missing defaults")) return 1;
  if (require(migratedCompressor.contains("threshold_db") && migratedCompressor.contains("auto_makeup"),
              "legacy compressor should receive missing defaults")) return 1;
  if (require(migratedGate.contains("threshold_db") && migratedGate.contains("hysteresis_db"),
              "noise gate blocks should receive missing defaults")) return 1;

  auto eqAsset = std::find_if(migrationState.assets.begin(), migrationState.assets.end(), [](const ardor::UiAsset& asset) {
    return asset.name == "Five Band EQ";
  });
  if (require(eqAsset != migrationState.assets.end(), "EQ should be in the asset list")) return 1;
  migrationState.dirty = false;
  ardor::appendAssetBlock(migrationState, static_cast<std::size_t>(std::distance(migrationState.assets.begin(), eqAsset)));
  const auto& eqBlock = migrationState.bank.presets[migrationState.activePreset].blocks.back();
  if (require(eqBlock.type == "eq" && eqBlock.label == "EQ", "EQ asset should create a native EQ block")) return 1;
  if (require(eqBlock.params.value("mode", "") == "parametric_eq_5", "EQ block should use the supported mode")) return 1;
  if (require(eqBlock.params.at("bands").size() == ardor::kParametricEqBandCount,
              "EQ block should include five bands")) return 1;
  if (require(migrationState.dirty, "adding an EQ block should dirty the preset")) return 1;

  completePreview(migrationState);

  const auto originalEq = ardor::selectedParametricEqParams(migrationState);
  auto editedBand = originalEq.bands[2];
  editedBand.enabled = false;
  editedBand.frequencyHz = 1200.0f;
  editedBand.q = 1.8f;
  editedBand.gainDb = 7.0f;
  migrationState.dirty = false;
  if (require(ardor::setSelectedEqBand(migrationState, 2, editedBand), "EQ band edit should succeed")) return 1;
  const auto editedEq = ardor::selectedParametricEqParams(migrationState);
  if (require(editedEq.bands[2] == editedBand, "EQ band edit should canonicalize and persist")) return 1;
  if (require(migrationState.dirty, "EQ band edit should dirty the preset")) return 1;
  if (require(ardor::resetSelectedEqBand(migrationState, 2), "EQ band reset should succeed")) return 1;
  if (require(ardor::selectedParametricEqParams(migrationState).bands[2] == ardor::defaultParametricEqBand(2),
              "EQ band reset should restore the indexed default")) return 1;

  const auto blocksBeforeDelete = migrationState.bank.presets[migrationState.activePreset].blocks.size();
  const auto deletedBlockId = migrationState.bank.presets[migrationState.activePreset].blocks[migrationState.selectedBlock].id;
  migrationState.dirty = false;
  if (require(ardor::deleteSelectedBlock(migrationState), "selected block delete should succeed")) return 1;
  if (require(migrationState.bank.presets[migrationState.activePreset].blocks.size() == blocksBeforeDelete - 1,
              "selected block delete should remove exactly one block")) return 1;
  if (require(std::none_of(migrationState.bank.presets[migrationState.activePreset].blocks.begin(),
                           migrationState.bank.presets[migrationState.activePreset].blocks.end(),
                           [&](const ardor::UiBlock& block) { return block.id == deletedBlockId; }),
              "selected block delete should remove the selected id")) return 1;
  if (require(migrationState.dirty, "selected block delete should dirty the preset")) return 1;

  {
    // Chain cards summarise a block with its first continuous controls only:
    // choice labels and values do not fit a card. No selection is needed.
    auto summaryState = ardor::makeDemoUiState();
    const auto& summaryBlocks = summaryState.bank.presets[summaryState.activePreset].blocks;
    for (std::size_t index = 0; index < summaryBlocks.size(); ++index) {
      ardor::selectBlock(summaryState, index);
      const auto full = ardor::parameterPage(summaryState, 0);
      std::vector<std::string> expected;
      for (const auto& item : full) {
        if (item.kind == ardor::ParameterControlKind::Continuous && expected.size() < 2) {
          expected.push_back(item.key);
        }
      }
      const auto summary = ardor::blockSummaryControls(summaryBlocks[index], 2);
      std::vector<std::string> keys;
      for (const auto& item : summary) keys.push_back(item.key);
      if (require(keys == expected,
                  "block summary should list only continuous controls: " + summaryBlocks[index].type)) {
        return 1;
      }
      if (require(summary.size() <= 2, "block summary should respect the requested count")) return 1;
    }
  }

  ardor::Preset eqAssetNamePreset;
  eqAssetNamePreset.name = "EQ Asset Name";
  eqAssetNamePreset.blocks.push_back({"eq-asset", "eq", true, "",
                                      ardor::parametricEqParamsToJson(ardor::defaultParametricEqParams())});
  ardor::replaceActivePreset(migrationState, eqAssetNamePreset);
  if (require(migrationState.bank.presets[migrationState.activePreset].blocks[0].assetName == "Five Band EQ",
              "EQ blocks without file assets should retain the EQ asset name")) return 1;

  {
    auto state = ardor::makeDemoUiState();
    ardor::selectBlock(state, 0);
    const auto* original = ardor::selectedUiBlock(state);
    const auto id = original->id;
    const auto oldPath = original->assetPath;
    const std::string replacement = "models/Pack #1/alternative.nam";
    state.assets.push_back({"Alternative", replacement, "amps"});
    if (require(ardor::replaceSelectedNam(state, replacement), "NAM capture replacement should succeed")) return 1;
    const auto* edited = ardor::selectedUiBlock(state);
    if (require(edited->id == id && edited->assetPath == replacement && state.dirty && state.pendingPreview.has_value(),
                "NAM replacement should retain block identity and queue audition")) return 1;
    if (require(state.pendingPreview->rollback.preset.blocks.front().assetPath == oldPath,
                "NAM audition rollback should retain previous capture")) return 1;
  }

  {
    const auto cacheRoot = std::filesystem::temp_directory_path() / "ardor-nam-cache-smoke";
    std::filesystem::remove_all(cacheRoot);
    std::filesystem::create_directories(cacheRoot / "models" / "Pack");

    const auto snapshotPath = cacheRoot / "models" / "snapshot.nam";
    const auto nestedPath = cacheRoot / "models" / "Pack" / "nested.nam";
    const auto parametricPath = cacheRoot / "models" / "drive.nam";
    const auto invalidParamPath = cacheRoot / "models" / "broken-param.nam";

    {
      std::ofstream out(snapshotPath);
      out << R"({"version":"0.5.4","architecture":"WaveNet","config":{},"weights":[0.1,0.2,0.3]})";
    }
    {
      std::ofstream out(nestedPath);
      out << R"({"version":"0.5.4","architecture":"WaveNet","config":{},"weights":[0.1]})";
    }
    {
      std::ofstream out(parametricPath);
      out << R"({
        "version":"1.0.0",
        "sample_rate":48000,
        "architecture":"ConcatLSTM",
        "metadata":{"gear_type":"pedal"},
        "config":{"params":[{"name":"drive","min":0.0,"max":1.0,"default":0.5,"type":"continuous"}]},
        "weights":[]
      })";
    }
    {
      std::ofstream out(invalidParamPath);
      out << R"({"version":"1.0.0","sample_rate":44100,"architecture":"ConcatLSTM","config":{"params":[]}})";
    }

    auto state1 = ardor::makeDemoUiState();
    ardor::loadAssetsFromDataRoot(state1, cacheRoot);
    const auto cacheFile = cacheRoot / "models" / ".ardor-nam-index.json";
    if (require(std::filesystem::exists(cacheFile), "NAM asset scan should persist metadata index")) return 1;

    const auto findByPath = [](const ardor::UiState& st, const std::string& p) {
      return std::find_if(st.assets.begin(), st.assets.end(),
                          [&](const ardor::UiAsset& a) { return a.path == p; });
    };
    const auto snap1 = findByPath(state1, "models/snapshot.nam");
    const auto nested1 = findByPath(state1, "models/Pack/nested.nam");
    const auto param1 = findByPath(state1, "models/drive.nam");
    const auto broken1 = findByPath(state1, "models/broken-param.nam");
    const auto cacheEntry1 = findByPath(state1, "models/.ardor-nam-index.json");
    if (require(snap1 != state1.assets.end() && snap1->blockType.empty() && snap1->modelParameterSpecs.empty(),
                "snapshot NAM should fast-scan as plain snapshot asset")) return 1;
    if (require(nested1 != state1.assets.end() && nested1->subtitle == "Pack",
                "nested NAM should keep its folder subtitle")) return 1;
    if (require(param1 != state1.assets.end() && param1->blockType == "namPedal"
                  && param1->modelParameterSpecs.size() == 1,
                "parametric pedal NAM should retain parameter specs and blockType")) return 1;
    if (require(broken1 == state1.assets.end(),
                "invalid parametric NAM should be skipped")) return 1;
    if (require(cacheEntry1 == state1.assets.end(),
                "metadata index file should never appear as an asset")) return 1;

    const auto cacheWriteTimeBefore = std::filesystem::last_write_time(cacheFile);
    auto state2 = ardor::makeDemoUiState();
    ardor::loadAssetsFromDataRoot(state2, cacheRoot);
    const auto param2 = findByPath(state2, "models/drive.nam");
    const auto nested2 = findByPath(state2, "models/Pack/nested.nam");
    if (require(param2 != state2.assets.end() && param2->blockType == "namPedal"
                  && param2->modelParameterSpecs.size() == 1,
                "warm reload should restore parametric metadata from cache")) return 1;
    if (require(nested2 != state2.assets.end() && nested2->subtitle == "Pack",
                "warm reload should preserve folder subtitle for nested NAM")) return 1;
    if (require(findByPath(state2, "models/broken-param.nam") == state2.assets.end(),
                "warm reload should continue skipping cached invalid parametric NAM")) return 1;
    if (require(std::filesystem::last_write_time(cacheFile) == cacheWriteTimeBefore,
                "warm reload with unchanged models should not rewrite the index")) return 1;

    {
      std::ofstream out(snapshotPath, std::ios::trunc);
      out << R"({
        "version":"1.0.0",
        "sample_rate":48000,
        "architecture":"ConcatLSTM",
        "metadata":{"gear_type":"amp"},
        "config":{"params":[{"name":"gain","min":0.0,"max":1.0,"default":0.5,"type":"continuous"}]},
        "weights":[]
      })";
    }
    std::filesystem::remove(invalidParamPath);
    auto state3 = ardor::makeDemoUiState();
    ardor::loadAssetsFromDataRoot(state3, cacheRoot);
    const auto snap3 = findByPath(state3, "models/snapshot.nam");
    if (require(snap3 != state3.assets.end() && snap3->blockType == "nam"
                  && snap3->modelParameterSpecs.size() == 1,
                "modified NAM file should invalidate cache and re-parse metadata")) return 1;

    {
      std::ofstream out(cacheFile, std::ios::trunc);
      out << "{not valid json";
    }
    auto state4 = ardor::makeDemoUiState();
    ardor::loadAssetsFromDataRoot(state4, cacheRoot);
    if (require(findByPath(state4, "models/drive.nam") != state4.assets.end(),
                "corrupt NAM metadata index should fall back and self-heal")) return 1;

    std::filesystem::remove_all(cacheRoot);
  }
  return 0;
}

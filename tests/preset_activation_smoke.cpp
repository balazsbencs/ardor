#include "audio/PresetActivation.h"
#include "audio/EngineTransition.h"
#include "preset/PresetStore.h"
#include "ui/UiModel.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

namespace {

void require(bool condition, const std::string& message)
{
  if (!condition) {
    throw std::runtime_error(message);
  }
}

ardor::Preset tremPreset(std::string name, std::string mode = "vintage_trem")
{
  ardor::Preset preset;
  preset.name = std::move(name);
  preset.blocks.push_back({"trem", "mod", true, "", {{"mode", std::move(mode)}}});
  return preset;
}

ardor::Preset sceneTremPreset()
{
  auto preset = tremPreset("Scene trem");
  preset.version = 4;
  ardor::PresetSceneSet set;
  set.defaultSceneId = "a";
  for (std::size_t index = 0; index < set.scenes.size(); ++index) {
    auto& scene = set.scenes[index];
    scene.id = std::string(1, static_cast<char>('a' + index));
    scene.name = "Scene " + std::to_string(index + 1);
    scene.enterTimeMs = index == 0 ? 0 : 500;
    scene.targets = {{ardor::PresetSceneTargetType::Parameter,
                      "trem", "mix", "", static_cast<float>(index) / 3.0f}};
  }
  preset.sceneSet = std::move(set);
  return preset;
}

void requireFiniteOutput(ardor::PedalEngine& engine, const std::string& context)
{
  float input[64] = {};
  float left[64] = {};
  float right[64] = {};
  input[0] = 0.5f;
  engine.processBlock(input, left, right, 64);
  for (const float sample : left) {
    require(std::isfinite(sample), context + ": left output must remain finite");
  }
  for (const float sample : right) {
    require(std::isfinite(sample), context + ": right output must remain finite");
  }
}

std::string readFile(const std::filesystem::path& path)
{
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

} // namespace

int main()
{
  try {
    const auto root = std::filesystem::temp_directory_path() / "ardor-preset-activation-smoke";
    const ardor::EngineLoadOptions options{48000, 64, 8192};
    {
      ardor::PedalEngine first, second;
      first.prepareBlockSize(64);
      second.prepareBlockSize(64);
      second.setOutputGain(0.5f);
      ardor::EngineTransition fade;
      fade.prepare(64, 48000);
      float input[64], left[64], right[64];
      std::fill_n(input, 64, 0.2f);
      for (int block = 0; block < 8; ++block) {
        const bool adopted = fade.render(first, &second, input, left, right);
        require(adopted == (block == 7), "handoff must finish on the eighth quantum");
        for (int i = 0; i < 64; ++i) {
          const float t = std::min(1.0f, (64 * block + i + 1) / 480.0f);
          require(std::abs(left[i] - (0.2f - 0.1f * t)) < 1e-5f && left[i] == right[i],
                  "crossfade lost live input or changed the linear gain ramp");
        }
      }
      for (int block = 0; block < 8; ++block)
        require(fade.render(second, &first, input, left, right, false) == (block == 7),
                "fallback handoff completed on the wrong block");
      require(left[63] == 0.0f, "fallback did not reach zero");
      for (int block = 0; block < 8; ++block)
        require(!fade.render(first, nullptr, input, left, right), "fade-in repeated handoff");
      require(std::abs(left[63] - 0.2f) < 1e-5f, "fallback did not restore full gain");
    }
    auto liveEngine = std::make_unique<ardor::PedalEngine>();
    std::string error;
    require(ardor::applyPreset(*liveEngine, tremPreset("Active"), root, options, error), error);

    auto pogPreset = tremPreset("POG3", "pog3");
    require(ardor::preflightPreset(pogPreset, root, options, error), error);
    ardor::PedalEngine pogEngine;
    require(ardor::applyPreset(pogEngine, pogPreset, root, options, error), error);
    requireFiniteOutput(pogEngine, "serial POG3 factory");
    auto twoPogs = pogPreset;
    twoPogs.blocks.push_back({"pog-2", "mod", false, "", {{"mode", "pog3"}}});
    require(!ardor::preflightPreset(twoPogs, root, options, error)
              && !ardor::applyPreset(pogEngine, twoPogs, root, options, error),
            "a second POG3 must be rejected even when initially disabled");
    auto splitPog = pogPreset;
    splitPog.blocks.push_back({"split", "dualRig", true, "", {}});
    require(!ardor::preflightPreset(splitPog, root, options, error)
              && error.find("serial chain") != std::string::npos,
            "POG3 must reserve the standalone worker rather than share a split worker");
    auto wdwPog = pogPreset;
    wdwPog.version = 3;
    wdwPog.routing = "wdw";
    wdwPog.wdw.emplace();
    wdwPog.wdw->wet.blocks = std::move(wdwPog.blocks);
    require(!ardor::preflightPreset(wdwPog, root, options, error)
              && !ardor::applyPreset(pogEngine, wdwPog, root, options, error),
            "WDW POG3 must fail the same routing admission before preparation");
    auto freezePog = pogPreset;
    freezePog.blocks[0].params["expression_mode"] = 1.0f;
#if !ARDOR_POG3_EXPERIMENTAL_FREEZE
    require(!ardor::preflightPreset(freezePog, root, options, error),
            "default app must reject reserved experimental freeze choices");
#endif

    ardor::PedalEngine sceneEngine;
    require(ardor::applyPreset(sceneEngine, sceneTremPreset(), root, options, error), error);
    require(sceneEngine.scenesPrepared() && sceneEngine.scenePresetGeneration() != 0,
            "version-4 activation should install its prepared scene program");
    const auto sceneGeneration = sceneEngine.scenePresetGeneration();
    require(sceneEngine.tryRequestScene({sceneGeneration, 1, 0, 3}),
            "activated preset should accept scene recall");
    float sceneInput[64]{};
    float sceneLeft[64]{};
    float sceneRight[64]{};
    sceneEngine.processBlock(sceneInput, sceneLeft, sceneRight, 64);
    require(sceneEngine.sceneTransitionTelemetry().currentSceneIndex == 3,
            "activated preset should dispatch an instant scene at the next block boundary");

    auto oversizedScenePreset = sceneTremPreset();
    oversizedScenePreset.blocks.push_back(
      {"trem-2", "mod", true, "", {{"mode", "vintage_trem"}}});
    for (auto& scene : oversizedScenePreset.sceneSet->scenes) {
      scene.targets.push_back({ardor::PresetSceneTargetType::Parameter,
                               "trem-2", "mix", "", 0.5f});
    }
    auto limitedSceneOptions = options;
    limitedSceneOptions.scenePreparedProcessorLimit = 1;
    require(!ardor::preflightPreset(
              oversizedScenePreset, root, limitedSceneOptions, error),
            "preset preflight must enforce prepared scene processor admission");
    require(error.find("processor states") != std::string::npos,
            "scene admission failure should explain its prepared-state budget");

    // Preset activation must not follow an asset symlink out of its data root.
    // This exercises the same guard used by NAM, cabinet, reverb, and wah
    // loading before any decoder or model reader receives the path.
    const auto securityRoot = root / "asset-root-security";
    const auto outsideAsset = root / "outside.wav";
    const auto escapingLink = securityRoot / "escape.wav";
    std::filesystem::remove_all(securityRoot);
    std::filesystem::remove(outsideAsset);
    std::filesystem::create_directories(securityRoot);
    {
      std::ofstream outside(outsideAsset, std::ios::binary);
      outside << "not a wav";
    }
    std::filesystem::create_symlink(outsideAsset, escapingLink);
    ardor::ChainPlan escapingPlan;
    ardor::ChainBlockPlan escapingCab;
    escapingCab.id = "escaping-cab";
    escapingCab.type = "cab";
    escapingCab.status = ardor::ChainBlockStatus::Ready;
    escapingCab.assetPath = escapingLink;
    escapingPlan.blocks.push_back(std::move(escapingCab));
    auto guardedOptions = options;
    guardedOptions.assetRoot = securityRoot;
    ardor::PedalEngine guardedEngine;
    require(!ardor::applyChainPlan(guardedEngine, escapingPlan, guardedOptions, error),
            "asset symlink escape must be rejected");
    require(error.find("escapes configured data root") != std::string::npos,
            "asset symlink rejection should explain the configured data root");
    const auto originalEngine = liveEngine.get();
    ardor::ActivePresetSelection selection{3, 1};

    auto uiState = ardor::makeDemoUiState();
    uiState.activeBank = selection.bank;
    ardor::synchronizePresetSelection(uiState, static_cast<std::size_t>(selection.slot));
    require(ardor::consumePendingSlotRequest(uiState) == -1, "initial UI selection must be committed");

    int replaceCalls = 0;
    const auto failedPreparation = ardor::prepareAndActivatePreset(
      liveEngine, selection, tremPreset("Invalid Daisy", "bogus"), {3, 2}, root, options, 0.8f,
      [&](ardor::PedalEngine&) {
        ++replaceCalls;
        return ardor::EngineReplaceResult::Activated;
      });
    require(failedPreparation.status == ardor::PresetActivationStatus::PreparationFailed,
            "invalid Daisy target must fail during replacement preparation");
    require(replaceCalls == 0, "backend must not see an unprepared Daisy target");
    require(liveEngine.get() == originalEngine, "failed target preparation must retain the actual live engine");
    require(selection.bank == 3 && selection.slot == 1,
            "failed target preparation must retain the committed audio selection");
    require(uiState.activeBank == 3 && uiState.activePreset == 1,
            "failed target preparation must retain the visible UI selection");
    requireFiniteOutput(*liveEngine, "failed target preparation");

    // Malformed JSON parameters must be reported as a failed preparation, not
    // allowed to escape from the control path and terminate the host.
    auto malformedPreset = tremPreset("Malformed parameters");
    malformedPreset.blocks.front().params["mode"] = 17;
    const auto engineBeforeMalformed = liveEngine.get();
    const auto malformedPreparation = ardor::prepareAndActivatePreset(
      liveEngine, selection, malformedPreset, {3, 2}, root, options, 0.8f,
      [&](ardor::PedalEngine&) {
        ++replaceCalls;
        return ardor::EngineReplaceResult::Activated;
      });
    require(malformedPreparation.status == ardor::PresetActivationStatus::PreparationFailed,
            "malformed preset parameters must fail during replacement preparation");
    require(!malformedPreparation.error.empty(),
            "malformed preset parameters should return an actionable error");
    require(replaceCalls == 0 && liveEngine.get() == engineBeforeMalformed,
            "malformed preset parameters must not reach or replace the live engine");

    require(liveEngine->prepareLooper(
                256 * ardor::RealtimeLooper::kBytesPerMasterFrame, error),
            "live engine should prepare its host looper");
    require(liveEngine->tryEnqueueLooperCommand(
                {1, ardor::LooperCommandType::OpenEmpty, 0, 0.0f}),
            "opening a loop session should enqueue");
    const auto lockedActivation = ardor::prepareAndActivatePreset(
      liveEngine, selection, tremPreset("Locked target"), {4, 0}, root, options, 0.8f,
      [&](ardor::PedalEngine&) {
        ++replaceCalls;
        return ardor::EngineReplaceResult::Activated;
      });
    require(lockedActivation.status == ardor::PresetActivationStatus::LooperLocked,
            "an open loop session must reject preset replacement before preparation");
    require(lockedActivation.error.find("close the loop session") != std::string::npos,
            "preset lock should provide an actionable reason");
    require(replaceCalls == 0, "locked preset replacement must not reach the backend");

    float silentInput[64]{};
    float silentLeft[64]{};
    float silentRight[64]{};
    liveEngine->processBlock(silentInput, silentLeft, silentRight, 64);
    require(liveEngine->tryEnqueueLooperCommand(
                {2, ardor::LooperCommandType::CloseSession, 0, 0.0f}),
            "empty paused loop session should close");
    liveEngine->processBlock(silentInput, silentLeft, silentRight, 64);
    require(!liveEngine->looperSessionOpen(), "processed close should release the engine lock");

    require(liveEngine->tryEnqueueLooperCommand(
                {3, ardor::LooperCommandType::OpenEmpty, 0, 0.0f}),
            "loop recall fixture should open an empty paused session");
    liveEngine->processBlock(silentInput, silentLeft, silentRight, 64);
    std::array<float, 128> recalledLeft;
    std::array<float, 128> recalledRight;
    recalledLeft.fill(0.1f);
    recalledRight.fill(0.2f);
    ardor::LooperPausedSessionView recalledSession;
    recalledSession.sampleRate = 48000.0f;
    recalledSession.loopFrames = recalledLeft.size();
    recalledSession.tracks[0].present = true;
    recalledSession.tracks[0].baseLeft = recalledLeft;
    recalledSession.tracks[0].baseRight = recalledRight;
    int recallReplaceCalls = 0;

    const auto engineBeforeRejectedRecall = liveEngine.get();
    const auto rejectedRecall = ardor::prepareAndActivateLoopSession(
      liveEngine, tremPreset("Recalled tone"), recalledSession, root, options,
      256 * ardor::RealtimeLooper::kBytesPerMasterFrame, 0.8f,
      [&](ardor::PedalEngine&) {
        ++recallReplaceCalls;
        return ardor::EngineReplaceResult::Busy;
      });
    require(rejectedRecall.status == ardor::PresetActivationStatus::BackendRejected
              && liveEngine.get() == engineBeforeRejectedRecall
              && liveEngine->looperSessionOpen(),
            "failed loop recall must preserve the prior paused engine and session lock");

    const auto activatedRecall = ardor::prepareAndActivateLoopSession(
      liveEngine, tremPreset("Recalled tone"), recalledSession, root, options,
      256 * ardor::RealtimeLooper::kBytesPerMasterFrame, 0.8f,
      [&](ardor::PedalEngine&) {
        ++recallReplaceCalls;
        return ardor::EngineReplaceResult::Activated;
      });
    require(activatedRecall.activated() && liveEngine.get() != engineBeforeRejectedRecall
              && liveEngine->looperSessionOpen() && recallReplaceCalls == 2,
            "accepted loop recall should atomically replace preset and paused loop audio");
    liveEngine->processBlock(silentInput, silentLeft, silentRight, 64);
    ardor::LooperTelemetry recalledTelemetry;
    require(liveEngine->tryReadLooperTelemetry(recalledTelemetry)
              && recalledTelemetry.sessionState == ardor::LooperSessionState::Paused
              && recalledTelemetry.masterFrames == recalledLeft.size()
              && !recalledTelemetry.tracks[0].undoAvailable,
            "recalled engine should publish a paused session without persisted undo history");
    require(liveEngine->tryEnqueueLooperCommand(
                {1, ardor::LooperCommandType::CloseSession, 0, 0.0f}),
            "recalled session should close for the remaining activation tests");
    liveEngine->processBlock(silentInput, silentLeft, silentRight, 64);
    const auto engineAfterRecall = liveEngine.get();

    const auto deviceLoss = ardor::prepareAndActivatePreset(
      liveEngine, selection, tremPreset("Device-loss target"), {4, 0}, root, options, 0.8f,
      [&](ardor::PedalEngine&) {
        ++replaceCalls;
        return ardor::EngineReplaceResult::DeviceStopped;
      });
    require(deviceLoss.status == ardor::PresetActivationStatus::BackendRejected,
            "device loss during swap must reject the uncommitted target");
    require(deviceLoss.replacementResult == ardor::EngineReplaceResult::DeviceStopped,
            "device loss must be visible to the control loop for requeue");
    require(replaceCalls == 1, "prepared target should reach the backend exactly once");
    require(liveEngine.get() == engineAfterRecall,
            "device loss must retain the live engine for recovery");
    require(selection.bank == 3 && selection.slot == 1,
            "device loss must not commit the target selection before recovery");
    require(uiState.activeBank == 3 && uiState.activePreset == 1,
            "device loss must not move the UI ahead of audible audio");
    requireFiniteOutput(*liveEngine, "device-loss recovery");

    const auto activated = ardor::prepareAndActivatePreset(
      liveEngine, selection, tremPreset("Activated target"), {4, 0}, root, options, 0.65f,
      [&](ardor::PedalEngine&) {
        ++replaceCalls;
        return ardor::EngineReplaceResult::Activated;
      });
    require(activated.activated(), "backend acknowledgement should commit the prepared target");
    require(replaceCalls == 2, "successful target should reach the backend exactly once");
    // Loop recall already freed the initial engine. Allocators may reuse that
    // address, so compare with the engine alive immediately before this swap.
    require(liveEngine.get() != engineAfterRecall, "successful activation must replace the live engine");
    require(selection.bank == 4 && selection.slot == 0,
            "audio selection changes only after backend acknowledgement");

    // This is the production post-activation UI operation. It cannot enqueue a
    // second swap, so visual state follows the newly committed audio state.
    uiState.activeBank = selection.bank;
    ardor::synchronizePresetSelection(uiState, static_cast<std::size_t>(selection.slot));
    require(uiState.activeBank == 4 && uiState.activePreset == 0,
            "UI selection must match the committed audio selection");
    require(ardor::consumePendingSlotRequest(uiState) == -1,
            "post-activation UI synchronization must not request a redundant swap");
    requireFiniteOutput(*liveEngine, "successful activation");

    // Exercise the same draft -> prepared-engine lifecycle used by the live
    // editor. The added block must immediately accept atomic updates after its
    // preview completes; delete and Undo must update the runtime too.
    auto previewUi = ardor::makeDemoUiState();
    previewUi.activeBank = 8;
    ardor::synchronizePresetSelection(previewUi, 2);
    ardor::replaceActivePreset(previewUi, tremPreset("Preview base"));
    auto tremAsset = std::find_if(previewUi.assets.begin(), previewUi.assets.end(), [](const ardor::UiAsset& asset) {
      return asset.name == "Vintage Trem";
    });
    require(tremAsset != previewUi.assets.end(), "preview test needs the Vintage Trem asset");
    auto previewEngine = std::make_unique<ardor::PedalEngine>();
    require(ardor::applyPreset(*previewEngine, ardor::activePresetToPreset(previewUi), root, options, error), error);
    ardor::ActivePresetSelection previewSelection{8, 2};
    ardor::PresetStore previewStore(root);
    previewStore.save({previewSelection.bank, previewSelection.slot}, ardor::activePresetToPreset(previewUi));
    const auto previewPath = previewStore.pathFor({previewSelection.bank, previewSelection.slot});
    const auto persistedBeforePreview = readFile(previewPath);
    int previewReplacements = 0;
    const auto activatePreview = [&]() {
      require(ardor::pendingStructuralPreview(previewUi), "live edit should have a pending preview");
      const auto outcome = ardor::prepareAndActivateDraft(
        previewEngine, ardor::activePresetToPreset(previewUi), root, options, 0.7f,
        [&](ardor::PedalEngine&) {
          ++previewReplacements;
          return ardor::EngineReplaceResult::Activated;
        });
      require(outcome.activated(), "live edit preview should activate");
      require(previewSelection.bank == 8 && previewSelection.slot == 2,
              "draft activation must not alter the committed preset selection");
      ardor::completeStructuralPreview(previewUi);
    };
    ardor::appendAssetBlock(previewUi, static_cast<std::size_t>(std::distance(previewUi.assets.begin(), tremAsset)));
    require(ardor::pendingStructuralPreview(previewUi),
            "adding an effect should create a pending live preview");
    const std::string addedId = previewUi.bank.presets[previewUi.activePreset].blocks.back().id;
    activatePreview();
    require(previewEngine->setDaisyParameter(addedId, "depth", 0.25f),
            "added effect must accept live parameters after activation");
    require(readFile(previewPath) == persistedBeforePreview,
            "successful preview must not write preset storage");
    const auto engineBeforeSave = previewEngine.get();
    require(ardor::saveActivePresetToStore(previewUi, previewStore, previewSelection.bank, error),
            "saving a synchronized preview should succeed");
    require(previewEngine.get() == engineBeforeSave && previewReplacements == 1,
            "Save must persist without another engine activation");
    require(readFile(previewPath) != persistedBeforePreview,
            "Save must persist the already-audible preview draft");

    require(ardor::deleteSelectedBlock(previewUi), "delete should queue a live preview");
    activatePreview();
    require(!previewEngine->setDaisyParameter(addedId, "depth", 0.5f),
            "deleted effect must no longer exist in the runtime chain");

    require(ardor::undoLastBlockEdit(previewUi), "Undo should queue restoration preview");
    activatePreview();
    require(previewEngine->setDaisyParameter(addedId, "depth", 0.5f),
            "Undo must restore the effect to the runtime chain");
    require(previewReplacements == 3, "each structural preview should activate exactly once");

    const auto engineBeforeRejectedPreview = previewEngine.get();
    const auto rejectedRollback = ardor::captureUiPreviewSnapshot(previewUi);
    previewUi.bank.presets[previewUi.activePreset].blocks.front().params["mode"] = "bogus";
    previewUi.dirty = true;
    require(ardor::queuePreview(previewUi, rejectedRollback, "invalid effect"),
            "invalid candidate should still enter preview flow");
    require(ardor::pendingStructuralPreview(previewUi), "invalid candidate should remain pending until attempted");
    const auto rejected = ardor::prepareAndActivateDraft(
      previewEngine, ardor::activePresetToPreset(previewUi), root, options, 0.7f,
      [&](ardor::PedalEngine&) {
        ++previewReplacements;
        return ardor::EngineReplaceResult::Activated;
      });
    require(rejected.status == ardor::PresetActivationStatus::PreparationFailed,
            "invalid candidate must fail before backend activation");
    ardor::failStructuralPreview(previewUi, rejected.error);
    require(previewEngine.get() == engineBeforeRejectedPreview
              && previewUi.bank.presets[previewUi.activePreset].blocks.front().params.value("mode", "")
                   == "vintage_trem",
            "failed preview must retain the audible engine and restore the complete draft");
    require(previewReplacements == 3, "failed preparation must not invoke the backend");

    const int replacementsBeforeStress = previewReplacements;
    for (int edit = 0; edit < 100; ++edit) {
      switch (edit % 4) {
      case 0: {
        const auto& blocks = previewUi.bank.presets[previewUi.activePreset].blocks;
        const auto added = std::find_if(blocks.begin(), blocks.end(), [&](const ardor::UiBlock& block) {
          return block.id == addedId;
        });
        require(added != blocks.end(), "stress chain must retain the added block");
        ardor::selectBlock(previewUi, static_cast<std::size_t>(std::distance(blocks.begin(), added)));
        ardor::setSelectedBlockEnabled(previewUi, !added->enabled);
        break;
      }
      case 1:
        ardor::moveBlock(previewUi, 0, 1);
        break;
      case 2:
        require(ardor::undoLastBlockEdit(previewUi), "stress Undo should be available after reorder");
        break;
      case 3:
        ardor::moveBlock(previewUi, 1, 0);
        break;
      }
      require(ardor::pendingStructuralPreview(previewUi),
              "each stress edit should create one pending preview");
      activatePreview();
      requireFiniteOutput(*previewEngine, "structural preview stress");
    }
    require(previewReplacements == replacementsBeforeStress + 100,
            "stress edits should produce exactly one activation each");
    requireFiniteOutput(*previewEngine, "live edit preview lifecycle");

    // Asynchronous preset preparation must prepare off-thread, coalesce rapid
    // requests latest-wins without dropping superseded applyIds, and retire old
    // engines cleanly.
    {
      const auto asyncRoot = root / "async-preparer";
      std::filesystem::remove_all(asyncRoot);
      ardor::PresetStore asyncStore(asyncRoot);
      asyncStore.save({0, 0}, tremPreset("Async Slot 0"));
      asyncStore.save({0, 1}, tremPreset("Async Slot 1"));
      asyncStore.save({0, 2}, tremPreset("Async Slot 2"));

      ardor::AsyncPresetPreparer preparer;
      auto asyncLive = std::make_unique<ardor::PedalEngine>();
      ardor::ActivePresetSelection asyncSelection{0, 0};
      require(ardor::applyPreset(*asyncLive, tremPreset("Async Initial"), asyncRoot, options, error),
              error);
      const auto* initialPtr = asyncLive.get();

      std::string slot2Revision;
      (void)asyncStore.loadOrEmpty({0, 2}, &slot2Revision);
      std::vector<ardor::AsyncPresetRequest> superseded;
      preparer.submit({{0, 1}, asyncRoot, options, "apply-1001", "", "", std::nullopt},
                      &superseded);
      preparer.submit({{0, 2}, asyncRoot, options, "apply-1002", "", slot2Revision, std::nullopt},
                      &superseded);

      bool sawSuperseded1001 = std::any_of(
        superseded.begin(), superseded.end(),
        [](const ardor::AsyncPresetRequest& req) { return req.applyId == "apply-1001"; });
      std::optional<ardor::AsyncPresetPreparationResult> finalResult;
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      while (std::chrono::steady_clock::now() < deadline && !finalResult.has_value()) {
        while (auto polled = preparer.pollResult()) {
          if (polled->superseded) {
            if (polled->applyId == "apply-1001") sawSuperseded1001 = true;
            continue;
          }
          finalResult = std::move(*polled);
        }
        if (!finalResult.has_value()) {
          std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
      }
      require(finalResult.has_value(), "async preparer did not complete latest request");
      require(sawSuperseded1001, "async preparer dropped superseded applyId");
      require(finalResult->selection.bank == 0 && finalResult->selection.slot == 2
                && finalResult->applyId == "apply-1002" && finalResult->engine != nullptr,
              "async preparer did not deliver the latest requested slot");

      std::unique_ptr<ardor::PedalEngine> retired;
      const auto outcome = ardor::activatePreparedPreset(
        asyncLive, asyncSelection, std::move(finalResult->engine), finalResult->selection, 0.75f,
        [](ardor::PedalEngine&) { return ardor::EngineReplaceResult::Activated; },
        &retired);
      require(outcome.activated(), "activatePreparedPreset failed on async result");
      require(asyncLive.get() != initialPtr && retired.get() == initialPtr,
              "activatePreparedPreset must swap engines and return the retired engine");
      require(asyncSelection.bank == 0 && asyncSelection.slot == 2,
              "activatePreparedPreset must commit the new selection");
      preparer.retireEngine(std::move(retired));
      requireFiniteOutput(*asyncLive, "async activated engine");

      preparer.prewarmBank(asyncSelection, asyncRoot, options);
      const auto waitIdle = [&] {
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (preparer.busy() && std::chrono::steady_clock::now() < limit)
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        require(!preparer.busy(), "bank preparation timed out");
      };
      waitIdle();
      require(!preparer.pollResult(), "prewarming published an unsolicited activation");
      asyncStore.save({0, 0}, tremPreset("Modified after prewarm"));
      preparer.submit({{0, 0}, asyncRoot, options});
      waitIdle();
      require(!preparer.trySubmitRecovery({{0, 2}, asyncRoot, options}),
              "fault recovery superseded an unpolled player request");
      auto changed = preparer.pollResult();
      require(changed && changed->engine && !changed->prewarmed
              && changed->preset.name == "Modified after prewarm", "stale bank entry was reused");
      preparer.submit({{0, 1}, asyncRoot, options});
      waitIdle();
      auto warm = preparer.pollResult();
      require(warm && warm->engine && warm->prewarmed, "unchanged bank slot missed cache");
      requireFiniteOutput(*warm->engine, "prewarmed engine");
      preparer.submit({{0, 1}, asyncRoot, options});
      waitIdle();
      auto fresh = preparer.pollResult();
      require(fresh && fresh->engine && !fresh->prewarmed, "live engine was reused");

      // Invalid preset must report preparation failure cleanly off-thread.
      preparer.submit({{0, 3}, asyncRoot, options, "apply-1003", "", "",
                       tremPreset("Bad Async", "bogus")});
      std::optional<ardor::AsyncPresetPreparationResult> badResult;
      const auto badDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      while (std::chrono::steady_clock::now() < badDeadline && !badResult.has_value()) {
        if (auto polled = preparer.pollResult()) {
          if (!polled->superseded) badResult = std::move(*polled);
        } else {
          std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
      }
      require(badResult.has_value() && badResult->engine == nullptr && !badResult->error.empty(),
              "invalid async preset must report an error without an engine");
      std::filesystem::remove_all(asyncRoot);
    }

    return 0;
  } catch (const std::exception& e) {
    std::cerr << "preset_activation_smoke failed: " << e.what() << '\n';
    return 1;
  }
}

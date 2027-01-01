#include "DeviceRuntimeHelpers.h"
#include "PedalCli.h"
#include "PresetControlDispatch.h"
#include "audio/EngineLoader.h"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

void require(bool condition, const char* message)
{
  if (!condition) {
    std::cerr << "pedal-cli-dispatch-smoke failed: " << message << '\n';
    std::exit(1);
  }
}

bool parseList(const std::vector<const char*>& argv, ardor::PedalCliArgs& args,
               bool hasUi, bool& versionRequested)
{
  return ardor::parsePedalCliArgs(static_cast<int>(argv.size()), argv.data(),
                                  args, hasUi, versionRequested);
}

} // namespace

int main()
{
  // 1. CLI parsing: version, realtime slot mode with tmpfs IPC & ready marker.
  {
    ardor::PedalCliArgs args;
    bool version = false;
    require(parseList({"pedal-poc", "--version"}, args, false, version) && version,
            "--version should set versionRequested without exiting");
  }
  {
    ardor::PedalCliArgs args;
    bool version = false;
    require(parseList({
              "pedal-poc", "--realtime", "--data-root", "/opt/ardor-pedal",
              "--bank", "2", "--slot", "3",
              "--runtime-dir", "/run/ardor-pedal",
              "--audio-ready-file", "/run/ardor-pedal.ready",
              "--parallel-rigs", "--audio-cpu", "2", "--rig-worker-cpu", "3",
              "--input-reference-dbu", "12.5",
              "--ui",
            }, args, true, version) && !version,
            "valid realtime slot invocation should parse");
    require(args.realtime && args.presetSlotMode && args.bank == 2 && args.slot == 3,
            "bank/slot flags were not parsed");
    require(args.runtimeDir == "/run/ardor-pedal", "--runtime-dir was not parsed");
    require(args.audioReadyFile == "/run/ardor-pedal.ready", "--audio-ready-file was not parsed");
    require(args.inputReferenceLevelDbU.has_value()
              && std::fabs(*args.inputReferenceLevelDbU - 12.5f) < 1e-4f,
            "--input-reference-dbu was not parsed");
    require(args.enableUi, "--ui should be accepted when hasUi=true");
  }
  {
    ardor::PedalCliArgs args;
    bool version = false;
    require(!parseList({"pedal-poc", "--realtime", "--bank", "0", "--slot", "0", "--ui"},
                       args, false, version),
            "--ui must be rejected when hasUi=false");
  }
  {
    ardor::PedalCliArgs args;
    bool version = false;
    require(!parseList({"pedal-poc", "--realtime", "--bank", "0", "--slot", "0",
                        "--parallel-rigs", "--audio-cpu", "2", "--rig-worker-cpu", "2"},
                       args, false, version),
            "identical audio and rig worker CPU must be rejected");
  }
  {
    ardor::PedalCliArgs args;
    bool version = false;
    require(!parseList({"pedal-poc", "--offline", "--alsa-exclusive",
                        "--preset", "p.json", "--input", "a.wav", "--output", "b.wav"},
                       args, false, version),
            "--alsa-exclusive must be rejected in offline mode");
  }
  require(ardor::pedalCliUsage().find("--runtime-dir") != std::string::npos
            && ardor::pedalCliUsage().find("--audio-ready-file") != std::string::npos,
          "usage text should document --runtime-dir and --audio-ready-file");

  // 2. Audio ready marker lifecycle & replaceResultName.
  {
    const auto tmpDir = std::filesystem::temp_directory_path() / "ardor-cli-dispatch-smoke";
    std::filesystem::remove_all(tmpDir);
    const auto readyPath = tmpDir / "ardor-pedal.ready";
    ardor::MiniaudioBackend stopped;
    require(!ardor::waitForFirstAudioCallback(stopped), "no completed callback must never mean ready");
    ardor::writeAudioReadyFile(readyPath);
    require(std::filesystem::exists(readyPath), "writeAudioReadyFile should create marker");
    ardor::clearAudioReadyFile(readyPath);
    require(!std::filesystem::exists(readyPath), "clearAudioReadyFile should remove marker");
    require(std::string(ardor::replaceResultName(ardor::EngineReplaceResult::Activated))
              == "activated",
            "replaceResultName mismatch");
    std::filesystem::remove_all(tmpDir);
  }

  // 3. Preset block lookup (serial, DualRig, WDW) and parameter/expression/MIDI dispatch.
  {
    ardor::Preset preset;
    preset.version = 4;
    preset.routing = "serial";
    preset.blocks.push_back({"delay-1", "delay", true, "", {{"mode", "digital"}, {"mix", 0.2f}}});
    ardor::PresetSceneSet scenes;
    scenes.defaultSceneId = "s1";
    for (std::size_t i = 0; i < 4; ++i) {
      scenes.scenes[i].id = "s" + std::to_string(i + 1);
      scenes.scenes[i].name = "Scene " + std::to_string(i + 1);
      scenes.scenes[i].targets = {
        {ardor::PresetSceneTargetType::Parameter, "delay-1", "mix", "", 0.1f + 0.2f * static_cast<float>(i)},
      };
    }
    preset.sceneSet = scenes;
    preset.expression = ardor::PresetExpression{"delay-1", "mix", 0.1f, 0.9f, false};

    require(ardor::findPresetBlock(preset, "delay-1") != nullptr,
            "findPresetBlock should locate top-level block");
    require(ardor::findPresetBlock(preset, "missing") == nullptr,
            "findPresetBlock should return nullptr for missing block");

    const auto idx = ardor::sceneTargetIndex(
      preset, "delay-1", "mix", ardor::PresetSceneTargetType::Parameter);
    require(idx.has_value() && *idx == 0, "sceneTargetIndex failed");
    const auto val = ardor::sceneParameterValue(preset.sceneSet->scenes[2], "delay-1", "mix");
    require(val.has_value() && std::fabs(*val - 0.5f) < 1e-4f, "sceneParameterValue failed");

    ardor::PedalEngine engine;
    std::string error;
    const ardor::EngineLoadOptions loadOptions{48000, 64, 8192};
    require(ardor::applyPreset(engine, preset, std::filesystem::temp_directory_path(), loadOptions, error),
            "applyPreset failed for dispatch test");
    require(ardor::applyPresetParameterValue(engine, preset, "delay-1", "mix", 0.4f, true),
            "applyPresetParameterValue should update enabled delay mix");
    require(ardor::applyExpressionPosition(engine, preset, 0.5f),
            "applyExpressionPosition should update mapped parameter");

    ardor::PresetMidiValue midiValue;
    midiValue.action.target = ardor::PresetMidiTargetType::BlockEnabled;
    midiValue.action.blockId = "delay-1";
    midiValue.value = 0.0f;
    require(ardor::applyPresetMidiValue(engine, preset, midiValue),
            "applyPresetMidiValue should toggle block enabled");
  }

  // Verify WDW block lookup finds blocks in both dry and wet lanes.
  {
    ardor::Preset wdwPreset;
    wdwPreset.version = 3;
    wdwPreset.routing = "wdw";
    wdwPreset.wdw.emplace();
    wdwPreset.wdw->dry.blocks.push_back({"dry-comp", "dynamics", true, "", {{"mode", "compressor"}}});
    wdwPreset.wdw->wet.blocks.push_back({"wet-rev", "reverb", true, "", {{"mode", "hall"}}});
    require(ardor::findPresetBlock(wdwPreset, "dry-comp") != nullptr,
            "findPresetBlock should locate WDW dry block");
    require(ardor::findPresetBlock(wdwPreset, "wet-rev") != nullptr,
            "findPresetBlock should locate WDW wet block");
  }

  // The out-of-memory score must reach the kernel file. A missing file (macOS,
  // or a restricted container) gives false and does not create the file.
  {
    const auto directory = std::filesystem::temp_directory_path() / "ardor-oom-score-test";
    std::filesystem::remove_all(directory);
    std::filesystem::create_directories(directory);
    const auto file = directory / "oom_score_adj";
    require(!ardor::protectFromOutOfMemoryKiller(file), "a missing score file was accepted");
    require(!std::filesystem::exists(file), "a missing score file was created");
    { std::ofstream output(file); output << "0\n"; }
    require(ardor::protectFromOutOfMemoryKiller(file), "the score was not written");
    std::ifstream input(file);
    int score = 0;
    require(static_cast<bool>(input >> score) && score == -900, "the score has the wrong value");
    std::filesystem::remove_all(directory);
  }

  std::cout << "pedal-cli-dispatch-smoke passed\n";
  return 0;
}

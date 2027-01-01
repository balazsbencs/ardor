#include "DeviceRuntimeHelpers.h"
#include "ManagerUpdateClient.h"
#include "PedalCli.h"
#include "PresetControlDispatch.h"
#include "EventLog.h"
#include "FaultMonitor.h"
#include "SessionStore.h"
#include "StartupGuard.h"
#include "audio/PreviewSession.h"
#if defined(ARDOR_HAS_UI) && !defined(ARDOR_UI_BACKEND_FBDEV)
#define SDL_MAIN_HANDLED
#endif

#include "miniaudio.h"

#include "audio/EngineLoader.h"
#include "equalizer/EqParameters.h"
#include "audio/MiniaudioBackend.h"
#include "audio/PresetActivation.h"
#include "control/ControlEvents.h"
#include "looper/LooperController.h"
#include "looper/LooperStore.h"
#include "control/Expression.h"
#include "control/Midi.h"
#if defined(__linux__)
#include "control/LinuxControlIo.h"
#include "control/LinuxInput.h"
#endif
#include "audio/WavIo.h"
#include "dsp/NamProcessor.h"
#include "dsp/PedalEngine.h"
#include "dsp/Tuner.h"
#include "preset/ChainPlan.h"
#include "preset/Preset.h"
#include "preset/PresetStore.h"
#include "preset/RuntimeCommands.h"
#include "preset/ScenePlan.h"
#include "preset/RuntimeState.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#if defined(__linux__)
#include <cerrno>
#include <cstring>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <unistd.h>
#endif
#include <chrono>
#include <csignal>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iomanip>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#ifndef ARDOR_VERSION
#define ARDOR_VERSION "0.0.0"
#endif
#ifndef ARDOR_COMMIT
#define ARDOR_COMMIT "unknown"
#endif

#if defined(ARDOR_HAS_UI)
#include "ui/CloudClaimOverlay.h"
#include "ui/LvglUi.h"
#include "ui/UiModel.h"
#include <lvgl.h>
#endif

namespace {

using ardor::DeviceRecoveryController;
using ardor::DeviceRecoveryResult;
using ardor::applyExpressionPosition;
using ardor::applyPresetMidiValue;
using ardor::applyPresetParameterValue;
using ardor::clearAudioReadyFile;
using ardor::findPresetBlock;
using ardor::publishRuntimeTelemetry;
using ardor::recordBootTiming;
using ardor::replaceResultName;
using ardor::sceneParameterValue;
using ardor::sceneTargetIndex;
using ardor::waitForFirstAudioCallback;
using ardor::writeAudioReadyFile;
#if defined(ARDOR_HAS_UI)
using ardor::managerUpdateRequest;
#endif

struct LooperSaveCompletion {
  bool saved = false;
  std::string id;
  std::string error;
};

volatile std::sig_atomic_t running = 1;
std::atomic<bool> audioRestartRequested{false};
// The stdin helper is detached because formatted stdin reads are not
// cancellation-friendly. These requests therefore need process lifetime rather
// than stack lifetime.
std::atomic<int> requestedSlot{-1};
std::atomic<int> requestedBank{-1};

#if defined(ARDOR_HAS_UI)
ardor::UiClipDebugTelemetry makeUiClipDebugTelemetry(const ardor::ClipDiagnosticsSnapshot& diagnostics)
{
  ardor::UiClipDebugTelemetry telemetry;
  telemetry.enabled = true;
  telemetry.limiterFrames = diagnostics.limiterFrames;
  if (!diagnostics.stages.empty()) {
    const float peak = diagnostics.stages.back().peak;
    telemetry.peakDb = peak > 0.0f ? 20.0f * std::log10(peak) : -120.0f;
  }
  for (const auto& stage : diagnostics.stages) {
    if (stage.overloadFrames == 0) continue;
    telemetry.overloaded = true;
    telemetry.firstStage = ardor::signalStageKindName(stage.kind);
    if (!stage.id.empty()) telemetry.firstStage += ":" + stage.id;
    telemetry.peakDb = stage.peak > 0.0f ? 20.0f * std::log10(stage.peak) : -120.0f;
    telemetry.overloadFrames = stage.overloadFrames;
    break;
  }
  return telemetry;
}
#endif

void handleSignal(int)
{
  running = 0;
}

#if defined(ARDOR_HAS_UI) && defined(ARDOR_UI_BACKEND_FBDEV)
// Locate the touchscreen evdev node by device name. On the Touch Display 2 the
// controller enumerates as "Goodix Capacitive TouchScreen"; the event number is
// not stable across boots, so match on name rather than hardcoding event0.
std::string findTouchDevice()
{
  namespace fs = std::filesystem;
  std::error_code ec;
  for (fs::directory_iterator it{"/sys/class/input", ec}, end; !ec && it != end; it.increment(ec)) {
    const auto& entry = *it;
    const std::string node = entry.path().filename().string();
    if (node.rfind("event", 0) != 0) continue;
    std::ifstream nameFile{entry.path() / "device" / "name"};
    std::string name;
    std::getline(nameFile, name);
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (name.find("goodix") != std::string::npos ||
        name.find("touch") != std::string::npos) {
      return "/dev/input/" + node;
    }
  }
  return {};
}

// Live touch-coordinate overlay for calibration (ARDOR_TOUCH_DEBUG=1).
struct TouchDebug {
  lv_obj_t* label;
  lv_obj_t* dot;
  lv_indev_t* indev;
};

void touchDebugTick(lv_timer_t* timer)
{
  auto* d = static_cast<TouchDebug*>(lv_timer_get_user_data(timer));
  lv_point_t p;
  lv_indev_get_point(d->indev, &p);
  const bool down = lv_indev_get_state(d->indev) == LV_INDEV_STATE_PRESSED;
  lv_label_set_text_fmt(d->label, "touch %s  x:%d  y:%d", down ? "DOWN" : "up",
                        static_cast<int>(p.x), static_cast<int>(p.y));
  if (down) {
    lv_obj_remove_flag(d->dot, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_pos(d->dot, static_cast<int32_t>(p.x) - 12, static_cast<int32_t>(p.y) - 12);
  } else {
    lv_obj_add_flag(d->dot, LV_OBJ_FLAG_HIDDEN);
  }
}

// Overlay lives on the top layer (above the UI, survives screen rebuilds).
void installTouchDebug(lv_indev_t* touch)
{
  lv_obj_t* top = lv_layer_top();

  lv_obj_t* label = lv_label_create(top);
  lv_obj_set_style_bg_opa(label, LV_OPA_70, 0);
  lv_obj_set_style_bg_color(label, lv_color_black(), 0);
  lv_obj_set_style_text_color(label, lv_color_white(), 0);
  lv_obj_set_style_pad_all(label, 6, 0);
  lv_obj_align(label, LV_ALIGN_TOP_LEFT, 4, 4);
  lv_label_set_text(label, "touch: --");

  lv_obj_t* dot = lv_obj_create(top);
  lv_obj_remove_style_all(dot);
  lv_obj_set_size(dot, 24, 24);
  lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(dot, lv_color_hex(0xff3b30), 0);
  lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);

  // Lives for the process lifetime; freeing is not worth the bookkeeping.
  auto* dbg = new TouchDebug{label, dot, touch};
  lv_timer_create(touchDebugTick, 30, dbg);
}
#endif

float dbToGain(float db)
{
  return std::pow(10.0f, db / 20.0f);
}

void writeStereo(const std::filesystem::path& path, const std::vector<float>& interleaved, ma_uint32 sampleRate)
{
  ma_encoder_config cfg = ma_encoder_config_init(ma_encoding_format_wav, ma_format_f32, 2, sampleRate);
  ma_encoder encoder;
  if (ma_encoder_init_file(path.string().c_str(), &cfg, &encoder) != MA_SUCCESS) {
    throw std::runtime_error("failed to create wav: " + path.string());
  }
  ma_uint64 framesWritten = 0;
  if (ma_encoder_write_pcm_frames(&encoder, interleaved.data(), interleaved.size() / 2, &framesWritten) != MA_SUCCESS
      || framesWritten != interleaved.size() / 2) {
    ma_encoder_uninit(&encoder);
    throw std::runtime_error("failed to write wav: " + path.string());
  }
  ma_encoder_uninit(&encoder);
}

int printDevices(bool alsaExclusive)
{
  ma_context context;
  const ma_backend alsaBackends[] = {ma_backend_alsa};
  const ma_backend* backends = alsaExclusive ? alsaBackends : nullptr;
  const ma_uint32 backendCount = alsaExclusive ? 1 : 0;
  if (ma_context_init(backends, backendCount, nullptr, &context) != MA_SUCCESS) {
    std::cerr << (alsaExclusive ? "Exclusive ALSA mode requires the ALSA backend\n"
                                : "Failed to initialize audio context\n");
    return 1;
  }

  ma_device_info* playback = nullptr;
  ma_uint32 playbackCount = 0;
  ma_device_info* capture = nullptr;
  ma_uint32 captureCount = 0;
  if (ma_context_get_devices(&context, &playback, &playbackCount, &capture, &captureCount) != MA_SUCCESS) {
    ma_context_uninit(&context);
    std::cerr << "Failed to enumerate audio devices\n";
    return 1;
  }

  std::cout << "Playback devices:\n";
  for (ma_uint32 i = 0; i < playbackCount; ++i) {
    std::cout << "  [" << i << "] " << playback[i].name << "\n";
  }
  std::cout << "Capture devices:\n";
  for (ma_uint32 i = 0; i < captureCount; ++i) {
    std::cout << "  [" << i << "] " << capture[i].name << "\n";
  }

  ma_context_uninit(&context);
  return 0;
}

#if defined(__linux__)
// RuntimeCommandWatcher lives in preset/RuntimeCommands.h so tests can verify
// on-demand directory creation and watch-failure fallback directly.
#endif

} // namespace

static void logDriverMessages(ardor::MiniaudioBackend& backend)
{
  for (const auto& message : backend.takeDeviceMessages()) std::cerr << "Audio driver: " << message << "\n";
}

int main(int argc, char** argv)
{
  try {
    ardor::PedalCliArgs args;
    bool versionRequested = false;
#if defined(ARDOR_HAS_UI)
    constexpr bool kHasUi = true;
#else
    constexpr bool kHasUi = false;
#endif
    if (!ardor::parsePedalCliArgs(argc, argv, args, kHasUi, versionRequested)) {
      std::cerr << ardor::pedalCliUsage();
      return 2;
    }
    if (versionRequested) {
      std::cout << "ardor-pedal " << ARDOR_VERSION << " (" << ARDOR_COMMIT << ")\n";
      return 0;
    }

    if (args.devices) {
      return printDevices(args.alsaExclusive);
    }

    if (ardor::NamProcessor::rustBackendAvailable()) {
      const char* envBackend = std::getenv("ARDOR_NAM_BACKEND");
      const bool forceCpp = envBackend != nullptr && std::string_view(envBackend) == "cpp";
      ardor::NamProcessor::setDefaultBackend(forceCpp ? ardor::NamBackend::Cpp : ardor::NamBackend::Rust);
      std::cerr << "NAM backend: " << (forceCpp ? "cpp (override)" : "rust (fallback: cpp)") << "\n";
    }

    if (args.realtime) {
      std::signal(SIGINT, handleSignal);
      std::signal(SIGTERM, handleSignal);
#if defined(__linux__)
      if (!ardor::protectFromOutOfMemoryKiller()) {
        std::cerr << "Could not lower the out-of-memory priority of the audio engine\n";
      }
#endif
    }

    if (!args.inputReferenceLevelDbU.has_value()) {
      std::ifstream settingsFile(args.dataRoot / "settings" / "global.json");
      if (settingsFile) {
        try {
          const auto settingsJson = nlohmann::json::parse(settingsFile);
          if (settingsJson.is_object() && settingsJson.contains("inputReferenceLevelDbU")
              && settingsJson["inputReferenceLevelDbU"].is_number()) {
            const float refDbU = settingsJson["inputReferenceLevelDbU"].get<float>();
            if (std::isfinite(refDbU) && refDbU >= -30.0f && refDbU <= 40.0f) {
              args.inputReferenceLevelDbU = refDbU;
            }
          }
        } catch (...) {
          // Ignore malformed optional settings document on startup.
        }
      }
    }

    ardor::EngineLoadOptions loadOptions{
      args.sampleRate,
      args.blockSize,
      args.irSamples == 0 ? size_t{8192} : args.irSamples,
      args.realtime && args.parallelRigs,
      args.rigWorkerCpu,
    };
    loadOptions.inputReferenceLevelDbU = args.inputReferenceLevelDbU;
    loadOptions.wdwAudioCpu = args.audioCpu;
    loadOptions.wdwDryWorkerCpu = args.wdwDryWorkerCpu;
    loadOptions.wdwWetWorkerCpu = args.wdwWetWorkerCpu;

    // Realtime slot mode: unique_ptr engine enables stop/swap/restart switching
    if (args.realtime && args.presetSlotMode) {
      const auto bootStart = std::chrono::steady_clock::now();
      recordBootTiming("pedal-main-enter", bootStart);
      ardor::EventLog eventLog(args.dataRoot / "system" / "logs" / "pedal.log");
      std::cerr << "Pedal start\n";
      const std::filesystem::path runtimeDir = args.runtimeDir.empty()
        ? ardor::defaultRuntimeDir(args.dataRoot) : args.runtimeDir;
      ardor::StartupGuard startupGuard(runtimeDir / "startup-guard",
                                       args.dataRoot / "system" / "update" / "transaction.json");
      const bool crashLoop = startupGuard.begin();
      const std::filesystem::path sessionFile = args.dataRoot / "settings" / "session.json";
      const auto storedSession = ardor::loadSession(sessionFile);
      // The supervisor always passes a bank and a slot. Both are 0 by default, so
      // only other values are a deliberate choice that the session must not change.
      if (storedSession && args.bank == 0 && args.slot == 0) {
        args.bank = storedSession->bank;
        args.slot = storedSession->slot;
      }
      const bool safeStart = crashLoop || (storedSession && storedSession->dryStart
        && args.bank == storedSession->bank && args.slot == storedSession->slot);
      const int startupVolume = std::min(
        storedSession ? storedSession->masterVolume : ardor::ControlState{}.masterVolume,
        ardor::kMaxStartupVolume);
      ardor::SessionRecorder sessionRecorder(sessionFile, storedSession);
      auto liveEngine = std::make_unique<ardor::PedalEngine>();
      std::unique_ptr<ardor::PreviewSession> managerPreview;
      bool managerControlAltered = false;
      std::vector<ardor::PresetSceneTarget> managerPerformanceTargets;
      const auto rememberManagerPerformance = [&](ardor::PresetSceneTarget target) {
        auto existing = std::find_if(managerPerformanceTargets.begin(), managerPerformanceTargets.end(),
          [&](const auto& item) { return item.target == target.target && item.blockId == target.blockId
            && item.parameter == target.parameter; });
        if (existing == managerPerformanceTargets.end()) managerPerformanceTargets.push_back(std::move(target));
        else *existing = std::move(target);
      };
      const auto rememberManagerMidi = [&](const ardor::PresetMidiValue& mapped) {
        const auto& action = mapped.action;
        rememberManagerPerformance({
          action.target == ardor::PresetMidiTargetType::BlockEnabled
            ? ardor::PresetSceneTargetType::BlockEnabled : ardor::PresetSceneTargetType::Parameter,
          action.blockId, action.parameter, {},
          action.target == ardor::PresetMidiTargetType::BlockEnabled
            ? nlohmann::json(mapped.value >= 0.5f) : nlohmann::json(mapped.value)});
      };
      const auto interruptManagerPreview = [&](const std::string& reason) {
        if (managerPreview) managerPreview->interrupt(reason);
      };
      ardor::PresetStore store(args.dataRoot);
      ardor::Preset activePreset;
      std::string loadError;
      std::string activePresetRevision;
      bool initialPresetLoaded = false;
      if (safeStart) {
        loadError = "safe start after repeated crashes";
      } else {
        try {
          activePreset = store.load({args.bank, args.slot}, &activePresetRevision);
          initialPresetLoaded = ardor::applyPreset(*liveEngine, activePreset, args.dataRoot, loadOptions, loadError);
        } catch (const std::exception& e) {
          loadError = e.what();
        }
      }
      const std::string initialPresetError = loadError;
      bool initialPresetFallback = false;
      if (!initialPresetLoaded) {
        std::cerr << "Warning: preset " << args.bank << ":" << args.slot << " failed (" << loadError
                  << "), using pass-through\n";
        liveEngine->clearEffects();
        liveEngine->prepareBlockSize(loadOptions.blockSize);

        // A malformed or not-yet-complete WDW draft must never be presented as
        // the audible preset after boot. Prefer the next runnable slot in this
        // bank so the UI selection and engine remain coupled even when the
        // requested slot cannot be prepared.
        // A safe start loads no preset, because each of them can be the cause.
        for (int offset = 1; offset < 4 && !initialPresetLoaded && !safeStart; ++offset) {
          const int fallbackSlot = (args.slot + offset) % 4;
          try {
            std::string fallbackRevision;
            auto fallbackPreset = store.loadOrEmpty({args.bank, fallbackSlot}, &fallbackRevision);
            std::string fallbackError;
            if (!ardor::applyPreset(*liveEngine, fallbackPreset, args.dataRoot,
                                    loadOptions, fallbackError)) {
              continue;
            }
            activePreset = std::move(fallbackPreset);
            activePresetRevision = std::move(fallbackRevision);
            args.slot = fallbackSlot;
            initialPresetLoaded = true;
            initialPresetFallback = true;
            std::cerr << "Recovered with preset " << args.bank << ":" << args.slot
                      << " after the requested preset failed\n";
          } catch (const std::exception&) {
            // Keep looking; an empty slot or another malformed slot can be
            // skipped without changing the pass-through safety fallback.
          }
        }
      }
      if (!initialPresetLoaded) {
        // Keep a concrete serial/pass-through snapshot for the control/UI
        // lifecycle even when every slot in the bank is unavailable.
        activePreset = {};
        activePreset.name = "No valid preset";
        activePresetRevision.clear();
      }
      recordBootTiming("pedal-preset-loaded", bootStart);

      requestedSlot.store(-1, std::memory_order_relaxed);
      requestedBank.store(-1, std::memory_order_relaxed);
      std::thread controlThread([]() {
        char c = 0;
        while (std::cin >> c) {
          if (c >= '0' && c <= '3') {
            requestedSlot.store(c - '0', std::memory_order_relaxed);
          }
        }
      });
      controlThread.detach();

      ardor::RealtimeOptions options;
      options.sampleRate = args.sampleRate;
      options.blockSize = args.blockSize;
      options.alsaExclusive = args.alsaExclusive;
      options.captureDeviceIndex = args.captureDeviceIndex;
      options.playbackDeviceIndex = args.playbackDeviceIndex;
      options.inputChannel = args.inputChannel;
      options.outputChannel = args.outputChannel;
      options.audioCpu = args.audioCpu;
#if defined(__linux__)
      options.requireRealtimeScheduler = !args.allowNonRealtime;
      options.requireNativeSampleRate = !args.allowDeviceResampling;
#endif

#if defined(__linux__)
      if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0) {
        std::cerr << "mlockall failed (running without locked memory): " << std::strerror(errno) << "\n";
      }
#endif
      clearAudioReadyFile(args.audioReadyFile);
      // Declared first so even an early return stops audio before either
      // side of an unfinished handoff is destroyed.
      std::optional<ardor::AsyncPresetPreparationResult> replacing;
      std::uint64_t draftToken = 0;
      ardor::MiniaudioBackend backend;
      // The first audio block must already have the restored volume.
      liveEngine->setMasterVolume(static_cast<float>(startupVolume) / 100.0f);
      if (!backend.start(*liveEngine, options)) {
        logDriverMessages(backend);
        std::cerr << "Failed to start realtime audio";
        if (!backend.lastError().empty()) std::cerr << ": " << backend.lastError();
        std::cerr << "\n";
        startupGuard.clear(); // An absent audio device is not a preset fault.
        return 1;
      }
      if (!waitForFirstAudioCallback(backend)) return 1;
      recordBootTiming("pedal-audio-started", bootStart);
      writeAudioReadyFile(args.audioReadyFile);
      recordBootTiming("pedal-audio-ready-file", bootStart);
      ardor::AsyncPresetPreparer presetPreparer;
      bool bankPrewarmStarted = false;
      const auto startInitialBankPrewarm = [&] {
        if (bankPrewarmStarted) return;
        bankPrewarmStarted = true;
        if (safeStart) return; // The prewarm loads the same models.
        presetPreparer.prewarmBank({args.bank, args.slot}, args.dataRoot, loadOptions);
        recordBootTiming("pedal-prewarm-started", bootStart);
      };
#if !defined(ARDOR_HAS_UI)
      startInitialBankPrewarm();
#else
      // When the UI is enabled, defer prewarming the other 3 bank slots until
      // after the first LVGL frame paints so background NAM/IR loading does
      // not contend with UI startup for CPU and SD I/O.
      if (!args.enableUi) {
        startInitialBankPrewarm();
      }
#endif
      DeviceRecoveryController deviceRecovery;
      managerPreview = std::make_unique<ardor::PreviewSession>(args.dataRoot, loadOptions, runtimeDir);

      ardor::ControlState controls{args.slot, startupVolume};
      ardor::FootswitchGesture footswitchGesture;
      bool sceneLayerActive = activePreset.sceneSet
        && activePreset.sceneSet->openIn == ardor::PresetSceneOpenMode::Scenes;
      bool sceneLayerChordEnabled = true;
      footswitchGesture.configureScenes(
        activePreset.sceneSet.has_value(), sceneLayerActive, sceneLayerChordEnabled);
      std::uint64_t nextSceneRequestId = 1;
      std::uint64_t pendingSceneRequestId = 0;
      std::uint64_t pendingSceneGeneration = 0;
      std::uint64_t pendingSceneIdentity = 0;
      bool sceneAltered = false;
      bool scenePedalOverride = false;
      bool sceneMidiOverride = false;
      const auto synchronizeFootswitchScenes = [&](bool useOpenPreference) {
        const bool available = activePreset.sceneSet.has_value();
        if (!available) sceneLayerActive = false;
        else if (useOpenPreference) {
          sceneLayerActive = activePreset.sceneSet->openIn == ardor::PresetSceneOpenMode::Scenes;
        }
        footswitchGesture.configureScenes(
          available, sceneLayerActive, sceneLayerChordEnabled);
      };
      ardor::LooperController looperController;
      ardor::ActivePresetSelection activeSelection{args.bank, args.slot};
      bool runtimePresetAvailable = initialPresetLoaded;
      const auto currentSession = [&] {
        return ardor::SessionState{activeSelection.bank, activeSelection.slot, controls.masterVolume,
                                   safeStart && !runtimePresetAvailable};
      };
      ardor::RuntimeSceneRecall networkRecall;
      std::vector<ardor::RuntimeSceneRecall> recentSceneRecalls;
      std::uint64_t recallResultGeneration = 0;
      const auto rememberRecall = [&](ardor::RuntimeSceneRecall result) {
        if (result.requestId.empty()) return;
        const auto found = std::find_if(recentSceneRecalls.begin(), recentSceneRecalls.end(),
          [&](const auto& previous) { return previous.requestId == result.requestId; });
        if (found != recentSceneRecalls.end()) *found = std::move(result);
        else recentSceneRecalls.push_back(std::move(result));
        if (recentSceneRecalls.size() > 128) recentSceneRecalls.erase(recentSceneRecalls.begin());
      };
      {
        std::string stateError;
        const auto sceneIndex = static_cast<std::size_t>(
          liveEngine->sceneTransitionTelemetry().currentSceneIndex);
        const std::string sceneId = activePreset.sceneSet && sceneIndex < 4
          ? activePreset.sceneSet->scenes[sceneIndex].id : std::string{};
        const bool published = initialPresetLoaded
          ? ardor::writeRuntimeActivePresetAt(runtimeDir, activeSelection.bank,
                                              activeSelection.slot, activePreset.name,
                                              stateError, liveEngine->scenePresetGeneration(),
                                              sceneId, sceneId.empty() ? -1 : static_cast<int>(sceneIndex),
                                              activePresetRevision)
          : ardor::clearRuntimeActivePresetAt(runtimeDir, stateError);
        if (!published && !stateError.empty()) {
          std::cerr << "Warning: could not publish active preset state: " << stateError << "\n";
        }
      }
      constexpr std::size_t looperMemoryBudget = 128ULL * 1024ULL * 1024ULL;
      ardor::LooperStore looperStore(args.dataRoot);
      std::future<LooperSaveCompletion> looperSaveFuture;
      std::string activeLoopId;
      std::string activeLoopName;
      ardor::LooperSourcePreset activeLoopSource{
        activeSelection.bank, activeSelection.slot, activePreset.name,
      };
      std::optional<ardor::Preset> loopReturnPreset;
      std::string loopReturnRevision;
      std::string loopReturnSceneId;
      std::optional<std::string> requestedLoopLoadId;
      uint64_t pendingNewCleanSequence = 0;
      bool pendingLoadedClean = false;
      bool restorePresetAfterLoopClose = false;
      bool looperIoBusy = false;
      ardor::TunerAnalyzer tuner(static_cast<float>(args.sampleRate));
      bool tunerMode = false;
      int requestedTunerMode = -1;
      uint64_t lastTunerRevision = 0;
      std::array<float, 2048> tunerInput{};
      int deferredTunerBank = -1;
      int deferredTunerSlot = -1;
      std::string deferredTunerApplyId;
      std::string deferredTunerSceneId;
      std::string deferredTunerRevision;
      liveEngine->setMasterVolume(static_cast<float>(controls.masterVolume) / 100.0f);
      bool presetMidiMappingsChanged = false;

#if defined(ARDOR_HAS_UI)
      std::unique_ptr<ardor::LvglUi> ui;
      std::uint64_t sceneSnapshotSerial = 0;
      std::vector<float> sceneSnapshotValues;
      std::unique_ptr<ardor::CloudClaimOverlay> claimOverlay;
      ardor::UiState uiState;
      ardor::GlobalSettingsStore globalSettings(args.dataRoot);
      if (args.enableUi) {
        lv_init();
#if defined(ARDOR_UI_BACKEND_FBDEV)
        {
          lv_display_t* disp = lv_linux_fbdev_create();
          lv_linux_fbdev_set_file(disp, "/dev/fb0");
          // Panel is 720x1280 portrait; present the UI as 1280x720 landscape.
          // The display is mounted upside down, so use the opposite landscape
          // rotation from the usual 90° orientation.
          lv_display_set_rotation(disp, LV_DISPLAY_ROTATION_270);

          // Touch: Goodix reports raw coords matching the panel's PHYSICAL
          // portrait orientation (x:0..719, y:0..1279). LVGL itself rotates the
          // pointer to the logical landscape frame (lv_display_rotate_point,
          // driven by the display rotation set above), so evdev must emit
          // *unrotated physical* coords — do NOT swap or pre-rotate here, or the
          // rotation is applied twice. Raw already equals physical 1:1, verified
          // by capturing swipes: horizontal motion drives raw Y, vertical drives
          // raw X, both straight through. This remains true at 270°: LVGL
          // applies the inverse transform for the selected display rotation.
          // Calibration just pins the ranges.
          // Set ARDOR_TOUCH_DEBUG=1 to overlay the live coordinate for tuning.
          const std::string touchDev = findTouchDevice();
          if (!touchDev.empty()) {
            lv_indev_t* touch = lv_evdev_create(LV_INDEV_TYPE_POINTER, touchDev.c_str());
            lv_indev_set_display(touch, disp);
            lv_evdev_set_swap_axes(touch, false);
            lv_evdev_set_calibration(touch, /*min_x*/ 0, /*min_y*/ 0,
                                            /*max_x*/ 719, /*max_y*/ 1279);
            if (std::getenv("ARDOR_TOUCH_DEBUG") != nullptr) {
              installTouchDebug(touch);
            }
          } else {
            std::cerr << "Warning: no touchscreen (Goodix) found under /dev/input\n";
          }
        }
#else
        lv_sdl_window_create(800, 480);
        lv_sdl_mouse_create();
        lv_sdl_mousewheel_create();
        lv_sdl_keyboard_create();
#endif
        recordBootTiming("pedal-lvgl-init", bootStart);
        uiState = ardor::makeDemoUiState();
        uiState.settings = globalSettings.load();
        // The command line is the source of truth for the running engine. The
        // persisted value will match it under the appliance supervisor, while
        // this assignment keeps manually launched builds honest as well.
        uiState.settings.audioBlockSize = args.blockSize;
        args.midiChannel = uiState.settings.midiChannel;
        args.midiTunerCc = uiState.settings.midiTunerCc;
        sceneLayerChordEnabled = uiState.settings.sceneLayerChordEnabled;
        synchronizeFootswitchScenes(false);
        args.expressionMinimumRaw = uiState.settings.expressionMinimumRaw;
        args.expressionMaximumRaw = uiState.settings.expressionMaximumRaw;
        args.expressionSmoothing = uiState.settings.expressionSmoothing;
        args.expressionDeadband = uiState.settings.expressionDeadband;
        ardor::loadAssetsFromDataRoot(uiState, args.dataRoot);
        recordBootTiming("pedal-assets-loaded", bootStart);
        ardor::loadBankFromStore(uiState, store, args.bank);
        recordBootTiming("pedal-bank-loaded", bootStart);
        // The engine was loaded immediately above. Reflect that state in the
        // UI without queuing the same preset for another audio-engine swap.
        ardor::synchronizePresetSelection(uiState, static_cast<std::size_t>(args.slot));
        if (initialPresetLoaded) {
          ardor::replaceActivePreset(uiState, activePreset);
          uiState.bank.presets[uiState.activePreset].storedRevision = activePresetRevision;
        }
        if (initialPresetFallback) {
          ardor::setUiStatus(uiState, "Requested preset unavailable; fallback preset active", true);
        } else if (safeStart) {
          ardor::setUiStatus(uiState, "Safe start after repeated crashes: dry signal only. Select another preset.", true);
        } else if (!initialPresetLoaded) {
          ardor::setUiStatus(uiState, "No valid preset active: " + initialPresetError, true);
        }
        ui = std::make_unique<ardor::LvglUi>(ardor::UiActions{
          [&](std::size_t index) {
            if (ardor::requestPresetNavigation(uiState, {uiState.activeBank, index})) {
              requestedBank.store(uiState.activeBank, std::memory_order_relaxed);
              requestedSlot.store(static_cast<int>(index), std::memory_order_relaxed);
            }
          },
          [&]() {
            interruptManagerPreview("The preset was saved from the pedal");
            std::string saveError;
            if (!ardor::previewIsSynchronized(uiState)) {
              ardor::setUiStatus(uiState, "Effect chain is still applying", true);
              return;
            }
            if (!ardor::saveActivePresetToStore(uiState, store, uiState.activeBank, saveError)) {
              std::cerr << saveError << "\n";
              ardor::setUiStatus(uiState, "Save failed: " + saveError, true);
            } else {
              activePresetRevision = uiState.bank.presets[uiState.activePreset].storedRevision;
              ardor::setUiStatus(uiState, "Preset saved");
            }
          },
          [&](const std::string& blockId, std::size_t bandIndex, const ardor::EqBandParams& params) {
            interruptManagerPreview("A pedal control changed");
            managerControlAltered = true;
            if (!liveEngine->setParametricEqBand(blockId, bandIndex, params)) {
              std::cerr << "Unable to update EQ band for block " << blockId << "\n";
              return false;
            }
            return true;
          },
          [&](const std::string& blockId, const std::string& key, float normalized) {
            interruptManagerPreview("A pedal control changed");
            managerControlAltered = true;
            if (!liveEngine->setDaisyParameter(blockId, key, normalized)) {
              std::cerr << "Unable to update Daisy parameter " << blockId << ":" << key << "\n";
              return false;
            }
            return true;
          },
          [&](const std::string& blockId, const std::string& key, float value) {
            interruptManagerPreview("A pedal control changed");
            managerControlAltered = true;
            if (!liveEngine->setCompressorParameter(blockId, key, value)) {
              std::cerr << "Unable to update compressor parameter " << blockId << ":" << key << "\n";
              return false;
            }
            return true;
          },
          [&](const std::string& blockId, const std::string& key, float value) {
            interruptManagerPreview("A pedal control changed");
            managerControlAltered = true;
            if (!liveEngine->setNoiseGateParameter(blockId, key, value)) {
              std::cerr << "Unable to update noise gate parameter " << blockId << ":" << key << "\n";
              return false;
            }
            return true;
          },
          [&](const std::string& blockId, const std::string& key, float value) {
            interruptManagerPreview("A pedal control changed");
            managerControlAltered = true;
            if (!liveEngine->setWahParameter(blockId, key, value)) {
              std::cerr << "Unable to update wah parameter " << blockId << ":" << key << "\n";
              return false;
            }
            return true;
          },
          [&](const std::string& blockId, const std::string& key, float value) {
            interruptManagerPreview("A pedal control changed");
            managerControlAltered = true;
            // Block identifiers are unique, so the first setter that recognises
            // this one is the right owner. Distortion must stay on this live
            // path: promoting the first touch to a structural preview blocks
            // the rest of a slider drag while that preview is pending.
            if ((key.starts_with("model:") && liveEngine->setNamParameter(blockId, key.substr(6), value))
                || liveEngine->setNamBlockParameter(blockId, key, value)
                || liveEngine->setConsoleEqParameter(blockId, key, value)
                || liveEngine->setTransientShaperParameter(blockId, key, value)
                || liveEngine->setDistortionParameter(blockId, key, value)
                || liveEngine->setStereoWidenerParameter(blockId, key, value)
                || liveEngine->setIrReverbParameter(blockId, key, value)
                || liveEngine->setCabParameter(blockId, key, value)) {
              return true;
            }
            std::cerr << "Unable to update parameter " << blockId << ":" << key << "\n";
            return false;
          },
          [&](float inputGainDb, float outputGainDb) {
            interruptManagerPreview("A pedal control changed");
            managerControlAltered = true;
            liveEngine->setInputGain(ardor::dbToGain(inputGainDb));
            liveEngine->setOutputGain(ardor::dbToGain(outputGainDb));
          },
          [&](float levelDb, float mix) {
            interruptManagerPreview("A pedal control changed");
            managerControlAltered = true;
            liveEngine->setCabLevel(ardor::dbToGain(levelDb));
            liveEngine->setCabMix(mix);
          },
          [&](int delta) {
            const int pending = requestedBank.load(std::memory_order_relaxed);
            const int current = pending >= 0 ? pending : uiState.activeBank;
            const int target = std::clamp(current + delta, 0, 99);
            if (target != current
                && ardor::requestPresetNavigation(uiState,
                                                   {target, uiState.activePreset})) {
              requestedBank.store(target, std::memory_order_relaxed);
              requestedSlot.store(static_cast<int>(uiState.activePreset), std::memory_order_relaxed);
            }
          },
          [&](ardor::UiNavigationDecision decision) {
            if (decision == ardor::UiNavigationDecision::Cancel) {
              ardor::confirmNavigation(uiState, decision);
              return;
            }
            if (decision == ardor::UiNavigationDecision::Save) {
              std::string saveError;
              if (!ardor::saveActivePresetToStore(uiState, store, uiState.activeBank, saveError)) {
                ardor::setUiStatus(uiState, "Save failed: " + saveError, true);
                return;
              }
              activePresetRevision = uiState.bank.presets[uiState.activePreset].storedRevision;
            }
            const auto target = ardor::confirmNavigation(uiState, decision);
            if (!target.has_value()) return;
            requestedBank.store(target->bank, std::memory_order_relaxed);
            requestedSlot.store(static_cast<int>(target->preset), std::memory_order_relaxed);
          },
          [&](bool enabled) {
            requestedTunerMode = enabled ? 1 : 0;
          },
          [&](ardor::PaletteId palette, std::string& error) {
            return globalSettings.savePalette(palette, error);
          },
          [&](std::uint32_t blockSize, std::string& error) {
            if (!globalSettings.saveAudioBlockSize(blockSize, error)) return false;
            std::thread([] {
              std::this_thread::sleep_for(std::chrono::milliseconds(750));
              audioRestartRequested.store(true, std::memory_order_relaxed);
            }).detach();
            return true;
          },
          [&](const std::string& ssid, const std::string& password,
              const std::string& country, std::string& error) {
            if (!globalSettings.saveWifi(ssid, password, country, error)) return false;
#if defined(__linux__)
            if (std::filesystem::exists("/etc/init.d/S42wifi")) {
              std::thread([] {
                std::this_thread::sleep_for(std::chrono::milliseconds(750));
                std::system("/etc/init.d/S42wifi restart >/dev/null 2>&1");
              }).detach();
            }
#endif
            return true;
          },
          [&](const std::optional<ardor::PresetExpression>& assignment) {
            activePreset.expression = assignment;
          },
          [&](const std::vector<ardor::PresetMidiBinding>& bindings) {
            activePreset.midiBindings = bindings;
            presetMidiMappingsChanged = true;
          },
          [&](const ardor::DeviceSettings& settings, std::string& error) {
            return globalSettings.saveControlInputs(settings, error);
          },
          [&](const std::string& blockId, bool enabled) {
            interruptManagerPreview("A pedal control changed");
            managerControlAltered = true;
            if (!liveEngine->setBlockEnabled(blockId, enabled)) return false;
            if (auto* block = findPresetBlock(activePreset, blockId)) {
              block->enabled = enabled;
            }
            return true;
          },
          [&](const std::string& blockId, ardor::EqPassFilterKind kind,
              const ardor::EqPassFilterParams& params) {
            interruptManagerPreview("A pedal control changed");
            managerControlAltered = true;
            if (!liveEngine->setParametricEqPassFilter(blockId, kind, params)) {
              std::cerr << "Unable to update EQ pass filter for block " << blockId << "\n";
              return false;
            }
            return true;
          },
          [&]() {
            if (looperController.sessionLocked()) {
              ardor::enterLooperMode(uiState);
              return;
            }
            if (replacing || draftToken || !ardor::previewIsSynchronized(uiState) || uiState.dirty) {
              ardor::setUiStatus(uiState, "Save preset changes before opening Looper", true);
              return;
            }
            std::string error;
            if (!liveEngine->prepareLooper(looperMemoryBudget, error)) {
              ardor::setUiStatus(uiState, "Looper unavailable: " + error, true);
              return;
            }
            const auto action = looperController.openSession();
            if (!action || !liveEngine->tryEnqueueLooperCommand(action->command)) {
              if (action) looperController.submissionFailed(*action);
              ardor::setUiStatus(uiState, "Looper command queue is busy", true);
              return;
            }
            footswitchGesture.reset();
            activeLoopSource = {
              activeSelection.bank, activeSelection.slot, activePreset.name,
            };
            ardor::enterLooperMode(
              uiState, activePreset.name, looperMemoryBudget);
          },
          [&]() {
            const auto session = looperController.telemetry().sessionState;
            if (session != ardor::LooperSessionState::Paused
                && session != ardor::LooperSessionState::EmptyPaused) {
              ardor::setUiStatus(uiState, "Stop all tracks before exiting Looper", true);
              return;
            }
            ardor::enterPresetMode(uiState);
          },
          [&](std::size_t track) {
            looperController.selectTrack(track);
            ardor::updateLooperUi(uiState, looperController.telemetry(),
                                  looperController.selectedTrack());
          },
          [&](ardor::LooperCommandType type, std::size_t track, float value) {
            if (looperIoBusy) {
              ardor::setUiStatus(uiState, "Wait for loop save to finish", true);
              return;
            }
            const auto action = looperController.requestCommand(type, track, value);
            if (!action || !liveEngine->tryEnqueueLooperCommand(action->command)) {
              if (action) looperController.submissionFailed(*action);
              ardor::setUiStatus(uiState, "Looper command queue is busy", true);
            } else if (uiState.statusIsError) {
              ardor::setUiStatus(uiState, {});
            }
          },
          [&]() {
            if (looperIoBusy) {
              ardor::setUiStatus(uiState, "Wait for loop save to finish", true);
              return;
            }
            const auto action = looperController.closeSession();
            if (!action || !liveEngine->tryEnqueueLooperCommand(action->command)) {
              if (action) looperController.submissionFailed(*action);
              ardor::setUiStatus(uiState, "Stop all tracks before closing Looper", true);
              return;
            }
            restorePresetAfterLoopClose = loopReturnPreset.has_value();
            ardor::enterPresetMode(uiState);
          },
          [&]() {
            if (looperIoBusy) {
              ardor::setUiStatus(uiState, "Wait for loop save to finish", true);
              return;
            }
            const auto session = looperController.telemetry().sessionState;
            if (session != ardor::LooperSessionState::Paused
                && session != ardor::LooperSessionState::EmptyPaused) {
              ardor::setUiStatus(uiState, "Stop all tracks before starting a new loop", true);
              return;
            }
            if (uiState.looper.modified) {
              ardor::setUiStatus(uiState, "Save or close the modified loop before starting new", true);
              return;
            }
            const auto action = looperController.requestCommand(ardor::LooperCommandType::ResetSession);
            if (!action || !liveEngine->tryEnqueueLooperCommand(action->command)) {
              if (action) looperController.submissionFailed(*action);
              ardor::setUiStatus(uiState, "Looper command queue is busy", true);
              return;
            }
            pendingNewCleanSequence = action->command.sequence;
            activeLoopId.clear();
            activeLoopName.clear();
            ardor::setUiStatus(uiState, "New loop ready");
          },
          [&]() {
            if (looperIoBusy) {
              ardor::setUiStatus(uiState, "Loop save already in progress", true);
              return;
            }
            const auto view = liveEngine->pausedLooperSessionView();
            if (!view || view->loopFrames == 0) {
              ardor::setUiStatus(uiState, "Stop all tracks before saving a non-empty loop", true);
              return;
            }
            ardor::LooperSaveRequest request;
            request.id = activeLoopId;
            request.name = activeLoopName.empty()
              ? (activePreset.name.empty() ? "Loop" : activePreset.name + " Loop") : activeLoopName;
            request.sourcePreset = activeLoopSource;
            request.preset = activePreset;
            if (activePreset.sceneSet) {
              const auto identity = liveEngine->sceneTransitionTelemetry().destinationIdentity;
              for (const auto& scene : activePreset.sceneSet->scenes) {
                if (ardor::sceneIdentity(scene.id) == identity) request.destinationSceneId = scene.id;
              }
            }
            request.session = *view;
            try {
              looperIoBusy = true;
              ardor::setLooperIoBusy(uiState, true);
              ardor::setUiStatus(uiState, "Saving loop…");
              looperSaveFuture = std::async(
                std::launch::async, [&looperStore, request = std::move(request)]() mutable {
                  LooperSaveCompletion completion;
                  try {
                    completion.saved = looperStore.save(request, completion.id, completion.error);
                  } catch (const std::exception& exception) {
                    completion.error = exception.what();
                  }
                  return completion;
                });
            } catch (const std::exception& exception) {
              looperIoBusy = false;
              ardor::setLooperIoBusy(uiState, false);
              ardor::setUiStatus(uiState,
                                 "Could not start loop save: " + std::string{exception.what()}, true);
            }
          },
          [&]() {
            if (looperIoBusy) {
              ardor::setUiStatus(uiState, "Wait for loop save to finish", true);
              return;
            }
            const auto session = looperController.telemetry().sessionState;
            if (session != ardor::LooperSessionState::Paused
                && session != ardor::LooperSessionState::EmptyPaused) {
              ardor::setUiStatus(uiState, "Stop all tracks before loading a loop", true);
              return;
            }
            if (uiState.looper.modified) {
              ardor::setUiStatus(uiState, "Save or close the modified loop before loading", true);
              return;
            }
            try {
              const auto entries = looperStore.list(
                looperMemoryBudget / ardor::RealtimeLooper::kBytesPerMasterFrame,
                [&](const ardor::Preset& preset, std::string& error) {
                  return ardor::preflightPreset(preset, args.dataRoot, loadOptions, error);
                });
              std::vector<ardor::UiLooperState::LibraryEntry> rows;
              rows.reserve(entries.size());
              for (const auto& entry : entries) {
                rows.push_back({entry.id, entry.name, entry.sourcePresetName, entry.savedAt,
                                entry.loopFrames, entry.populatedTracks, entry.available,
                                entry.unavailableReason});
              }
              ardor::openLooperLibrary(uiState, std::move(rows));
              ardor::setUiStatus(uiState, {});
            } catch (const std::exception& exception) {
              ardor::setUiStatus(uiState,
                                 "Could not open loop library: " + std::string{exception.what()}, true);
            }
          },
          [&](const std::string& id) {
            if (looperIoBusy || uiState.looper.modified) {
              ardor::setUiStatus(uiState,
                                 looperIoBusy ? "Wait for loop save to finish"
                                              : "Save or close the modified loop before loading",
                                 true);
              return;
            }
            requestedLoopLoadId = id;
            ardor::setUiStatus(uiState, "Loading saved loop…");
          },
          [&](const std::string& id) {
            std::string deleteError;
            if (!looperStore.remove(id, deleteError)) {
              ardor::setUiStatus(uiState, "Loop delete failed: " + deleteError, true);
              return;
            }
            if (id == activeLoopId) {
              activeLoopId.clear();
              activeLoopName.clear();
              ardor::markLooperUnsaved(uiState);
            }
            const auto entries = looperStore.list(
              looperMemoryBudget / ardor::RealtimeLooper::kBytesPerMasterFrame,
              [&](const ardor::Preset& preset, std::string& error) {
                return ardor::preflightPreset(preset, args.dataRoot, loadOptions, error);
              });
            std::vector<ardor::UiLooperState::LibraryEntry> rows;
            rows.reserve(entries.size());
            for (const auto& entry : entries) {
              rows.push_back({entry.id, entry.name, entry.sourcePresetName, entry.savedAt,
                              entry.loopFrames, entry.populatedTracks, entry.available,
                              entry.unavailableReason});
            }
            ardor::openLooperLibrary(uiState, std::move(rows));
            ardor::setUiStatus(uiState, "Saved loop deleted");
          },
          [&](ardor::DeviceUpdateStatus& status, std::string& error) {
            return managerUpdateRequest("GET", "/api/system/update/status", "", status, error);
          },
          [&](ardor::DeviceUpdateStatus& status, std::string& error) {
            return managerUpdateRequest("POST", "/api/system/update/check", "{}", status, error);
          },
          [&](const std::string& version, ardor::DeviceUpdateStatus& status,
              std::string& error) {
            return managerUpdateRequest("POST", "/api/system/update/install",
              nlohmann::json{{"version", version}}.dump(), status, error);
          },
          [](bool enabled, ardor::DeviceUpdateStatus& status, std::string& error) {
            return managerUpdateRequest("PUT", "/api/system/update/beta",
              nlohmann::json{{"enabled", enabled}}.dump(), status, error);
          },
          [](ardor::DeviceUpdateStatus& status, std::string& error) {
            return managerUpdateRequest("POST", "/api/system/reboot", "{}", status, error);
          },
        });
        ui->setWifiActions(
          [](ardor::DeviceWifiStatus& status, std::string& error) {
            return ardor::managerWifiStatusRequest("GET", "/api/settings/wifi", "", status, error);
          },
          [](std::vector<ardor::WifiScannedNetwork>& networks, std::string& error) {
            return ardor::managerWifiScanRequest(networks, error);
          },
          [](ardor::DeviceWifiStatus& status, std::string& error) {
            return ardor::managerWifiStatusRequest("POST", "/api/settings/wifi/reconnect", "{}", status, error);
          },
          [](ardor::DeviceWifiStatus& status, std::string& error) {
            return ardor::managerWifiStatusRequest("DELETE", "/api/settings/wifi", "", status, error);
          });
        if (sceneLayerActive && activePreset.sceneSet) ardor::enterScenesMode(uiState);
        ui->build(lv_screen_active(), uiState);
        recordBootTiming("pedal-ui-built", bootStart);
        claimOverlay = std::make_unique<ardor::CloudClaimOverlay>(args.dataRoot);
      }
      bool bootFirstFrameLogged = false;
#endif

      ardor::RuntimeState runtime;
      uint64_t previousCallbacks = 0;
      uint64_t previousOverBudget = 0;
      double previousTotalProcessingMs = 0.0;
      ardor::EventCounters loggedEvents;
      ardor::FaultMonitor faultMonitor;
      // The number of the engine that waits for a reload after a fault, or 0.
      std::uint64_t engineToReload = 0;
      ardor::CounterDelta wdwMissedBlocks;
      const ardor::PedalEngine* previousRecoveryEngine = nullptr;
      ardor::pog3::RecoverySnapshot previousPogRecovery;
#if defined(__linux__)
      std::vector<ardor::LinuxInputDevice> inputDevices;
      const auto controlDevicePaths = args.controlDevices.empty()
        ? ardor::discoverPedalControlDevices() : args.controlDevices;
#if defined(ARDOR_HAS_UI) && defined(ARDOR_UI_BACKEND_FBDEV)
      if (args.enableUi && controlDevicePaths.empty()) {
        ardor::setUiStatus(uiState, "Footswitch input unavailable", true);
      }
#endif
      inputDevices.resize(controlDevicePaths.size());
      for (std::size_t i = 0; i < controlDevicePaths.size(); ++i) {
        std::string error;
        if (!inputDevices[i].open(controlDevicePaths[i], error)) {
          std::cerr << "Failed to open control device " << controlDevicePaths[i] << ": " << error << "\n";
          startupGuard.clear();
          return 1;
        }
        std::cerr << "Control input active on " << controlDevicePaths[i] << "\n";
      }

      ardor::LinuxMidiInput midiInput;
      ardor::MidiControlMapper midiMapper{{
        args.midiChannel, static_cast<std::uint8_t>(args.midiTunerCc),
      }};
      ardor::PresetMidiMapper presetMidiMapper;
      ardor::SceneMidiMapper sceneMidiMapper;
      ardor::ControllerPickup expressionPickup;
      const auto armControllerPickupForScene = [&](const ardor::PresetScene& scene) {
        presetMidiMapper.rearmSceneOwned(scene);
        if (!activePreset.expression) return;
        const auto& assignment = *activePreset.expression;
        const auto target = sceneParameterValue(
          scene, assignment.blockId, assignment.parameter);
        if (!target) return;
        const float span = assignment.maximum - assignment.minimum;
        const bool crossingPossible = std::fabs(span) > 1.0e-9f;
        float targetPosition = crossingPossible
          ? (*target - assignment.minimum) / span : 0.0f;
        if (assignment.inverted) targetPosition = 1.0f - targetPosition;
        expressionPickup.arm(targetPosition, 0.02f, 0.02f, crossingPossible);
      };
      const auto loadPresetMidiMappings = [&] {
        presetMidiMapper.load(activePreset.midiBindings);
        sceneMidiMapper.load(activePreset.sceneMidiBindings, activePreset.sceneSet);
        for (const auto& value : presetMidiMapper.reset()) {
          if (sceneTargetIndex(
                activePreset, value.action.blockId, value.action.parameter,
                value.action.target == ardor::PresetMidiTargetType::BlockEnabled
                  ? ardor::PresetSceneTargetType::BlockEnabled
                  : ardor::PresetSceneTargetType::Parameter)) continue;
          if (!applyPresetMidiValue(*liveEngine, activePreset, value)) {
            std::cerr << "MIDI scene target is not live-controllable: "
                      << value.action.blockId << ":" << value.action.parameter << "\n";
          } else {
            rememberManagerMidi(value);
          }
        }
        expressionPickup.reset();
        if (activePreset.sceneSet) {
          const auto sceneIndex = std::min<std::size_t>(
            liveEngine->sceneTransitionTelemetry().destinationSceneIndex, 3);
          armControllerPickupForScene(activePreset.sceneSet->scenes[sceneIndex]);
        }
      };
      loadPresetMidiMappings();
      bool midiEnabled = false;
      if (!args.midiDevice.empty()) {
        std::string error;
        midiEnabled = midiInput.open(args.midiDevice, error);
        if (!midiEnabled) {
          std::cerr << "Warning: MIDI input " << args.midiDevice
                    << " unavailable: " << error << "\n";
        } else {
          std::cerr << "MIDI input active on " << args.midiDevice << "\n";
        }
      }

      ardor::LinuxExpressionInput expressionInput;
      ardor::ExpressionFilter expressionFilter{{
        args.expressionMinimumRaw,
        args.expressionMaximumRaw,
        args.expressionSmoothing,
        args.expressionDeadband,
      }};
      bool expressionEnabled = false;
      if (!args.expressionDevice.empty()) {
        auto device = args.expressionDevice;
        if (device == "auto") {
          device = ardor::LinuxExpressionInput::findIioDevice();
        }
        if (device.empty()) {
          std::cerr << "Warning: ADS1115 expression input was not found\n";
        } else {
          std::string error;
          expressionEnabled = expressionInput.open(device, error);
          if (!expressionEnabled) {
            std::cerr << "Warning: expression input " << device
                      << " unavailable: " << error << "\n";
          } else {
            std::cerr << "Expression input active on " << device << "\n";
          }
        }
      }
      auto nextExpressionPoll = std::chrono::steady_clock::now();
      bool expressionTargetWarningPrinted = false;
#if defined(ARDOR_HAS_UI)
      if (args.enableUi && ui) {
        ardor::updateControlInputTelemetry(uiState, {
          !args.midiDevice.empty(), midiEnabled, expressionEnabled, false, 0.0f, false, 0,
        });
      }
#endif
#else
      if (!args.controlDevices.empty() || !args.midiDevice.empty()
          || !args.expressionDevice.empty()) {
        std::cerr << "Physical control, MIDI, and expression devices are only supported on Linux\n";
        return 1;
      }
#endif
      auto nextRuntimeCommandPoll = std::chrono::steady_clock::now();
#if defined(__linux__)
      ardor::RuntimeCommandWatcher runtimeCommandWatcher(runtimeDir);
#endif
      std::string requestedApplyId;
      std::string requestedApplySceneId;
      std::string requestedApplyRevision;
      int requestedApplyBank = -1;
      int requestedApplySlot = -1;
      const auto publishApplyResult = [&](const std::string& id, const std::string& state,
                                           int bank, int slot, const std::string& message) {
        if (id.empty()) return;
        std::string stateError;
        if (!ardor::writeRuntimeApplyResultAt(runtimeDir, id, state, bank, slot,
                                              message, stateError)) {
          std::cerr << "Warning: could not publish apply result " << id << ": "
                    << stateError << "\n";
        }
      };
      const auto publishSupersededRequests = [&](const std::vector<ardor::AsyncPresetRequest>& superseded) {
        for (const auto& item : superseded) {
          publishApplyResult(item.applyId, "superseded", item.selection.bank,
                             item.selection.slot, "a newer apply request replaced it");
        }
      };
      auto nextTelemetry = nextRuntimeCommandPoll;
      // Faster than nextTelemetry's 1 s tier: a gain-reduction meter that only
      // refreshed once a second would look frozen while someone is actually
      // watching it and dragging the threshold slider.
      auto nextGainReductionPoll = nextRuntimeCommandPoll;
      auto nextSceneTelemetryPoll = nextRuntimeCommandPoll;
#if defined(ARDOR_HAS_UI)
      std::uint64_t publishedSceneDraft = 0;
      const auto syncSceneDraft = [&]() {
        if (!args.enableUi || !ui || publishedSceneDraft == uiState.sceneDraftRevision
            || !ardor::previewIsSynchronized(uiState)) return;
        interruptManagerPreview("The pedal scene draft changed");
        publishedSceneDraft = uiState.sceneDraftRevision;
        const auto& draft = uiState.bank.presets[uiState.activePreset];
        if (!draft.sceneSet || !activePreset.sceneSet) return;
        auto authored = activePreset;
        authored.sceneSet = draft.sceneSet;
        std::string error;
        if (ardor::publishPresetSceneBank(*liveEngine, authored, loadOptions, error)) {
#if defined(__linux__)
          bool slotsChanged = false;
          for (std::size_t index = 0; index < authored.sceneSet->scenes.size(); ++index)
            slotsChanged |= authored.sceneSet->scenes[index].id != activePreset.sceneSet->scenes[index].id;
          if (slotsChanged) sceneMidiMapper.load(activePreset.sceneMidiBindings, authored.sceneSet);
          const auto identity = liveEngine->sceneTransitionTelemetry().destinationIdentity;
          const auto byIdentity = [&](const auto& scene) { return ardor::sceneIdentity(scene.id) == identity; };
          const auto& previous = activePreset.sceneSet->scenes;
          const auto& next = authored.sceneSet->scenes;
          const auto before = std::find_if(previous.begin(), previous.end(), byIdentity);
          const auto after = std::find_if(next.begin(), next.end(), byIdentity);
          if (before != previous.end() && after != next.end() && before->targets != after->targets)
            armControllerPickupForScene(*after);
#endif
          activePreset.sceneSet = std::move(authored.sceneSet);
        } else {
          if (ardor::undoLastBlockEdit(uiState)) ardor::completeStructuralPreview(uiState);
          ardor::setUiStatus(uiState, error, true);
        }
      };
#endif
      const auto sceneIndexForIdentity = [&](std::uint64_t identity) {
        if (!activePreset.sceneSet) return -1;
        const auto& scenes = activePreset.sceneSet->scenes;
        const auto found = std::find_if(scenes.begin(), scenes.end(), [&](const auto& scene) {
          return ardor::sceneIdentity(scene.id) == identity;
        });
        return found == scenes.end() ? -1 : static_cast<int>(std::distance(scenes.begin(), found));
      };
      const auto remoteRecallBlock = [&]() -> std::string {
        if (tunerMode) return "Tuner is active.";
        if (backend.deviceStopped()) return "Audio is unavailable.";
#if defined(ARDOR_HAS_UI)
        if (args.enableUi && ui && (uiState.dirty || !ardor::previewIsSynchronized(uiState)))
          return "Resolve the unsaved pedal edits before recalling from the Manager.";
#endif
        return {};
      };
      using PublishedSceneStatus = std::tuple<int, int, std::string, std::string, std::uint64_t,
                                              int, ardor::RuntimeSceneStatus, std::string, bool>;
      std::optional<PublishedSceneStatus> lastPublishedSceneStatus;
      const auto publishSceneStatus = [&](const ardor::SceneTransitionTelemetry& telemetry) {
        if (!runtimePresetAvailable) return;
        const auto generation = liveEngine->scenePresetGeneration();
        if (recallResultGeneration != generation) {
          recentSceneRecalls.clear();
          networkRecall = {};
          recallResultGeneration = generation;
        }
        ardor::RuntimeSceneStatus status;
        status.recallBlocked = remoteRecallBlock();
        status.transitioning = telemetry.transitioning;
        status.altered = sceneAltered;
        if (telemetry.totalFrames != 0) {
          status.transitionPercent = static_cast<int>(
            std::min<std::uint64_t>(100, 100ULL * telemetry.elapsedFrames / telemetry.totalFrames));
        }
        status.recalls = recentSceneRecalls;
        const auto current = sceneIndexForIdentity(telemetry.currentIdentity);
        const auto destination = sceneIndexForIdentity(telemetry.destinationIdentity);
        std::string sceneId;
        if (activePreset.sceneSet) {
          const auto& scenes = activePreset.sceneSet->scenes;
          for (const auto& scene : scenes) status.sceneIds.push_back(scene.id);
          if (current >= 0) sceneId = scenes[current].id;
          if (destination >= 0) status.destinationSceneId = scenes[destination].id;
        }
        const auto revision = status.recallBlocked.empty() ? activePresetRevision : std::string{};
        PublishedSceneStatus published{activeSelection.bank, activeSelection.slot, activePreset.name,
                                       revision, generation, current, status, managerPreview->activationId(), managerPreview->active()};
        if (published == lastPublishedSceneStatus) return;
        std::string error;
        if (ardor::writeRuntimeActivePresetAt(runtimeDir, activeSelection.bank, activeSelection.slot,
              activePreset.name, error, generation, sceneId, current, revision, &status,
              managerPreview->activationId(), managerPreview->available(), managerPreview->active())) {
          lastPublishedSceneStatus = std::move(published);
        } else {
          std::cerr << "Warning: could not publish live scene state: " << error << "\n";
        }
      };
      const auto settleCompletedSceneRecall = [&](const ardor::SceneTransitionTelemetry& telemetry) {
        if (pendingSceneGeneration != liveEngine->scenePresetGeneration()) {
          pendingSceneRequestId = 0;
          return;
        }
        if (pendingSceneRequestId == 0 || telemetry.lastAppliedRequestId != pendingSceneRequestId
            || telemetry.transitioning) return;
        networkRecall.state = "applied";
        rememberRecall(std::exchange(networkRecall, {}));
        pendingSceneRequestId = 0;
      };
      const auto requestSceneSelection = [&](int index, std::string remoteRequestId = {}) {
        interruptManagerPreview("The audible scene changed");
#if defined(ARDOR_HAS_UI)
        syncSceneDraft();
#endif
        if (tunerMode || !activePreset.sceneSet || index < 0 || index >= 4) return false;
        const auto& scene = activePreset.sceneSet->scenes[static_cast<std::size_t>(index)];
        const auto identity = ardor::sceneIdentity(scene.id);
        const auto telemetryBeforeRecall = liveEngine->sceneTransitionTelemetry();
        const bool samePending = pendingSceneRequestId > telemetryBeforeRecall.lastAppliedRequestId
          && pendingSceneIdentity == identity && pendingSceneGeneration == liveEngine->scenePresetGeneration();
        const bool sameDestination = telemetryBeforeRecall.destinationIdentity == identity;
        const bool preservesSound = samePending
          || (sameDestination && (telemetryBeforeRecall.transitioning || !sceneAltered));
        const auto durationFrames = static_cast<std::uint32_t>(std::llround(
          static_cast<double>(scene.enterTimeMs) * args.sampleRate / 1000.0));
        const auto requestId = nextSceneRequestId++;
        const ardor::SceneTransitionRequest request{
          liveEngine->scenePresetGeneration(), requestId, durationFrames,
          static_cast<std::uint8_t>(index),
        };
        if (!liveEngine->tryRequestScene(request)) {
#if defined(ARDOR_HAS_UI)
          if (args.enableUi && ui) {
            auto telemetry = uiState.scenes;
            telemetry.pending = false;
            telemetry.rejection = "SCENE RECALL REJECTED";
            ardor::updateSceneTelemetry(uiState, std::move(telemetry));
          }
#endif
          return false;
        }
        // The previous recall can finish between status polls. Preserve its
        // result before recording this request as the new destination.
        settleCompletedSceneRecall(telemetryBeforeRecall);
        if (!networkRecall.requestId.empty()) {
          networkRecall.state = "superseded";
          networkRecall.message = "A newer scene recall replaced this request.";
          rememberRecall(std::move(networkRecall));
        }
        networkRecall = {std::move(remoteRequestId), scene.id, "queued", {}};
        rememberRecall(networkRecall);
        pendingSceneRequestId = requestId;
        pendingSceneGeneration = request.presetGeneration;
        pendingSceneIdentity = identity;
        if (!preservesSound) {
          managerPerformanceTargets.clear();
          sceneAltered = false;
          scenePedalOverride = false;
          sceneMidiOverride = false;
        }
#if defined(ARDOR_HAS_UI)
        if (args.enableUi && ui) {
          auto telemetry = uiState.scenes;
          telemetry.destinationScene = static_cast<std::size_t>(index);
          telemetry.pending = true;
          telemetry.rejection.clear();
          ardor::updateSceneTelemetry(uiState, std::move(telemetry));
        }
#endif
#if defined(__linux__)
        if (!preservesSound) armControllerPickupForScene(scene);
#endif
        return true;
      };
#if defined(ARDOR_HAS_UI)
      if (args.enableUi && ui) {
        ui->setSceneActions(
          [&](std::size_t index) {
            if (!requestSceneSelection(static_cast<int>(index))) {
              ardor::setUiStatus(uiState, "Scene recall was rejected", true);
            }
          },
          [&](bool scenes) {
            if (scenes && !activePreset.sceneSet) return;
            sceneLayerActive = scenes;
            synchronizeFootswitchScenes(false);
            if (scenes) ardor::enterScenesMode(uiState);
            else ardor::enterPresetMode(uiState);
          });
        ui->setSceneTargetAction([&](std::size_t, float) {
          interruptManagerPreview("A pedal scene control changed");
          managerControlAltered = true;
          return liveEngine->scenesPrepared();
        });
        ui->setSceneCaptureAction([&]() {
          liveEngine->requestSceneValueSnapshot();
        });
      }
#endif
      const auto applyFootswitchAction = [&](const ardor::FootswitchAction& action) {
#if defined(ARDOR_HAS_UI)
        if (args.enableUi && ui && !ardor::previewIsSynchronized(uiState)) {
          // The physical master-volume path remains independent below, but a
          // local chain transaction must not be superseded by a footswitch
          // preset/bank change or tuner entry.
          return;
        }
#endif
        if (action.type == ardor::FootswitchActionType::PreviousBank
            || action.type == ardor::FootswitchActionType::NextBank) {
          const int delta = action.type == ardor::FootswitchActionType::PreviousBank ? -1 : 1;
#if defined(ARDOR_HAS_UI)
          if (args.enableUi && ui) {
            if (ui->actions().changeBank) ui->actions().changeBank(delta);
            return;
          }
#endif
          const int pendingBank = requestedBank.load(std::memory_order_relaxed);
          const int currentBank = pendingBank >= 0 ? pendingBank : args.bank;
          const int targetBank = std::clamp(currentBank + delta, 0, 99);
          if (targetBank != currentBank) {
            requestedBank.store(targetBank, std::memory_order_relaxed);
            requestedSlot.store(controls.activeSlot, std::memory_order_relaxed);
          }
          return;
        }
        if (action.type == ardor::FootswitchActionType::ToggleSceneLayer) {
          if (!activePreset.sceneSet) return;
          sceneLayerActive = !sceneLayerActive;
          footswitchGesture.configureScenes(
            true, sceneLayerActive, sceneLayerChordEnabled);
#if defined(ARDOR_HAS_UI)
          if (args.enableUi && ui) {
            if (sceneLayerActive) ardor::enterScenesMode(uiState);
            else ardor::enterPresetMode(uiState);
            ardor::setUiStatus(uiState,
              sceneLayerActive ? "Scene footswitches active" : "Preset footswitches active");
          }
#endif
          return;
        }
        if (action.type == ardor::FootswitchActionType::ToggleTuner) {
          footswitchGesture.reset();
          tunerMode = !tunerMode;
#if defined(__linux__)
          if (!tunerMode && activePreset.sceneSet) {
            const auto sceneIndex = std::min<std::size_t>(
              liveEngine->sceneTransitionTelemetry().destinationSceneIndex, 3);
            armControllerPickupForScene(activePreset.sceneSet->scenes[sceneIndex]);
          }
#endif
          backend.setOutputMuted(tunerMode);
          backend.discardCapturedInput();
          tuner.reset();
          lastTunerRevision = 0;
#if defined(ARDOR_HAS_UI)
          if (args.enableUi && ui) {
            if (tunerMode) ardor::enterTunerMode(uiState);
            else if (looperController.sessionLocked()) ardor::enterLooperMode(uiState);
            else if (sceneLayerActive) ardor::enterScenesMode(uiState);
            else ardor::enterPresetMode(uiState);
          }
#endif
          std::cerr << (tunerMode ? "Tuner active; output muted\n" : "Tuner closed; output restored\n");
          if (!tunerMode && deferredTunerSlot >= 0) {
            requestedApplyId = std::move(deferredTunerApplyId);
            requestedApplySceneId = std::move(deferredTunerSceneId);
            requestedApplyRevision = std::move(deferredTunerRevision);
            requestedApplyBank = deferredTunerBank;
            requestedApplySlot = deferredTunerSlot;
            if (deferredTunerBank >= 0) {
              requestedBank.store(deferredTunerBank, std::memory_order_relaxed);
            }
            requestedSlot.store(deferredTunerSlot, std::memory_order_relaxed);
            deferredTunerBank = -1;
            deferredTunerSlot = -1;
            deferredTunerApplyId.clear();
            deferredTunerSceneId.clear();
            deferredTunerRevision.clear();
          }
          return;
        }
        if (tunerMode) return;
        if (action.type == ardor::FootswitchActionType::SelectScene) {
          if (!sceneLayerActive) return;
          if (!requestSceneSelection(action.index)) {
#if defined(ARDOR_HAS_UI)
            if (args.enableUi && ui) {
              ardor::setUiStatus(uiState, "Scene recall was rejected", true);
            }
#endif
          }
          return;
        }
        const int previousSlot = controls.activeSlot;
        if (ardor::applyControlEvent(
              controls, {ardor::ControlEventType::FootswitchPressed, action.index, 0})
            && controls.activeSlot != previousSlot) {
          const int pendingBank = requestedBank.load(std::memory_order_relaxed);
          const int targetBank = pendingBank >= 0 ? pendingBank : args.bank;
#if defined(ARDOR_HAS_UI)
          if (args.enableUi && ui) {
            if (ardor::requestPresetNavigation(
                  uiState, {targetBank, static_cast<std::size_t>(controls.activeSlot)})) {
              requestedBank.store(targetBank, std::memory_order_relaxed);
              requestedSlot.store(controls.activeSlot, std::memory_order_relaxed);
            } else {
              // A dirty draft opened the confirmation prompt (or navigation
              // was otherwise unavailable). Keep the hardware selection in
              // sync with the still-audible preset until a decision commits.
              controls.activeSlot = previousSlot;
            }
          } else {
            requestedBank.store(targetBank, std::memory_order_relaxed);
            requestedSlot.store(controls.activeSlot, std::memory_order_relaxed);
          }
#else
          requestedBank.store(targetBank, std::memory_order_relaxed);
          requestedSlot.store(controls.activeSlot, std::memory_order_relaxed);
#endif
        }
      };
      const auto applyLooperAction = [&](const ardor::LooperControllerAction& action) {
        if (looperIoBusy) {
          if (action.type == ardor::LooperControllerActionType::Command) {
            looperController.submissionFailed(action);
          } else {
            (void)looperController.leaveTuner();
          }
#if defined(ARDOR_HAS_UI)
          if (args.enableUi && ui) {
            ardor::setUiStatus(uiState, "Wait for loop save to finish", true);
          }
#endif
          return;
        }
        if (action.type == ardor::LooperControllerActionType::EnterTuner) {
          applyFootswitchAction({ardor::FootswitchActionType::ToggleTuner, 0});
          return;
        }
        if (!liveEngine->tryEnqueueLooperCommand(action.command)) {
          looperController.submissionFailed(action);
#if defined(ARDOR_HAS_UI)
          if (args.enableUi && ui) {
            ardor::setUiStatus(uiState, "Looper command queue is busy", true);
          }
#endif
          return;
        }
        if (tunerMode && action.command.type == ardor::LooperCommandType::Resume) {
          applyFootswitchAction({ardor::FootswitchActionType::ToggleTuner, 0});
        }
      };
      const auto requestPresetSelection = [&](int bank, int slot) {
        bank = std::clamp(bank, 0, 99);
        slot = std::clamp(slot, 0, 3);
        if (looperController.sessionLocked()) {
#if defined(ARDOR_HAS_UI)
          if (args.enableUi && ui) {
            ardor::setUiStatus(uiState, "Close the loop session before changing presets", true);
          }
#endif
          return;
        }
#if defined(ARDOR_HAS_UI)
        if (args.enableUi && ui) {
          if (!ardor::requestPresetNavigation(
                uiState, {bank, static_cast<std::size_t>(slot)})) {
            return;
          }
        }
#endif
        requestedBank.store(bank, std::memory_order_relaxed);
        requestedSlot.store(slot, std::memory_order_relaxed);
      };
#if defined(ARDOR_HAS_UI)
      const auto currentDraftRequest = [&] {
        auto previewPreset = ardor::activePresetToPreset(uiState);
        std::string sceneId;
        if (previewPreset.sceneSet) {
          const auto identity = liveEngine->sceneTransitionTelemetry().destinationIdentity;
          for (const auto& scene : previewPreset.sceneSet->scenes) {
            if (ardor::sceneIdentity(scene.id) == identity) sceneId = scene.id;
          }
        }
        return ardor::AsyncPresetRequest{
          activeSelection, args.dataRoot, loadOptions, {}, sceneId, {}, std::move(previewPreset),
        };
      };
#endif
      while (running && !audioRestartRequested.load(std::memory_order_relaxed)) {
#if defined(ARDOR_HAS_UI)
        if (!replacing && !draftToken && restorePresetAfterLoopClose
            && !looperController.sessionLocked() && loopReturnPreset) {
          interruptManagerPreview("The active preset is changing");
          std::vector<ardor::AsyncPresetRequest> superseded;
          draftToken = presetPreparer.submit({
            activeSelection, args.dataRoot, loadOptions, {}, loopReturnSceneId, {}, *loopReturnPreset,
          }, &superseded);
          publishSupersededRequests(superseded);
        }

        if (looperSaveFuture.valid()
            && looperSaveFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
          LooperSaveCompletion completion;
          try {
            completion = looperSaveFuture.get();
          } catch (const std::exception& exception) {
            completion.error = exception.what();
          }
          looperIoBusy = false;
          ardor::setLooperIoBusy(uiState, false);
          if (completion.saved) {
            activeLoopId = completion.id;
            if (activeLoopName.empty()) {
              activeLoopName = activePreset.name.empty() ? "Loop" : activePreset.name + " Loop";
            }
            ardor::markLooperSaved(uiState);
            ardor::setUiStatus(uiState, "Loop saved");
          } else {
            ardor::setUiStatus(uiState, "Loop save failed: " + completion.error, true);
          }
        }

        if (requestedLoopLoadId && !replacing && !draftToken) {
          std::vector<ardor::AsyncPresetRequest> superseded;
          presetPreparer.cancelPending(&superseded);
          publishSupersededRequests(superseded);
          const auto id = std::exchange(requestedLoopLoadId, std::nullopt);
          ardor::LooperLoadedSet loaded;
          std::string loopError;
          if (!looperStore.load(*id,
                                looperMemoryBudget / ardor::RealtimeLooper::kBytesPerMasterFrame,
                                loaded, loopError)) {
            ardor::setUiStatus(uiState, "Loop load failed: " + loopError, true);
          } else {
            auto activationPreset = loaded.preset;
            if (activationPreset.sceneSet && !loaded.destinationSceneId.empty())
              activationPreset.sceneSet->defaultSceneId = loaded.destinationSceneId;
            const auto previousSceneIdentity = liveEngine->sceneTransitionTelemetry().destinationIdentity;
            interruptManagerPreview("The active preset is changing");
            const auto activation = ardor::prepareAndActivateLoopSession(
              liveEngine, activationPreset, loaded.pausedSessionView(), args.dataRoot,
              loadOptions, looperMemoryBudget,
              static_cast<float>(controls.masterVolume) / 100.0f,
              [&](ardor::PedalEngine& prepared) { return backend.replaceEngine(prepared); });
            if (!activation.activated()) {
              const auto reason = activation.error.empty()
                ? std::string{replaceResultName(activation.replacementResult)} : activation.error;
              ardor::setUiStatus(uiState, "Loop load failed: " + reason, true);
            } else {
              if (!loopReturnPreset) {
                loopReturnPreset = activePreset;
                loopReturnRevision = activePresetRevision;
                if (activePreset.sceneSet) {
                  const auto index = sceneIndexForIdentity(previousSceneIdentity);
                  if (index >= 0) loopReturnSceneId = activePreset.sceneSet->scenes[index].id;
                }
              }
              managerControlAltered = false;
              managerPerformanceTargets.clear();
              activePreset = std::move(loaded.preset);
              activePresetRevision.clear();
              runtimePresetAvailable = true;
              activeLoopId = loaded.id;
              activeLoopName = loaded.name;
              activeLoopSource = loaded.sourcePreset;
              pendingLoadedClean = true;
              liveEngine->setEffectsBypassed(runtime.effectsBypassed());
              footswitchGesture.reset();
              looperController.resetGestures();
#if defined(__linux__)
              expressionFilter.reset();
              expressionPickup.reset();
              loadPresetMidiMappings();
#endif
              ardor::enterLooperMode(
                uiState,
                loaded.sourcePreset.name.empty() ? activePreset.name : loaded.sourcePreset.name,
                looperMemoryBudget);
              ardor::setUiStatus(uiState, "Loaded " + activeLoopName);
            }
          }
        }

        ardor::LooperTelemetry looperTelemetry;
        bool receivedLooperTelemetry = false;
        bool markCurrentLoopClean = false;
        while (liveEngine->tryReadLooperTelemetry(looperTelemetry)) {
          looperController.updateTelemetry(looperTelemetry);
          if (pendingNewCleanSequence > 0
              && looperTelemetry.lastAppliedCommandSequence >= pendingNewCleanSequence) {
            pendingNewCleanSequence = 0;
            markCurrentLoopClean = true;
          }
          if (pendingLoadedClean
              && looperTelemetry.sessionState == ardor::LooperSessionState::Paused) {
            pendingLoadedClean = false;
            markCurrentLoopClean = true;
          }
          receivedLooperTelemetry = true;
        }
        if (args.enableUi && ui
            && (receivedLooperTelemetry || uiState.mode == ardor::UiMode::Looper)) {
          ardor::updateLooperUi(
            uiState, looperController.telemetry(), looperController.selectedTrack(),
            looperController.clearHoldProgress(ardor::LooperController::Clock::now()));
          if (markCurrentLoopClean) ardor::markLooperSaved(uiState);
        }
#else
        ardor::LooperTelemetry looperTelemetry;
        while (liveEngine->tryReadLooperTelemetry(looperTelemetry)) {
          looperController.updateTelemetry(looperTelemetry);
        }
#endif
#if defined(ARDOR_HAS_UI)
        if (args.enableUi && ui) {
          if (uiState.sceneCapturePending
              && liveEngine->tryReadSceneValueSnapshot(sceneSnapshotSerial, sceneSnapshotValues)) {
            ardor::completeCurrentSoundCapture(uiState, sceneSnapshotValues);
          }
          claimOverlay->poll();
          lv_timer_handler();
          if (!bootFirstFrameLogged) {
            bootFirstFrameLogged = true;
            recordBootTiming("pedal-first-frame", bootStart);
            startInitialBankPrewarm();
          }
          ui->refresh(lv_screen_active(), uiState);
          // LVGL's default delay is a busy-wait when LV_USE_OS is
          // LV_OS_NONE. Yield the core while preserving the 5 ms input
          // service cadence.
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
        } else {
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
#else
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
#endif
        if (!replacing && backend.deviceStopped()) {
          interruptManagerPreview("Audio is unavailable");
          const bool startingRecovery = !deviceRecovery.pending();
          if (startingRecovery) {
            clearAudioReadyFile(args.audioReadyFile);
          }
          const auto recoveryResult = deviceRecovery.service(backend, *liveEngine, options);
#if defined(ARDOR_HAS_UI)
          if (args.enableUi && ui && startingRecovery) {
            ardor::setUiStatus(uiState, "Audio device lost; reconnecting", true);
          }
#endif
          if (recoveryResult == DeviceRecoveryResult::Failed) {
            logDriverMessages(backend);
            std::cerr << "Audio-device restart failed after bounded retries\n";
#if defined(ARDOR_HAS_UI)
            if (args.enableUi && ui) {
              ardor::setUiStatus(uiState, "Audio restart failed", true);
            }
#endif
            startupGuard.clear();
            return 1;
          }
          if (recoveryResult == DeviceRecoveryResult::Restarted) {
            if (!waitForFirstAudioCallback(backend)) return 1;
            writeAudioReadyFile(args.audioReadyFile);
            previousCallbacks = 0;
            previousOverBudget = 0;
            previousTotalProcessingMs = 0.0;
            backend.setOutputMuted(tunerMode);
            backend.discardCapturedInput();
            tuner.reset();
            lastTunerRevision = 0;
#if defined(ARDOR_HAS_UI)
            if (args.enableUi && ui) {
              ardor::setUiStatus(uiState, "Audio device reconnected");
            }
#endif
          } else {
            continue;
          }
        }
#if defined(__linux__)
#if defined(ARDOR_HAS_UI)
        if (args.enableUi && ui
            && (args.midiChannel != uiState.settings.midiChannel
                || args.midiTunerCc != uiState.settings.midiTunerCc
                || sceneLayerChordEnabled != uiState.settings.sceneLayerChordEnabled
                || args.expressionMinimumRaw != uiState.settings.expressionMinimumRaw
                || args.expressionMaximumRaw != uiState.settings.expressionMaximumRaw
                || args.expressionSmoothing != uiState.settings.expressionSmoothing
                || args.expressionDeadband != uiState.settings.expressionDeadband)) {
          args.midiChannel = uiState.settings.midiChannel;
          args.midiTunerCc = uiState.settings.midiTunerCc;
          if (sceneLayerChordEnabled != uiState.settings.sceneLayerChordEnabled) {
            sceneLayerChordEnabled = uiState.settings.sceneLayerChordEnabled;
            synchronizeFootswitchScenes(false);
          }
          args.expressionMinimumRaw = uiState.settings.expressionMinimumRaw;
          args.expressionMaximumRaw = uiState.settings.expressionMaximumRaw;
          args.expressionSmoothing = uiState.settings.expressionSmoothing;
          args.expressionDeadband = uiState.settings.expressionDeadband;
          midiMapper = ardor::MidiControlMapper{{
            args.midiChannel, static_cast<std::uint8_t>(args.midiTunerCc),
          }};
          expressionFilter = ardor::ExpressionFilter{{
            args.expressionMinimumRaw, args.expressionMaximumRaw,
            args.expressionSmoothing, args.expressionDeadband,
          }};
        }
#endif
        for (auto& inputDevice : inputDevices) {
          ardor::ControlEvent controlEvent;
          while (inputDevice.poll(controlEvent)) {
            if (controlEvent.type == ardor::ControlEventType::FootswitchPressed
                || controlEvent.type == ardor::ControlEventType::FootswitchReleased) {
#if defined(ARDOR_HAS_UI)
              if (args.enableUi && claimOverlay && claimOverlay->active()) {
                if (controlEvent.type == ardor::ControlEventType::FootswitchPressed) {
                  claimOverlay->handleFootswitch(controlEvent.index);
                }
                footswitchGesture.reset();
                continue;
              }
#endif
              if (looperController.sessionLocked()) {
                const auto action = looperController.handleFootswitch(
                  controlEvent, ardor::LooperController::Clock::now());
                if (action) {
                  applyLooperAction(*action);
                } else if (tunerMode && !looperController.tunerActive()) {
                  applyFootswitchAction({ardor::FootswitchActionType::ToggleTuner, 0});
                }
                footswitchGesture.reset();
                continue;
              }
              if (tunerMode && controlEvent.type == ardor::ControlEventType::FootswitchPressed) {
                applyFootswitchAction({ardor::FootswitchActionType::ToggleTuner, 0});
                // The release belonging to this exit press must not turn into
                // a delayed preset selection.
                footswitchGesture.reset();
                continue;
              }
              if (const auto action = footswitchGesture.handle(
                    controlEvent, ardor::FootswitchGesture::Clock::now())) {
                applyFootswitchAction(*action);
              }
              continue;
            }
#if defined(ARDOR_HAS_UI)
            if (args.enableUi && ui && controlEvent.type == ardor::ControlEventType::EncoderTurned
                && ardor::previewIsSynchronized(uiState)
                && ui->applyFocusedParameterDelta(uiState, controlEvent.delta)) {
              const auto& global = uiState.bank.presets[uiState.activePreset].global;
              liveEngine->setInputGain(ardor::dbToGain(global.inputGainDb));
              liveEngine->setOutputGain(ardor::dbToGain(global.outputGainDb));
              continue;
            }
#endif
            const int previousSlot = controls.activeSlot;
            const int previousVolume = controls.masterVolume;
            if (!ardor::applyControlEvent(controls, controlEvent)) {
              continue;
            }
            if (controls.activeSlot != previousSlot) {
              requestedSlot.store(controls.activeSlot, std::memory_order_relaxed);
            }
            if (controls.masterVolume != previousVolume) {
              liveEngine->setMasterVolume(static_cast<float>(controls.masterVolume) / 100.0f);
              std::cerr << "Master volume " << controls.masterVolume << "%\n";
            }
          }
        }
        if (looperController.sessionLocked()) {
          if (const auto action = looperController.poll(ardor::LooperController::Clock::now())) {
            applyLooperAction(*action);
          }
        } else if (const auto action = footswitchGesture.poll(
                     ardor::FootswitchGesture::Clock::now())) {
          applyFootswitchAction(*action);
        }

        if (presetMidiMappingsChanged) {
          loadPresetMidiMappings();
          presetMidiMappingsChanged = false;
        }
        if (midiEnabled) {
          ardor::MidiMessage message;
          while (midiInput.poll(message)) {
#if defined(ARDOR_HAS_UI)
            if (args.enableUi && ui
                && message.type == ardor::MidiMessageType::ControlChange
                && ardor::observeMidiLearnControlChange(
                  uiState, message.channel, message.data1, message.data2)) {
              continue;
            }
#endif
            if (sceneMidiMapper.handles(message)) {
              const auto action = sceneMidiMapper.map(message);
              if (!action) continue;
              if (action->type == ardor::SceneMidiActionType::ShowPresets
                  || action->type == ardor::SceneMidiActionType::ShowScenes) {
                sceneLayerActive = action->type == ardor::SceneMidiActionType::ShowScenes;
                synchronizeFootswitchScenes(false);
#if defined(ARDOR_HAS_UI)
                if (args.enableUi && ui) {
                  if (sceneLayerActive) ardor::enterScenesMode(uiState);
                  else ardor::enterPresetMode(uiState);
                  ardor::setUiStatus(uiState, sceneLayerActive
                    ? "Scene footswitches active" : "Preset footswitches active");
                }
#endif
              } else if (!requestSceneSelection(action->sceneIndex)) {
#if defined(ARDOR_HAS_UI)
                if (args.enableUi && ui) {
                  ardor::setUiStatus(uiState, "MIDI scene recall was rejected", true);
                }
#endif
              }
              continue;
            }
            if (presetMidiMapper.handles(message)) {
              for (const auto& value : presetMidiMapper.map(message)) {
                interruptManagerPreview("A MIDI control changed");
                if (!applyPresetMidiValue(*liveEngine, activePreset, value)) {
                  std::cerr << "MIDI mapping target is not live-controllable: "
                            << value.action.blockId << ":" << value.action.parameter << "\n";
                } else {
                  rememberManagerMidi(value);
                  if (const auto targetIndex = sceneTargetIndex(
                        activePreset, value.action.blockId, value.action.parameter,
                        value.action.target == ardor::PresetMidiTargetType::BlockEnabled
                          ? ardor::PresetSceneTargetType::BlockEnabled
                          : ardor::PresetSceneTargetType::Parameter)) {
                    liveEngine->tryOverrideSceneTarget(*targetIndex, value.value);
                    sceneAltered = true;
                    scenePedalOverride = false;
                    sceneMidiOverride = true;
                  }
                }
              }
              continue;
            }
            const auto action = midiMapper.map(message);
            if (!action.has_value()) continue;
            if (action->type == ardor::MidiActionType::SelectPreset) {
              const int pendingBank = requestedBank.load(std::memory_order_relaxed);
              requestPresetSelection(
                pendingBank >= 0 ? pendingBank : args.bank, action->value);
            } else if (action->type == ardor::MidiActionType::SelectBank) {
              const int pendingSlot = requestedSlot.load(std::memory_order_relaxed);
              requestPresetSelection(
                action->value, pendingSlot >= 0 ? pendingSlot : controls.activeSlot);
            } else if (action->type == ardor::MidiActionType::SetTuner) {
              requestedTunerMode = action->value;
            }
          }
        }

        const auto expressionNow = std::chrono::steady_clock::now();
        if (expressionEnabled && expressionNow >= nextExpressionPoll) {
          nextExpressionPoll = expressionNow + std::chrono::milliseconds(8);
          int raw = 0;
          if (expressionInput.readRaw(raw)) {
#if defined(ARDOR_HAS_UI)
            if (args.enableUi && ui) {
              auto inputs = uiState.controlInputs;
              inputs.expressionRawKnown = true;
              inputs.expressionRaw = raw;
              ardor::updateControlInputTelemetry(uiState, inputs);
            }
#endif
            if (const auto position = expressionFilter.update(raw); position.has_value()) {
#if defined(ARDOR_HAS_UI)
              if (args.enableUi && ui) {
                ardor::updateControlInputTelemetry(uiState, {
                  !args.midiDevice.empty(), midiEnabled, expressionEnabled, true, *position,
                  true, raw,
                });
              }
#endif
              const bool expressionAccepted = expressionPickup.observe(*position);
              if (expressionAccepted && activePreset.expression) {
                interruptManagerPreview("The expression pedal changed");
              }
              if (expressionAccepted && activePreset.expression.has_value()
                  && applyExpressionPosition(*liveEngine, activePreset, *position)) {
                expressionTargetWarningPrinted = false;
                const auto& assignment = *activePreset.expression;
                rememberManagerPerformance({ardor::PresetSceneTargetType::Parameter,
                  assignment.blockId, assignment.parameter, {},
                  ardor::expressionValueAt(assignment, *position)});
                if (const auto targetIndex = sceneTargetIndex(
                      activePreset, assignment.blockId, assignment.parameter,
                      ardor::PresetSceneTargetType::Parameter)) {
                  liveEngine->tryOverrideSceneTarget(
                    *targetIndex, ardor::expressionValueAt(assignment, *position));
                  sceneAltered = true;
                  scenePedalOverride = !sceneMidiOverride;
                }
              } else if (expressionAccepted && activePreset.expression.has_value()
                         && !expressionTargetWarningPrinted) {
                const auto& assignment = *activePreset.expression;
                std::cerr << "Expression assignment is not live-controllable: "
                          << assignment.blockId << ":" << assignment.parameter << "\n";
                expressionTargetWarningPrinted = true;
              }
            }
          }
        }
#endif
        if (requestedTunerMode >= 0) {
          const bool requested = requestedTunerMode != 0;
          requestedTunerMode = -1;
          if (requested != tunerMode) {
            if (looperController.sessionLocked()) {
              const auto action = requested ? looperController.requestTunerMode()
                                            : looperController.leaveTuner();
              if (action) applyLooperAction(*action);
              else if (!requested && tunerMode && !looperController.tunerActive()) {
                applyFootswitchAction({ardor::FootswitchActionType::ToggleTuner, 0});
              }
            } else {
              applyFootswitchAction({ardor::FootswitchActionType::ToggleTuner, 0});
            }
          }
        }
        if (tunerMode) {
          for (;;) {
            const std::size_t captured = backend.readCapturedInput(tunerInput.data(), tunerInput.size());
            if (captured == 0) break;
            tuner.process(tunerInput.data(), captured);
            if (captured < tunerInput.size()) break;
          }
          const auto& reading = tuner.reading();
          if (reading.revision != lastTunerRevision) {
            lastTunerRevision = reading.revision;
#if defined(ARDOR_HAS_UI)
            if (args.enableUi && ui) {
              ardor::updateTunerTelemetry(uiState, {
                reading.signalDetected, reading.frequencyHz, reading.cents,
                reading.confidence, reading.note, reading.octave,
              });
            }
#endif
          }
        } else {
          backend.discardCapturedInput();
        }
#if defined(ARDOR_HAS_UI)
        if (args.enableUi && ui) {
          const int uiSlot = ardor::consumePendingSlotRequest(uiState);
          if (uiSlot >= 0) {
            requestedSlot.store(uiSlot, std::memory_order_relaxed);
          }
          if (uiState.masterVolume != controls.masterVolume) {
            ardor::setMasterVolume(uiState, controls.masterVolume);
          }
          if (!replacing && !draftToken && ardor::pendingStructuralPreview(uiState)) {
            interruptManagerPreview("The active preset is changing");
            std::vector<ardor::AsyncPresetRequest> superseded;
            draftToken = presetPreparer.submit(currentDraftRequest(), &superseded);
            publishSupersededRequests(superseded);
          }
          syncSceneDraft();
        }
#endif
        const auto now = std::chrono::steady_clock::now();
#if defined(ARDOR_HAS_UI)
        if (args.enableUi && ui && now >= nextGainReductionPoll) {
          nextGainReductionPoll = now + std::chrono::milliseconds(40);
          if (uiState.paramDrawerOpen && uiState.paramTarget == ardor::UiParamTarget::Block) {
            if (const auto* selected = ardor::selectedUiBlock(uiState)) {
              if (selected->type == "dynamics"
                  && selected->params.value("mode", std::string{}) == "compressor") {
                ardor::updateCompressorGainReduction(
                  uiState, liveEngine->compressorGainReductionDb(selected->id));
              }
            }
          }
        }
#endif
        std::string previewBlocked = remoteRecallBlock();
        if (replacing || draftToken) previewBlocked = "The active preset is changing";
        if (previewBlocked.empty() && (!runtimePresetAvailable || managerControlAltered))
          previewBlocked = "Reload the preset to resolve pedal performance edits";
        if (previewBlocked.empty() && looperController.sessionLocked())
          previewBlocked = "Close the loop session before previewing";
        const auto previewScene = liveEngine->sceneTransitionTelemetry();
        if (previewBlocked.empty() && (previewScene.transitioning || pendingSceneRequestId != 0))
          previewBlocked = "Wait for the scene recall to finish";
        const auto revisionBeforePreview = activePresetRevision;
        managerPreview->poll(*liveEngine, activePreset, activePresetRevision,
          activeSelection.bank, activeSelection.slot,
          static_cast<std::size_t>(std::max(0, sceneIndexForIdentity(previewScene.currentIdentity))),
          previewBlocked, managerPerformanceTargets);
        if (activePresetRevision != revisionBeforePreview)
          managerPerformanceTargets = managerPreview->performanceTargets();
#if defined(ARDOR_HAS_UI)
        if (args.enableUi && ui && activePresetRevision != revisionBeforePreview) {
          ardor::replaceActivePreset(uiState, activePreset);
          uiState.bank.presets[uiState.activePreset].storedRevision = activePresetRevision;
        }
#endif
        if (now >= nextSceneTelemetryPoll) {
          nextSceneTelemetryPoll = now + std::chrono::milliseconds(50);
          const auto scene = liveEngine->sceneTransitionTelemetry();
          settleCompletedSceneRecall(scene);
          publishSceneStatus(scene);
#if defined(ARDOR_HAS_UI)
          if (args.enableUi && ui) {
            const bool pending = pendingSceneRequestId != 0
              && scene.lastAppliedRequestId < pendingSceneRequestId;
            const float progress = scene.totalFrames == 0 ? 1.0f
              : std::clamp(static_cast<float>(scene.elapsedFrames)
                  / static_cast<float>(scene.totalFrames), 0.0f, 1.0f);
            ardor::updateSceneTelemetry(uiState, {
              static_cast<std::size_t>(std::max(0, sceneIndexForIdentity(scene.currentIdentity))),
              static_cast<std::size_t>(std::max(0, sceneIndexForIdentity(scene.destinationIdentity))), progress,
              pending, scene.transitioning, sceneAltered, scenePedalOverride,
              uiState.scenes.rejection,
            });
          }
#endif
        }
#if defined(__linux__)
        bool commandReady = runtimeCommandWatcher.shouldConsume();
        if (!commandReady && !runtimeCommandWatcher.fullyWatched()
            && now >= nextRuntimeCommandPoll) {
          runtimeCommandWatcher.retryWatches();
          commandReady = true;
        }
        if (commandReady) {
          nextRuntimeCommandPoll = now + std::chrono::milliseconds(100);
#else
        if (now >= nextRuntimeCommandPoll) {
          nextRuntimeCommandPoll = now + std::chrono::milliseconds(25);
#endif
          bool reloadAssets = false;
          for (const auto& command : ardor::consumeRuntimeCommandsAt(runtimeDir)) {
            if (command.type == ardor::RuntimeCommandType::ReloadAssets) {
              reloadAssets = true;
            } else if (command.type == ardor::RuntimeCommandType::ApplyPreset) {
              if (!requestedApplyId.empty()) {
                publishApplyResult(requestedApplyId, "superseded", requestedApplyBank,
                                   requestedApplySlot, "a newer apply request replaced it");
              }
              requestedApplyId = command.id;
              requestedApplySceneId = command.sceneId;
              requestedApplyRevision = command.revision;
              requestedApplyBank = command.bank;
              requestedApplySlot = command.slot;
              requestedBank.store(command.bank, std::memory_order_relaxed);
              requestedSlot.store(command.slot, std::memory_order_relaxed);
            } else if (command.type == ardor::RuntimeCommandType::RecallScene) {
              if (command.generation != liveEngine->scenePresetGeneration()) continue;
              if (std::any_of(recentSceneRecalls.begin(), recentSceneRecalls.end(),
                    [&](const auto& recall) { return recall.requestId == command.requestId; })) continue;
              const auto rejectRecall = [&](std::string reason) {
                rememberRecall({command.requestId, command.sceneId, "rejected", std::move(reason)});
              };
              if (const auto blocked = remoteRecallBlock(); !blocked.empty()) {
                rejectRecall(blocked);
                continue;
              }
              if (!activePreset.sceneSet) {
                rejectRecall("There is no scene bank active.");
                continue;
              }
              const auto& scenes = activePreset.sceneSet->scenes;
              const auto scene = std::find_if(scenes.begin(), scenes.end(),
                [&](const auto& candidate) { return candidate.id == command.sceneId; });
              if (scene == scenes.end()) {
                rejectRecall("Scene does not exist in the active preset.");
              } else if (!requestSceneSelection(static_cast<int>(std::distance(scenes.begin(), scene)),
                                                command.requestId)) {
                rejectRecall("The audio engine rejected the recall.");
              }
            }
          }
#if defined(ARDOR_HAS_UI)
          if (reloadAssets && args.enableUi && ui) {
            ardor::loadAssetsFromDataRoot(uiState, args.dataRoot);
            ardor::setUiStatus(uiState, "Assets reloaded");
          }
#endif
        }
        const int nextBank = draftToken ? -1 : requestedBank.exchange(-1, std::memory_order_relaxed);
        const int nextSlot = draftToken ? -1 : requestedSlot.exchange(-1, std::memory_order_relaxed);
        if (nextSlot >= 0) {
          const std::string applyId = std::move(requestedApplyId);
          const std::string applySceneId = std::move(requestedApplySceneId);
          const std::string applyRevision = std::move(requestedApplyRevision);
          requestedApplyId.clear();
          requestedApplySceneId.clear();
          requestedApplyRevision.clear();
          requestedApplyBank = -1;
          requestedApplySlot = -1;
          const int targetBank = nextBank >= 0 ? nextBank : args.bank;
          if (!applyId.empty()) {
            std::string blocked;
            if (tunerMode) blocked = "Tuner is active.";
            else if (looperController.sessionLocked()) blocked = "Close the loop session before applying a preset.";
#if defined(ARDOR_HAS_UI)
            else if (args.enableUi && ui && (uiState.dirty || !ardor::previewIsSynchronized(uiState)))
              blocked = "Resolve the unsaved pedal edits before applying a preset.";
#endif
            if (!blocked.empty()) {
              publishApplyResult(applyId, "rejected", targetBank, nextSlot, blocked);
            } else {
              std::vector<ardor::AsyncPresetRequest> superseded;
              presetPreparer.submit({
                {targetBank, nextSlot},
                args.dataRoot,
                loadOptions,
                applyId,
                applySceneId,
                applyRevision,
                std::nullopt,
              }, &superseded);
              publishSupersededRequests(superseded);
            }
          } else if (tunerMode) {
            std::vector<ardor::AsyncPresetRequest> superseded;
            presetPreparer.cancelPending(&superseded);
            publishSupersededRequests(superseded);
            if (!deferredTunerApplyId.empty()) {
              publishApplyResult(deferredTunerApplyId, "superseded", deferredTunerBank,
                                 deferredTunerSlot, "a newer apply request replaced it");
            }
            deferredTunerBank = targetBank;
            deferredTunerSlot = nextSlot;
            deferredTunerApplyId = applyId;
            deferredTunerSceneId = applySceneId;
            deferredTunerRevision = applyRevision;
          } else {
            // Prepare the candidate preset off the main loop so NAM parsing,
            // prewarming, and IR setup never freeze LVGL, footswitches, MIDI,
            // or expression tracking. Rapid taps coalesce latest-wins.
            std::vector<ardor::AsyncPresetRequest> superseded;
            presetPreparer.submit({
              {targetBank, nextSlot},
              args.dataRoot,
              loadOptions,
              applyId,
              applySceneId,
              applyRevision,
              std::nullopt,
            }, &superseded);
            publishSupersededRequests(superseded);
          }
        }

        for (;;) {
          const bool submitted = replacing.has_value();
          auto prepared = submitted ? std::exchange(replacing, std::nullopt) : presetPreparer.pollResult();
          if (!prepared) break;
          const bool draft = prepared->token == draftToken;
          if (prepared->superseded) {
            publishApplyResult(prepared->applyId, "superseded", prepared->selection.bank,
                               prepared->selection.slot, "a newer apply request replaced it");
            continue;
          }
          const int targetBank = prepared->selection.bank;
          const int targetSlot = prepared->selection.slot;
          const std::string& applyId = prepared->applyId;
          const std::string& applySceneId = prepared->sceneId;
          const std::string& applyRevision = prepared->revision;
          if (!submitted && !applyId.empty()) {
            std::string blocked;
            if (tunerMode) blocked = "Tuner is active.";
            else if (looperController.sessionLocked()) blocked = "Close the loop session before applying a preset.";
#if defined(ARDOR_HAS_UI)
            else if (args.enableUi && ui && (uiState.dirty || !ardor::previewIsSynchronized(uiState)))
              blocked = "Resolve the unsaved pedal edits before applying a preset.";
#endif
            if (!blocked.empty()) {
              presetPreparer.retireEngine(std::move(prepared->engine));
              publishApplyResult(applyId, "rejected", targetBank, targetSlot, blocked);
              continue;
            }
          }
          if (!submitted && !draft && tunerMode) {
            presetPreparer.retireEngine(std::move(prepared->engine));
            if (!deferredTunerApplyId.empty()) {
              publishApplyResult(deferredTunerApplyId, "superseded", deferredTunerBank,
                                 deferredTunerSlot, "a newer apply request replaced it");
            }
            deferredTunerBank = targetBank;
            deferredTunerSlot = targetSlot;
            deferredTunerApplyId = applyId;
            deferredTunerSceneId = applySceneId;
            deferredTunerRevision = applyRevision;
            continue;
          }
#if defined(ARDOR_HAS_UI)
          if (draft && !prepared->engine) {
            draftToken = 0;
            if (restorePresetAfterLoopClose) {
              restorePresetAfterLoopClose = false;
              ardor::setUiStatus(uiState, "Could not restore preset after loop: " + prepared->error, true);
            } else {
              ardor::failStructuralPreview(uiState, prepared->error);
            }
            continue;
          }
#endif
          if (prepared->loadFailed) {
            std::cerr << "Preset switch rejected before activation: " << prepared->error << "\n";
            publishApplyResult(applyId, "rejected", targetBank, targetSlot, prepared->error);
#if defined(ARDOR_HAS_UI)
            if (args.enableUi && ui) {
              if (uiState.dirty) {
                ardor::setUiStatus(uiState, "Could not switch preset; current edits retained.", true);
              } else {
                ardor::loadBankFromStore(uiState, store, args.bank);
                ardor::synchronizePresetSelection(uiState, static_cast<std::size_t>(args.slot));
                ardor::setUiStatus(uiState, "Preset load failed: " + prepared->error, true);
              }
            }
#endif
            continue;
          }
          if (!prepared->engine) {
            std::cerr << "Preset switch failed: " << prepared->error << "\n";
            publishApplyResult(applyId, "rejected", targetBank, targetSlot, prepared->error);
#if defined(ARDOR_HAS_UI)
            if (args.enableUi && ui) {
              if (uiState.dirty) {
                ardor::setUiStatus(uiState, "Could not switch preset; current edits retained.", true);
              } else {
                ardor::loadBankFromStore(uiState, store, args.bank);
                ardor::synchronizePresetSelection(uiState, static_cast<std::size_t>(args.slot));
                ardor::setUiStatus(uiState, "Preset unavailable: " + prepared->error
                                            + ". Current preset retained.", true);
              }
            }
#endif
            continue;
          }

          if (!submitted) interruptManagerPreview("The active preset is changing");
          ardor::PresetActivationOutcome activation;
          if (!submitted && liveEngine->looperSessionOpen()) {
            activation.status = ardor::PresetActivationStatus::LooperLocked;
            activation.error = "close the loop session before changing presets";
          } else {
            prepared->engine->setMasterVolume(static_cast<float>(controls.masterVolume) / 100.0f);
            const auto result = submitted ? backend.pollReplacement()
                                          : backend.beginReplacement(*prepared->engine);
            if (!result) {
              replacing = std::move(prepared);
              break;
            }
            activation.replacementResult = *result;
            if (*result == ardor::EngineReplaceResult::Activated) {
              activation.status = ardor::PresetActivationStatus::Activated;
              liveEngine.swap(prepared->engine);
              if (!draft) activeSelection = prepared->selection;
            } else {
              activation.status = ardor::PresetActivationStatus::BackendRejected;
            }
          }
          presetPreparer.retireEngine(std::move(prepared->engine));
#if defined(ARDOR_HAS_UI)
          if (draft && restorePresetAfterLoopClose) {
            draftToken = 0;
            if (!activation.activated()) {
              restorePresetAfterLoopClose = false;
              ardor::setUiStatus(uiState, "Could not restore preset after loop: "
                + std::string{replaceResultName(activation.replacementResult)}, true);
              continue;
            }
            managerControlAltered = false;
            managerPerformanceTargets.clear();
            activePreset = std::move(*loopReturnPreset);
            activePresetRevision = std::move(loopReturnRevision);
            loopReturnSceneId.clear();
            synchronizeFootswitchScenes(true);
            loopReturnPreset.reset();
            restorePresetAfterLoopClose = false;
            activeLoopId.clear();
            activeLoopName.clear();
            activeLoopSource = {
              activeSelection.bank, activeSelection.slot, activePreset.name,
            };
            liveEngine->setEffectsBypassed(runtime.effectsBypassed());
#if defined(__linux__)
            expressionFilter.reset();
            expressionPickup.reset();
            loadPresetMidiMappings();
#endif
            ardor::setUiStatus(uiState, "Loop session closed");
            continue;
          }
          if (draft) {
            draftToken = 0;
            if (activation.activated()) {
              managerControlAltered = false;
              managerPerformanceTargets.clear();
              runtime.changePreset();
              liveEngine->setEffectsBypassed(runtime.effectsBypassed());
              activePreset = std::move(prepared->preset);
              runtimePresetAvailable = true;
              activePresetRevision.clear();
              if (!uiState.dirty) {
                try {
                  std::string revision;
                  const auto stored = store.loadOrEmpty({uiState.activeBank, static_cast<int>(uiState.activePreset)}, &revision);
                  if (ardor::samePreset(stored, activePreset)) activePresetRevision = std::move(revision);
                } catch (const std::exception&) {
                  // Leave this runtime unmatched if the slot changed or became unavailable.
                }
              }
              publishedSceneDraft = uiState.sceneDraftRevision;
              synchronizeFootswitchScenes(false);
#if defined(__linux__)
              expressionTargetWarningPrinted = false;
              loadPresetMidiMappings();
#endif
              // Repairing an unavailable preset through a structural edit
              // makes that draft the audible selection for subsequent saves
              // and navigation.
              activeSelection = {uiState.activeBank, static_cast<int>(uiState.activePreset)};
              args.bank = activeSelection.bank;
              args.slot = activeSelection.slot;
              controls.activeSlot = activeSelection.slot;
              auto telemetry = uiState.telemetry;
              telemetry.bypassed = runtime.effectsBypassed();
              ardor::updateRealtimeTelemetry(uiState, telemetry);
              ardor::completeStructuralPreview(uiState);
            } else {
              ardor::failStructuralPreview(uiState, activation.error.empty()
                ? std::string{replaceResultName(activation.replacementResult)} : activation.error);
            }
            continue;
          }
#endif
          if (!activation.activated()) {
            if (activation.status == ardor::PresetActivationStatus::LooperLocked
                || activation.status == ardor::PresetActivationStatus::PreparationFailed) {
              std::cerr << "Preset switch failed: " << activation.error << "\n";
              publishApplyResult(applyId, "rejected", targetBank, targetSlot, activation.error);
#if defined(ARDOR_HAS_UI)
              if (args.enableUi && ui) {
                if (uiState.dirty) {
                  ardor::setUiStatus(uiState, "Could not switch preset; current edits retained.", true);
                } else {
                  ardor::loadBankFromStore(uiState, store, args.bank);
                  ardor::synchronizePresetSelection(uiState, static_cast<std::size_t>(args.slot));
                  ardor::setUiStatus(uiState, "Preset unavailable: " + activation.error
                                              + ". Current preset retained.", true);
                }
              }
#endif
              continue;
            }
            std::cerr << "Failed to activate prepared preset: "
                      << replaceResultName(activation.replacementResult) << "\n";
            if (activation.replacementResult == ardor::EngineReplaceResult::DeviceStopped) {
              requestedApplyId = applyId;
              requestedApplySceneId = applySceneId;
              requestedApplyRevision = applyRevision;
              requestedApplyBank = targetBank;
              requestedApplySlot = targetSlot;
              requestedBank.store(targetBank, std::memory_order_relaxed);
              requestedSlot.store(targetSlot, std::memory_order_relaxed);
              continue;
            }
            publishApplyResult(applyId, "rejected", targetBank, targetSlot,
                               replaceResultName(activation.replacementResult));
            clearAudioReadyFile(args.audioReadyFile);
            return 1;
          }
          managerControlAltered = false;
          managerPerformanceTargets.clear();
          runtime.changePreset();
          liveEngine->setEffectsBypassed(runtime.effectsBypassed());
          if (!safeStart) presetPreparer.prewarmBank(activeSelection, args.dataRoot, loadOptions);
          activePreset = std::move(prepared->preset);
          activePresetRevision = std::move(prepared->loadedRevision);
          runtimePresetAvailable = true;
          synchronizeFootswitchScenes(true);
#if defined(__linux__)
          expressionFilter.reset();
          expressionPickup.reset();
          expressionTargetWarningPrinted = false;
          loadPresetMidiMappings();
#endif
          if (args.bank != activeSelection.bank || args.slot != activeSelection.slot) faultMonitor.presetChanged();
          args.bank = activeSelection.bank;
          args.slot = activeSelection.slot;
          controls.activeSlot = activeSelection.slot;
          std::cerr << "Switched to preset " << args.bank << ":" << args.slot << "\n";
#if defined(ARDOR_HAS_UI)
          if (args.enableUi && ui) {
            ardor::loadBankFromStore(uiState, store, args.bank);
            ardor::synchronizePresetSelection(uiState, static_cast<std::size_t>(args.slot));
            ardor::replaceActivePreset(uiState, activePreset);
            uiState.bank.presets[uiState.activePreset].storedRevision = activePresetRevision;
            if (sceneLayerActive) ardor::enterScenesMode(uiState);
            else ardor::enterPresetMode(uiState);
            auto telemetry = uiState.telemetry;
            telemetry.bypassed = runtime.effectsBypassed();
            ardor::updateRealtimeTelemetry(uiState, telemetry);
            ardor::setUiStatus(uiState, {});
          }
#endif
          publishSceneStatus(liveEngine->sceneTransitionTelemetry());
          publishApplyResult(applyId, "applied", activeSelection.bank, activeSelection.slot, {});
        }
        sessionRecorder.observe(currentSession(), now);
        if (now >= nextTelemetry) {
          nextTelemetry = now + std::chrono::seconds(1);
          const auto stats = backend.stats();
          const auto pogRecovery = liveEngine->pog3Recovery();
          if (previousRecoveryEngine != liveEngine.get()
              || pogRecovery.faults < previousPogRecovery.faults) {
            previousRecoveryEngine = liveEngine.get();
            previousPogRecovery = {};
          }
          if (pogRecovery.faults != previousPogRecovery.faults
              || pogRecovery.recoveries != previousPogRecovery.recoveries
              || pogRecovery.state != previousPogRecovery.state) {
            std::string message;
            bool isError = false;
            if (pogRecovery.state == ardor::pog3::RecoveryState::Bypassed) {
              message = "POG3 bypassed after a processing fault; reload the preset";
              isError = true;
            } else if (pogRecovery.state == ardor::pog3::RecoveryState::Waiting
                       || pogRecovery.state == ardor::pog3::RecoveryState::Restarting) {
              message = "POG3 worker late; recovering";
            } else if (pogRecovery.recoveries > previousPogRecovery.recoveries) {
              message = "POG3 recovered after a worker deadline miss";
            }
            if (!message.empty()) {
              std::cerr << message << "\n";
#if defined(ARDOR_HAS_UI)
              if (args.enableUi && ui) ardor::setUiStatus(uiState, message, isError);
#else
              (void)isError;
#endif
            }
            previousPogRecovery = pogRecovery;
          }
          const auto nonFiniteBlocks = liveEngine->nonFiniteBlockCount();
          const auto faultAction = faultMonitor.observe(liveEngine->instanceId(), nonFiniteBlocks,
                                                        liveEngine->backendFaultCount(), now);
          if (faultAction != ardor::FaultAction::None) {
            auto blockId = liveEngine->firstNonFiniteBlockId();
            if (blockId.empty()) blockId = liveEngine->firstBackendFaultBlockId();
            const std::string message = "DSP fault: " + (blockId.empty() ? std::string{"unnamed block"} : blockId)
              + (faultAction == ardor::FaultAction::Reload ? "; reload pending"
                                                           : "; bypassed after repeated faults");
            std::cerr << message << "\n";
            engineToReload = faultAction == ardor::FaultAction::Reload ? liveEngine->instanceId() : 0;
#if defined(ARDOR_HAS_UI)
            if (args.enableUi && ui) {
              ardor::setUiStatus(uiState, message, true);
            }
#endif
          }
          if (engineToReload != liveEngine->instanceId()) engineToReload = 0;
          // Do not replace a request of the player or an open loop session.
          const bool reloadBlocked = replacing || draftToken || tunerMode || presetPreparer.busy()
            || looperController.sessionLocked() || requestedSlot.load(std::memory_order_relaxed) >= 0;
          if (engineToReload != 0 && !reloadBlocked) {
            // The worker can finish after pollResult. Admission and submission
            // share its lock so recovery never discards a completed selection.
            std::uint64_t token = 0;
#if defined(ARDOR_HAS_UI)
            if (args.enableUi && ui) {
              if (ardor::previewIsSynchronized(uiState) && uiState.activeBank == args.bank
                  && static_cast<int>(uiState.activePreset) == args.slot) {
                token = presetPreparer.trySubmitRecovery(currentDraftRequest());
                if (token) {
                  draftToken = token;
                  ardor::queuePreview(uiState, ardor::captureUiPreviewSnapshot(uiState),
                                      "fault recovery", false);
                  interruptManagerPreview("The active preset is changing");
                }
              }
            } else
#endif
            {
              token = presetPreparer.trySubmitRecovery({activeSelection, args.dataRoot, loadOptions});
            }
            if (token) {
              faultMonitor.reloadSubmitted(now);
              engineToReload = 0;
            }
          }
          const auto recentAverageMs = ardor::recentCallbackAverageMs(
            previousCallbacks, previousTotalProcessingMs,
            stats.callbacks, stats.totalProcessingMs, stats.averageMs);
          const bool wasBypassed = runtime.effectsBypassed();
          const auto missedWdwBlocks = wdwMissedBlocks.observe(liveEngine->instanceId(), liveEngine->wdwMissedBlockCount());
          runtime.observeRealtimeStats(previousCallbacks, stats.callbacks, previousOverBudget, stats.overBudget,
                                       missedWdwBlocks);
          if (!wasBypassed && runtime.effectsBypassed()) {
            std::cerr << "Effects bypassed after an overload: late callbacks="
                      << stats.overBudget - previousOverBudget
                      << " missed WDW blocks=" << missedWdwBlocks << " in the last second\n";
          }
          startupGuard.observeSecond(stats.callbacks > previousCallbacks);
          previousCallbacks = stats.callbacks;
          previousOverBudget = stats.overBudget;
          previousTotalProcessingMs = stats.totalProcessingMs;
          liveEngine->setEffectsBypassed(runtime.effectsBypassed());
          auto telemetry = ardor::makeRuntimeTelemetry(stats.callbacks, stats.overBudget, stats.callbackGaps,
                                                             stats.maxMs, stats.averageMs, stats.budgetMs,
                                                             runtime.effectsBypassed(),
                                                             liveEngine->parallelWaitOverBudgetCount(),
                                                             nonFiniteBlocks,
                                                             liveEngine->blockSizeMismatchCount(),
                                                             recentAverageMs,
                                                             liveEngine->parallelUnderflowCount(),
                                                             liveEngine->parallelSubmissionMissCount(),
                                                             liveEngine->parallelWorkersReady());
          telemetry.pog3Recoveries = pogRecovery.recoveries;
          telemetry.pog3Bypassed = pogRecovery.state == ardor::pog3::RecoveryState::Bypassed;
          logDriverMessages(backend);
          const double recentMaxMs = backend.takeRecentMaxMs();
          // The event log keeps only the seconds with a problem.
          if (loggedEvents.changed(telemetry) || !eventLog.active()) {
            std::cerr << ardor::formatRuntimeTelemetry(telemetry) << " recent_max=" << recentMaxMs << "ms\n";
          }
          eventLog.rotateIfFull();
          publishRuntimeTelemetry(args.telemetryFile, telemetry);
          if (args.clipDebug) {
            const auto diagnostics = liveEngine->takeClipDiagnostics();
            std::cerr << ardor::formatClipDiagnostics(diagnostics) << "\n";
#if defined(ARDOR_HAS_UI)
            if (args.enableUi && ui) {
              ardor::updateClipDebugTelemetry(uiState, makeUiClipDebugTelemetry(diagnostics));
            }
#endif
          }
#if defined(ARDOR_HAS_UI)
          if (args.enableUi && ui) {
            ardor::updateRealtimeTelemetry(uiState, telemetry);
          }
#endif
        }
      }
      clearAudioReadyFile(args.audioReadyFile);
      startupGuard.clear();
      backend.stop();
      sessionRecorder.observe(currentSession(), std::chrono::steady_clock::now());
      sessionRecorder.flush();
      return 0;
    }

    // All other paths use a stack engine
    ardor::PedalEngine engine;
    if (args.presetSlotMode) {
      std::string error;
      ardor::PresetStore store(args.dataRoot);
      if (!ardor::applyPresetSlot(engine, store, {args.bank, args.slot}, args.dataRoot, loadOptions, error)) {
        std::cerr << error << "\n";
        return 1;
      }
    } else if (!args.preset.empty()) {
      std::string error;
      std::ifstream in(args.preset);
      if (!in) {
        std::cerr << "failed to open preset: " << args.preset << "\n";
        return 1;
      }
      nlohmann::json json;
      in >> json;
      if (!ardor::applyPreset(engine, ardor::presetFromJson(json), args.dataRoot, loadOptions, error)) {
        std::cerr << error << "\n";
        return 1;
      }
    } else {
      auto irWav = ardor::readMonoWav(args.ir);
      const ma_uint32 irRate = irWav.sampleRate;
      if (irRate != args.sampleRate) {
        std::cerr << "Expected " << args.sampleRate << " Hz IR\n";
        return 1;
      }

      const size_t originalIrFrames = irWav.samples.size();
      std::string irError;
      if (!ardor::prepareMonoIr(irWav, args.irSamples, irError)) {
        std::cerr << "Invalid IR: " << irError << "\n";
        return 1;
      }
      if (irWav.samples.size() != originalIrFrames) {
        std::cerr << "Trimmed IR from " << originalIrFrames << " to " << irWav.samples.size() << " samples\n";
      }
      // RuntimeChain is serial, so preserve the conventional guitar path:
      // input -> NAM amp model -> cabinet IR. The older fixed pipeline did not
      // depend on load order, but the serial runner does.
      if (!args.bypassNam
          && !engine.loadNam(args.model, args.sampleRate, static_cast<int>(args.blockSize),
                             "nam", 1.0f, ardor::NamInputMode::Sum,
                             args.inputReferenceLevelDbU)) {
        std::cerr << "Failed to load NAM model\n";
        return 1;
      }
      engine.loadIr(std::move(irWav.samples));
      engine.setInputGain(dbToGain(args.inputGainDb));
      engine.setOutputGain(dbToGain(args.outputGainDb));
      engine.setSafetyLimiterEnabled(args.safetyLimiter);
      engine.setSafetyLimit(dbToGain(args.safetyLimitDb));
      std::cerr << "Gains: input " << args.inputGainDb << " dB, output " << args.outputGainDb << " dB"
                << ", safety ";
      if (args.safetyLimiter) {
        std::cerr << args.safetyLimitDb << " dB\n";
      } else {
        std::cerr << "off\n";
      }
    }

    if (args.realtime) {
      ardor::RealtimeOptions options;
      options.sampleRate = args.sampleRate;
      options.blockSize = args.blockSize;
      options.alsaExclusive = args.alsaExclusive;
      options.captureDeviceIndex = args.captureDeviceIndex;
      options.playbackDeviceIndex = args.playbackDeviceIndex;
      options.inputChannel = args.inputChannel;
      options.outputChannel = args.outputChannel;
      options.audioCpu = args.audioCpu;
#if defined(__linux__)
      options.requireRealtimeScheduler = !args.allowNonRealtime;
      options.requireNativeSampleRate = !args.allowDeviceResampling;
#endif

#if defined(__linux__)
      if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0) {
        std::cerr << "mlockall failed (running without locked memory): " << std::strerror(errno) << "\n";
      }
#endif
      clearAudioReadyFile(args.audioReadyFile);
      ardor::MiniaudioBackend backend;
      if (!backend.start(engine, options)) {
        std::cerr << "Failed to start realtime audio";
        if (!backend.lastError().empty()) std::cerr << ": " << backend.lastError();
        std::cerr << "\n";
        return 1;
      }
      if (!waitForFirstAudioCallback(backend)) return 1;
      writeAudioReadyFile(args.audioReadyFile);

      DeviceRecoveryController deviceRecovery;
      ardor::RuntimeState runtime;
      uint64_t previousCallbacks = 0;
      uint64_t previousOverBudget = 0;
      double previousTotalProcessingMs = 0.0;
      ardor::CounterDelta dspFaults;
      ardor::CounterDelta wdwMissedBlocks;
      auto nextTelemetry = std::chrono::steady_clock::now();
      while (running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        if (backend.deviceStopped()) {
          if (!deviceRecovery.pending()) {
            clearAudioReadyFile(args.audioReadyFile);
          }
          const auto recoveryResult = deviceRecovery.service(backend, engine, options);
          if (recoveryResult == DeviceRecoveryResult::Failed) {
            std::cerr << "Audio-device restart failed after bounded retries\n";
            return 1;
          }
          if (recoveryResult == DeviceRecoveryResult::Restarted) {
            if (!waitForFirstAudioCallback(backend)) return 1;
            writeAudioReadyFile(args.audioReadyFile);
            previousCallbacks = 0;
            previousOverBudget = 0;
            previousTotalProcessingMs = 0.0;
          } else {
            continue;
          }
        }
        const auto now = std::chrono::steady_clock::now();
        if (now < nextTelemetry) continue;
        nextTelemetry = now + std::chrono::seconds(1);
        const auto stats = backend.stats();
        const auto nonFiniteBlocks = engine.nonFiniteBlockCount();
        if (dspFaults.observe(engine.instanceId(), nonFiniteBlocks + engine.backendFaultCount()) > 0) {
          auto blockId = engine.firstNonFiniteBlockId();
          if (blockId.empty()) blockId = engine.firstBackendFaultBlockId();
          std::cerr << "DSP fault: " << (blockId.empty() ? "unnamed block" : blockId) << "\n";
        }
        const auto recentAverageMs = ardor::recentCallbackAverageMs(
          previousCallbacks, previousTotalProcessingMs,
          stats.callbacks, stats.totalProcessingMs, stats.averageMs);
        runtime.observeRealtimeStats(previousCallbacks, stats.callbacks, previousOverBudget, stats.overBudget,
                                     wdwMissedBlocks.observe(engine.instanceId(), engine.wdwMissedBlockCount()));
        previousCallbacks = stats.callbacks;
        previousOverBudget = stats.overBudget;
        previousTotalProcessingMs = stats.totalProcessingMs;
        engine.setEffectsBypassed(runtime.effectsBypassed());
        const auto telemetry = ardor::makeRuntimeTelemetry(stats.callbacks, stats.overBudget, stats.callbackGaps,
                                                           stats.maxMs, stats.averageMs, stats.budgetMs,
                                                           runtime.effectsBypassed(),
                                                           engine.parallelWaitOverBudgetCount(),
                                                           nonFiniteBlocks,
                                                           engine.blockSizeMismatchCount(),
                                                           recentAverageMs);
        std::cerr << ardor::formatRuntimeTelemetry(telemetry) << "\n";
        publishRuntimeTelemetry(args.telemetryFile, telemetry);
        if (args.clipDebug) {
          std::cerr << ardor::formatClipDiagnostics(engine.takeClipDiagnostics()) << "\n";
        }
      }
      clearAudioReadyFile(args.audioReadyFile);
      backend.stop();
      return 0;
    }

    auto inputWav = ardor::readMonoWav(args.input);
    auto input = std::move(inputWav.samples);
    const ma_uint32 inputRate = inputWav.sampleRate;
    if (inputRate != args.sampleRate) {
      std::cerr << "Expected " << args.sampleRate << " Hz input\n";
      return 1;
    }

    const size_t requestedTailFrames = args.noTail ? 0
      : args.tailSeconds >= 0.0f ? static_cast<size_t>(std::llround(args.tailSeconds * args.sampleRate))
                                 : engine.tailFrames();
    std::vector<float> out;
    out.reserve((input.size() + requestedTailFrames) * 2);
    std::vector<float> inBlock(args.blockSize, 0.0f);
    std::vector<float> leftBlock(args.blockSize, 0.0f);
    std::vector<float> rightBlock(args.blockSize, 0.0f);
    size_t remainingTailFrames = requestedTailFrames;
    auto appendOutput = [&](size_t frames) {
      for (size_t i = 0; i < frames; ++i) {
        out.push_back(leftBlock[i]);
        out.push_back(rightBlock[i]);
      }
    };
    for (size_t offset = 0; offset < input.size(); offset += args.blockSize) {
      const size_t frames = std::min<size_t>(args.blockSize, input.size() - offset);
      std::fill(inBlock.begin(), inBlock.end(), 0.0f);
      std::copy(input.begin() + static_cast<std::ptrdiff_t>(offset),
                input.begin() + static_cast<std::ptrdiff_t>(offset + frames),
                inBlock.begin());
      engine.processBlock(inBlock.data(), leftBlock.data(), rightBlock.data(), args.blockSize);
      appendOutput(frames);
      if (offset + frames == input.size() && remainingTailFrames > 0) {
        const size_t paddedFrames = args.blockSize - frames;
        const size_t retainedPadding = std::min(paddedFrames, remainingTailFrames);
        if (retainedPadding > 0) {
          const size_t start = frames;
          for (size_t i = 0; i < retainedPadding; ++i) {
            out.push_back(leftBlock[start + i]);
            out.push_back(rightBlock[start + i]);
          }
          remainingTailFrames -= retainedPadding;
        }
      }
    }
    std::fill(inBlock.begin(), inBlock.end(), 0.0f);
    while (remainingTailFrames > 0) {
      engine.processBlock(inBlock.data(), leftBlock.data(), rightBlock.data(), args.blockSize);
      const size_t frames = std::min<size_t>(args.blockSize, remainingTailFrames);
      appendOutput(frames);
      remainingTailFrames -= frames;
    }

    if (args.clipDebug) {
      std::cerr << ardor::formatClipDiagnostics(engine.takeClipDiagnostics()) << "\n";
    }
    writeStereo(args.output, out, inputRate);
    std::cerr << "Wrote " << args.output << "\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
  }
}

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
#include <netinet/in.h>
#include <sys/socket.h>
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

#if defined(ARDOR_HAS_UI)
#if defined(__linux__)
bool managerUpdateRequest(const std::string& method, const std::string& path,
                          const std::string& body, ardor::DeviceUpdateStatus& result,
                          std::string& error)
{
  const int socketFd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (socketFd < 0) { error = "Update service is unavailable"; return false; }
  timeval timeout{20, 0};
  setsockopt(socketFd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
  setsockopt(socketFd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(8080);
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (::connect(socketFd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
    ::close(socketFd); error = "Update service is unavailable"; return false;
  }
  std::string request = method + " " + path + " HTTP/1.0\r\nHost: 127.0.0.1\r\n"
    "X-Ardor-Device-UI: 1\r\nContent-Type: application/json\r\nContent-Length: "
    + std::to_string(body.size()) + "\r\n\r\n" + body;
  for (std::size_t sent = 0; sent < request.size();) {
    const auto count = ::send(socketFd, request.data() + sent, request.size() - sent, MSG_NOSIGNAL);
    if (count <= 0) { ::close(socketFd); error = "Could not contact update service"; return false; }
    sent += static_cast<std::size_t>(count);
  }
  std::string response;
  std::array<char, 4096> buffer{};
  for (;;) {
    const auto count = ::recv(socketFd, buffer.data(), buffer.size(), 0);
    if (count <= 0) break;
    response.append(buffer.data(), static_cast<std::size_t>(count));
  }
  ::close(socketFd);
  const auto headerEnd = response.find("\r\n\r\n");
  if (headerEnd == std::string::npos) { error = "Invalid response from update service"; return false; }
  const bool success = response.starts_with("HTTP/1.0 200") || response.starts_with("HTTP/1.0 202");
  try {
    const auto json = nlohmann::json::parse(response.substr(headerEnd + 4));
    result.state = json.value("state", "idle");
    result.enabled = json.value("enabled", false);
    result.installedVersion = json.value("installedVersion", std::string{});
    result.baseVersion = json.value("baseVersion", std::string{});
    result.errorMessage = json.value("errorMessage", std::string{});
    result.availableVersion.clear();
    if (json.contains("available") && json["available"].is_object()) {
      const auto& available = json["available"];
      result.availableVersion = available.value("version", std::string{});
      result.bundleSize = available.value("bundleSize", std::uint64_t{0});
      result.reflashRequired = available.value("reflashRequired", false);
      result.incompatibility = available.value("incompatibility", std::string{});
    }
    if (!success) error = result.errorMessage.empty() ? "Update request was rejected" : result.errorMessage;
    return success;
  } catch (const std::exception&) {
    error = "Invalid response from update service";
    return false;
  }
}
#else
bool managerUpdateRequest(const std::string&, const std::string&, const std::string&,
                          ardor::DeviceUpdateStatus&, std::string& error)
{
  error = "Updates are available on the pedal hardware";
  return false;
}
#endif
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

void publishRuntimeTelemetry(const std::filesystem::path& path,
                             const ardor::RuntimeTelemetry& telemetry)
{
  if (path.empty()) return;
  std::string error;
  if (ardor::writeRuntimeTelemetrySnapshot(path, telemetry, error)) return;
  static bool warningPrinted = false;
  if (!warningPrinted) {
    std::cerr << "Runtime telemetry export disabled: " << error << "\n";
    warningPrinted = true;
  }
}

void clearAudioReadyFile(const std::filesystem::path& path)
{
  if (path.empty()) return;
  std::error_code ec;
  std::filesystem::remove(path, ec);
}

void writeAudioReadyFile(const std::filesystem::path& path)
{
  if (path.empty()) return;
  std::error_code ec;
  if (!path.parent_path().empty()) {
    std::filesystem::create_directories(path.parent_path(), ec);
  }
  auto temporary = path;
  temporary += ".tmp";
  {
    std::ofstream output(temporary, std::ios::trunc);
    if (!output) return;
    output << "ready\n";
    output.flush();
    if (!output) return;
  }
  std::filesystem::rename(temporary, path, ec);
  if (ec) {
    std::filesystem::remove(temporary, ec);
  }
}

void waitForFirstAudioCallback(const ardor::MiniaudioBackend& backend)
{
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
  while (backend.callbackCount() == 0 && !backend.deviceStopped()
         && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
}

const char* replaceResultName(ardor::EngineReplaceResult result)
{
  switch (result) {
  case ardor::EngineReplaceResult::Activated:
    return "activated";
  case ardor::EngineReplaceResult::Busy:
    return "another replacement is already pending";
  case ardor::EngineReplaceResult::DeviceStopped:
    return "the audio device stopped";
  case ardor::EngineReplaceResult::TimedOut:
    return "the audio callback did not acknowledge the replacement within 2 seconds";
  }
  return "unknown replacement result";
}

enum class DeviceRecoveryResult {
  NotNeeded,
  Waiting,
  Restarted,
  Failed,
};

class DeviceRecoveryController {
public:
  bool pending() const { return pending_; }

  DeviceRecoveryResult service(ardor::MiniaudioBackend& backend,
                               ardor::PedalEngine& engine,
                               const ardor::RealtimeOptions& options)
  {
    if (!backend.deviceStopped()) {
      return DeviceRecoveryResult::NotNeeded;
    }

    const auto now = std::chrono::steady_clock::now();
    if (!pending_) {
      pending_ = true;
      attempts_ = 0;
      nextAttempt_ = now;
    }
    if (now < nextAttempt_) {
      return DeviceRecoveryResult::Waiting;
    }

    backend.stop();
    ++attempts_;
    std::cerr << "Attempting audio-device restart " << attempts_ << "/" << kMaxAttempts << "\n";
    if (backend.start(engine, options)) {
      pending_ = false;
      return DeviceRecoveryResult::Restarted;
    }
    if (attempts_ == kMaxAttempts) {
      pending_ = false;
      return DeviceRecoveryResult::Failed;
    }

    const auto delay = std::chrono::milliseconds(100 * (1 << (attempts_ - 1)));
    nextAttempt_ = now + delay;
    return DeviceRecoveryResult::Waiting;
  }

private:
  static constexpr int kMaxAttempts = 3;
  bool pending_ = false;
  int attempts_ = 0;
  std::chrono::steady_clock::time_point nextAttempt_{};
};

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

struct Args {
  bool offline = false;
  bool realtime = false;
  bool allowNonRealtime = false;
  bool alsaExclusive = false;
  bool allowDeviceResampling = false;
  bool parallelRigs = false;
  bool bypassNam = false;
  bool devices = false;
  uint32_t sampleRate = 48000;
  uint32_t blockSize = 64;
  size_t irSamples = 0;
  float tailSeconds = -1.0f;
  bool noTail = false;
  float inputGainDb = 0.0f;
  std::optional<float> inputReferenceLevelDbU;
  float outputGainDb = 0.0f;
  float safetyLimitDb = -1.0f;
  bool safetyLimiter = true;
  bool clipDebug = false;
  int captureDeviceIndex = -1;
  int playbackDeviceIndex = -1;
  int audioCpu = -1;
  int rigWorkerCpu = -1;
  int wdwDryWorkerCpu = -1;
  int wdwWetWorkerCpu = -1;
  uint32_t inputChannel = 0;
  ardor::OutputChannel outputChannel = ardor::OutputChannel::Both;
  std::filesystem::path preset;
  std::filesystem::path dataRoot = ".";
  std::filesystem::path runtimeDir;
  std::filesystem::path telemetryFile;
  std::filesystem::path audioReadyFile;
  bool presetSlotMode = false;
  int bank = 0;
  int slot = 0;
  std::vector<std::filesystem::path> controlDevices;
  std::filesystem::path midiDevice;
  int midiChannel = -1;
  int midiTunerCc = 20;
  std::filesystem::path expressionDevice;
  int expressionMinimumRaw = 0;
  int expressionMaximumRaw = 26400;
  float expressionSmoothing = 0.25f;
  float expressionDeadband = 0.002f;
  bool enableUi = false;
  std::filesystem::path model;
  std::filesystem::path ir;
  std::filesystem::path input;
  std::filesystem::path output;
};

bool parse(int argc, char** argv, Args& args)
{
  auto parseChannel = [](const std::string& value, uint32_t& channel) {
    if (value == "left" || value == "0") {
      channel = 0;
      return true;
    }
    if (value == "right" || value == "1") {
      channel = 1;
      return true;
    }
    return false;
  };

  try {
    for (int i = 1; i < argc; ++i) {
      const std::string a = argv[i];
      auto value = [&]() -> const char* {
        if (i + 1 >= argc) return nullptr;
        return argv[++i];
      };

      if (a == "--version") {
        std::cout << "ardor-pedal " << ARDOR_VERSION << " (" << ARDOR_COMMIT << ")\n";
        std::exit(0);
      } else if (a == "--offline") {
        args.offline = true;
      } else if (a == "--realtime") {
        args.realtime = true;
      } else if (a == "--allow-non-realtime") {
        args.allowNonRealtime = true;
      } else if (a == "--allow-device-resampling") {
        args.allowDeviceResampling = true;
      } else if (a == "--parallel-rigs" || a == "--parallel-dual-amp") {
        args.parallelRigs = true;
      } else if (a == "--devices") {
        args.devices = true;
      } else if (a == "--bypass-nam") {
        args.bypassNam = true;
      } else if (a == "--preset") {
        const char* v = value();
        if (!v) return false;
        args.preset = v;
      } else if (a == "--data-root") {
        const char* v = value();
        if (!v) return false;
        args.dataRoot = v;
      } else if (a == "--runtime-dir") {
        const char* v = value();
        if (!v) return false;
        args.runtimeDir = v;
      } else if (a == "--telemetry-file") {
        const char* v = value();
        if (!v) return false;
        args.telemetryFile = v;
      } else if (a == "--audio-ready-file") {
        const char* v = value();
        if (!v) return false;
        args.audioReadyFile = v;
      } else if (a == "--bank") {
        const char* v = value();
        if (!v) return false;
        args.bank = std::stoi(v);
        args.presetSlotMode = true;
      } else if (a == "--slot") {
        const char* v = value();
        if (!v) return false;
        args.slot = std::stoi(v);
        args.presetSlotMode = true;
      } else if (a == "--sample-rate") {
        const char* v = value();
        if (!v) return false;
        args.sampleRate = static_cast<uint32_t>(std::stoul(v));
      } else if (a == "--block-size") {
        const char* v = value();
        if (!v) return false;
        args.blockSize = static_cast<uint32_t>(std::stoul(v));
      } else if (a == "--alsa-exclusive") {
        args.alsaExclusive = true;
      } else if (a == "--ir-samples") {
        const char* v = value();
        if (!v) return false;
        args.irSamples = static_cast<size_t>(std::stoull(v));
      } else if (a == "--tail-seconds") {
        const char* v = value();
        if (!v) return false;
        args.tailSeconds = std::stof(v);
        if (!std::isfinite(args.tailSeconds) || args.tailSeconds < 0.0f) return false;
      } else if (a == "--no-tail") {
        args.noTail = true;
      } else if (a == "--input-gain-db") {
        const char* v = value();
        if (!v) return false;
        args.inputGainDb = std::stof(v);
      } else if (a == "--input-reference-dbu") {
        const char* v = value();
        if (!v) return false;
        const std::string text(v);
        size_t consumed = 0;
        const float level = std::stof(text, &consumed);
        if (consumed != text.size() || !std::isfinite(level) || level < -30.0f || level > 40.0f) return false;
        args.inputReferenceLevelDbU = level;
      } else if (a == "--output-gain-db") {
        const char* v = value();
        if (!v) return false;
        args.outputGainDb = std::stof(v);
      } else if (a == "--safety-limit-db") {
        const char* v = value();
        if (!v) return false;
        args.safetyLimitDb = std::stof(v);
      } else if (a == "--no-safety-limit") {
        args.safetyLimiter = false;
      } else if (a == "--clip-debug") {
        args.clipDebug = true;
      } else if (a == "--capture-device") {
        const char* v = value();
        if (!v) return false;
        args.captureDeviceIndex = std::stoi(v);
      } else if (a == "--playback-device") {
        const char* v = value();
        if (!v) return false;
        args.playbackDeviceIndex = std::stoi(v);
      } else if (a == "--audio-cpu") {
        const char* v = value();
        if (!v) return false;
        args.audioCpu = std::stoi(v);
      } else if (a == "--rig-worker-cpu" || a == "--dual-amp-worker-cpu") {
        const char* v = value();
        if (!v) return false;
        args.rigWorkerCpu = std::stoi(v);
      } else if (a == "--wdw-dry-worker-cpu") {
        const char* v = value();
        if (!v) return false;
        args.wdwDryWorkerCpu = std::stoi(v);
      } else if (a == "--wdw-wet-worker-cpu") {
        const char* v = value();
        if (!v) return false;
        args.wdwWetWorkerCpu = std::stoi(v);
      } else if (a == "--input-channel") {
        const char* v = value();
        if (!v || !parseChannel(v, args.inputChannel)) return false;
      } else if (a == "--output-channel") {
        const char* v = value();
        if (!v) return false;
        const std::string channel = v;
        if (channel == "both") args.outputChannel = ardor::OutputChannel::Both;
        else if (channel == "left") args.outputChannel = ardor::OutputChannel::Left;
        else if (channel == "right") args.outputChannel = ardor::OutputChannel::Right;
        else return false;
      } else if (a == "--control-device") {
        const char* v = value();
        if (!v) return false;
        args.controlDevices.emplace_back(v);
      } else if (a == "--midi-device") {
        const char* v = value();
        if (!v) return false;
        args.midiDevice = v;
      } else if (a == "--midi-channel") {
        const char* v = value();
        if (!v) return false;
        const std::string channel = v;
        if (channel == "omni") {
          args.midiChannel = -1;
        } else {
          const int oneBased = std::stoi(channel);
          if (oneBased < 1 || oneBased > 16) return false;
          args.midiChannel = oneBased - 1;
        }
      } else if (a == "--midi-tuner-cc") {
        const char* v = value();
        if (!v) return false;
        args.midiTunerCc = std::stoi(v);
      } else if (a == "--expression-device") {
        const char* v = value();
        if (!v) return false;
        args.expressionDevice = v;
      } else if (a == "--expression-min-raw") {
        const char* v = value();
        if (!v) return false;
        args.expressionMinimumRaw = std::stoi(v);
      } else if (a == "--expression-max-raw") {
        const char* v = value();
        if (!v) return false;
        args.expressionMaximumRaw = std::stoi(v);
      } else if (a == "--expression-smoothing") {
        const char* v = value();
        if (!v) return false;
        args.expressionSmoothing = std::stof(v);
      } else if (a == "--expression-deadband") {
        const char* v = value();
        if (!v) return false;
        args.expressionDeadband = std::stof(v);
#if defined(ARDOR_HAS_UI)
      } else if (a == "--ui") {
        args.enableUi = true;
#endif
      } else if (a == "--model") {
        const char* v = value();
        if (!v) return false;
        args.model = v;
      } else if (a == "--ir") {
        const char* v = value();
        if (!v) return false;
        args.ir = v;
      } else if (a == "--input") {
        const char* v = value();
        if (!v) return false;
        args.input = v;
      } else if (a == "--output") {
        const char* v = value();
        if (!v) return false;
        args.output = v;
      } else {
        return false;
      }
    }
  } catch (const std::exception&) {
    return false;
  }

  if (!args.preset.empty() && args.bypassNam) {
    return false;
  }

  if (args.presetSlotMode && (args.bank < 0 || args.bank >= 100 || args.slot < 0 || args.slot >= 4)) {
    return false;
  }

  if (args.sampleRate != 48000) {
    return false;
  }
  if (args.blockSize == 0) {
    return false;
  }
  if (args.midiTunerCc < 0 || args.midiTunerCc > 127
      || args.expressionMaximumRaw <= args.expressionMinimumRaw
      || !std::isfinite(args.expressionSmoothing)
      || args.expressionSmoothing <= 0.0f
      || args.expressionSmoothing > 1.0f
      || !std::isfinite(args.expressionDeadband)
      || args.expressionDeadband < 0.0f
      || args.expressionDeadband > 1.0f) {
    return false;
  }
  if (args.audioCpu < -1 || args.rigWorkerCpu < -1
      || args.wdwDryWorkerCpu < -1 || args.wdwWetWorkerCpu < -1
      || (args.parallelRigs
          && (args.audioCpu < 0 || args.rigWorkerCpu < 0
              || args.audioCpu == args.rigWorkerCpu))
      || (!args.parallelRigs && args.rigWorkerCpu >= 0)) {
    return false;
  }

  if (args.alsaExclusive && (args.offline || (!args.realtime && !args.devices))) return false;
  if (args.devices) return true;
  if (args.offline) {
    if (!args.preset.empty() || args.presetSlotMode) {
      return !args.input.empty() && !args.output.empty();
    }
    return !args.ir.empty() && !args.input.empty() && !args.output.empty() && (args.bypassNam || !args.model.empty());
  }
  if (args.realtime) {
    if (!args.preset.empty() || args.presetSlotMode) {
      return true;
    }
    return !args.ir.empty() && !args.model.empty();
  }
  return false;
}

float dbToGain(float db)
{
  return std::pow(10.0f, db / 20.0f);
}

const ardor::PresetBlock* findPresetBlock(
  const std::vector<ardor::PresetBlock>& blocks, std::string_view id)
{
  for (const auto& block : blocks) {
    if (block.id == id) return &block;
    for (const auto& lane : block.lanes) {
      if (const auto* nested = findPresetBlock(lane, id)) return nested;
    }
  }
  return nullptr;
}

ardor::PresetBlock* findPresetBlock(
  std::vector<ardor::PresetBlock>& blocks, std::string_view id)
{
  for (auto& block : blocks) {
    if (block.id == id) return &block;
    for (auto& lane : block.lanes) {
      if (auto* nested = findPresetBlock(lane, id)) return nested;
    }
  }
  return nullptr;
}

const ardor::PresetBlock* findPresetBlock(const ardor::Preset& preset, std::string_view id)
{
  if (const auto* block = findPresetBlock(preset.blocks, id)) return block;
  if (!preset.wdw) return nullptr;
  if (const auto* block = findPresetBlock(preset.wdw->dry.blocks, id)) return block;
  return findPresetBlock(preset.wdw->wet.blocks, id);
}

ardor::PresetBlock* findPresetBlock(ardor::Preset& preset, std::string_view id)
{
  if (auto* block = findPresetBlock(preset.blocks, id)) return block;
  if (!preset.wdw) return nullptr;
  if (auto* block = findPresetBlock(preset.wdw->dry.blocks, id)) return block;
  return findPresetBlock(preset.wdw->wet.blocks, id);
}

bool applyPresetParameterValue(
  ardor::PedalEngine& engine, const ardor::Preset& preset,
  const std::string& blockId, const std::string& parameter, float value,
  bool requireEnabled)
{
  const auto* block = findPresetBlock(preset, blockId);
  if (block == nullptr || (requireEnabled && !block->enabled)) return false;
  if (block->type == "mod" || block->type == "delay" || block->type == "reverb") {
    return engine.setDaisyParameter(block->id, parameter, value);
  }
  if (block->type == "eq" && ardor::isConsoleEqMode(block->params)) {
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

bool applyExpressionPosition(
  ardor::PedalEngine& engine, const ardor::Preset& preset, float position)
{
  if (!preset.expression.has_value()) return true;
  const auto& assignment = *preset.expression;
  return applyPresetParameterValue(
    engine, preset, assignment.blockId, assignment.parameter,
    ardor::expressionValueAt(assignment, position), true);
}

bool applyPresetMidiValue(
  ardor::PedalEngine& engine, const ardor::Preset& preset,
  const ardor::PresetMidiValue& mapped)
{
  const auto& action = mapped.action;
  const auto* block = findPresetBlock(preset, action.blockId);
  if (block == nullptr) return false;
  if (action.target == ardor::PresetMidiTargetType::BlockEnabled) {
    return engine.setBlockEnabled(block->id, mapped.value >= 0.5f);
  }
  // Parameter mappings intentionally remain live even when a scene has just
  // bypassed the block; the new target is ready when that block is enabled.
  return applyPresetParameterValue(
    engine, preset, action.blockId, action.parameter, mapped.value, false);
}

std::optional<std::size_t> sceneTargetIndex(
  const ardor::Preset& preset, const std::string& blockId, const std::string& parameter,
  ardor::PresetSceneTargetType type)
{
  if (!preset.sceneSet) return std::nullopt;
  const auto& targets = preset.sceneSet->scenes[0].targets;
  const auto found = std::find_if(targets.begin(), targets.end(), [&](const auto& target) {
    return target.target == type && target.blockId == blockId
      && (type == ardor::PresetSceneTargetType::BlockEnabled
          || target.parameter == parameter);
  });
  if (found == targets.end()) return std::nullopt;
  return static_cast<std::size_t>(std::distance(targets.begin(), found));
}

std::optional<float> sceneParameterValue(
  const ardor::PresetScene& scene, const std::string& blockId, const std::string& parameter)
{
  const auto found = std::find_if(scene.targets.begin(), scene.targets.end(),
    [&](const auto& target) {
      return target.target == ardor::PresetSceneTargetType::Parameter
        && target.blockId == blockId && target.parameter == parameter;
    });
  if (found == scene.targets.end() || !found->value.is_number()) return std::nullopt;
  return found->value.get<float>();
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

} // namespace

int main(int argc, char** argv)
{
  try {
    Args args;
    if (!parse(argc, argv, args)) {
      std::cerr << "Usage:\n"
                << "  pedal-poc --devices [--alsa-exclusive]\n"
                << "  pedal-poc --offline --preset preset.json --data-root data --input dry.wav --output wet.wav\n"
                << "  pedal-poc --offline --data-root data --bank 0 --slot 0 --input dry.wav --output wet.wav\n"
                << "  pedal-poc --offline --ir cab.wav --input dry.wav --output wet.wav (--model amp.nam | --bypass-nam)\n"
                << "            [--tail-seconds N | --no-tail]\n"
                << "  pedal-poc --realtime --preset preset.json --data-root data [--sample-rate 48000] [--block-size 64]\n"
                << "  pedal-poc --realtime --data-root data --bank 0 --slot 0 [--sample-rate 48000] [--block-size 64]\n"
                << "  pedal-poc --realtime --model amp.nam --ir cab.wav [--sample-rate 48000] [--block-size 64]\n"
                << "            [--allow-non-realtime] (development only)\n"
                << "            [--allow-device-resampling] (development only)\n"
                << "            [--alsa-exclusive] (request exclusive ALSA capture and playback)\n"
                << "            [--parallel-rigs] [--audio-cpu N] [--rig-worker-cpu N]\n"
                << "            [--wdw-dry-worker-cpu N] [--wdw-wet-worker-cpu N]\n"
                << "            [--capture-device N] [--playback-device N] [--input-channel left|right]\n"
                << "            [--output-channel both|left|right] [--ir-samples N]\n"
                << "            [--telemetry-file /run/ardor-pedal.telemetry]\n"
                << "            [--runtime-dir /run/ardor-pedal]\n"
                << "            [--audio-ready-file /run/ardor-pedal.ready]\n"
                << "            [--input-gain-db DB] [--output-gain-db DB]\n"
                << "            [--input-reference-dbu DBU] (enables NAM input calibration)\n"
                << "            [--safety-limit-db DB] [--no-safety-limit]\n"
                << "            [--clip-debug] (per-stage peak/overload diagnostics)\n"
                << "            [--control-device /dev/input/eventX]...\n"
                << "            [--midi-device /dev/ttyAMA4] [--midi-channel omni|1..16]\n"
                << "            [--midi-tuner-cc 0..127]\n"
                << "            [--expression-device auto|PATH]\n"
                << "            [--expression-min-raw N] [--expression-max-raw N]\n"
                << "            [--expression-smoothing 0..1] [--expression-deadband 0..1]\n"
                << "            [--ui]\n";
      return 2;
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
      try {
        activePreset = store.load({args.bank, args.slot}, &activePresetRevision);
        initialPresetLoaded = ardor::applyPreset(*liveEngine, activePreset, args.dataRoot, loadOptions, loadError);
      } catch (const std::exception& e) {
        loadError = e.what();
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
        for (int offset = 1; offset < 4 && !initialPresetLoaded; ++offset) {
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
      const std::filesystem::path runtimeDir = args.runtimeDir.empty()
        ? ardor::defaultRuntimeDir(args.dataRoot) : args.runtimeDir;
      clearAudioReadyFile(args.audioReadyFile);
      ardor::MiniaudioBackend backend;
      if (!backend.start(*liveEngine, options)) {
        std::cerr << "Failed to start realtime audio";
        if (!backend.lastError().empty()) std::cerr << ": " << backend.lastError();
        std::cerr << "\n";
        return 1;
      }
      waitForFirstAudioCallback(backend);
      writeAudioReadyFile(args.audioReadyFile);
      ardor::AsyncPresetPreparer presetPreparer;
      DeviceRecoveryController deviceRecovery;
      managerPreview = std::make_unique<ardor::PreviewSession>(args.dataRoot, loadOptions, runtimeDir);

      ardor::ControlState controls{args.slot, 80};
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
        ardor::loadBankFromStore(uiState, store, args.bank);
        // The engine was loaded immediately above. Reflect that state in the
        // UI without queuing the same preset for another audio-engine swap.
        ardor::synchronizePresetSelection(uiState, static_cast<std::size_t>(args.slot));
        if (initialPresetLoaded) {
          ardor::replaceActivePreset(uiState, activePreset);
          uiState.bank.presets[uiState.activePreset].storedRevision = activePresetRevision;
        }
        if (initialPresetFallback) {
          ardor::setUiStatus(uiState, "Requested preset unavailable; fallback preset active", true);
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
            if (!ardor::previewIsSynchronized(uiState) || uiState.dirty) {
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
        });
        if (sceneLayerActive && activePreset.sceneSet) ardor::enterScenesMode(uiState);
        ui->build(lv_screen_active(), uiState);
        claimOverlay = std::make_unique<ardor::CloudClaimOverlay>(args.dataRoot);
      }
#endif

      ardor::RuntimeState runtime;
      uint64_t previousCallbacks = 0;
      uint64_t previousOverBudget = 0;
      double previousTotalProcessingMs = 0.0;
      uint64_t previousNonFiniteBlocks = 0;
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
      while (running && !audioRestartRequested.load(std::memory_order_relaxed)) {
#if defined(ARDOR_HAS_UI)
        if (restorePresetAfterLoopClose && !looperController.sessionLocked()
            && loopReturnPreset) {
          auto activationPreset = *loopReturnPreset;
          if (activationPreset.sceneSet && !loopReturnSceneId.empty())
            activationPreset.sceneSet->defaultSceneId = loopReturnSceneId;
          interruptManagerPreview("The active preset is changing");
          const auto activation = ardor::prepareAndActivateDraft(
            liveEngine, activationPreset, args.dataRoot, loadOptions,
            static_cast<float>(controls.masterVolume) / 100.0f,
            [&](ardor::PedalEngine& prepared) { return backend.replaceEngine(prepared); });
          if (activation.activated()) {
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
          } else if (activation.replacementResult != ardor::EngineReplaceResult::Busy) {
            restorePresetAfterLoopClose = false;
            ardor::setUiStatus(uiState, "Could not restore preset after loop: "
                                         + (activation.error.empty()
                                              ? std::string{replaceResultName(activation.replacementResult)}
                                              : activation.error), true);
          }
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

        if (requestedLoopLoadId) {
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
        if (backend.deviceStopped()) {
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
            std::cerr << "Audio-device restart failed after bounded retries\n";
#if defined(ARDOR_HAS_UI)
            if (args.enableUi && ui) {
              ardor::setUiStatus(uiState, "Audio restart failed", true);
            }
#endif
            return 1;
          }
          if (recoveryResult == DeviceRecoveryResult::Restarted) {
            waitForFirstAudioCallback(backend);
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
          if (const auto* pendingPreview = ardor::pendingStructuralPreview(uiState)) {
            std::vector<ardor::AsyncPresetRequest> superseded;
            presetPreparer.cancelPending(&superseded);
            publishSupersededRequests(superseded);
            const auto operation = pendingPreview->operation;
            const auto blockCount = uiState.bank.presets[uiState.activePreset].blocks.size();
            const auto preparationStarted = std::chrono::steady_clock::now();
            std::optional<std::chrono::steady_clock::time_point> activationStarted;
            auto previewPreset = ardor::activePresetToPreset(uiState);
            const auto authoredDefault = previewPreset.sceneSet ? previewPreset.sceneSet->defaultSceneId : std::string{};
            if (previewPreset.sceneSet) {
              const auto identity = liveEngine->sceneTransitionTelemetry().destinationIdentity;
              for (const auto& scene : previewPreset.sceneSet->scenes) {
                if (ardor::sceneIdentity(scene.id) == identity) previewPreset.sceneSet->defaultSceneId = scene.id;
              }
            }
            interruptManagerPreview("The active preset is changing");
            const auto activation = ardor::prepareAndActivateDraft(
              liveEngine, previewPreset, args.dataRoot,
              loadOptions, static_cast<float>(controls.masterVolume) / 100.0f,
              [&](ardor::PedalEngine& prepared) {
                activationStarted = std::chrono::steady_clock::now();
                return backend.replaceEngine(prepared);
              });
            const auto completedAt = std::chrono::steady_clock::now();
            const auto preparationMs = std::chrono::duration<double, std::milli>(
              (activationStarted.has_value() ? *activationStarted : completedAt) - preparationStarted).count();
            const auto activationMs = activationStarted.has_value()
              ? std::chrono::duration<double, std::milli>(completedAt - *activationStarted).count() : 0.0;
            const auto totalMs = std::chrono::duration<double, std::milli>(
              completedAt - preparationStarted).count();
            std::cerr << std::fixed << std::setprecision(1)
                      << "Live chain preview operation='" << operation << "' bank=" << activeSelection.bank
                      << " slot=" << activeSelection.slot << " blocks=" << blockCount
                      << " prepare_ms=" << preparationMs << " activate_ms=" << activationMs
                      << " total_ms=" << totalMs << " result="
                      << (activation.activated() ? "activated" : "rejected") << "\n" << std::defaultfloat;
            if (totalMs > 500.0) {
              std::cerr << "Slow live chain preview: " << totalMs << "ms operation='" << operation << "'\n";
            }
            if (activation.activated()) {
              managerControlAltered = false;
              managerPerformanceTargets.clear();
              runtime.changePreset();
              liveEngine->setEffectsBypassed(runtime.effectsBypassed());
              if (previewPreset.sceneSet) previewPreset.sceneSet->defaultSceneId = authoredDefault;
              activePreset = std::move(previewPreset);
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
              const std::string reason = activation.error.empty()
                ? replaceResultName(activation.replacementResult) : activation.error;
              std::cerr << "Live chain preview failed: " << reason << "\n";
              ardor::failStructuralPreview(uiState, reason);
            }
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
        if (now >= nextRuntimeCommandPoll) {
          nextRuntimeCommandPoll = now + std::chrono::milliseconds(25);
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
        const int nextBank = requestedBank.exchange(-1, std::memory_order_relaxed);
        const int nextSlot = requestedSlot.exchange(-1, std::memory_order_relaxed);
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

        while (auto prepared = presetPreparer.pollResult()) {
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
          if (!applyId.empty()) {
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
          if (tunerMode) {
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

          interruptManagerPreview("The active preset is changing");
          std::unique_ptr<ardor::PedalEngine> retiredEngine;
          const auto activation = ardor::activatePreparedPreset(
            liveEngine, activeSelection, std::move(prepared->engine), prepared->selection,
            static_cast<float>(controls.masterVolume) / 100.0f,
            [&](ardor::PedalEngine& candidate) { return backend.replaceEngine(candidate); },
            &retiredEngine);
          presetPreparer.retireEngine(std::move(retiredEngine));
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
          if (nonFiniteBlocks != previousNonFiniteBlocks) {
            previousNonFiniteBlocks = nonFiniteBlocks;
            const auto blockId = liveEngine->firstNonFiniteBlockId();
            const std::string message = "DSP fault: " + (blockId.empty() ? std::string{"unnamed block"} : blockId);
            std::cerr << message << "\n";
            // Prepare and swap a clean program from the control thread. Never
            // reset a potentially large effect state from the audio callback.
            requestedBank.store(args.bank, std::memory_order_relaxed);
            requestedSlot.store(args.slot, std::memory_order_relaxed);
#if defined(ARDOR_HAS_UI)
            if (args.enableUi && ui) {
              ardor::setUiStatus(uiState, message, true);
            }
#endif
          }
          const auto recentAverageMs = ardor::recentCallbackAverageMs(
            previousCallbacks, previousTotalProcessingMs,
            stats.callbacks, stats.totalProcessingMs, stats.averageMs);
          runtime.observeRealtimeStats(previousCallbacks, stats.callbacks, previousOverBudget, stats.overBudget);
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
          std::cerr << ardor::formatRuntimeTelemetry(telemetry) << "\n";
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
      backend.stop();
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
      waitForFirstAudioCallback(backend);
      writeAudioReadyFile(args.audioReadyFile);

      DeviceRecoveryController deviceRecovery;
      ardor::RuntimeState runtime;
      uint64_t previousCallbacks = 0;
      uint64_t previousOverBudget = 0;
      double previousTotalProcessingMs = 0.0;
      uint64_t previousNonFiniteBlocks = 0;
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
            waitForFirstAudioCallback(backend);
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
        if (nonFiniteBlocks != previousNonFiniteBlocks) {
          previousNonFiniteBlocks = nonFiniteBlocks;
          const auto blockId = engine.firstNonFiniteBlockId();
          std::cerr << "DSP fault: " << (blockId.empty() ? "unnamed block" : blockId) << "\n";
        }
        const auto recentAverageMs = ardor::recentCallbackAverageMs(
          previousCallbacks, previousTotalProcessingMs,
          stats.callbacks, stats.totalProcessingMs, stats.averageMs);
        runtime.observeRealtimeStats(previousCallbacks, stats.callbacks, previousOverBudget, stats.overBudget);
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

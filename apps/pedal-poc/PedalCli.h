#pragma once

#include "audio/MiniaudioBackend.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ardor {

struct PedalCliArgs {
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
  OutputChannel outputChannel = OutputChannel::Both;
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

// Parses pedal-poc command-line flags without exiting the process. Sets
// `versionRequested` to true and returns true if `--version` was passed.
bool parsePedalCliArgs(int argc, const char* const* argv, PedalCliArgs& args,
                       bool hasUi, bool& versionRequested);

std::string pedalCliUsage();

} // namespace ardor

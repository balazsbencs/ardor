#include "PedalCli.h"

#include <cmath>
#include <exception>
#include <string>

namespace ardor {

bool parsePedalCliArgs(int argc, const char* const* argv, PedalCliArgs& args,
                       bool hasUi, bool& versionRequested)
{
  versionRequested = false;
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
        versionRequested = true;
        return true;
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
        if (consumed != text.size() || !std::isfinite(level) || level < -30.0f || level > 40.0f) {
          return false;
        }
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
        if (channel == "both") args.outputChannel = OutputChannel::Both;
        else if (channel == "left") args.outputChannel = OutputChannel::Left;
        else if (channel == "right") args.outputChannel = OutputChannel::Right;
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
      } else if (a == "--ui" && hasUi) {
        args.enableUi = true;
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

  if (args.presetSlotMode
      && (args.bank < 0 || args.bank >= 100 || args.slot < 0 || args.slot >= 4)) {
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
    return !args.ir.empty() && !args.input.empty() && !args.output.empty()
      && (args.bypassNam || !args.model.empty());
  }
  if (args.realtime) {
    if (!args.preset.empty() || args.presetSlotMode) {
      return true;
    }
    return !args.ir.empty() && !args.model.empty();
  }
  return false;
}

std::string pedalCliUsage()
{
  return
    "Usage:\n"
    "  pedal-poc --devices [--alsa-exclusive]\n"
    "  pedal-poc --offline --preset preset.json --data-root data --input dry.wav --output wet.wav\n"
    "  pedal-poc --offline --data-root data --bank 0 --slot 0 --input dry.wav --output wet.wav\n"
    "  pedal-poc --offline --ir cab.wav --input dry.wav --output wet.wav (--model amp.nam | --bypass-nam)\n"
    "            [--tail-seconds N | --no-tail]\n"
    "  pedal-poc --realtime --preset preset.json --data-root data [--sample-rate 48000] [--block-size 64]\n"
    "  pedal-poc --realtime --data-root data --bank 0 --slot 0 [--sample-rate 48000] [--block-size 64]\n"
    "  pedal-poc --realtime --model amp.nam --ir cab.wav [--sample-rate 48000] [--block-size 64]\n"
    "            [--allow-non-realtime] (development only)\n"
    "            [--allow-device-resampling] (development only)\n"
    "            [--alsa-exclusive] (Linux: bypass PulseAudio/PipeWire via ALSA)\n"
    "            [--parallel-rigs] [--audio-cpu N] [--rig-worker-cpu N]\n"
    "            [--wdw-dry-worker-cpu N] [--wdw-wet-worker-cpu N]\n"
    "            [--capture-device N] [--playback-device N] [--input-channel left|right]\n"
    "            [--output-channel both|left|right] [--ir-samples N]\n"
    "            [--telemetry-file /run/ardor-pedal.telemetry]\n"
    "            [--runtime-dir /run/ardor-pedal]\n"
    "            [--audio-ready-file /run/ardor-pedal.ready]\n"
    "            [--input-gain-db DB] [--output-gain-db DB]\n"
    "            [--input-reference-dbu DBU] (enables NAM input calibration)\n"
    "            [--safety-limit-db DB] [--no-safety-limit]\n"
    "            [--clip-debug] (per-stage peak/overload diagnostics)\n"
    "            [--control-device /dev/input/eventX]...\n"
    "            [--midi-device /dev/ttyAMA4] [--midi-channel omni|1..16]\n"
    "            [--midi-tuner-cc 0..127]\n"
    "            [--expression-device auto|PATH]\n"
    "            [--expression-min-raw N] [--expression-max-raw N]\n"
    "            [--expression-smoothing 0..1] [--expression-deadband 0..1]\n"
    "            [--ui]\n";
}

} // namespace ardor

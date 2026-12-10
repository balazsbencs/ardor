#include "audio/EngineLoader.h"
#include "audio/WdwRoutingBuilder.h"

#include "audio/WavIo.h"

#include "daisyfx/DaisyFxCatalog.h"
#include "daisyfx/DaisyFxProcessor.h"
#include "daisyfx/pog3/Pog3Parameters.h"
#include "dsp/DualAmpProcessor.h"
#include "dsp/DualRigProcessor.h"
#include "dynamics/CompressorProcessor.h"
#include "dynamics/NoiseGateProcessor.h"
#include "equalizer/EqParameters.h"
#include "preset/ScenePlan.h"
#include "wah/WahProcessor.h"

#include <cmath>
#include <atomic>
#include <chrono>
#include <exception>
#include <filesystem>
#include <utility>

namespace ardor {

namespace {

std::atomic<std::uint64_t> nextSceneGeneration{
  static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
    std::chrono::system_clock::now().time_since_epoch()).count())};

template<class Block>
void inspectPogBlocks(const std::vector<Block>& blocks, std::size_t& count, bool& split)
{
  for (const auto& block : blocks) {
    if (block.type == "mod" && block.params.value("mode", std::string{}) == "pog3") ++count;
    split = split || block.type == "dualAmp" || block.type == "dualRig";
    for (const auto& lane : block.lanes) inspectPogBlocks(lane, count, split);
  }
}

bool validatePogTopology(const ChainPlan& plan, std::string& error)
{
  std::size_t count = 0; bool split = false;
  inspectPogBlocks(plan.blocks, count, split);
  if (count > 1 || (count && split)) {
    error = "Poly Octave 3 supports one block in a serial chain with standalone NAM";
    return false;
  }
  return true;
}

bool validatePogRouting(const Preset& preset, std::string& error)
{
  std::size_t count = 0; bool split = false;
  inspectPogBlocks(preset.blocks, count, split);
  if (preset.wdw) {
    inspectPogBlocks(preset.wdw->dry.blocks, count, split);
    inspectPogBlocks(preset.wdw->wet.blocks, count, split);
  }
  if (count > 1 || (count && (split || preset.routing != "serial"))) {
    error = "Poly Octave 3 supports one block in a serial chain with standalone NAM";
    return false;
  }
  return true;
}

const char* statusName(ChainBlockStatus status)
{
  switch (status) {
  case ChainBlockStatus::Ready:
    return "ready";
  case ChainBlockStatus::MissingAsset:
    return "missing asset";
  case ChainBlockStatus::Unsupported:
    return "unsupported";
  case ChainBlockStatus::Disabled:
    return "disabled";
  }
  return "unknown";
}

} // namespace

namespace {

bool validateLoadOptions(const EngineLoadOptions& options, std::string& error)
{
  if (options.sampleRate != 48000) {
    error = "the pedal engine requires a 48000 Hz sample rate";
    return false;
  }
  if (options.blockSize == 0) {
    error = "audio block size must be greater than zero";
    return false;
  }
  if (options.inputReferenceLevelDbU
      && !std::isfinite(*options.inputReferenceLevelDbU)) {
    error = "input reference level must be finite";
    return false;
  }
  return true;
}

// Preset assets are resolved from a single data root before they reach any
// file-backed DSP component. Canonicalizing both sides makes the check
// resistant to traversal and symlink escapes; a lexical prefix check alone
// would accept a path such as dataRoot/assets/link -> /etc/passwd.
bool validateAssetPath(const std::filesystem::path& assetPath,
                       const EngineLoadOptions& options, std::string& error,
                       std::filesystem::path* resolvedPath = nullptr)
{
  if (assetPath.empty()) {
    error = "asset path is empty";
    return false;
  }
  if (options.assetRoot.empty()) {
    // applyChainPlan()/prepareRuntimeChain() are also used by offline tools
    // that intentionally provide already-resolved paths. Preset activation
    // always supplies assetRoot below, so production user-selected assets
    // never take this compatibility path.
    std::error_code directEc;
    const auto canonicalAsset = std::filesystem::canonical(assetPath, directEc);
    if (!directEc && std::filesystem::is_regular_file(canonicalAsset, directEc) && !directEc) {
      if (resolvedPath != nullptr) *resolvedPath = canonicalAsset;
    } else if (resolvedPath != nullptr) {
      // Keep the low-level/offline API's historical failure behavior for
      // missing assets; the eventual reader reports the useful load error.
      *resolvedPath = assetPath;
    }
    return true;
  }

  std::error_code ec;
  const auto canonicalRoot = std::filesystem::canonical(options.assetRoot, ec);
  if (ec || !std::filesystem::is_directory(canonicalRoot, ec) || ec) {
    error = "configured asset root is unavailable: " + options.assetRoot.string();
    return false;
  }
  const auto canonicalAsset = std::filesystem::canonical(assetPath, ec);
  if (ec || !std::filesystem::is_regular_file(canonicalAsset, ec) || ec) {
    error = "asset is not a regular file: " + assetPath.string();
    return false;
  }

  const auto relative = canonicalAsset.lexically_relative(canonicalRoot);
  const auto first = relative.begin();
  if (relative.empty() || first == relative.end() || *first == "..") {
    error = "asset path escapes configured data root: " + assetPath.string();
    return false;
  }
  if (resolvedPath != nullptr) *resolvedPath = canonicalAsset;
  return true;
}

// Return the directory-entry spelling of a confined asset. The caller's
// assetPath is used only to locate and compare the canonical target; the path
// forwarded to a file-backed DSP component comes from the trusted directory
// iterator instead of from the preset/command-line value.
bool resolveConfinedAssetPath(const std::filesystem::path& assetPath,
                              const EngineLoadOptions& options, std::string& error,
                              std::filesystem::path& resolvedPath)
{
  if (options.assetRoot.empty()) {
    error = "configured asset root is required for file-backed effects";
    return false;
  }
  if (assetPath.empty()) {
    error = "asset path is empty";
    return false;
  }

  std::error_code ec;
  const auto canonicalRoot = std::filesystem::canonical(options.assetRoot, ec);
  if (ec || !std::filesystem::is_directory(canonicalRoot, ec) || ec) {
    error = "configured asset root is unavailable: " + options.assetRoot.string();
    return false;
  }
  const auto canonicalAsset = std::filesystem::canonical(assetPath, ec);
  if (ec || !std::filesystem::is_regular_file(canonicalAsset, ec) || ec) {
    error = "asset is not a regular file: " + assetPath.string();
    return false;
  }

  const auto relative = canonicalAsset.lexically_relative(canonicalRoot);
  const auto first = relative.begin();
  if (relative.empty() || first == relative.end() || *first == "..") {
    error = "asset path escapes configured data root: " + assetPath.string();
    return false;
  }

  std::filesystem::recursive_directory_iterator iterator(
    canonicalRoot, std::filesystem::directory_options::skip_permission_denied, ec);
  const std::filesystem::recursive_directory_iterator end;
  for (; iterator != end; iterator.increment(ec)) {
    if (ec) {
      ec.clear();
      continue;
    }
    std::error_code entryEc;
    if (!iterator->is_regular_file(entryEc) || entryEc) continue;
    const auto entryCanonical = std::filesystem::canonical(iterator->path(), entryEc);
    if (!entryEc && entryCanonical == canonicalAsset) {
      resolvedPath = iterator->path();
      return true;
    }
  }

  error = "asset could not be resolved within configured data root: " + assetPath.string();
  return false;
}

WdwRoutingBuildOptions wdwBuildOptions(const EngineLoadOptions& options,
                                       const WdwRouting& routing)
{
  WdwRoutingBuildOptions result;
  result.engine = options;
  result.dryWorkerCpu = options.wdwDryWorkerCpu;
  result.wetWorkerCpu = options.wdwWetWorkerCpu;
  result.program.audioCpu = options.wdwAudioCpu;
  result.program.executor.pipelineSlots = options.wdwPipelineSlots == 0
    ? 3 : options.wdwPipelineSlots;
  result.program.executor.mode = options.parallelRigs
    ? WdwPairExecutionMode::Pipelined : WdwPairExecutionMode::Direct;
  result.program.mix = {
    dbToGain(std::clamp(routing.dry.levelDb, -60.0f, 12.0f)),
    std::clamp(routing.dry.pan, -1.0f, 1.0f),
    routing.dry.enabled,
    dbToGain(std::clamp(routing.wet.levelDb, -60.0f, 12.0f)),
    std::clamp(routing.wet.width, 0.0f, 1.0f),
    routing.wet.enabled,
  };
  return result;
}

bool validateDaisyParameters(const ChainBlockPlan& block, std::string& error)
{
  if (block.type == "mod" && block.params.value("mode", std::string{}) == "pog3") {
    pog3::Configuration configuration;
    if (!pog3::parseConfiguration(block.params, configuration, error)) return false;
    if (!pog3::kExperimentalFreezeEnabled && pog3::choiceIndex(
          configuration.base[pog3::index(pog3::Parameter::ExpressionMode)], 7) >= 5) {
      error = "Freeze modes are not available in Poly Octave 3"; return false;
    }
  }
  const auto* descriptor = findDaisyFxDescriptor(block.type, block.params.value("mode", ""));
  if (!descriptor) {
    error = "unsupported Daisy effect: " + block.type + "/" + block.params.value("mode", "");
    return false;
  }
  for (const auto& parameter : descriptor->params) {
    const auto it = block.params.find(parameter.key);
    if (it != block.params.end() && (!it->is_number() || !std::isfinite(it->get<float>()))) {
      error = "Daisy parameter must be finite: " + parameter.key;
      return false;
    }
  }
  return true;
}

bool namSlimmableSize(const ChainBlockPlan& block, float& size, std::string& error)
{
  // SlimmableContainer uses 0 for its smallest (nano) submodel and 1 for its
  // full submodel. Presets without an explicit preference retain the historic
  // full-model behavior.
  size = 1.0f;
  const auto useNano = block.params.find("useNano");
  if (useNano != block.params.end()) {
    if (!useNano->is_boolean()) {
      error = "NAM Use nano model must be a boolean";
      return false;
    }
    size = useNano->get<bool>() ? 0.0f : 1.0f;
    return true;
  }

  // Compatibility for presets created by the short-lived numeric Quality
  // control. New writes use the explicit boolean above.
  const auto it = block.params.find("quality");
  if (it == block.params.end()) {
    return true;
  }
  if (!it->is_number() || !std::isfinite(it->get<float>())) {
    error = "NAM Quality must be finite";
    return false;
  }
  size = it->get<float>();
  if (size < 0.0f || size > 1.0f) {
    error = "NAM Quality must be between 0 and 1";
    return false;
  }
  return true;
}

bool namInputMode(const ChainBlockPlan& block, NamInputMode& mode, std::string& error)
{
  mode = NamInputMode::Sum;
  const auto it = block.params.find("inputMode");
  if (it == block.params.end()) {
    return true;
  }
  if (!it->is_string()) {
    error = "NAM Input source must be sum, left, or right";
    return false;
  }
  const auto value = it->get<std::string>();
  if (value == "sum") {
    mode = NamInputMode::Sum;
  } else if (value == "left") {
    mode = NamInputMode::Left;
  } else if (value == "right") {
    mode = NamInputMode::Right;
  } else {
    error = "NAM Input source must be sum, left, or right";
    return false;
  }
  return true;
}

bool namOutputMode(const ChainBlockPlan& block, NamOutputMode& mode, std::string& error)
{
  mode = NamOutputMode::Normalized;
  const auto it = block.params.find("outputMode");
  if (it == block.params.end()) {
    return true;
  }
  if (!it->is_string()) {
    error = "NAM Output mode must be normalized, raw, or calibrated";
    return false;
  }
  const auto value = it->get<std::string>();
  if (value == "normalized") {
    mode = NamOutputMode::Normalized;
  } else if (value == "raw") {
    mode = NamOutputMode::Raw;
  } else if (value == "calibrated") {
    mode = NamOutputMode::Calibrated;
  } else {
    error = "NAM Output mode must be normalized, raw, or calibrated";
    return false;
  }
  return true;
}

bool namGainParameters(const ChainBlockPlan& block, float& inputGainDb, float& outputGainDb,
                       std::string& error)
{
  auto parseDb = [&](const char* key, float minimum, float maximum, float& out) {
    out = 0.0f;
    const auto it = block.params.find(key);
    if (it == block.params.end()) return true;
    if (!it->is_number()) {
      error = std::string{"NAM "} + key + " must be a number";
      return false;
    }
    const float value = it->get<float>();
    if (!std::isfinite(value)) {
      error = std::string{"NAM "} + key + " must be finite";
      return false;
    }
    if (value < minimum || value > maximum) {
      error = std::string{"NAM "} + key + " is out of range";
      return false;
    }
    out = value;
    return true;
  };
  return parseDb("inputGainDb", -24.0f, 24.0f, inputGainDb)
      && parseDb("outputGainDb", -60.0f, 12.0f, outputGainDb);
}

bool dualRigJoin(const ChainBlockPlan& block, DualRigJoin& join, std::string& error)
{
  const auto it = block.params.find("join");
  if (it == block.params.end() || *it == "stereo") {
    join = DualRigJoin::Stereo;
  } else if (*it == "monoSum") {
    join = DualRigJoin::MonoSum;
  } else {
    error = "Dual Rig join must be stereo or monoSum: " + block.id;
    return false;
  }
  return true;
}

bool boolParameter(const ChainBlockPlan& block, const char* key, bool fallback,
                   bool& value, std::string& error)
{
  value = fallback;
  const auto it = block.params.find(key);
  if (it == block.params.end()) return true;
  if (!it->is_boolean()) {
    error = std::string{"parallel rig parameter must be boolean: "} + key;
    return false;
  }
  value = it->get<bool>();
  return true;
}

bool numberParameter(const ChainBlockPlan& block, const char* key, float fallback,
                     float minimum, float maximum, float& value, std::string& error)
{
  value = fallback;
  const auto it = block.params.find(key);
  if (it == block.params.end()) return true;
  if (!it->is_number()) {
    error = std::string{"parallel rig parameter must be finite: "} + key;
    return false;
  }
  value = it->get<float>();
  if (!std::isfinite(value) || value < minimum || value > maximum) {
    error = std::string{"parallel rig parameter out of range: "} + key;
    return false;
  }
  return true;
}

bool validateDualAmpParameters(const ChainBlockPlan& block, std::string& error)
{
  NamInputMode ignoredMode = NamInputMode::Sum;
  if (!namInputMode(block, ignoredMode, error)) return false;
  for (const char* prefix : {"left", "right"}) {
    const std::string nanoKey = std::string{prefix} + "UseNano";
    const std::string levelKey = std::string{prefix} + "CabLevelDb";
    const std::string mixKey = std::string{prefix} + "CabMix";
    const std::string polarityKey = std::string{prefix} + "PolarityInvert";
    bool ignoredBool = false;
    float ignoredNumber = 0.0f;
    if (!boolParameter(block, nanoKey.c_str(), false, ignoredBool, error)
        || !numberParameter(block, levelKey.c_str(), 0.0f, -60.0f, 12.0f,
                            ignoredNumber, error)
        || !numberParameter(block, mixKey.c_str(), 1.0f, 0.0f, 1.0f,
                            ignoredNumber, error)
        || !boolParameter(block, polarityKey.c_str(), false, ignoredBool, error)) {
      return false;
    }
  }
  return true;
}

float reverbParam(const nlohmann::json& params, const char* key, float fallback)
{
  if (!params.is_object()) return fallback;
  const auto it = params.find(key);
  if (it == params.end() || !it->is_number()) return fallback;
  const float value = it->get<float>();
  return std::isfinite(value) ? value : fallback;
}

// Splits an interleaved impulse into per-channel buffers and scales it so a
// dense tail comes back at roughly the level that went in.
//
// The cabinet path normalises against its estimated frequency-response peak,
// which is right for a short colouring filter but wrong here: a reverb impulse
// is thousands of times longer and it is total energy, not peak response, that
// sets how loud the tail returns. Normalising by energy keeps two impulses of
// very different length and loudness at a comparable wet level, so the Mix
// control means the same thing whichever one is loaded.
bool prepareReverbIr(const InterleavedWav& wav, std::vector<float>& left,
                     std::vector<float>& right, std::string& error)
{
  if (wav.samples.empty() || wav.channels == 0) {
    error = "impulse is empty";
    return false;
  }
  const std::size_t frames = wav.samples.size() / wav.channels;
  if (frames < 2) {
    error = "impulse is too short";
    return false;
  }

  left.assign(frames, 0.0f);
  right.assign(frames, 0.0f);
  for (std::size_t i = 0; i < frames; ++i) {
    left[i] = wav.samples[i * wav.channels];
    right[i] = wav.channels > 1 ? wav.samples[i * wav.channels + 1] : left[i];
  }

  double energy = 0.0;
  for (std::size_t i = 0; i < frames; ++i) {
    energy += static_cast<double>(left[i]) * left[i];
    energy += static_cast<double>(right[i]) * right[i];
  }
  energy *= 0.5;   // per channel
  if (!(energy > 0.0)) {
    error = "impulse carries no energy";
    return false;
  }
  // Attenuate only. A quiet capture stays quiet rather than being blown up into
  // whatever noise floor it was recorded with.
  const float scale = static_cast<float>(1.0 / std::sqrt(energy));
  if (scale < 1.0f) {
    for (std::size_t i = 0; i < frames; ++i) {
      left[i] *= scale;
      right[i] *= scale;
    }
  }
  return true;
}

bool loadPreparedIr(const std::filesystem::path& path, const EngineLoadOptions& options,
                    std::vector<float>& samples, std::string& error)
{
  std::filesystem::path resolvedPath;
  if (!validateAssetPath(path, options, error, &resolvedPath)) return false;
  MonoWav wav;
  try {
    wav = readMonoWav(resolvedPath);
  } catch (const std::exception& e) {
    error = "failed to load IR: " + path.string() + ": " + e.what();
    return false;
  }
  if (wav.sampleRate != options.sampleRate) {
    error = "IR sample rate mismatch: " + path.string();
    return false;
  }
  std::string irError;
  if (!prepareMonoIr(wav, options.irSamples, irError)) {
    error = "invalid IR: " + path.string() + ": " + irError;
    return false;
  }
  samples = std::move(wav.samples);
  return true;
}

bool makeDualAmpLane(const ChainBlockPlan& block, std::size_t laneIndex,
                     const EngineLoadOptions& options, DualAmpLaneConfig& lane,
                     std::string& error)
{
  const char* prefix = laneIndex == 0 ? "left" : "right";
  const std::string nanoKey = std::string{prefix} + "UseNano";
  const std::string levelKey = std::string{prefix} + "CabLevelDb";
  const std::string mixKey = std::string{prefix} + "CabMix";
  const std::string polarityKey = std::string{prefix} + "PolarityInvert";
  bool useNano = false;
  float levelDb = 0.0f;
  if (!boolParameter(block, nanoKey.c_str(), false, useNano, error)
      || !numberParameter(block, levelKey.c_str(), 0.0f, -60.0f, 12.0f, levelDb, error)
      || !numberParameter(block, mixKey.c_str(), 1.0f, 0.0f, 1.0f, lane.cabMix, error)
      || !boolParameter(block, polarityKey.c_str(), false, lane.polarityInverted, error)) {
    return false;
  }
  lane.modelPath = block.dualAmpLanes[laneIndex].modelPath;
  if (!validateAssetPath(lane.modelPath, options, error, &lane.modelPath)) return false;
  lane.slimmableSize = useNano ? 0.0f : 1.0f;
  lane.inputReferenceLevelDbU = options.inputReferenceLevelDbU;
  lane.cabLevel = std::pow(10.0f, levelDb / 20.0f);
  return loadPreparedIr(block.dualAmpLanes[laneIndex].cabPath, options, lane.impulse, error);
}

bool prepareLaneChain(RuntimeChain& chain, const std::vector<ChainBlockPlan>& blocks,
                      const EngineLoadOptions& options, std::string& error)
{
  chain.prepareBlockSize(options.blockSize);
  bool loadedNam = false;
  bool loadedCab = false;
  bool stereoEstablished = false;
  for (const auto& block : blocks) {
    if (block.status != ChainBlockStatus::Ready) {
      if (block.status != ChainBlockStatus::Disabled) {
        error = "routing lane block not ready: " + block.id + " (" + statusName(block.status) + ")";
        return false;
      }
      continue;
    }
    if (block.type == "dualRig" || block.type == "dualAmp") {
      error = "nested split blocks are not supported in a routing lane: " + block.id;
      return false;
    }
    if (block.type == "nam" || block.type == "namPedal") {
      if (loadedNam && block.type == "nam") {
        error = "multiple NAM blocks are not supported in one routing lane: " + block.id;
        return false;
      }
      float slimmableSize = 1.0f;
      NamInputMode inputMode = NamInputMode::Sum;
      NamOutputMode outputMode = NamOutputMode::Normalized;
      float inputGainDb = 0.0f;
      float outputGainDb = 0.0f;
      if (!namSlimmableSize(block, slimmableSize, error)
          || !namInputMode(block, inputMode, error)
          || !namOutputMode(block, outputMode, error)
          || !namGainParameters(block, inputGainDb, outputGainDb, error)) {
        return false;
      }
      std::filesystem::path resolvedPath;
      if (!validateAssetPath(block.assetPath, options, error, &resolvedPath)) return false;
      if (!chain.addNam(resolvedPath, options.sampleRate,
                        static_cast<int>(options.blockSize), block.id,
                        slimmableSize, inputMode, options.inputReferenceLevelDbU,
                        block.params.value("modelParameters", nlohmann::json::object()),
                        inputGainDb, outputGainDb, outputMode)) {
        error = "failed to load dual rig NAM: " + block.assetPath.string();
        return false;
      }
      loadedNam = loadedNam || block.type == "nam";
      stereoEstablished = false;
      chain.setBlockEnabled(block.id, block.enabled);
      continue;
    }
    if (block.type == "cab") {
      if (loadedCab) {
        error = "multiple cabinet blocks are not supported in one routing lane: " + block.id;
        return false;
      }
      if (stereoEstablished) {
        error = "cabinet must precede stereo effects in a routing lane: " + block.id;
        return false;
      }
      std::vector<float> impulse;
      if (!loadPreparedIr(block.assetPath, options, impulse, error)) return false;
      chain.addCab(std::move(impulse), block.level, block.mix, block.id);
      loadedCab = true;
      chain.setBlockEnabled(block.id, block.enabled);
      continue;
    }
    if (block.type == "mod" || block.type == "delay" || block.type == "reverb") {
      if (!validateDaisyParameters(block, error)) return false;
      DaisyFxProcessor processor;
      if (!processor.configure(block.type, block.params,
                               static_cast<float>(options.sampleRate), error, options.blockSize,
                               options.parallelRigs ? options.rigWorkerCpu : -1,
                               options.parallelRigs && options.rigWorkerCpu >= 0)) {
        return false;
      }
      chain.addDaisy(block.id, std::move(processor), block.sceneLetRing);
      stereoEstablished = true;
      chain.setBlockEnabled(block.id, block.enabled);
      continue;
    }
    if (block.type == "irreverb") {
      std::filesystem::path resolvedPath;
      if (!validateAssetPath(block.assetPath, options, error, &resolvedPath)) return false;
      InterleavedWav wav;
      try {
        wav = readInterleavedWav(resolvedPath, options.sampleRate);
      } catch (const std::exception& e) {
        error = "failed to load reverb impulse: " + block.assetPath.string() + ": " + e.what();
        return false;
      }
      if (wav.sampleRate != options.sampleRate) {
        error = "reverb impulse sample rate mismatch: " + block.assetPath.string();
        return false;
      }
      std::vector<float> left;
      std::vector<float> right;
      std::string irError;
      if (!prepareReverbIr(wav, left, right, irError)) {
        error = "invalid reverb impulse: " + block.assetPath.string() + ": " + irError;
        return false;
      }
      if (!chain.addIrReverb(block.id, std::move(left), std::move(right),
                             static_cast<float>(options.sampleRate), error,
                             block.sceneLetRing,
                             reverbParam(block.params, "reverbTimeRatio", 1.0f))) {
        return false;
      }
      const auto& params = block.params;
      chain.setIrReverbParameter(block.id, "mix", reverbParam(params, "mix", 0.35f));
      chain.setIrReverbParameter(block.id, "levelDb", reverbParam(params, "levelDb", 0.0f));
      chain.setIrReverbParameter(block.id, "preDelayMs", reverbParam(params, "preDelayMs", 0.0f));
      chain.setIrReverbParameter(block.id, "lowCutHz", reverbParam(params, "lowCutHz", 20.0f));
      chain.setIrReverbParameter(block.id, "highCutHz", reverbParam(params, "highCutHz", 20000.0f));
      stereoEstablished = true;
      chain.setBlockEnabled(block.id, block.enabled);
      continue;
    }
    if (block.type == "stereo") {
      if (!chain.addStereoWidener(block.id, static_cast<float>(options.sampleRate), error)) {
        return false;
      }
      const auto& params = block.params;
      chain.setStereoWidenerParameter(block.id, "width", reverbParam(params, "width", 1.0f));
      chain.setStereoWidenerParameter(block.id, "delayMs", reverbParam(params, "delayMs", 0.0f));
      chain.setStereoWidenerParameter(block.id, "bassMonoHz", reverbParam(params, "bassMonoHz", 0.0f));
      chain.setStereoWidenerParameter(block.id, "levelDb", reverbParam(params, "levelDb", 0.0f));
      stereoEstablished = true;
      chain.setBlockEnabled(block.id, block.enabled);
      continue;
    }
    if (block.type == "dynamics") {
      const auto mode = block.params.value("mode", std::string{});
      if (mode == "compressor") {
        CompressorProcessor processor;
        if (!processor.configure(block.params, static_cast<float>(options.sampleRate), error)) {
          return false;
        }
        chain.addCompressor(block.id, std::move(processor));
      } else if (mode == "noise_gate") {
        NoiseGateProcessor processor;
        if (!processor.configure(block.params, static_cast<float>(options.sampleRate), error)) {
          return false;
        }
        chain.addNoiseGate(block.id, std::move(processor));
      } else if (mode == "transient_shaper") {
        TransientShaperProcessor processor;
        if (!processor.configure(block.params, static_cast<float>(options.sampleRate), error)) {
          return false;
        }
        chain.addTransientShaper(block.id, std::move(processor));
      } else {
        error = "unsupported dynamics mode in routing lane: " + block.id;
        return false;
      }
      chain.setBlockEnabled(block.id, block.enabled);
      continue;
    }
    if (block.type == "eq") {
      if (isConsoleEqMode(block.params)) {
        ConsoleEqProcessor processor;
        if (!processor.configure(block.params, static_cast<float>(options.sampleRate), error)) return false;
        chain.addConsoleEq(block.id, std::move(processor));
        chain.setBlockEnabled(block.id, block.enabled);
        continue;
      }
      if (!chain.addParametricEq(block.id, parametricEqParamsFromJson(block.params),
                                 static_cast<float>(options.sampleRate), error)) {
        return false;
      }
      chain.setBlockEnabled(block.id, block.enabled);
      continue;
    }
    if (block.type == "distortion") {
      const auto distortionMode = block.params.value("mode", std::string{"rat"});
      if (distortionMode == "tape") {
        TapeProcessor processor;
        if (!processor.configure(block.params, static_cast<float>(options.sampleRate), error)) {
          return false;
        }
        chain.addDistortion(block.id, std::move(processor));
        chain.setBlockEnabled(block.id, block.enabled);
        continue;
      }
      if (distortionMode == "big_cheese") {
        CheeseProcessor processor;
        if (!processor.configure(block.params, static_cast<float>(options.sampleRate), error)) {
          return false;
        }
        chain.addDistortion(block.id, std::move(processor));
        chain.setBlockEnabled(block.id, block.enabled);
        continue;
      }
      RatProcessor processor;
      if (!processor.configure(block.params, static_cast<float>(options.sampleRate), error)) {
        return false;
      }
      chain.addDistortion(block.id, std::move(processor));
      chain.setBlockEnabled(block.id, block.enabled);
      continue;
    }
    if (block.type == "wah") {
      std::filesystem::path resolvedPath;
      if (!resolveConfinedAssetPath(block.assetPath, options, error, resolvedPath)) return false;
      WahProcessor processor;
      // resolveConfinedAssetPath canonicalizes the preset asset against the
      // configured data root before WahCircuit loads it.
      if (!processor.configure(block.params, static_cast<float>(options.sampleRate), resolvedPath, error)) {
        return false;
      }
      chain.addWah(block.id, std::move(processor));
      chain.setBlockEnabled(block.id, block.enabled);
      continue;
    }
    error = "unsupported block in routing lane: " + block.id;
    return false;
  }
  return true;
}

bool makeDualRigLane(const ChainBlockPlan& block, std::size_t laneIndex,
                     const EngineLoadOptions& options, DualRigLaneConfig& lane,
                     std::string& error)
{
  const char* prefix = laneIndex == 0 ? "left" : "right";
  const std::string levelKey = std::string{prefix} + "LevelDb";
  const std::string polarityKey = std::string{prefix} + "PolarityInvert";
  float levelDb = 0.0f;
  if (!numberParameter(block, levelKey.c_str(), 0.0f, -60.0f, 12.0f, levelDb, error)
      || !boolParameter(block, polarityKey.c_str(), false,
                        lane.polarityInverted, error)) {
    return false;
  }
  lane.level = std::pow(10.0f, levelDb / 20.0f);
  lane.chain = std::make_unique<RuntimeChain>();
  return prepareLaneChain(*lane.chain, block.lanes[laneIndex], options, error);
}

bool preflightChainPlan(const ChainPlan& plan, const EngineLoadOptions& options, std::string& error)
{
  error.clear();
  if (!validatePogTopology(plan, error)) return false;
  if (!validateLoadOptions(options, error)) {
    return false;
  }

  bool loadedNam = false;
  bool loadedCab = false;
  bool stereoEstablished = false;
  for (const auto& block : plan.blocks) {
    if (block.status != ChainBlockStatus::Ready) {
      if (block.status != ChainBlockStatus::Disabled) {
        error = "block not ready: " + block.id + " (" + statusName(block.status) + ")";
        return false;
      }
      continue;
    }
    if (block.type == "nam" || block.type == "namPedal") {
      if (loadedNam && block.type == "nam") {
        error = "multiple NAM blocks are not supported: " + block.id;
        return false;
      }
      float ignoredSize = 1.0f;
      if (!namSlimmableSize(block, ignoredSize, error)) {
        return false;
      }
      NamInputMode ignoredInputMode = NamInputMode::Sum;
      if (!namInputMode(block, ignoredInputMode, error)) {
        return false;
      }
      NamOutputMode ignoredOutputMode = NamOutputMode::Normalized;
      if (!namOutputMode(block, ignoredOutputMode, error)) {
        return false;
      }
      float ignoredInputGainDb = 0.0f;
      float ignoredOutputGainDb = 0.0f;
      if (!namGainParameters(block, ignoredInputGainDb, ignoredOutputGainDb, error)) {
        return false;
      }
      if (!validateAssetPath(block.assetPath, options, error)) return false;
      loadedNam = loadedNam || block.type == "nam";
      stereoEstablished = false;
      continue;
    }
    if (block.type == "dualAmp") {
      if (loadedNam || loadedCab) {
        error = "dual amp cannot be combined with standalone NAM or cabinet blocks: " + block.id;
        return false;
      }
      if (!validateDualAmpParameters(block, error)) {
        return false;
      }
      for (const auto& lane : block.dualAmpLanes) {
        std::vector<float> ignored;
        if (!loadPreparedIr(lane.cabPath, options, ignored, error)) return false;
      }
      loadedNam = true;
      loadedCab = true;
      stereoEstablished = true;
      continue;
    }
    if (block.type == "dualRig") {
      if (loadedNam || loadedCab) {
        error = "dual rig cannot be combined with standalone NAM or cabinet blocks: " + block.id;
        return false;
      }
      NamInputMode ignoredMode = NamInputMode::Sum;
      DualRigLaneConfig left;
      DualRigLaneConfig right;
      DualRigJoin join;
      if (!namInputMode(block, ignoredMode, error)
          || !dualRigJoin(block, join, error)
          || !makeDualRigLane(block, 0, options, left, error)
          || !makeDualRigLane(block, 1, options, right, error)) {
        return false;
      }
      loadedNam = true;
      loadedCab = true;
      stereoEstablished = true;
      continue;
    }
    if (block.type == "cab") {
      if (loadedCab) {
        error = "multiple cabinet blocks are not supported: " + block.id;
        return false;
      }
      if (stereoEstablished) {
        error = "cabinet must precede stereo effects: " + block.id;
        return false;
      }
      if (!validateAssetPath(block.assetPath, options, error)) return false;
      MonoWav wav;
      try {
        wav = readMonoWav(block.assetPath);
      } catch (const std::exception& e) {
        error = "failed to load IR: " + block.assetPath.string() + ": " + e.what();
        return false;
      }
      if (wav.sampleRate != options.sampleRate) {
        error = "IR sample rate mismatch: " + block.assetPath.string();
        return false;
      }
      std::string irError;
      if (!prepareMonoIr(wav, options.irSamples, irError)) {
        error = "invalid IR: " + block.assetPath.string() + ": " + irError;
        return false;
      }
      loadedCab = true;
      continue;
    }
    if (block.type == "mod" || block.type == "delay" || block.type == "reverb") {
      if (!validateDaisyParameters(block, error)) {
        return false;
      }
      stereoEstablished = true;
    }
  }
  return true;
}

bool prepareChainPlan(PedalEngine& engine, const ChainPlan& plan, const EngineLoadOptions& options, std::string& error)
{
  error.clear();
  if (!validateLoadOptions(options, error)) {
    return false;
  }
  engine.clearEffects();
  engine.setSampleRate(options.sampleRate);
  engine.prepareBlockSize(options.blockSize);
  engine.setInputGain(plan.inputGain);
  engine.setOutputGain(plan.outputGain);
  engine.setSafetyLimit(plan.safetyLimit);
  engine.setSafetyLimiterEnabled(true);

  bool loadedNam = false;
  bool loadedCab = false;
  bool stereoEstablished = false;
  for (const auto& block : plan.blocks) {
    if (block.status != ChainBlockStatus::Ready) {
      if (block.status != ChainBlockStatus::Disabled) {
        error = "block not ready: " + block.id + " (" + statusName(block.status) + ")";
        return false;
      }
      continue;
    }
    if (block.type == "nam" || block.type == "namPedal") {
      if (loadedNam && block.type == "nam") {
        error = "multiple NAM blocks are not supported: " + block.id;
        return false;
      }
      float slimmableSize = 1.0f;
      if (!namSlimmableSize(block, slimmableSize, error)) {
        return false;
      }
      NamInputMode inputMode = NamInputMode::Sum;
      if (!namInputMode(block, inputMode, error)) {
        return false;
      }
      NamOutputMode outputMode = NamOutputMode::Normalized;
      if (!namOutputMode(block, outputMode, error)) {
        return false;
      }
      float inputGainDb = 0.0f;
      float outputGainDb = 0.0f;
      if (!namGainParameters(block, inputGainDb, outputGainDb, error)) {
        return false;
      }
      std::filesystem::path resolvedPath;
      if (!validateAssetPath(block.assetPath, options, error, &resolvedPath)) return false;
      if (!engine.loadNam(resolvedPath, options.sampleRate, static_cast<int>(options.blockSize),
                          block.id, slimmableSize, inputMode,
                          options.inputReferenceLevelDbU,
                          block.params.value("modelParameters", nlohmann::json::object()),
                          inputGainDb, outputGainDb, outputMode)) {
        error = "failed to load NAM: " + block.assetPath.string();
        return false;
      }
      loadedNam = loadedNam || block.type == "nam";
      stereoEstablished = false;
      engine.setBlockEnabled(block.id, block.enabled);
      continue;
    }
    if (block.type == "dualAmp") {
      if (loadedNam || loadedCab) {
        error = "dual amp cannot be combined with standalone NAM or cabinet blocks: " + block.id;
        return false;
      }
      DualAmpLaneConfig left;
      DualAmpLaneConfig right;
      NamInputMode inputMode = NamInputMode::Sum;
      if (!namInputMode(block, inputMode, error)
          || !makeDualAmpLane(block, 0, options, left, error)
          || !makeDualAmpLane(block, 1, options, right, error)) {
        return false;
      }
      if (!engine.addDualAmp(block.id, std::move(left), std::move(right), inputMode,
                             options.sampleRate, static_cast<int>(options.blockSize),
                             options.parallelRigs, options.rigWorkerCpu, error)) {
        return false;
      }
      loadedNam = true;
      loadedCab = true;
      stereoEstablished = true;
      engine.setBlockEnabled(block.id, block.enabled);
      continue;
    }
    if (block.type == "dualRig") {
      if (loadedNam || loadedCab) {
        error = "dual rig cannot be combined with standalone NAM or cabinet blocks: " + block.id;
        return false;
      }
      DualRigLaneConfig left;
      DualRigLaneConfig right;
      NamInputMode inputMode = NamInputMode::Sum;
      DualRigJoin join;
      if (!namInputMode(block, inputMode, error)
          || !dualRigJoin(block, join, error)
          || !makeDualRigLane(block, 0, options, left, error)
          || !makeDualRigLane(block, 1, options, right, error)) {
        return false;
      }
      if (!engine.addDualRig(block.id, std::move(left), std::move(right), inputMode,
                             options.sampleRate, static_cast<int>(options.blockSize),
                             options.parallelRigs, options.rigWorkerCpu, error, join)) {
        return false;
      }
      loadedNam = true;
      loadedCab = true;
      stereoEstablished = true;
      engine.setBlockEnabled(block.id, block.enabled);
      continue;
    }
    if (block.type == "cab") {
      if (loadedCab) {
        error = "multiple cabinet blocks are not supported: " + block.id;
        return false;
      }
      if (stereoEstablished) {
        error = "cabinet must precede stereo effects: " + block.id;
        return false;
      }
      std::filesystem::path resolvedPath;
      if (!validateAssetPath(block.assetPath, options, error, &resolvedPath)) return false;
      MonoWav wav;
      try {
        wav = readMonoWav(resolvedPath);
      } catch (const std::exception& e) {
        error = "failed to load IR: " + block.assetPath.string() + ": " + e.what();
        return false;
      }
      if (wav.sampleRate != options.sampleRate) {
        error = "IR sample rate mismatch: " + block.assetPath.string();
        return false;
      }
      std::string irError;
      if (!prepareMonoIr(wav, options.irSamples, irError)) {
        error = "invalid IR: " + block.assetPath.string() + ": " + irError;
        return false;
      }
      engine.addCab(std::move(wav.samples), block.level, block.mix, block.id);
      loadedCab = true;
      engine.setBlockEnabled(block.id, block.enabled);
      continue;
    }
    if (block.type == "irreverb") {
      std::filesystem::path resolvedPath;
      if (!validateAssetPath(block.assetPath, options, error, &resolvedPath)) return false;
      InterleavedWav wav;
      try {
        wav = readInterleavedWav(resolvedPath, options.sampleRate);
      } catch (const std::exception& e) {
        error = "failed to load reverb impulse: " + block.assetPath.string() + ": " + e.what();
        return false;
      }
      if (wav.sampleRate != options.sampleRate) {
        error = "reverb impulse sample rate mismatch: " + block.assetPath.string();
        return false;
      }
      std::vector<float> left;
      std::vector<float> right;
      std::string irError;
      if (!prepareReverbIr(wav, left, right, irError)) {
        error = "invalid reverb impulse: " + block.assetPath.string() + ": " + irError;
        return false;
      }
      if (!engine.addIrReverb(block.id, std::move(left), std::move(right),
                              static_cast<float>(options.sampleRate), error,
                              block.sceneLetRing,
                              reverbParam(block.params, "reverbTimeRatio", 1.0f))) {
        return false;
      }
      const auto& params = block.params;
      engine.setIrReverbParameter(block.id, "mix", reverbParam(params, "mix", 0.35f));
      engine.setIrReverbParameter(block.id, "levelDb", reverbParam(params, "levelDb", 0.0f));
      engine.setIrReverbParameter(block.id, "preDelayMs", reverbParam(params, "preDelayMs", 0.0f));
      engine.setIrReverbParameter(block.id, "lowCutHz", reverbParam(params, "lowCutHz", 20.0f));
      engine.setIrReverbParameter(block.id, "highCutHz", reverbParam(params, "highCutHz", 20000.0f));
      stereoEstablished = true;
      engine.setBlockEnabled(block.id, block.enabled);
      continue;
    }
    if (block.type == "stereo") {
      if (!engine.addStereoWidener(block.id, static_cast<float>(options.sampleRate), error)) {
        return false;
      }
      const auto& params = block.params;
      engine.setStereoWidenerParameter(block.id, "width", reverbParam(params, "width", 1.0f));
      engine.setStereoWidenerParameter(block.id, "delayMs", reverbParam(params, "delayMs", 0.0f));
      engine.setStereoWidenerParameter(block.id, "bassMonoHz", reverbParam(params, "bassMonoHz", 0.0f));
      engine.setStereoWidenerParameter(block.id, "levelDb", reverbParam(params, "levelDb", 0.0f));
      stereoEstablished = true;
      engine.setBlockEnabled(block.id, block.enabled);
      continue;
    }
    if (block.type == "mod" || block.type == "delay" || block.type == "reverb") {
      if (!engine.addDaisyFx(block.id, block.type, block.params,
                             static_cast<float>(options.sampleRate), error,
                             block.sceneLetRing, options.parallelRigs ? options.rigWorkerCpu : -1,
                             options.parallelRigs && options.rigWorkerCpu >= 0)) {
        return false;
      }
      stereoEstablished = true;
      engine.setBlockEnabled(block.id, block.enabled);
      continue;
    }
    if (block.type == "dynamics") {
      const auto mode = block.params.value("mode", std::string{});
      if (mode == "compressor") {
        if (!engine.addCompressor(
              block.id, block.params, static_cast<float>(options.sampleRate), error)) {
          return false;
        }
      } else if (mode == "noise_gate") {
        if (!engine.addNoiseGate(
              block.id, block.params, static_cast<float>(options.sampleRate), error)) {
          return false;
        }
      } else if (mode == "transient_shaper") {
        if (!engine.addTransientShaper(
              block.id, block.params, static_cast<float>(options.sampleRate), error)) {
          return false;
        }
      } else {
        error = "unsupported dynamics mode: " + block.id;
        return false;
      }
      engine.setBlockEnabled(block.id, block.enabled);
      continue;
    }
    if (block.type == "eq") {
      if (isConsoleEqMode(block.params)) {
        if (!engine.addConsoleEq(block.id, block.params, static_cast<float>(options.sampleRate), error)) return false;
        engine.setBlockEnabled(block.id, block.enabled);
        continue;
      }
      if (!engine.addParametricEq(block.id, block.params, static_cast<float>(options.sampleRate), error)) {
        return false;
      }
      engine.setBlockEnabled(block.id, block.enabled);
      continue;
    }
    if (block.type == "distortion") {
      if (!engine.addDistortion(block.id, block.params,
                                static_cast<float>(options.sampleRate), error)) {
        return false;
      }
      engine.setBlockEnabled(block.id, block.enabled);
      continue;
    }
    if (block.type == "wah") {
      std::filesystem::path resolvedPath;
      if (!resolveConfinedAssetPath(block.assetPath, options, error, resolvedPath)) return false;
      // resolveConfinedAssetPath canonicalizes and confines the table path
      // before it reaches WahCircuit's file-backed loader.
      if (!engine.addWah(block.id, block.params, static_cast<float>(options.sampleRate),
                         resolvedPath, error)) {
        return false;
      }
      engine.setBlockEnabled(block.id, block.enabled);
      continue;
    }
  }

  return true;
}

} // namespace

bool prepareRuntimeChain(RuntimeChain& chain, const std::vector<ChainBlockPlan>& blocks,
                         const EngineLoadOptions& options, std::string& error)
{
  return prepareLaneChain(chain, blocks, options, error);
}

bool applyChainPlan(PedalEngine& engine, const ChainPlan& plan, const EngineLoadOptions& options, std::string& error)
{
  PedalEngine prepared;
  if (!prepareChainPlan(prepared, plan, options, error)) {
    return false;
  }
  engine.replacePreparedProgram(std::move(prepared));
  return true;
}

bool preflightPreset(const Preset& preset, const std::filesystem::path& dataRoot,
                     const EngineLoadOptions& options, std::string& error)
{
  if (!validatePogRouting(preset, error)) return false;
  try {
    if (preset.sceneSet) {
      ScenePlan scenePlan;
      if (!buildScenePlan(preset, scenePlan, error)) return false;
      if (!admitScenePlan(scenePlan, options.scenePreparedProcessorLimit,
                          options.sceneConcurrentProcessorLimit, error)) return false;
    }
    EngineLoadOptions guardedOptions = options;
    guardedOptions.assetRoot = dataRoot;
    if (preset.routing == "wdw") {
      if (!preset.wdw) {
        error = "wet/dry/wet preset is missing its lane configuration";
        return false;
      }
      const auto dryPlan = buildChainPlanForBlocks(
        preset.global, preset.wdw->dry.blocks, dataRoot, preset.midiBindings,
        preset.sceneSet ? &*preset.sceneSet : nullptr);
      const auto wetPlan = buildChainPlanForBlocks(
        preset.global, preset.wdw->wet.blocks, dataRoot, preset.midiBindings,
        preset.sceneSet ? &*preset.sceneSet : nullptr);
      std::unique_ptr<WdwRoutingProgram> ignoredProgram;
      WdwRoutingBuildReport ignoredReport;
      return buildWdwRoutingProgram(
        dryPlan, wetPlan, wdwBuildOptions(guardedOptions, *preset.wdw),
        ignoredProgram, ignoredReport, error);
    }
    return preflightChainPlan(buildChainPlan(preset, dataRoot), guardedOptions, error);
  } catch (const std::exception& e) {
    error = e.what();
    return false;
  }
}

bool preflightPresetSlot(const PresetStore& store, PresetSlot slot,
                         const std::filesystem::path& dataRoot,
                         const EngineLoadOptions& options, std::string& error)
{
  try {
    return preflightPreset(store.load(slot), dataRoot, options, error);
  } catch (const std::exception& e) {
    error = e.what();
    return false;
  }
}

bool publishPresetSceneBank(PedalEngine& engine, const Preset& preset,
                           const EngineLoadOptions& options, std::string& error)
{
  ScenePlan plan;
  if (!buildScenePlan(preset, plan, error)
      || !admitScenePlan(plan, options.scenePreparedProcessorLimit,
                         options.sceneConcurrentProcessorLimit, error)) return false;
  if (!engine.publishSceneBank(makeSceneTransitionProgram(plan, engine.scenePresetGeneration()))) {
    error = "Scene targets changed and require preparing the preset again.";
    return false;
  }
  return true;
}

bool applyPreset(PedalEngine& engine, const Preset& preset, const std::filesystem::path& dataRoot,
                 const EngineLoadOptions& options, std::string& error)
{
  if (!validatePogRouting(preset, error)) return false;
  std::optional<SceneTransitionProgram> sceneProgram;
  if (preset.sceneSet) {
    ScenePlan scenePlan;
    if (!buildScenePlan(preset, scenePlan, error)) return false;
    if (!admitScenePlan(scenePlan, options.scenePreparedProcessorLimit,
                        options.sceneConcurrentProcessorLimit, error)) return false;
    sceneProgram = makeSceneTransitionProgram(
      scenePlan, nextSceneGeneration.fetch_add(1, std::memory_order_relaxed));
  }
  EngineLoadOptions guardedOptions = options;
  guardedOptions.assetRoot = dataRoot;
  if (preset.routing == "wdw") {
    if (!preset.wdw) {
      error = "wet/dry/wet preset is missing its lane configuration";
      return false;
    }
    const auto dryPlan = buildChainPlanForBlocks(
      preset.global, preset.wdw->dry.blocks, dataRoot, preset.midiBindings,
      preset.sceneSet ? &*preset.sceneSet : nullptr);
    const auto wetPlan = buildChainPlanForBlocks(
      preset.global, preset.wdw->wet.blocks, dataRoot, preset.midiBindings,
      preset.sceneSet ? &*preset.sceneSet : nullptr);
    WdwRoutingBuildReport ignoredReport;
    return applyWdwRouting(
      engine, dryPlan, wetPlan, wdwBuildOptions(guardedOptions, *preset.wdw),
      ignoredReport, error, sceneProgram ? &*sceneProgram : nullptr);
  }
  const auto chainPlan = buildChainPlan(preset, dataRoot);
  PedalEngine prepared;
  if (!prepareChainPlan(prepared, chainPlan, guardedOptions, error)) return false;
  if (sceneProgram && !prepared.installPreparedScenes(std::move(*sceneProgram), error)) return false;
  engine.replacePreparedProgram(std::move(prepared));
  return true;
}

bool applyPresetSlot(PedalEngine& engine, const PresetStore& store, PresetSlot slot,
                     const std::filesystem::path& dataRoot, const EngineLoadOptions& options, std::string& error)
{
  try {
    return applyPreset(engine, store.load(slot), dataRoot, options, error);
  } catch (const std::exception& e) {
    error = e.what();
    return false;
  }
}

} // namespace ardor

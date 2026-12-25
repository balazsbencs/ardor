#include "dsp/RuntimeChain.h"

#include "dsp/DualAmpProcessor.h"
#include "dsp/DualRigProcessor.h"
#include "dsp/IrConvolver.h"
#include "dsp/NamProcessor.h"
#include "equalizer/ParametricEqProcessor.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <utility>
#include <variant>

namespace ardor {

namespace {

struct LevelState {
  std::atomic<uint32_t> peakBits{0};
  std::atomic<uint64_t> overloadFrames{0};
};

struct CabLiveState {
  std::atomic<float> levelTarget{1.0f};
  std::atomic<float> mixTarget{1.0f};
  float level = 1.0f;
  float mix = 1.0f;
};

constexpr float kCabControlSmoothing = 0.001f;

constexpr float kBlockBypassStep = 1.0f / 480.0f; // 10 ms at the fixed 48 kHz rate.
constexpr std::uint64_t kMaximumDelayLetRingFrames = 30U * 48000U;
constexpr std::uint64_t kMaximumReverbLetRingFrames = 60U * 48000U;
constexpr std::uint64_t kOrdinaryTailFadeFrames = 480U;
constexpr std::uint64_t kCappedTailFadeFrames = 120000U; // one maximum-length delay repeat

float advanceBypassMix(float current, bool enabled)
{
  return enabled ? std::min(1.0f, current + kBlockBypassStep)
                 : std::max(0.0f, current - kBlockBypassStep);
}

void observeLevel(LevelState& state, float left, float right)
{
  const float peak = std::max(std::fabs(left), std::fabs(right));
  const uint32_t bits = std::bit_cast<uint32_t>(peak);
  uint32_t previous = state.peakBits.load(std::memory_order_relaxed);
  while (previous < bits
         && !state.peakBits.compare_exchange_weak(previous, bits, std::memory_order_relaxed)) {
  }
  if (peak > 1.0f) {
    state.overloadFrames.fetch_add(1, std::memory_order_relaxed);
  }
}

ClipStageSnapshot takeLevel(LevelState& state, SignalStageKind kind, const std::string& id)
{
  return {
    kind,
    id,
    std::bit_cast<float>(state.peakBits.exchange(0, std::memory_order_relaxed)),
    state.overloadFrames.exchange(0, std::memory_order_relaxed),
  };
}

// One storage slot for every distortion-family processor. Two parallel
// unique_ptrs and a `a ? a->f() : b->f()` ternary worked while there were two,
// but the ternary dereferenced `b` without checking it, so a Block holding
// neither was a crash rather than a compile error, and each processor added
// multiplied the sites that had to agree. A variant makes "exactly one of these
// is live" the type's job instead of a convention.
using DistortionProcessor = std::variant<RatProcessor, CheeseProcessor, TapeProcessor>;

} // namespace

struct RuntimeChain::Block {
  enum class Kind {
    Nam,
    Cab,
    IrReverb,
    StereoWidener,
    Daisy,
    Compressor,
    NoiseGate,
    TransientShaper,
    ConsoleEq,
    Equalizer,
    Wah,
    Distortion,
    DualAmp,
    DualRig
  };

  Kind kind = Kind::Cab;
  std::string id;
  std::unique_ptr<NamProcessor> nam;
  std::unique_ptr<IrConvolver> cab;
  std::unique_ptr<IrReverbProcessor> irReverb;
  std::unique_ptr<StereoWidenerProcessor> stereoWidener;
  std::unique_ptr<DaisyFxProcessor> daisy;
  std::unique_ptr<CompressorProcessor> compressor;
  std::unique_ptr<NoiseGateProcessor> noiseGate;
  std::unique_ptr<TransientShaperProcessor> transientShaper;
  std::unique_ptr<ConsoleEqProcessor> consoleEq;
  std::unique_ptr<ParametricEqProcessor> equalizer;
  std::unique_ptr<WahProcessor> wah;
  std::unique_ptr<DistortionProcessor> distortion;
  std::unique_ptr<DualAmpProcessor> dualAmp;
  std::unique_ptr<DualRigProcessor> dualRig;
  std::unique_ptr<LevelState> meter = std::make_unique<LevelState>();
  std::unique_ptr<std::atomic<bool>> enabled = std::make_unique<std::atomic<bool>>(true);
  std::unique_ptr<std::atomic<bool>> sceneBypassRequested =
    std::make_unique<std::atomic<bool>>(false);
  std::unique_ptr<CabLiveState> cabState;
  float bypassMix = 1.0f; // audio-thread-owned transition position
  bool drainWhenBypassed = false;
  bool sceneLetRing = false;
  bool lastEnabled = true;
  // Audio-thread-owned. A faulty block passes its input until a reset or until
  // the control thread installs a new chain.
  bool faulted = false;
  std::uint64_t tailFramesRemaining = 0;
  std::uint64_t tailFadeFrames = kOrdinaryTailFadeFrames;
  std::vector<StereoSample> bypassDryDelay;
  size_t bypassDryIndex = 0;
  NamInputMode namInputMode = NamInputMode::Sum;

  // A failed model gives silence. Each lane of a dual rig is a chain, so it finds
  // its own faults. A dual amp has no such chain.
  bool backendFaulted() const noexcept
  {
    return (nam && nam->backendFaulted()) || (dualAmp && dualAmp->backendFaultCount() > 0);
  }

  StereoSample alignedBypassDry(StereoSample input)
  {
    if (bypassDryDelay.empty()) return input;
    const auto delayed = bypassDryDelay[bypassDryIndex];
    bypassDryDelay[bypassDryIndex] = input;
    bypassDryIndex = (bypassDryIndex + 1U) % bypassDryDelay.size();
    return delayed;
  }
};

struct RuntimeChain::FaultState {
  std::atomic<uint64_t> count{0};
  std::atomic<int> firstIndex{-1};

  void record(std::size_t index) noexcept
  {
    count.fetch_add(1, std::memory_order_relaxed);
    int expected = -1;
    firstIndex.compare_exchange_strong(expected, static_cast<int>(index), std::memory_order_relaxed);
  }
};

namespace {

struct BlockScan {
  bool nonFinite = false;
  float peak = 0.0f;
  uint64_t overloadFrames = 0;
};

template <bool Stereo>
BlockScan scanAndSanitizeFrames(float* left, float* right, size_t frames)
{
  BlockScan scan;
  for (size_t i = 0; i < frames; ++i) {
    if (!std::isfinite(left[i]) || (Stereo && !std::isfinite(right[i]))) {
      left[i] = 0.0f;
      right[i] = 0.0f;
      scan.nonFinite = true;
    }
    const float framePeak = Stereo ? std::max(std::fabs(left[i]), std::fabs(right[i])) : std::fabs(left[i]);
    scan.peak = std::max(scan.peak, framePeak);
    scan.overloadFrames += framePeak > 1.0f ? 1U : 0U;
  }
  return scan;
}

// Measures the level of a block and sets each non-finite frame to zero.
BlockScan scanAndSanitize(float* left, float* right, size_t frames, bool stereo)
{
  return stereo ? scanAndSanitizeFrames<true>(left, right, frames)
                : scanAndSanitizeFrames<false>(left, right, frames);
}

float finiteOrZero(float sample)
{
  return std::isfinite(sample) ? sample : 0.0f;
}

} // namespace

RuntimeChain::RuntimeChain() : faults_(std::make_shared<FaultState>()) {}
RuntimeChain::~RuntimeChain() = default;
RuntimeChain::RuntimeChain(RuntimeChain&&) noexcept = default;
RuntimeChain& RuntimeChain::operator=(RuntimeChain&&) noexcept = default;

void RuntimeChain::prepareBlockSize(size_t frames)
{
  if (frames == 0) {
    return;
  }

  if (blockSize_ == frames && leftA_.size() == frames) {
    return;
  }

  blockSize_ = frames;
  leftA_.assign(frames, 0.0f);
  rightA_.assign(frames, 0.0f);
  leftB_.assign(frames, 0.0f);
  rightB_.assign(frames, 0.0f);
  monoScratch_.assign(frames, 0.0f);
  bypassDryLeft_.assign(frames, 0.0f);
  bypassDryRight_.assign(frames, 0.0f);
  for (auto& block : blocks_) {
    if (block.cab) {
      block.cab->prepareBlockSize(frames);
    }
    if (block.dualAmp) {
      block.dualAmp->prepareBlockSize(frames);
    }
    if (block.dualRig) {
      block.dualRig->prepareBlockSize(frames);
    }
  }
}

void RuntimeChain::clear()
{
  blocks_.clear();
  faults_ = std::make_shared<FaultState>();
}

bool RuntimeChain::addNam(const std::filesystem::path& modelPath, double sampleRate, int maxBlockSize,
                          std::string id, float slimmableSize, NamInputMode inputMode,
                          std::optional<float> inputReferenceLevelDbU,
                          const nlohmann::json& modelParameters,
                          float inputGainDb, float outputGainDb, NamOutputMode outputMode)
{
  auto nam = std::make_unique<NamProcessor>();
  if (!nam->load(modelPath, sampleRate, maxBlockSize, slimmableSize,
                 inputReferenceLevelDbU, modelParameters,
                 inputGainDb, outputGainDb, outputMode)) {
    return false;
  }
  Block block;
  block.kind = Block::Kind::Nam;
  block.id = std::move(id);
  block.nam = std::move(nam);
  block.namInputMode = inputMode;
  blocks_.push_back(std::move(block));
  return true;
}

bool RuntimeChain::addDualAmp(std::string id, DualAmpLaneConfig left, DualAmpLaneConfig right,
                              NamInputMode inputMode, double sampleRate, int maxBlockSize,
                              bool requestParallel, int workerCpu, std::string& error)
{
  auto dualAmp = std::make_unique<DualAmpProcessor>();
  if (!dualAmp->configure(std::move(left), std::move(right), inputMode, sampleRate,
                          maxBlockSize, requestParallel, workerCpu, error)) {
    return false;
  }
  Block block;
  block.kind = Block::Kind::DualAmp;
  block.id = std::move(id);
  block.dualAmp = std::move(dualAmp);
  blocks_.push_back(std::move(block));
  return true;
}

bool RuntimeChain::addDualRig(std::string id, DualRigLaneConfig left, DualRigLaneConfig right,
                              NamInputMode inputMode, double sampleRate, std::size_t blockSize,
                              bool requestParallel, int workerCpu, std::string& error,
                              DualRigJoin join)
{
  auto dualRig = std::make_unique<DualRigProcessor>();
  if (!dualRig->configure(std::move(left), std::move(right), inputMode, sampleRate,
                          blockSize, requestParallel, workerCpu, error, join)) {
    return false;
  }
  Block block;
  block.kind = Block::Kind::DualRig;
  block.id = std::move(id);
  block.bypassDryDelay.resize(dualRig->latencyFrames());
  block.dualRig = std::move(dualRig);
  blocks_.push_back(std::move(block));
  return true;
}

void RuntimeChain::addCab(std::vector<float> impulse, float level, float mix, std::string id)
{
  auto cab = std::make_unique<IrConvolver>();
  cab->loadImpulse(std::move(impulse));
  cab->prepareBlockSize(blockSize_);

  Block block;
  block.kind = Block::Kind::Cab;
  block.id = std::move(id);
  block.cab = std::move(cab);
  block.cabState = std::make_unique<CabLiveState>();
  block.cabState->level = std::max(0.0f, level);
  block.cabState->mix = std::clamp(mix, 0.0f, 1.0f);
  block.cabState->levelTarget.store(block.cabState->level, std::memory_order_relaxed);
  block.cabState->mixTarget.store(block.cabState->mix, std::memory_order_relaxed);
  blocks_.push_back(std::move(block));
}

bool RuntimeChain::setCabParameter(const std::string& id, const std::string& key, float value)
{
  if (!std::isfinite(value)) return false;
  for (auto& block : blocks_) {
    if (block.kind != Block::Kind::Cab || block.id != id || !block.cabState) continue;
    if (key == "mix") {
      block.cabState->mixTarget.store(std::clamp(value, 0.0f, 1.0f),
                                      std::memory_order_relaxed);
    } else if (key == "levelDb") {
      const float db = std::clamp(value, -60.0f, 12.0f);
      const float level = db <= -60.0f ? 0.0f : std::pow(10.0f, db / 20.0f);
      block.cabState->levelTarget.store(level, std::memory_order_relaxed);
    } else {
      return false;
    }
    return true;
  }
  return false;
}

bool RuntimeChain::addIrReverb(std::string id, std::vector<float> left, std::vector<float> right,
                               float sampleRate, std::string& error, bool sceneLetRing,
                               float reverbTimeRatio)
{
  auto reverb = std::make_unique<IrReverbProcessor>();
  if (!reverb->load(std::move(left), std::move(right), sampleRate, error, reverbTimeRatio)) {
    return false;
  }

  Block block;
  block.kind = Block::Kind::IrReverb;
  block.id = std::move(id);
  block.irReverb = std::move(reverb);
  block.drainWhenBypassed = true;
  block.sceneLetRing = sceneLetRing;
  blocks_.push_back(std::move(block));
  return true;
}

bool RuntimeChain::setIrReverbParameter(const std::string& id, const std::string& key, float value)
{
  for (auto& block : blocks_) {
    if (block.kind != Block::Kind::IrReverb || block.id != id) continue;
    if (key == "mix") block.irReverb->setMix(value);
    else if (key == "levelDb") block.irReverb->setLevelDb(value);
    else if (key == "reverbTimeRatio") block.irReverb->setReverbTimeRatio(value);
    else if (key == "preDelayMs") block.irReverb->setPreDelayMs(value);
    else if (key == "lowCutHz") block.irReverb->setLowCutHz(value);
    else if (key == "highCutHz") block.irReverb->setHighCutHz(value);
    else return false;
    return true;
  }
  return false;
}

bool RuntimeChain::addStereoWidener(std::string id, float sampleRate, std::string& error)
{
  auto widener = std::make_unique<StereoWidenerProcessor>();
  if (!widener->prepare(sampleRate, error)) return false;

  Block block;
  block.kind = Block::Kind::StereoWidener;
  block.id = std::move(id);
  block.stereoWidener = std::move(widener);
  blocks_.push_back(std::move(block));
  return true;
}

bool RuntimeChain::setStereoWidenerParameter(const std::string& id, const std::string& key, float value)
{
  for (auto& block : blocks_) {
    if (block.kind != Block::Kind::StereoWidener || block.id != id) continue;
    if (key == "width") block.stereoWidener->setWidth(value);
    else if (key == "delayMs") block.stereoWidener->setDelayMs(value);
    else if (key == "bassMonoHz") block.stereoWidener->setBassMonoHz(value);
    else if (key == "levelDb") block.stereoWidener->setLevelDb(value);
    else return false;
    return true;
  }
  return false;
}

void RuntimeChain::addDaisy(std::string id, DaisyFxProcessor processor, bool sceneLetRing)
{
  Block block;
  block.kind = Block::Kind::Daisy;
  block.id = std::move(id);
  block.drainWhenBypassed = processor.tailFrames() > 0;
  // Preserve each effect's resampling latency through bypass (31 frames for
  // hosted reverbs, 15 for PH-2). Live dry would cause a comb null mid-fade.
  block.bypassDryDelay.resize(processor.latencyFrames());
  // POG3 uses the modulation crossfade/cut policy. Its worker must always
  // receive complete blocks, including while a local bypass drains the core.
  block.sceneLetRing = sceneLetRing && !processor.isPog3();
  block.daisy = std::make_unique<DaisyFxProcessor>(std::move(processor));
  blocks_.push_back(std::move(block));
}

std::optional<NamBackend> RuntimeChain::namBackend(const std::string& id) const
{
  for (const auto& block : blocks_)
    if (block.kind == Block::Kind::Nam && block.id == id) return block.nam->backend();
  return std::nullopt;
}

bool RuntimeChain::setNamParameter(const std::string& id, const std::string& name, float value)
{
  for (auto& block : blocks_) {
    if (block.kind == Block::Kind::Nam && block.id == id)
      return block.nam->setParameterTarget(name, value);
    if (block.kind == Block::Kind::DualRig
        && block.dualRig->setNamParameter(id, name, value)) return true;
  }
  return false;
}

bool RuntimeChain::setNamBlockParameter(const std::string& id, const std::string& key, float value)
{
  for (auto& block : blocks_) {
    if (block.kind == Block::Kind::Nam && block.id == id)
      return block.nam->setBlockParameter(key, value);
    if (block.kind == Block::Kind::DualRig
        && block.dualRig->setNamBlockParameter(id, key, value)) return true;
  }
  return false;
}

bool RuntimeChain::setDaisyParameter(const std::string& id, const std::string& key, float normalized)
{
  for (auto& block : blocks_) {
    if (block.kind == Block::Kind::Daisy && block.id == id) {
      return block.daisy->setParameterTarget(key, normalized);
    }
    if (block.kind == Block::Kind::DualRig
        && block.dualRig->setDaisyParameter(id, key, normalized)) return true;
  }
  return false;
}

void RuntimeChain::addCompressor(std::string id, CompressorProcessor processor)
{
  Block block;
  block.kind = Block::Kind::Compressor;
  block.id = std::move(id);
  block.compressor = std::make_unique<CompressorProcessor>(std::move(processor));
  blocks_.push_back(std::move(block));
}

bool RuntimeChain::setCompressorParameter(const std::string& id, const std::string& key, float value)
{
  for (auto& block : blocks_) {
    if (block.kind == Block::Kind::Compressor && block.id == id) {
      return block.compressor->setParameterTarget(key, value);
    }
    if (block.kind == Block::Kind::DualRig
        && block.dualRig->setCompressorParameter(id, key, value)) return true;
  }
  return false;
}

bool RuntimeChain::compressorGainReductionDb(const std::string& id, float& outDb) const
{
  for (const auto& block : blocks_) {
    if (block.kind == Block::Kind::Compressor && block.id == id) {
      outDb = block.compressor->currentGainReductionDb();
      return true;
    }
    if (block.kind == Block::Kind::DualRig
        && block.dualRig->compressorGainReductionDb(id, outDb)) return true;
  }
  return false;
}

void RuntimeChain::addNoiseGate(std::string id, NoiseGateProcessor processor)
{
  Block block;
  block.kind = Block::Kind::NoiseGate;
  block.id = std::move(id);
  block.noiseGate = std::make_unique<NoiseGateProcessor>(std::move(processor));
  blocks_.push_back(std::move(block));
}

bool RuntimeChain::setNoiseGateParameter(const std::string& id, const std::string& key, float value)
{
  for (auto& block : blocks_) {
    if (block.kind == Block::Kind::NoiseGate && block.id == id) {
      return block.noiseGate->setParameterTarget(key, value);
    }
    if (block.kind == Block::Kind::DualRig
        && block.dualRig->setNoiseGateParameter(id, key, value)) return true;
  }
  return false;
}

void RuntimeChain::addTransientShaper(std::string id, TransientShaperProcessor processor)
{
  Block block;
  block.kind = Block::Kind::TransientShaper;
  block.id = std::move(id);
  block.transientShaper = std::make_unique<TransientShaperProcessor>(std::move(processor));
  blocks_.push_back(std::move(block));
}

void RuntimeChain::addConsoleEq(std::string id, ConsoleEqProcessor processor)
{
  Block block;
  block.kind = Block::Kind::ConsoleEq;
  block.id = std::move(id);
  block.consoleEq = std::make_unique<ConsoleEqProcessor>(std::move(processor));
  block.bypassDryDelay.resize(ConsoleEqProcessor::kLatencyFrames);
  blocks_.push_back(std::move(block));
}

bool RuntimeChain::setTransientShaperParameter(const std::string& id, const std::string& key, float value)
{
  for (auto& block : blocks_) {
    if (block.kind == Block::Kind::TransientShaper && block.id == id) {
      return block.transientShaper->setParameterTarget(key, value);
    }
    if (block.kind == Block::Kind::DualRig
        && block.dualRig->setTransientShaperParameter(id, key, value)) return true;
  }
  return false;
}

bool RuntimeChain::setConsoleEqParameter(const std::string& id, const std::string& key, float value)
{
  for (auto& block : blocks_) {
    if (block.kind == Block::Kind::ConsoleEq && block.id == id) {
      return block.consoleEq->setParameterTarget(key, value);
    }
    if (block.kind == Block::Kind::DualRig
        && block.dualRig->setConsoleEqParameter(id, key, value)) return true;
  }
  return false;
}

void RuntimeChain::addWah(std::string id, WahProcessor processor)
{
  Block block;
  block.kind = Block::Kind::Wah;
  block.id = std::move(id);
  block.bypassDryDelay.resize(processor.latencyFrames());
  block.wah = std::make_unique<WahProcessor>(std::move(processor));
  blocks_.push_back(std::move(block));
}

bool RuntimeChain::setWahParameter(const std::string& id, const std::string& key, float value)
{
  for (auto& block : blocks_) {
    if (block.kind == Block::Kind::Wah && block.id == id) {
      return block.wah->setParameterTarget(key, value);
    }
    if (block.kind == Block::Kind::DualRig
        && block.dualRig->setWahParameter(id, key, value)) return true;
  }
  return false;
}

void RuntimeChain::addDistortion(std::string id, RatProcessor processor)
{
  Block block;
  block.kind = Block::Kind::Distortion;
  block.id = std::move(id);
  block.bypassDryDelay.resize(processor.latencyFrames());
  block.distortion = std::make_unique<DistortionProcessor>(std::move(processor));
  blocks_.push_back(std::move(block));
}

void RuntimeChain::addDistortion(std::string id, CheeseProcessor processor)
{
  Block block;
  block.kind = Block::Kind::Distortion;
  block.id = std::move(id);
  block.bypassDryDelay.resize(processor.latencyFrames());
  block.distortion = std::make_unique<DistortionProcessor>(std::move(processor));
  blocks_.push_back(std::move(block));
}

void RuntimeChain::addDistortion(std::string id, TapeProcessor processor)
{
  Block block;
  block.kind = Block::Kind::Distortion;
  block.id = std::move(id);
  block.bypassDryDelay.resize(processor.latencyFrames());
  block.distortion = std::make_unique<DistortionProcessor>(std::move(processor));
  blocks_.push_back(std::move(block));
}

bool RuntimeChain::setDistortionParameter(const std::string& id, const std::string& key, float value)
{
  for (auto& block : blocks_) {
    if (block.kind == Block::Kind::Distortion && block.id == id) {
      return std::visit([&](auto& processor) { return processor.setParameterTarget(key, value); },
                        *block.distortion);
    }
    if (block.kind == Block::Kind::DualRig
        && block.dualRig->setDistortionParameter(id, key, value)) return true;
  }
  return false;
}

bool RuntimeChain::setBlockEnabled(const std::string& id, bool enabled)
{
  for (auto& block : blocks_) {
    if (block.id == id) {
      block.sceneBypassRequested->store(false, std::memory_order_relaxed);
      block.enabled->store(enabled, std::memory_order_relaxed);
      return true;
    }
    if (block.kind == Block::Kind::DualRig
        && block.dualRig->setBlockEnabled(id, enabled)) return true;
  }
  return false;
}

bool RuntimeChain::applySceneTarget(const SceneRuntimeAddress& address, float value) noexcept
{
  if (address.topIndex >= blocks_.size() || !std::isfinite(value)) return false;
  auto& block = blocks_[address.topIndex];
  if (address.child) {
    if (block.kind != Block::Kind::DualRig || !block.dualRig) return false;
    const std::size_t lane = address.container == SceneBlockContainer::DualRigRight ? 1U : 0U;
    return block.dualRig->applySceneTarget(lane, address.childIndex, address.kind,
                                           address.parameterIndex, value);
  }
  if (address.kind == SceneRuntimeTargetKind::BlockEnabled) {
    const bool enabled = value >= 0.5f;
    block.sceneBypassRequested->store(!enabled, std::memory_order_relaxed);
    block.enabled->store(enabled, std::memory_order_relaxed);
    return true;
  }
  if (address.kind == SceneRuntimeTargetKind::DaisyParameter) {
    return block.kind == Block::Kind::Daisy && block.daisy
      && block.daisy->setParameterTarget(address.parameterIndex, value);
  }

  const auto parameter = static_cast<SceneRuntimeParameter>(address.parameterIndex);
  if (address.kind == SceneRuntimeTargetKind::NamParameter) {
    if (block.kind != Block::Kind::Nam || !block.nam) return false;
    if (parameter == SceneRuntimeParameter::InputGainDb) return block.nam->setInputGainDb(value);
    if (parameter == SceneRuntimeParameter::OutputGainDb) return block.nam->setOutputGainDb(value);
    return false;
  }
  if (address.kind == SceneRuntimeTargetKind::CabParameter) {
    if (block.kind != Block::Kind::Cab || !block.cabState) return false;
    if (parameter == SceneRuntimeParameter::Mix) {
      block.cabState->mixTarget.store(std::clamp(value, 0.0f, 1.0f), std::memory_order_relaxed);
    } else if (parameter == SceneRuntimeParameter::LevelDb) {
      const float db = std::clamp(value, -60.0f, 12.0f);
      block.cabState->levelTarget.store(db <= -60.0f ? 0.0f : std::pow(10.0f, db / 20.0f),
                                        std::memory_order_relaxed);
    } else return false;
    return true;
  }

  const char* key = nullptr;
  switch (parameter) {
  case SceneRuntimeParameter::Mix: key = "mix"; break;
  case SceneRuntimeParameter::LevelDb: key = address.kind == SceneRuntimeTargetKind::WahParameter
      ? "level" : "levelDb"; break;
  case SceneRuntimeParameter::PreDelayMs: key = "preDelayMs"; break;
  case SceneRuntimeParameter::LowCutHz: key = "lowCutHz"; break;
  case SceneRuntimeParameter::HighCutHz: key = "highCutHz"; break;
  case SceneRuntimeParameter::Width: key = "width"; break;
  case SceneRuntimeParameter::DelayMs: key = "delayMs"; break;
  case SceneRuntimeParameter::BassMonoHz: key = "bassMonoHz"; break;
  case SceneRuntimeParameter::Position: key = "position"; break;
  case SceneRuntimeParameter::ThresholdDb: key = "threshold_db"; break;
  case SceneRuntimeParameter::Ratio: key = "ratio"; break;
  case SceneRuntimeParameter::AttackMs: key = "attack_ms"; break;
  case SceneRuntimeParameter::ReleaseMs: key = "release_ms"; break;
  case SceneRuntimeParameter::KneeDb: key = "knee_db"; break;
  case SceneRuntimeParameter::MakeupDb: key = "makeup_db"; break;
  case SceneRuntimeParameter::InputGainDb: key = "input_gain_db"; break;
  case SceneRuntimeParameter::SidechainHpfHz: key = "sidechain_hpf_hz"; break;
  case SceneRuntimeParameter::ReductionDb: key = "reduction_db"; break;
  case SceneRuntimeParameter::HoldMs: key = "hold_ms"; break;
  case SceneRuntimeParameter::HysteresisDb: key = "hysteresis_db"; break;
  case SceneRuntimeParameter::Attack: key = "attack"; break;
  case SceneRuntimeParameter::Sustain: key = "sustain"; break;
  case SceneRuntimeParameter::OutputDb: key = "output_db"; break;
  case SceneRuntimeParameter::Distortion: key = "distortion"; break;
  case SceneRuntimeParameter::Filter: key = "filter"; break;
  case SceneRuntimeParameter::Volume: key = "volume"; break;
  case SceneRuntimeParameter::Fuzz: key = "fuzz"; break;
  case SceneRuntimeParameter::Tone: key = "tone"; break;
  case SceneRuntimeParameter::Drive: key = "drive"; break;
  case SceneRuntimeParameter::HissDb: key = "hiss_db"; break;
  case SceneRuntimeParameter::Flutter: key = "flutter"; break;
  case SceneRuntimeParameter::Saturation: key = "saturation"; break;
  case SceneRuntimeParameter::Bias: key = "bias"; break;
  case SceneRuntimeParameter::HeadBump: key = "head_bump"; break;
  case SceneRuntimeParameter::LowDb: key = "low_db"; break;
  case SceneRuntimeParameter::LowFreq: key = "low_freq"; break;
  case SceneRuntimeParameter::MidDb: key = "mid_db"; break;
  case SceneRuntimeParameter::MidFreq: key = "mid_freq"; break;
  case SceneRuntimeParameter::HighDb: key = "high_db"; break;
  case SceneRuntimeParameter::HighPass: key = "high_pass"; break;
  case SceneRuntimeParameter::Polarity: key = "polarity"; break;
  case SceneRuntimeParameter::Character: key = "character"; break;
  default: return false;
  }
  if (address.kind == SceneRuntimeTargetKind::IrReverbParameter) {
    if (block.kind != Block::Kind::IrReverb || !block.irReverb) return false;
    if (parameter == SceneRuntimeParameter::Mix) block.irReverb->setMix(value);
    else if (parameter == SceneRuntimeParameter::LevelDb) block.irReverb->setLevelDb(value);
    else if (parameter == SceneRuntimeParameter::PreDelayMs) block.irReverb->setPreDelayMs(value);
    else if (parameter == SceneRuntimeParameter::LowCutHz) block.irReverb->setLowCutHz(value);
    else if (parameter == SceneRuntimeParameter::HighCutHz) block.irReverb->setHighCutHz(value);
    else return false;
    return true;
  }
  if (address.kind == SceneRuntimeTargetKind::StereoParameter) {
    if (block.kind != Block::Kind::StereoWidener || !block.stereoWidener) return false;
    if (parameter == SceneRuntimeParameter::Width) block.stereoWidener->setWidth(value);
    else if (parameter == SceneRuntimeParameter::DelayMs) block.stereoWidener->setDelayMs(value);
    else if (parameter == SceneRuntimeParameter::BassMonoHz) block.stereoWidener->setBassMonoHz(value);
    else if (parameter == SceneRuntimeParameter::LevelDb) block.stereoWidener->setLevelDb(value);
    else return false;
    return true;
  }
  if (address.kind == SceneRuntimeTargetKind::CompressorParameter)
    return block.kind == Block::Kind::Compressor && block.compressor
      && block.compressor->setParameterTarget(key, value);
  if (address.kind == SceneRuntimeTargetKind::NoiseGateParameter)
    return block.kind == Block::Kind::NoiseGate && block.noiseGate
      && block.noiseGate->setParameterTarget(key, value);
  if (address.kind == SceneRuntimeTargetKind::TransientShaperParameter)
    return block.kind == Block::Kind::TransientShaper && block.transientShaper
      && block.transientShaper->setParameterTarget(key, value);
  if (address.kind == SceneRuntimeTargetKind::ConsoleEqParameter)
    return block.kind == Block::Kind::ConsoleEq && block.consoleEq
      && block.consoleEq->setParameterTarget(key, value);
  if (address.kind == SceneRuntimeTargetKind::WahParameter)
    return block.kind == Block::Kind::Wah && block.wah
      && block.wah->setParameterTarget(key, value);
  if (address.kind == SceneRuntimeTargetKind::DistortionParameter)
    return block.kind == Block::Kind::Distortion && block.distortion
      && std::visit([&](auto& processor) { return processor.setParameterTarget(key, value); },
                    *block.distortion);
  return false;
}

bool RuntimeChain::addParametricEq(std::string id, const ParametricEqParams& params,
                                   float sampleRate, std::string& error)
{
  auto equalizer = std::make_unique<ParametricEqProcessor>();
  if (!equalizer->configure(params, sampleRate, error)) {
    return false;
  }

  Block block;
  block.kind = Block::Kind::Equalizer;
  block.id = std::move(id);
  block.equalizer = std::move(equalizer);
  blocks_.push_back(std::move(block));
  return true;
}

bool RuntimeChain::setParametricEqBand(const std::string& id, std::size_t band, const EqBandParams& params)
{
  for (auto& block : blocks_) {
    if (block.kind == Block::Kind::Equalizer && block.id == id) {
      return block.equalizer->setBandTarget(band, params);
    }
    if (block.kind == Block::Kind::DualRig
        && block.dualRig->setParametricEqBand(id, band, params)) return true;
  }
  return false;
}

bool RuntimeChain::setParametricEqPassFilter(const std::string& id, EqPassFilterKind kind,
                                             const EqPassFilterParams& params)
{
  for (auto& block : blocks_) {
    if (block.kind == Block::Kind::Equalizer && block.id == id) {
      return block.equalizer->setPassFilterTarget(kind, params);
    }
    if (block.kind == Block::Kind::DualRig
        && block.dualRig->setParametricEqPassFilter(id, kind, params)) return true;
  }
  return false;
}

StereoSample RuntimeChain::process(StereoSample input, float cabLevel, float cabMix)
{
  StereoSample current = input;
  for (size_t index = 0; index < blocks_.size(); ++index) {
    auto& block = blocks_[index];
    const StereoSample alignedDry = block.alignedBypassDry(current);
    const bool enabled = block.enabled->load(std::memory_order_relaxed);
    if (enabled != block.lastEnabled) {
      if (!enabled && block.sceneLetRing && (block.irReverb || block.daisy)
          && block.sceneBypassRequested->load(std::memory_order_relaxed)) {
        const std::uint64_t tailFrames = block.irReverb
          ? block.irReverb->tailFrames() : block.daisy->tailFrames();
        const auto maximumFrames = block.irReverb
          ? kMaximumReverbLetRingFrames : kMaximumDelayLetRingFrames;
        block.tailFadeFrames = block.daisy
          && tailFrames + kOrdinaryTailFadeFrames >= maximumFrames
          ? kCappedTailFadeFrames : kOrdinaryTailFadeFrames;
        block.tailFramesRemaining = std::min<std::uint64_t>(
          tailFrames + kOrdinaryTailFadeFrames,
          maximumFrames);
      }
      block.lastEnabled = enabled;
    }
    const bool renderLetRing = block.sceneLetRing && (block.irReverb || block.daisy)
      && block.tailFramesRemaining > 0;
    if (block.faulted || (!enabled && block.bypassMix <= 0.0f && !renderLetRing)) {
      if (block.drainWhenBypassed && !block.faulted) {
        if (block.irReverb) (void)block.irReverb->process({});
        else if (block.daisy) (void)block.daisy->process({});
      }
      current = alignedDry;
      observeLevel(*block.meter, current.left, current.right);
      continue;
    }
    const StereoSample dry = current;
    switch (block.kind) {
    case Block::Kind::Nam: {
      const float mono = block.nam->process(
        routeNamInput(block.namInputMode, current.left, current.right));
      current = {mono, mono};
      break;
    }
    case Block::Kind::Cab: {
      const float dry = current.left;
      block.cabState->level += kCabControlSmoothing
        * (block.cabState->levelTarget.load(std::memory_order_relaxed) - block.cabState->level);
      block.cabState->mix += kCabControlSmoothing
        * (block.cabState->mixTarget.load(std::memory_order_relaxed) - block.cabState->mix);
      const float level = cabLevel >= 0.0f ? cabLevel : block.cabState->level;
      const float mix = cabMix >= 0.0f ? cabMix : block.cabState->mix;
      const float wet = block.cab->processSample(dry) * level;
      const float mixed = (wet * mix) + (dry * (1.0f - mix));
      current = {mixed, mixed};
      break;
    }
    case Block::Kind::IrReverb: {
      if (renderLetRing) {
        block.bypassMix = advanceBypassMix(block.bypassMix, enabled);
        const float mix = block.bypassMix;
        const auto frame = block.irReverb->processFrame({dry.left * mix, dry.right * mix});
        current = {
          frame.mixed.left + (1.0f - mix) * dry.left,
          frame.mixed.right + (1.0f - mix) * dry.right,
        };
        if (!enabled) --block.tailFramesRemaining;
        else if (mix >= 1.0f) block.tailFramesRemaining = 0;
      } else {
        current = block.irReverb->process(current);
      }
      break;
    }
    case Block::Kind::StereoWidener:
      current = block.stereoWidener->process(current);
      break;
    case Block::Kind::Daisy:
      if (renderLetRing) {
        block.bypassMix = advanceBypassMix(block.bypassMix, enabled);
        const float mix = block.bypassMix;
        const auto frame = block.daisy->processFrame({dry.left * mix, dry.right * mix});
        const float tailGain = !enabled && block.tailFramesRemaining < block.tailFadeFrames
          ? static_cast<float>(block.tailFramesRemaining) /
              static_cast<float>(block.tailFadeFrames) : 1.0f;
        current = {
          frame.mixed.left * tailGain + (1.0f - mix) * alignedDry.left,
          frame.mixed.right * tailGain + (1.0f - mix) * alignedDry.right,
        };
        if (!enabled) --block.tailFramesRemaining;
        else if (mix >= 1.0f) block.tailFramesRemaining = 0;
      } else {
        current = block.daisy->process(current);
      }
      break;
    case Block::Kind::Compressor:
      current = block.compressor->process(current);
      break;
    case Block::Kind::NoiseGate:
      current = block.noiseGate->process(current);
      break;
    case Block::Kind::TransientShaper:
      current = block.transientShaper->process(current);
      break;
    case Block::Kind::ConsoleEq:
      current = block.consoleEq->process(current);
      break;
    case Block::Kind::Equalizer:
      block.equalizer->process(current.left, current.right);
      break;
    case Block::Kind::Wah:
      current = block.wah->process(current);
      break;
    case Block::Kind::Distortion:
      current = std::visit([&](auto& processor) { return processor.process(current); },
                           *block.distortion);
      break;
    case Block::Kind::DualAmp:
      block.dualAmp->process(current.left, current.right, current.left, current.right);
      break;
    case Block::Kind::DualRig:
      block.dualRig->process(current.left, current.right, current.left, current.right);
      break;
    }
    const bool nonFinite = !std::isfinite(current.left) || !std::isfinite(current.right);
    if (nonFinite || block.backendFaulted()) {
      block.faulted = true;
      if (nonFinite) faults_->record(index);
      current = {finiteOrZero(alignedDry.left), finiteOrZero(alignedDry.right)};
      observeLevel(*block.meter, current.left, current.right);
      continue;
    }
    if (!renderLetRing) block.bypassMix = advanceBypassMix(block.bypassMix, enabled);
    if (!renderLetRing && block.bypassMix < 1.0f) {
      current.left = alignedDry.left + block.bypassMix * (current.left - alignedDry.left);
      current.right = alignedDry.right + block.bypassMix * (current.right - alignedDry.right);
    }
    observeLevel(*block.meter, current.left, current.right);
  }
  return current;
}

void RuntimeChain::processBlock(const float* input, float* left, float* right, size_t frames,
                                const float* cabLevels, const float* cabMixes)
{
  if (frames == 0) {
    return;
  }

  // This path is normally prepared by EngineLoader/MiniaudioBackend before
  // audio begins. The fallback keeps the offline API usable, but callers in a
  // realtime callback must prepare a fixed quantum ahead of time.
  if (blockSize_ < frames || leftA_.size() < frames) {
    prepareBlockSize(frames);
  }

  std::copy(input, input + frames, leftA_.begin());
  std::copy(input, input + frames, rightA_.begin());

  float* currentLeft = leftA_.data();
  float* currentRight = rightA_.data();
  float* nextLeft = leftB_.data();
  float* nextRight = rightB_.data();
  bool currentIsStereo = false;

  for (auto& block : blocks_) {
    const bool alignBypassDry = !block.bypassDryDelay.empty();
    const float* bypassLeft = currentLeft;
    const float* bypassRight = currentRight;
    if (alignBypassDry) {
      for (size_t i = 0; i < frames; ++i) {
        const auto delayed = block.alignedBypassDry({currentLeft[i], currentRight[i]});
        bypassDryLeft_[i] = delayed.left;
        bypassDryRight_[i] = delayed.right;
      }
      bypassLeft = bypassDryLeft_.data();
      bypassRight = bypassDryRight_.data();
    }
    const bool enabled = block.enabled->load(std::memory_order_relaxed);
    if (enabled != block.lastEnabled) {
      if (!enabled && block.sceneLetRing && (block.irReverb || block.daisy)
          && block.sceneBypassRequested->load(std::memory_order_relaxed)) {
        const std::uint64_t tailFrames = block.irReverb
          ? block.irReverb->tailFrames() : block.daisy->tailFrames();
        const auto maximumFrames = block.irReverb
          ? kMaximumReverbLetRingFrames : kMaximumDelayLetRingFrames;
        block.tailFadeFrames = block.daisy
          && tailFrames + kOrdinaryTailFadeFrames >= maximumFrames
          ? kCappedTailFadeFrames : kOrdinaryTailFadeFrames;
        block.tailFramesRemaining = std::min<std::uint64_t>(
          tailFrames + kOrdinaryTailFadeFrames,
          maximumFrames);
      }
      block.lastEnabled = enabled;
    }
    const bool renderLetRing = block.sceneLetRing && (block.irReverb || block.daisy)
      && block.tailFramesRemaining > 0;
    const bool inputWasStereo = currentIsStereo;
    if (block.faulted || (!enabled && block.bypassMix <= 0.0f && !renderLetRing)) {
      if (block.drainWhenBypassed && !block.faulted) {
        if (block.irReverb) {
          for (size_t i = 0; i < frames; ++i) (void)block.irReverb->process({});
        } else if (block.daisy) {
          if (block.daisy->isPog3()) {
            std::fill_n(monoScratch_.data(), frames, 0.0f);
            block.daisy->processBlock(monoScratch_.data(), monoScratch_.data(), nextLeft, nextRight, frames);
          } else {
            for (size_t i = 0; i < frames; ++i) (void)block.daisy->process({});
          }
        }
      }
      std::copy(bypassLeft, bypassLeft + frames, nextLeft);
      std::copy(bypassRight, bypassRight + frames, nextRight);
    } else switch (block.kind) {
    case Block::Kind::Nam: {
      for (size_t i = 0; i < frames; ++i) {
        monoScratch_[i] = routeNamInput(block.namInputMode, currentLeft[i], currentRight[i]);
      }
      block.nam->processBlock(monoScratch_.data(), nextLeft, frames);
      std::copy(nextLeft, nextLeft + frames, nextRight);
      currentIsStereo = false;
      break;
    }
    case Block::Kind::Cab: {
      const float* cabInput = currentLeft;
      if (currentIsStereo) {
        for (size_t i = 0; i < frames; ++i) {
          monoScratch_[i] = (currentLeft[i] + currentRight[i]) * 0.5f;
        }
        cabInput = monoScratch_.data();
      }
      block.cab->processBlock(cabInput, nextLeft, frames);
      for (size_t i = 0; i < frames; ++i) {
        block.cabState->level += kCabControlSmoothing
          * (block.cabState->levelTarget.load(std::memory_order_relaxed) - block.cabState->level);
        block.cabState->mix += kCabControlSmoothing
          * (block.cabState->mixTarget.load(std::memory_order_relaxed) - block.cabState->mix);
        const float level = cabLevels ? cabLevels[i] : block.cabState->level;
        const float mix = cabMixes ? cabMixes[i] : block.cabState->mix;
        const float wet = nextLeft[i] * level;
        nextLeft[i] = wet * mix + cabInput[i] * (1.0f - mix);
      }
      std::copy(nextLeft, nextLeft + frames, nextRight);
      currentIsStereo = false;
      break;
    }
    case Block::Kind::IrReverb:
      // The processor buffers internally to its own partition size, so a
      // per-sample loop here costs nothing extra and keeps both paths identical.
      for (size_t i = 0; i < frames; ++i) {
        if (renderLetRing && block.tailFramesRemaining > 0) {
          const StereoSample dry{currentLeft[i], currentRight[i]};
          block.bypassMix = advanceBypassMix(block.bypassMix, enabled);
          const float mix = block.bypassMix;
          const auto frame = block.irReverb->processFrame({dry.left * mix, dry.right * mix});
          nextLeft[i] = frame.mixed.left + (1.0f - mix) * dry.left;
          nextRight[i] = frame.mixed.right + (1.0f - mix) * dry.right;
          if (!enabled && block.tailFramesRemaining > 0) --block.tailFramesRemaining;
          else if (enabled && mix >= 1.0f) block.tailFramesRemaining = 0;
        } else if (renderLetRing && !enabled) {
          (void)block.irReverb->processFrame({});
          nextLeft[i] = currentLeft[i];
          nextRight[i] = currentRight[i];
        } else {
          const auto processed = block.irReverb->process({currentLeft[i], currentRight[i]});
          nextLeft[i] = processed.left;
          nextRight[i] = processed.right;
        }
      }
      currentIsStereo = true;
      break;
    case Block::Kind::StereoWidener:
      for (size_t i = 0; i < frames; ++i) {
        const auto processed = block.stereoWidener->process({currentLeft[i], currentRight[i]});
        nextLeft[i] = processed.left;
        nextRight[i] = processed.right;
      }
      currentIsStereo = true;
      break;
    case Block::Kind::Daisy:
      if (!renderLetRing) {
        block.daisy->processBlock(currentLeft, currentRight, nextLeft, nextRight, frames);
        currentIsStereo = true;
        break;
      }
      for (size_t i = 0; i < frames; ++i) {
        if (renderLetRing && block.tailFramesRemaining > 0) {
          const StereoSample dry{currentLeft[i], currentRight[i]};
          block.bypassMix = advanceBypassMix(block.bypassMix, enabled);
          const float mix = block.bypassMix;
          const auto frame = block.daisy->processFrame({dry.left * mix, dry.right * mix});
          const float tailGain = !enabled && block.tailFramesRemaining < block.tailFadeFrames
            ? static_cast<float>(block.tailFramesRemaining) /
                static_cast<float>(block.tailFadeFrames) : 1.0f;
          nextLeft[i] = frame.mixed.left * tailGain + (1.0f - mix) * bypassLeft[i];
          nextRight[i] = frame.mixed.right * tailGain + (1.0f - mix) * bypassRight[i];
          if (!enabled && block.tailFramesRemaining > 0) --block.tailFramesRemaining;
          else if (enabled && mix >= 1.0f) block.tailFramesRemaining = 0;
        } else if (renderLetRing && !enabled) {
          (void)block.daisy->processFrame({});
          nextLeft[i] = bypassLeft[i];
          nextRight[i] = bypassRight[i];
        } else {
          const auto processed = block.daisy->process({currentLeft[i], currentRight[i]});
          nextLeft[i] = processed.left;
          nextRight[i] = processed.right;
        }
      }
      currentIsStereo = true;
      break;
    case Block::Kind::Compressor:
      block.compressor->processBlock(currentLeft, currentRight, nextLeft, nextRight, frames,
                                     currentIsStereo);
      break;
    case Block::Kind::NoiseGate:
      for (size_t i = 0; i < frames; ++i) {
        const auto processed = block.noiseGate->process({currentLeft[i], currentRight[i]});
        nextLeft[i] = processed.left;
        nextRight[i] = processed.right;
      }
      break;
    case Block::Kind::TransientShaper:
      for (size_t i = 0; i < frames; ++i) {
        const auto processed = block.transientShaper->process({currentLeft[i], currentRight[i]});
        nextLeft[i] = processed.left;
        nextRight[i] = processed.right;
      }
      break;
    case Block::Kind::ConsoleEq:
      block.consoleEq->processBlock(currentLeft, currentRight, nextLeft, nextRight, frames,
                                    currentIsStereo);
      break;
    case Block::Kind::Equalizer:
      currentIsStereo = block.equalizer->processBlock(
        currentLeft, currentRight, nextLeft, nextRight, frames, currentIsStereo);
      break;
    case Block::Kind::Wah:
      for (size_t i = 0; i < frames; ++i) {
        const auto processed = block.wah->process({currentLeft[i], currentRight[i]});
        nextLeft[i] = processed.left;
        nextRight[i] = processed.right;
      }
      currentIsStereo = false;
      break;
    case Block::Kind::Distortion:
      std::visit([&](auto& processor) {
        using Processor = std::decay_t<decltype(processor)>;
        if constexpr (std::is_same_v<Processor, CheeseProcessor>) {
          processor.processBlock(currentLeft, currentRight, nextLeft, nextRight, frames);
          currentIsStereo = false;
        } else if constexpr (std::is_same_v<Processor, TapeProcessor>) {
          processor.processBlock(currentLeft, currentRight, nextLeft, nextRight, frames,
                                 currentIsStereo);
          // TapeTransport adds stereo flutter/hiss even to mono input.
          currentIsStereo = true;
        } else {
          for (size_t i = 0; i < frames; ++i) {
            const auto processed = processor.process({currentLeft[i], currentRight[i]});
            nextLeft[i] = processed.left;
            nextRight[i] = processed.right;
          }
          currentIsStereo = false;
        }
      }, *block.distortion);
      break;
    case Block::Kind::DualAmp:
      block.dualAmp->processBlock(currentLeft, currentRight, nextLeft, nextRight, frames);
      currentIsStereo = true;
      break;
    case Block::Kind::DualRig:
      block.dualRig->processBlock(currentLeft, currentRight, nextLeft, nextRight, frames);
      currentIsStereo = block.dualRig->outputsStereo();
      break;
    }

    const bool processedIsStereo = currentIsStereo;
    if (!renderLetRing && (enabled || block.bypassMix > 0.0f)) {
      if (!(enabled && block.bypassMix >= 1.0f)) {
        float mix = block.bypassMix;
        const float firstMix = advanceBypassMix(mix, enabled);
        for (size_t i = 0; i < frames; ++i) {
          mix = advanceBypassMix(mix, enabled);
          nextLeft[i] = bypassLeft[i] + mix * (nextLeft[i] - bypassLeft[i]);
          nextRight[i] = bypassRight[i] + mix * (nextRight[i] - bypassRight[i]);
        }
        block.bypassMix = mix;
        const float minMix = std::min(firstMix, mix);
        const float maxMix = std::max(firstMix, mix);
        currentIsStereo = (minMix < 1.0f && inputWasStereo)
                       || (maxMix > 0.0f && processedIsStereo);
      }
    } else if (!renderLetRing) {
      currentIsStereo = inputWasStereo;
    }

    auto scan = scanAndSanitize(nextLeft, nextRight, frames, currentIsStereo);
    if (!block.faulted && (scan.nonFinite || block.backendFaulted())) {
      block.faulted = true;
      if (scan.nonFinite) faults_->record(static_cast<size_t>(&block - blocks_.data()));
      std::copy(bypassLeft, bypassLeft + frames, nextLeft);
      std::copy(bypassRight, bypassRight + frames, nextRight);
      currentIsStereo = inputWasStereo;
      scan = scanAndSanitize(nextLeft, nextRight, frames, currentIsStereo);
    }

    const uint32_t peakBits = std::bit_cast<uint32_t>(scan.peak);
    uint32_t previousPeak = block.meter->peakBits.load(std::memory_order_relaxed);
    while (previousPeak < peakBits
           && !block.meter->peakBits.compare_exchange_weak(previousPeak, peakBits,
                                                           std::memory_order_relaxed)) {
    }
    if (scan.overloadFrames > 0) {
      block.meter->overloadFrames.fetch_add(scan.overloadFrames, std::memory_order_relaxed);
    }

    std::swap(currentLeft, nextLeft);
    std::swap(currentRight, nextRight);
  }

  std::copy(currentLeft, currentLeft + frames, left);
  std::copy(currentRight, currentRight + frames, right);
}

bool RuntimeChain::heavyForOverlap() const noexcept
{
  for (const auto& block : blocks_) {
    if (block.dualAmp || block.dualRig || (block.daisy && block.daisy->isPog3())) return true;
  }
  return false;
}

size_t RuntimeChain::latencyFrames() const noexcept
{
  size_t frames = 0;
  for (const auto& block : blocks_) {
    // Each latency-bearing serial processor sizes this ring from its declared
    // latency at construction. Use the same value for bypass and lane alignment
    // so the two contracts cannot drift. Zero-latency blocks leave it empty.
    frames += block.bypassDryDelay.size();
  }
  return frames;
}

uint64_t RuntimeChain::backendFaultCount() const noexcept {
  uint64_t count=0;
  for(const auto& block:blocks_) {
    if(block.nam && block.nam->backendFaulted()) ++count;
    if(block.dualAmp) count+=block.dualAmp->backendFaultCount();
    if(block.dualRig) count+=block.dualRig->backendFaultCount();
  }
  return count;
}
std::string RuntimeChain::firstBackendFaultBlockId() const {
  for(const auto& block:blocks_) {
    if((block.nam && block.nam->backendFaulted())
        || (block.dualAmp && block.dualAmp->backendFaultCount())
        || (block.dualRig && block.dualRig->backendFaultCount())) return block.id;
  }
  return {};
}

uint64_t RuntimeChain::nonFiniteBlockCount() const noexcept
{
  auto count = faults_->count.load(std::memory_order_relaxed);
  for (const auto& block : blocks_) {
    if (block.dualRig) count += block.dualRig->nonFiniteBlockCount();
  }
  return count;
}

uint64_t RuntimeChain::parallelWaitOverBudgetCount() const noexcept
{
  uint64_t count = 0;
  for (const auto& block : blocks_) {
    if (block.dualAmp) {
      count += block.dualAmp->parallelWaitOverBudgetCount();
    }
    if (block.dualRig) {
      count += block.dualRig->parallelWaitOverBudgetCount();
    }
  }
  return count;
}

uint64_t RuntimeChain::workerUnderflowCount() const noexcept
{
  uint64_t count = 0;
  for (const auto& block : blocks_) if (block.daisy) count += block.daisy->workerUnderflowCount();
  return count;
}

pog3::RecoverySnapshot RuntimeChain::pog3Recovery() const noexcept
{
  // EngineLoader admits one POG3 in a serial chain only.
  for (const auto& block : blocks_) {
    if (block.daisy && block.daisy->isPog3()) return block.daisy->pog3Recovery();
  }
  return {};
}

std::string RuntimeChain::firstNonFiniteBlockId() const
{
  const int index = faults_->firstIndex.load(std::memory_order_relaxed);
  if (index >= 0 && static_cast<size_t>(index) < blocks_.size()) return blocks_[index].id;
  for (const auto& block : blocks_) {
    if (!block.dualRig) continue;
    const auto id = block.dualRig->firstNonFiniteBlockId();
    if (!id.empty()) return block.id + "/" + id;
  }
  return {};
}

std::vector<ClipStageSnapshot> RuntimeChain::takeClipDiagnostics()
{
  std::vector<ClipStageSnapshot> diagnostics;
  diagnostics.reserve(blocks_.size());
  for (auto& block : blocks_) {
    SignalStageKind kind = SignalStageKind::Cab;
    switch (block.kind) {
    case Block::Kind::Nam:
      kind = SignalStageKind::Nam;
      break;
    case Block::Kind::Cab:
      kind = SignalStageKind::Cab;
      break;
    case Block::Kind::IrReverb:
      kind = SignalStageKind::IrReverb;
      break;
    case Block::Kind::StereoWidener:
      kind = SignalStageKind::StereoWidener;
      break;
    case Block::Kind::Daisy:
      kind = SignalStageKind::Daisy;
      break;
    case Block::Kind::Compressor:
      kind = SignalStageKind::Compressor;
      break;
    case Block::Kind::NoiseGate:
      kind = SignalStageKind::NoiseGate;
      break;
    case Block::Kind::TransientShaper:
      kind = SignalStageKind::TransientShaper;
      break;
    case Block::Kind::ConsoleEq:
    case Block::Kind::Equalizer:
      kind = SignalStageKind::Equalizer;
      break;
    case Block::Kind::Wah:
      kind = SignalStageKind::Wah;
      break;
    case Block::Kind::Distortion:
      kind = SignalStageKind::Distortion;
      break;
    case Block::Kind::DualAmp:
      kind = SignalStageKind::DualAmp;
      break;
    case Block::Kind::DualRig:
      kind = SignalStageKind::DualRig;
      break;
    }
    diagnostics.push_back(takeLevel(*block.meter, kind, block.id));
  }
  return diagnostics;
}

void RuntimeChain::reset()
{
  for (auto& block : blocks_) {
    block.faulted = false;
    block.tailFramesRemaining = 0;
    block.lastEnabled = block.enabled->load(std::memory_order_relaxed);
    block.bypassMix = block.lastEnabled ? 1.0f : 0.0f;
    std::fill(block.bypassDryDelay.begin(), block.bypassDryDelay.end(), StereoSample{});
    block.bypassDryIndex = 0;
    if (block.nam) {
      block.nam->reset();
    }
    if (block.cab) {
      block.cab->reset();
      block.cabState->level = block.cabState->levelTarget.load(std::memory_order_relaxed);
      block.cabState->mix = block.cabState->mixTarget.load(std::memory_order_relaxed);
    }
    if (block.irReverb) {
      block.irReverb->reset();
    }
    if (block.stereoWidener) {
      block.stereoWidener->reset();
    }
    if (block.daisy) {
      block.daisy->reset();
    }
    if (block.compressor) {
      block.compressor->reset();
    }
    if (block.noiseGate) {
      block.noiseGate->reset();
    }
    if (block.transientShaper) {
      block.transientShaper->reset();
    }
    if (block.consoleEq) block.consoleEq->reset();
    if (block.equalizer) {
      block.equalizer->reset();
    }
    if (block.wah) {
      block.wah->reset();
    }
    if (block.distortion) {
      std::visit([](auto& processor) { processor.reset(); }, *block.distortion);
    }
    if (block.dualAmp) {
      block.dualAmp->reset();
    }
    if (block.dualRig) {
      block.dualRig->reset();
    }
  }
}

size_t RuntimeChain::tailFrames() const noexcept
{
  size_t tail = 0;
  for (const auto& block : blocks_) {
    if (block.cab) {
      tail += block.cab->tailFrames();
    }
    if (block.irReverb) {
      tail += block.irReverb->tailFrames();
    }
    if (block.daisy) {
      tail += block.daisy->tailFrames();
    }
    if (block.dualAmp) {
      tail += block.dualAmp->tailFrames();
    }
    if (block.dualRig) {
      tail += block.dualRig->tailFrames();
    }
  }
  return tail;
}

} // namespace ardor

#pragma once

#include "json.hpp"

#include "dsp/ClipDiagnostics.h"
#include "dsp/IrReverbProcessor.h"
#include "dsp/StereoWidenerProcessor.h"
#include "dsp/SignalRouting.h"
#include "dsp/SceneTransition.h"
#include "daisyfx/DaisyFxProcessor.h"
#include "dynamics/CompressorProcessor.h"
#include "dynamics/NoiseGateProcessor.h"
#include "dynamics/TransientShaperProcessor.h"
#include "equalizer/EqParameters.h"
#include "equalizer/ConsoleEqProcessor.h"
#include "tape/TapeProcessor.h"
#include "cheese/CheeseProcessor.h"
#include "rat/RatProcessor.h"
#include "wah/WahProcessor.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ardor {

class IrConvolver;
class NamProcessor;
enum class NamBackend;
struct DualRigLaneConfig;
struct DualAmpLaneConfig;

class RuntimeChain {
public:
  // Current latched inference failures; resets preserve faults until reload.
  uint64_t backendFaultCount() const noexcept;
  std::string firstBackendFaultBlockId() const;

  RuntimeChain();
  ~RuntimeChain();
  RuntimeChain(const RuntimeChain&) = delete;
  RuntimeChain& operator=(const RuntimeChain&) = delete;
  RuntimeChain(RuntimeChain&&) noexcept;
  RuntimeChain& operator=(RuntimeChain&&) noexcept;

  void prepareBlockSize(size_t frames);
  void clear();
  bool addNam(const std::filesystem::path& modelPath, double sampleRate, int maxBlockSize,
              std::string id = "nam", float slimmableSize = 1.0f,
              NamInputMode inputMode = NamInputMode::Sum,
              std::optional<float> inputReferenceLevelDbU = std::nullopt,
              const nlohmann::json& modelParameters = nlohmann::json::object(),
              float inputGainDb = 0.0f, float outputGainDb = 0.0f,
              NamOutputMode outputMode = NamOutputMode::Normalized);
  bool addDualAmp(std::string id, DualAmpLaneConfig left, DualAmpLaneConfig right,
                  NamInputMode inputMode, double sampleRate, int maxBlockSize,
                  bool requestParallel, int workerCpu, std::string& error);
  bool addDualRig(std::string id, DualRigLaneConfig left, DualRigLaneConfig right,
                  NamInputMode inputMode, double sampleRate, std::size_t blockSize,
                  bool requestParallel, int workerCpu, std::string& error,
                  DualRigJoin join = DualRigJoin::Stereo);
  void addCab(std::vector<float> impulse, float level, float mix, std::string id = "cab");
  // Convolution reverb. `right` may be empty for a mono impulse.
  bool addIrReverb(std::string id, std::vector<float> left, std::vector<float> right,
                   float sampleRate, std::string& error, bool sceneLetRing = false,
                   float reverbTimeRatio = 1.0f);
  // reverbTimeRatio prepares kernels: call this setter from the control thread.
  bool setIrReverbParameter(const std::string& id, const std::string& key, float value);
  bool setCabParameter(const std::string& id, const std::string& key, float value);
  bool addStereoWidener(std::string id, float sampleRate, std::string& error);
  bool setStereoWidenerParameter(const std::string& id, const std::string& key, float value);
  void addDaisy(std::string id, DaisyFxProcessor processor, bool sceneLetRing = false);
  void addCompressor(std::string id, CompressorProcessor processor);
  void addNoiseGate(std::string id, NoiseGateProcessor processor);
  void addTransientShaper(std::string id, TransientShaperProcessor processor);
  void addConsoleEq(std::string id, ConsoleEqProcessor processor);
  void addWah(std::string id, WahProcessor processor);
  void addDistortion(std::string id, RatProcessor processor);
  void addDistortion(std::string id, CheeseProcessor processor);
  void addDistortion(std::string id, TapeProcessor processor);
  bool addParametricEq(std::string id, const ParametricEqParams& params, float sampleRate, std::string& error);
  bool setParametricEqBand(const std::string& id, std::size_t band, const EqBandParams& params);
  bool setParametricEqPassFilter(const std::string& id, EqPassFilterKind kind,
                                 const EqPassFilterParams& params);
  bool setDaisyParameter(const std::string& id, const std::string& key, float normalized);
  bool setNamParameter(const std::string& id, const std::string& name, float value);
  bool setNamBlockParameter(const std::string& id, const std::string& key, float value);
  // Control-thread diagnostics for a direct serial NAM block (no nested lanes).
  std::optional<NamBackend> namBackend(const std::string& id) const;
  bool setCompressorParameter(const std::string& id, const std::string& key, float value);
  // Returns false (leaving outDb untouched) if `id` does not name a live
  // compressor block anywhere in the chain, including nested Dual Rig lanes.
  bool compressorGainReductionDb(const std::string& id, float& outDb) const;
  bool setNoiseGateParameter(const std::string& id, const std::string& key, float value);
  bool setTransientShaperParameter(const std::string& id, const std::string& key, float value);
  bool setConsoleEqParameter(const std::string& id, const std::string& key, float value);
  bool setWahParameter(const std::string& id, const std::string& key, float value);
  bool setDistortionParameter(const std::string& id, const std::string& key, float value);
  bool setBlockEnabled(const std::string& id, bool enabled);
  bool applySceneTarget(const SceneRuntimeAddress& address, float value) noexcept;
  // Negative cab arguments use each cabinet block's prepared level/mix. The
  // PedalEngine supplies non-negative smoothed values for its legacy
  // top-level cabinet control; nested Dual Rig lanes use prepared values.
  StereoSample process(StereoSample input, float cabLevel = -1.0f, float cabMix = -1.0f);
  // The live path processes complete, preallocated blocks. `input` is mono;
  // `left` and `right` receive the final stereo block.
  void processBlock(const float* input, float* left, float* right, size_t frames,
                    const float* cabLevels, const float* cabMixes);
  void processBlock(const float* input, float* left, float* right, size_t frames)
  {
    processBlock(input, left, right, frames, nullptr, nullptr);
  }
  void reset();
  // Sum of declared fixed latencies for the serial processors admitted in a
  // WDW lane, in host frames. Bypass and mix changes preserve these delays.
  // NAM/cab response timing and intentional effect delay/pre-delay are excluded.
  // WDW rejects nested Dual Amp/Rig splits; this is not a split alignment policy.
  size_t latencyFrames() const noexcept;
  bool heavyForOverlap() const noexcept;
  size_t tailFrames() const noexcept;
  uint64_t nonFiniteBlockCount() const noexcept;
  uint64_t parallelWaitOverBudgetCount() const noexcept;
  uint64_t workerUnderflowCount() const noexcept;
  pog3::RecoverySnapshot pog3Recovery() const noexcept;
  std::string firstNonFiniteBlockId() const;
  // Atomically consumes peaks and overload-frame counts accumulated since the
  // previous call. Snapshot allocation happens only on the calling/control
  // thread; the audio-thread observations are allocation-free.
  std::vector<ClipStageSnapshot> takeClipDiagnostics();

private:
  struct Block;
  struct FaultState;
  std::vector<Block> blocks_;
  size_t blockSize_ = 0;

  // Ping-pong storage owned by the chain. It is sized by prepareBlockSize(),
  // never resized by the normal realtime path, and lets adjacent processors
  // exchange whole blocks without hidden in-place assumptions.
  std::vector<float> leftA_;
  std::vector<float> rightA_;
  std::vector<float> leftB_;
  std::vector<float> rightB_;
  std::vector<float> monoScratch_;
  std::vector<float> bypassDryLeft_;
  std::vector<float> bypassDryRight_;
  std::shared_ptr<FaultState> faults_;
};

} // namespace ardor

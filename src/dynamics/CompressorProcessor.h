#pragma once

#include "daisyfx/DaisyFxProcessor.h"

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <memory>

namespace ardor {

// The knee-soft threshold/ratio law shared by the live detector path
// (CompressorProcessor::gainForLevel) and anything previewing the static
// curve without a live envelope (e.g. a UI demo mode with no real audio).
// Returns a gain change in dB (<= 0; 0 means no reduction).
float compressorStaticGainDb(float levelDb, float thresholdDb, float ratio, float kneeDb);

class CompressorProcessor {
public:
  CompressorProcessor() = default;
  CompressorProcessor(CompressorProcessor&&) noexcept = default;
  CompressorProcessor& operator=(CompressorProcessor&&) noexcept = default;
  bool configure(const nlohmann::json& params, float sampleRate, std::string& error);
  bool setParameterTarget(std::string_view key, float value);
  void reset();
  StereoSample process(StereoSample input);
  void processBlock(const float* inputLeft, const float* inputRight,
                    float* outputLeft, float* outputRight, std::size_t frames,
                    bool stereo = true);
  // Current gain reduction in dB (<= 0), published from the audio thread on
  // every process() call. Safe to read from another thread: it is stored in
  // the same LiveParameters block already used for cross-thread parameter
  // push, just carrying data the other direction.
  float currentGainReductionDb() const;

private:
  CompressorProcessor(const CompressorProcessor&) = delete;
  CompressorProcessor& operator=(const CompressorProcessor&) = delete;
  struct LiveParameters;
  enum class Detector {
    Peak,
    Rms
  };

  float thresholdDb_ = -24.0f;
  float ratio_ = 4.0f;
  float kneeDb_ = 6.0f;
  float kneeStartLinear_ = 0.0f;
  float attackCoefficient_ = 0.0f;
  float releaseCoefficient_ = 0.0f;
  float inputGain_ = 1.0f;
  float makeupGain_ = 1.0f;
  float mix_ = 1.0f;
  float sidechainHpfCoefficient_ = 0.0f;
  Detector detector_ = Detector::Peak;
  float sidechainPreviousInputLeft_ = 0.0f;
  float sidechainPreviousInputRight_ = 0.0f;
  float sidechainPreviousOutputLeft_ = 0.0f;
  float sidechainPreviousOutputRight_ = 0.0f;
  float envelopeLeft_ = 0.0f;
  float envelopeRight_ = 0.0f;
  float gain_ = 1.0f;
  float lastGainReductionDb_ = 0.0f;
  bool lastBlockStereo_ = true;
  float sampleRate_ = 48000.0f;
  std::shared_ptr<LiveParameters> liveParameters_;
  uint64_t liveRevision_ = 0;

  void refreshLiveParameters();
  float detectorLevel(float input, float& previousInput, float& previousOutput, float& envelope) const;
  float gainForLevel(float level, float& outGainDb) const;
};

} // namespace ardor

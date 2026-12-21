#pragma once

#include "equalizer/EqParameters.h"
#include "equalizer/ParametricEqMath.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <string>

namespace ardor {

class ParametricEqProcessor {
public:
  bool configure(const ParametricEqParams& params, float sampleRate, std::string& error);
  bool setBandTarget(std::size_t index, const EqBandParams& params);
  bool setPassFilterTarget(EqPassFilterKind kind, const EqPassFilterParams& params);
  void process(float& left, float& right);
  bool processBlock(const float* inputLeft, const float* inputRight,
                    float* outputLeft, float* outputRight, std::size_t frames,
                    bool stereo = true);
  void reset();

private:
  struct AtomicBand {
    std::atomic<bool> enabled{true};
    std::atomic<float> frequencyHz{1000.0f};
    std::atomic<float> q{1.0f};
    std::atomic<float> gainDb{0.0f};
  };

  struct AtomicPassFilter {
    std::atomic<bool> enabled{false};
    std::atomic<float> frequencyHz{1000.0f};
    std::atomic<float> q{0.70710678f};
    std::atomic<int> slopeDbPerOctave{12};
  };

  struct FilterState {
    float z1 = 0.0f;
    float z2 = 0.0f;

    float process(float input, const BiquadCoefficients& coefficients);
  };

  void updateCoefficients(std::size_t frames);
  void processPrepared(float& left, float& right);
  void processPreparedMono(float& sample);
  void syncRightFromLeft() noexcept;
  bool stereoStatesConverged() const noexcept;

  std::array<AtomicBand, kParametricEqBandCount> targets_{};
  std::array<EqBandParams, kParametricEqBandCount> current_{};
  std::array<BiquadCoefficients, kParametricEqBandCount> coefficients_{};
  std::array<bool, kParametricEqBandCount> bandActive_{};
  std::array<std::array<FilterState, 2>, kParametricEqBandCount> states_{};
  AtomicPassFilter highPassTarget_{};
  AtomicPassFilter lowPassTarget_{};
  EqPassFilterParams currentHighPass_{};
  EqPassFilterParams currentLowPass_{};
  PassFilterCascade highPassCascade_{};
  PassFilterCascade lowPassCascade_{};
  std::array<std::array<FilterState, 2>, 2> highPassStates_{};
  std::array<std::array<FilterState, 2>, 2> lowPassStates_{};
  float highPassMix_ = 0.0f;
  float lowPassMix_ = 0.0f;
  std::atomic<std::uint64_t> targetRevision_{0};
  std::uint64_t appliedRevision_ = 0;
  bool smoothingActive_ = false;
  bool lastBlockStereo_ = false;
  float sampleRate_ = 48000.0f;
  std::size_t scalarSamplesUntilUpdate_ = 0;
  bool configured_ = false;
};

} // namespace ardor

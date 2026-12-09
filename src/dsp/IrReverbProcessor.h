#pragma once

#include "daisyfx/DaisyFxProcessor.h"
#include "dsp/NonUniformConvolver.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ardor {

struct IrReverbLiveParameters;
struct IrReverbKernel;

struct IrReverbFrame {
  StereoSample mixed;
  // The wet contribution after the block's mix and level controls. Keeping
  // this separate lets scene bypass preserve a tail without adding a second
  // dry signal or advancing the convolution engine twice.
  StereoSample wet;
};

// True convolution reverb.
//
// Long-tail accumulation is spread across large scheduled partitions instead
// of arriving as one callback-boundary burst. The first 1024 taps use 128-frame
// partitions so initial reflections begin after 2.67 ms at 48 kHz; the rest use
// 1024-frame partitions to keep the steady-state cost low. Only the
// nonredundant half of each real-input spectrum is stored and multiplied.
//
// The partition delay lands on the wet path only; the dry passes straight
// through. On a reverb that reads as pre-delay rather than as latency, which is
// why it is reported through preDelayFrames() and folded into the displayed
// pre-delay instead of being handed to the host for compensation. Compensating
// it would delay the dry signal to match, which is the opposite of wanted.
class IrReverbProcessor {
public:
  IrReverbProcessor();
  ~IrReverbProcessor();
  IrReverbProcessor(const IrReverbProcessor&) = delete;
  IrReverbProcessor& operator=(const IrReverbProcessor&) = delete;
  // Impulses longer than this are truncated. At 48 kHz a 4 s stereo impulse
  // uses about 10 MB including the retained original samples. A live decay
  // edit temporarily retains additional prepared spectra during its crossfade.
  static constexpr float MAX_IMPULSE_SECONDS = 4.0f;
  static constexpr std::size_t PARTITION_FRAMES =
      NonUniformConvolver::EARLY_PARTITION_FRAMES;
  // Ends of the wet tone controls; at these values the filter is bypassed.
  static constexpr float LOW_CUT_MIN_HZ = 20.0f;
  static constexpr float LOW_CUT_MAX_HZ = 2000.0f;
  static constexpr float HIGH_CUT_MIN_HZ = 500.0f;
  static constexpr float HIGH_CUT_MAX_HZ = 20000.0f;

  // `right` may be empty, in which case `left` feeds both channels.
  bool load(std::vector<float> left, std::vector<float> right, float sampleRate,
            std::string& error, float reverbTimeRatio = 1.0f);
  void reset();

  void setMix(float mix);              // 0..1
  void setLevelDb(float levelDb);
  void setPreDelayMs(float milliseconds);
  void setLowCutHz(float hz);          // high-pass on the wet path
  void setHighCutHz(float hz);         // low-pass on the wet path
  // Control thread only: prepares FFT kernels and publishes a live crossfade.
  // 1 preserves the recording; .25 quarters its estimated decay time.
  // Short or non-decaying impulses without a reliable estimate are unchanged.
  void setReverbTimeRatio(float ratio);
  std::optional<float> originalRt60Seconds() const noexcept { return originalRt60_; }

  StereoSample process(StereoSample input);
  IrReverbFrame processFrame(StereoSample input);
  void processBlock(const float* inLeft, const float* inRight,
                    float* outLeft, float* outRight, std::size_t frames);

  // Delay the wet path carries before any pre-delay is added, in frames.
  std::size_t preDelayFrames() const noexcept { return PARTITION_FRAMES; }
  std::size_t tailFrames() const noexcept;
  bool loaded() const noexcept { return loaded_; }

private:
  // 2nd-order Butterworth (12 dB/oct) TDF-II biquad for clean wet tail shaping.
  struct BiquadCoeffs {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f;
    float a1 = 0.0f, a2 = 0.0f;
  };
  struct Biquad {
    BiquadCoeffs c{};
    float s1 = 0.0f, s2 = 0.0f;
    void reset() { s1 = s2 = 0.0f; }
    void set(const BiquadCoeffs& coeffs) { c = coeffs; }
    void slewToward(const BiquadCoeffs& target, float step) {
      c.b0 += step * (target.b0 - c.b0);
      c.b1 += step * (target.b1 - c.b1);
      c.b2 += step * (target.b2 - c.b2);
      c.a1 += step * (target.a1 - c.a1);
      c.a2 += step * (target.a2 - c.a2);
    }
    float process(float x) {
      const float y = c.b0 * x + s1;
      s1 = c.b1 * x - c.a1 * y + s2;
      s2 = c.b2 * x - c.a2 * y;
      return y;
    }
  };

  static BiquadCoeffs butterworthCoeffs(bool highPass, float cutoffHz, float sampleRate);
  void updateFilters();
  void refreshLiveParameters() noexcept;
  void beginKernelTransition() noexcept;
  void finishKernelTransition() noexcept;
  void retireKernel(IrReverbKernel* kernel) noexcept;

  NonUniformConvolver left_;
  NonUniformConvolver right_;
  bool loaded_ = false;
  float sampleRate_ = 48000.0f;
  std::size_t impulseFrames_ = 0;
  std::vector<float> originalLeft_, originalRight_;
  std::optional<float> originalRt60_;
  std::size_t impulseOnset_ = 0;
  float requestedReverbTimeRatio_ = 1.0f; // control thread only
  std::unique_ptr<IrReverbKernel> activeKernel_, nextKernel_; // audio thread only
  std::size_t kernelWarmupRemaining_ = 0;
  std::size_t kernelFadeFrame_ = 0;

  // Pre-delay sits ahead of the convolver, so its buffer only needs to cover
  // the additional delay the user asks for.
  std::vector<float> preLeft_;
  std::vector<float> preRight_;
  std::size_t preMask_ = 0;
  std::size_t preWrite_ = 0;
  std::size_t preDelaySamples_ = 0;
  std::size_t preDelayCurrent_ = 0;
  std::size_t preDelayTarget_ = 0;
  std::size_t preDelayFadeRemaining_ = 0;

  Biquad lowCutL_, lowCutR_, highCutL_, highCutR_;
  float lowCutHz_ = LOW_CUT_MIN_HZ;
  float highCutHz_ = HIGH_CUT_MAX_HZ;
  // At the ends of their travel these controls are off, not merely gentle. A
  // low-pass at 20 kHz still costs a few percent of a transient, so leaving it
  // in circuit would mean the tail never matches the impulse it was loaded from.
  bool lowCutActive_ = false;
  bool highCutActive_ = false;
  BiquadCoeffs lowCutTarget_{};
  BiquadCoeffs highCutTarget_{};
  float lowCutMix_ = 0.0f;
  float highCutMix_ = 0.0f;

  float mixTarget_ = 0.35f;
  float mix_ = 0.35f;
  float levelTarget_ = 1.0f;
  float level_ = 1.0f;
  std::shared_ptr<IrReverbLiveParameters> liveParameters_;
  std::uint64_t liveRevision_ = 0;
};

} // namespace ardor

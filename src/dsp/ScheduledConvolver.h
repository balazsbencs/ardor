#pragma once

#include "dsp/RealtimeFft.h"

#include <complex>
#include <cstddef>
#include <vector>
#include <memory>

namespace ardor {

// Uniformly partitioned convolution with the per-partition work spread evenly
// across the period between block boundaries.
class ScheduledConvolver {
public:
  // Split real/imaginary representation enables SIMD FMA vectorization in the
  // frequency-domain MAC without C99 complex NaN/Inf helper calls (__mulsc3).
  struct SplitSpectrum {
    std::vector<float> re;
    std::vector<float> im;
  };
  using PreparedImpulse = std::vector<SplitSpectrum>;
  struct Frame { float current; float next; };

  // `impulse` may be any length; `partitionFrames` must be a power of two.
  void load(std::vector<float> impulse, std::size_t partitionFrames);
  void reset();
  bool loaded() const noexcept { return !impulse_.empty(); }

  std::size_t partitionFrames() const noexcept { return partition_; }
  std::size_t impulseFrames() const noexcept { return impulse_.size(); }

  // Feeds one sample and returns one sample, delayed by partitionFrames().
  float process(float input);

  // Control-thread preparation, with the same length/partition geometry as
  // load(). The FFT plans are immutable; workspaces belong to this call.
  PreparedImpulse prepareImpulse(const std::vector<float>& impulse) const;

  // Two kernels share one input history during a live IR edit. The caller
  // warms next, crossfades the returned samples, then promotes its state.
  Frame processFrame(float input, const PreparedImpulse* current,
                     const PreparedImpulse* next);
  void finishTransition() noexcept;

private:
  void beginPeriod();
  void advanceSchedule(const PreparedImpulse& current, const PreparedImpulse* next);
  void closeBlock(const PreparedImpulse& current, const PreparedImpulse* next);
  void accumulate(std::size_t p, const SplitSpectrum& x,
                  const PreparedImpulse& current, const PreparedImpulse* next);
  void render(const SplitSpectrum& accumulator,
              std::vector<float>& overlap, std::vector<float>& output);

  std::vector<float> impulse_;
  std::size_t partition_ = 0;
  std::size_t fftSize_ = 0;
  std::size_t frequencyBins_ = 0;
  std::size_t partitionCount_ = 0;
  RealtimeFft fft_;

  std::shared_ptr<const PreparedImpulse> impulseSpectra_;
  std::vector<SplitSpectrum> inputSpectra_;
  std::size_t newestInput_ = 0;

  SplitSpectrum accumulator_;
  SplitSpectrum nextAccumulator_;
  std::vector<float> timeScratch_;
  std::vector<std::complex<float>> freqScratch_;
  std::vector<float> overlap_;
  std::vector<float> inBuffer_;
  std::vector<float> outBuffer_;
  std::vector<float> nextOverlap_;
  std::vector<float> nextOutBuffer_;
  const PreparedImpulse* transitioning_ = nullptr;
  std::size_t fill_ = 0;

  // Spreads partitionCount_ - 1 multiply passes over partition_ samples without
  // needing a division per sample.
  std::size_t schedulePending_ = 0;
  std::size_t scheduleCursor_ = 1;
};

} // namespace ardor

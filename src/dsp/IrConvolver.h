#pragma once

#include "dsp/RealtimeFft.h"

#include <complex>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <memory>

namespace ardor {

class IrConvolver {
public:
  void loadImpulse(std::vector<float> impulse);
  void prepareBlockSize(size_t frames);
  float processSample(float input);
  void processBlock(const float* input, float* output, size_t frames);
  void reset();
  size_t tailFrames() const noexcept;
  uint64_t blockSizeMismatchCount() const noexcept;

private:
  struct SplitSpectrum {
    std::vector<float> re;
    std::vector<float> im;
  };

  struct FlatSpectra {
    std::vector<float> re;
    std::vector<float> im;
    size_t partitionCount = 0;
    size_t stride = 0;
  };

  void preparePartitions(size_t frames, bool cacheable);

  std::vector<float> impulse_;
  std::vector<float> history_;
  size_t pos_ = 0;

  size_t blockSize_ = 0;
  uint64_t blockSizeMismatchCount_ = 0;
  size_t fftSize_ = 0;
  size_t frequencyBins_ = 0;
  size_t binStride_ = 0;
  size_t writeIndex_ = 0;
  std::vector<float> overlap_;
  std::vector<float> timeScratch_;
  std::vector<std::complex<float>> freqScratch_;
  SplitSpectrum sum_;
  std::shared_ptr<const FlatSpectra> impulsePartitions_;
  FlatSpectra inputPartitions_;
  RealtimeFft fft_;
};

} // namespace ardor

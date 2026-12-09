#pragma once

#include <complex>
#include <cstddef>
#include <memory>
#include <mutex>
#include <vector>

namespace ardor {

// Shared serialization lock for FFTW3f plan creation/destruction across all
// Ardor DSP subsystems (convolution and POG3). Never acquired on audio execution.
std::mutex& fftwPlannerMutex() noexcept;

// Real-time FFT wrapper backed by single-precision FFTW3f (FFTW_NO_BUFFERING).
//
// Plans are created once in prepare() under fftwPlannerMutex(); transform(),
// forwardReal(), and inverseReal() perform zero allocations and acquire no locks.
class RealtimeFft {
public:
  // `size` must be a power of two >= 2.
  void prepare(std::size_t size);
  std::size_t size() const noexcept { return size_; }

  // Complex-to-complex transform (normalized by 1/size on inverse).
  void transform(std::vector<std::complex<float>>& values, bool inverse) const;

  // Real-to-complex forward FFT: reads `size()` real floats from `timeData`
  // and writes `size()/2 + 1` complex bins to `freqData`. Unnormalized.
  void forwardReal(float* timeData, std::complex<float>* freqData) const noexcept;

  // Complex-to-real inverse FFT: reads (and may overwrite!) `size()/2 + 1`
  // complex bins from `freqData` and writes `size()` real floats to `timeData`.
  // Unnormalized (caller scales by 1/size, or pre-scales the filter spectrum).
  void inverseReal(std::complex<float>* freqData, float* timeData) const noexcept;

private:
  struct Plans;
  std::size_t size_ = 0;
  std::shared_ptr<Plans> plans_;
};

// Smallest power of two greater than or equal to `value`.
std::size_t nextPowerOfTwo(std::size_t value);

} // namespace ardor

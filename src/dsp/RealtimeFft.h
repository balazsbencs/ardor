#pragma once

#include <complex>
#include <cstddef>
#include <memory>
#include <vector>

namespace ardor {

// Real-time FFT wrapper backed by single-precision PFFFT (SIMD SSE/NEON).
//
// Plans are created once in prepare() with no global lock; transform(),
// forwardReal(), and inverseReal() perform zero allocations on the audio thread
// and acquire no locks.
class RealtimeFft {
public:
  RealtimeFft() = default;
  RealtimeFft(const RealtimeFft&);
  RealtimeFft& operator=(const RealtimeFft&);
  RealtimeFft(RealtimeFft&&) noexcept = default;
  RealtimeFft& operator=(RealtimeFft&&) noexcept = default;

  // `size` must be a power of two >= 2.
  void prepare(std::size_t size);
  std::size_t size() const noexcept { return size_; }

  // Complex-to-complex transform (normalized by 1/size on inverse).
  void transform(std::vector<std::complex<float>>& values, bool inverse) const;

  // Real transforms require exclusive access to this instance. Copy it
  // on the control thread for independent scratch during live IR edits.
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

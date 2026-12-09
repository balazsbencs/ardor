#include "dsp/RealtimeFft.h"

#include <fftw3.h>
#include <stdexcept>

namespace ardor {

std::mutex& fftwPlannerMutex() noexcept
{
  static std::mutex mutex;
  return mutex;
}

std::size_t nextPowerOfTwo(std::size_t value)
{
  std::size_t out = 1;
  while (out < value) out <<= 1;
  return out;
}

struct RealtimeFft::Plans {
  fftwf_plan forwardComplex = nullptr;
  fftwf_plan inverseComplex = nullptr;
  fftwf_plan forwardReal = nullptr;
  fftwf_plan inverseReal = nullptr;
  fftwf_plan unalignedForwardComplex = nullptr;
  fftwf_plan unalignedInverseComplex = nullptr;
  fftwf_plan unalignedForwardReal = nullptr;
  fftwf_plan unalignedInverseReal = nullptr;
  int realAlignment = 0;
  int freqAlignment = 0;
  int complexAlignment = 0;

  explicit Plans(std::size_t n)
  {
    std::vector<float> dummyTime(n, 0.0f);
    std::vector<std::complex<float>> dummyFreq(n / 2 + 1);
    std::vector<std::complex<float>> dummyComplex(n);
    auto* timePtr = dummyTime.data();
    auto* freqPtr = reinterpret_cast<fftwf_complex*>(dummyFreq.data());
    auto* complexPtr = reinterpret_cast<fftwf_complex*>(dummyComplex.data());

    std::lock_guard lock(fftwPlannerMutex());
    realAlignment = fftwf_alignment_of(timePtr);
    freqAlignment = fftwf_alignment_of(reinterpret_cast<float*>(freqPtr));
    complexAlignment = fftwf_alignment_of(reinterpret_cast<float*>(complexPtr));

    // FFTW_ESTIMATE keeps preset/IR loading instantaneous while still using
    // SIMD codelets; FFTW_NO_BUFFERING guarantees zero heap allocation during
    // execute() on the audio thread.
    constexpr unsigned alignedFlags = FFTW_ESTIMATE | FFTW_NO_BUFFERING;
    constexpr unsigned unalignedFlags = FFTW_ESTIMATE | FFTW_UNALIGNED | FFTW_NO_BUFFERING;
    const int sizeInt = static_cast<int>(n);

    forwardReal = fftwf_plan_dft_r2c_1d(sizeInt, timePtr, freqPtr, alignedFlags);
    inverseReal = fftwf_plan_dft_c2r_1d(sizeInt, freqPtr, timePtr, alignedFlags);
    unalignedForwardReal = fftwf_plan_dft_r2c_1d(sizeInt, timePtr, freqPtr, unalignedFlags);
    unalignedInverseReal = fftwf_plan_dft_c2r_1d(sizeInt, freqPtr, timePtr, unalignedFlags);

    forwardComplex = fftwf_plan_dft_1d(sizeInt, complexPtr, complexPtr, FFTW_FORWARD, alignedFlags);
    inverseComplex = fftwf_plan_dft_1d(sizeInt, complexPtr, complexPtr, FFTW_BACKWARD, alignedFlags);
    unalignedForwardComplex = fftwf_plan_dft_1d(
        sizeInt, complexPtr, complexPtr, FFTW_FORWARD, unalignedFlags);
    unalignedInverseComplex = fftwf_plan_dft_1d(
        sizeInt, complexPtr, complexPtr, FFTW_BACKWARD, unalignedFlags);

    if (!forwardReal || !inverseReal || !unalignedForwardReal || !unalignedInverseReal
        || !forwardComplex || !inverseComplex || !unalignedForwardComplex || !unalignedInverseComplex) {
      destroy();
      throw std::runtime_error("FFTW3f planning failed");
    }
  }

  ~Plans()
  {
    std::lock_guard lock(fftwPlannerMutex());
    destroy();
  }

  Plans(const Plans&) = delete;
  Plans& operator=(const Plans&) = delete;

  void destroy() noexcept
  {
    for (auto plan : {forwardComplex, inverseComplex, forwardReal, inverseReal,
                      unalignedForwardComplex, unalignedInverseComplex,
                      unalignedForwardReal, unalignedInverseReal}) {
      if (plan) fftwf_destroy_plan(plan);
    }
  }
};

void RealtimeFft::prepare(std::size_t size)
{
  if (size == size_ && plans_) return;
  size_ = size;
  plans_ = size >= 2 ? std::make_shared<Plans>(size) : nullptr;
}

void RealtimeFft::transform(std::vector<std::complex<float>>& values, bool inverse) const
{
  if (!plans_ || values.size() != size_) return;
  auto* data = reinterpret_cast<fftwf_complex*>(values.data());
  const bool aligned = fftwf_alignment_of(reinterpret_cast<float*>(data)) == plans_->complexAlignment;
  const auto plan = inverse
      ? (aligned ? plans_->inverseComplex : plans_->unalignedInverseComplex)
      : (aligned ? plans_->forwardComplex : plans_->unalignedForwardComplex);
  fftwf_execute_dft(plan, data, data);
  if (inverse) {
    const float scale = 1.0f / static_cast<float>(size_);
    for (auto& x : values) x *= scale;
  }
}

void RealtimeFft::forwardReal(float* timeData, std::complex<float>* freqData) const noexcept
{
  if (!plans_) return;
  auto* freq = reinterpret_cast<fftwf_complex*>(freqData);
  const bool aligned = fftwf_alignment_of(timeData) == plans_->realAlignment
      && fftwf_alignment_of(reinterpret_cast<float*>(freq)) == plans_->freqAlignment;
  fftwf_execute_dft_r2c(aligned ? plans_->forwardReal : plans_->unalignedForwardReal,
                        timeData, freq);
}

void RealtimeFft::inverseReal(std::complex<float>* freqData, float* timeData) const noexcept
{
  if (!plans_) return;
  auto* freq = reinterpret_cast<fftwf_complex*>(freqData);
  const bool aligned = fftwf_alignment_of(timeData) == plans_->realAlignment
      && fftwf_alignment_of(reinterpret_cast<float*>(freq)) == plans_->freqAlignment;
  fftwf_execute_dft_c2r(aligned ? plans_->inverseReal : plans_->unalignedInverseReal,
                        freq, timeData);
}

} // namespace ardor

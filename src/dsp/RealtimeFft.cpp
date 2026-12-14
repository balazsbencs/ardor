#include "dsp/RealtimeFft.h"

#include <pffft/pffft.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace ardor {

namespace {

constexpr std::size_t kMinPffftSize = 32;
constexpr std::size_t kMaxStackSize = 4096;
constexpr double kTwoPi = 6.2831853071795864769;

inline bool isAligned16(const void* ptr) noexcept
{
  return (reinterpret_cast<std::uintptr_t>(ptr) & 15u) == 0;
}

// In-place radix-2 fallback for tiny sizes and concurrent large complex transforms.
void transformRadix2(std::complex<float>* data, std::size_t n, bool inverse) noexcept
{
  for (std::size_t i = 1, j = 0; i < n; ++i) {
    std::size_t bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) std::swap(data[i], data[j]);
  }
  const double sign = inverse ? 1.0 : -1.0;
  for (std::size_t len = 2; len <= n; len <<= 1) {
    const double angle = sign * kTwoPi / static_cast<double>(len);
    const std::complex<double> wlen(std::cos(angle), std::sin(angle));
    for (std::size_t i = 0; i < n; i += len) {
      std::complex<double> w(1.0, 0.0);
      const std::size_t half = len >> 1;
      for (std::size_t j = 0; j < half; ++j) {
        const auto u = data[i + j];
        const auto v = data[i + j + half] * std::complex<float>(w);
        data[i + j] = u + v;
        data[i + j + half] = u - v;
        w *= wlen;
      }
    }
  }
}

} // namespace

std::size_t nextPowerOfTwo(std::size_t value)
{
  std::size_t out = 1;
  while (out < value) out <<= 1;
  return out;
}

struct RealtimeFft::Plans {
  std::size_t n = 0;
  PFFFT_Setup* realSetup = nullptr;
  PFFFT_Setup* complexSetup = nullptr;
  // Preallocated 64-byte aligned work/scratch buffers for large sizes (> 4096)
  // so execution never risks overflowing small audio worker thread stacks and
  // performs zero heap allocations.
  float* largeWork = nullptr;
  float* largeScratch = nullptr;
  mutable std::atomic_flag complexBusy = ATOMIC_FLAG_INIT;

  explicit Plans(std::size_t size) : n(size)
  {
    if (size < kMinPffftSize) return;
    realSetup = pffft_new_setup(static_cast<int>(size), PFFFT_REAL);
    complexSetup = pffft_new_setup(static_cast<int>(size), PFFFT_COMPLEX);
    if (!realSetup || !complexSetup) {
      destroy();
      throw std::runtime_error("PFFFT planning failed");
    }
    if (size > kMaxStackSize) {
      largeWork = static_cast<float*>(pffft_aligned_malloc(2 * size * sizeof(float)));
      largeScratch = static_cast<float*>(pffft_aligned_malloc(2 * size * sizeof(float)));
      if (!largeWork || !largeScratch) {
        destroy();
        throw std::runtime_error("PFFFT workspace allocation failed");
      }
    }
  }

  ~Plans() { destroy(); }
  Plans(const Plans&) = delete;
  Plans& operator=(const Plans&) = delete;

  void destroy() noexcept
  {
    if (realSetup) { pffft_destroy_setup(realSetup); realSetup = nullptr; }
    if (complexSetup) { pffft_destroy_setup(complexSetup); complexSetup = nullptr; }
    if (largeWork) { pffft_aligned_free(largeWork); largeWork = nullptr; }
    if (largeScratch) { pffft_aligned_free(largeScratch); largeScratch = nullptr; }
  }
};

RealtimeFft::RealtimeFft(const RealtimeFft& other)
{
  if (other.size_ > kMaxStackSize) prepare(other.size_);
  else {
    size_ = other.size_;
    plans_ = other.plans_;
  }
}

RealtimeFft& RealtimeFft::operator=(const RealtimeFft& other)
{
  if (this != &other) *this = RealtimeFft(other);
  return *this;
}

void RealtimeFft::prepare(std::size_t size)
{
  if (size == size_ && plans_) return;
  if (size >= 2 && (size & (size - 1)) != 0)
    throw std::invalid_argument("RealtimeFft requires a power-of-two size");
  plans_ = size >= 2 ? std::make_shared<Plans>(size) : nullptr;
  size_ = size;
}

void RealtimeFft::transform(std::vector<std::complex<float>>& values, bool inverse) const
{
  if (!plans_ || values.size() != size_) return;
  if (size_ < kMinPffftSize) {
    transformRadix2(values.data(), size_, inverse);
    if (inverse) {
      const float scale = 1.0f / static_cast<float>(size_);
      for (auto& x : values) x *= scale;
    }
    return;
  }

  auto* data = reinterpret_cast<float*>(values.data());
  const pffft_direction_t dir = inverse ? PFFFT_BACKWARD : PFFFT_FORWARD;
  const bool aligned = isAligned16(data);

  if (size_ <= kMaxStackSize) {
    alignas(64) float work[2 * kMaxStackSize];
    if (aligned) {
      pffft_transform_ordered(plans_->complexSetup, data, data, work, dir);
    } else {
      alignas(64) float scratch[2 * kMaxStackSize];
      std::memcpy(scratch, data, 2 * size_ * sizeof(float));
      pffft_transform_ordered(plans_->complexSetup, scratch, scratch, work, dir);
      std::memcpy(data, scratch, 2 * size_ * sizeof(float));
    }
  } else {
    // SpectralPlan may be shared across renderers. A busy workspace must
    // never make the other renderer wait or allocate on the audio thread.
    if (plans_->complexBusy.test_and_set(std::memory_order_acquire)) {
      transformRadix2(values.data(), size_, inverse);
    } else {
      auto* buffer = aligned ? data : plans_->largeScratch;
      if (!aligned) std::memcpy(buffer, data, 2 * size_ * sizeof(float));
      pffft_transform_ordered(plans_->complexSetup, buffer, buffer, plans_->largeWork, dir);
      if (!aligned) std::memcpy(data, buffer, 2 * size_ * sizeof(float));
      plans_->complexBusy.clear(std::memory_order_release);
    }
  }

  if (inverse) {
    const float scale = 1.0f / static_cast<float>(size_);
    for (auto& x : values) x *= scale;
  }
}

void RealtimeFft::forwardReal(float* timeData, std::complex<float>* freqData) const noexcept
{
  if (!plans_) return;
  if (size_ < kMinPffftSize) {
    std::complex<float> buf[kMinPffftSize];
    for (std::size_t i = 0; i < size_; ++i) buf[i] = {timeData[i], 0.0f};
    transformRadix2(buf, size_, false);
    for (std::size_t k = 0; k <= size_ / 2; ++k) freqData[k] = buf[k];
    return;
  }

  auto* out = reinterpret_cast<float*>(freqData);
  const bool aligned = isAligned16(timeData) && isAligned16(out);

  if (size_ <= kMaxStackSize) {
    alignas(64) float work[kMaxStackSize];
    if (aligned) {
      pffft_transform_ordered(plans_->realSetup, timeData, out, work, PFFFT_FORWARD);
    } else {
      alignas(64) float scratch[kMaxStackSize];
      std::memcpy(scratch, timeData, size_ * sizeof(float));
      pffft_transform_ordered(plans_->realSetup, scratch, scratch, work, PFFFT_FORWARD);
      std::memcpy(out, scratch, size_ * sizeof(float));
    }
  } else {
    auto* work = plans_->largeWork;
    auto* scratch = plans_->largeScratch;
    if (aligned) {
      pffft_transform_ordered(plans_->realSetup, timeData, out, work, PFFFT_FORWARD);
    } else {
      std::memcpy(scratch, timeData, size_ * sizeof(float));
      pffft_transform_ordered(plans_->realSetup, scratch, scratch, work, PFFFT_FORWARD);
      std::memcpy(out, scratch, size_ * sizeof(float));
    }
  }

  // PFFFT stores F(0) in out[0] and F(N/2) in out[1]; bins 1..N/2-1 are in place.
  const float nyquist = out[1];
  freqData[0] = {out[0], 0.0f};
  freqData[size_ / 2] = {nyquist, 0.0f};
}

void RealtimeFft::inverseReal(std::complex<float>* freqData, float* timeData) const noexcept
{
  if (!plans_) return;
  if (size_ < kMinPffftSize) {
    std::complex<float> buf[kMinPffftSize];
    const std::size_t half = size_ / 2;
    buf[0] = {freqData[0].real(), 0.0f};
    buf[half] = {freqData[half].real(), 0.0f};
    for (std::size_t k = 1; k < half; ++k) {
      buf[k] = freqData[k];
      buf[size_ - k] = std::conj(freqData[k]);
    }
    transformRadix2(buf, size_, true);
    for (std::size_t i = 0; i < size_; ++i) timeData[i] = buf[i].real();
    return;
  }

  auto* in = reinterpret_cast<float*>(freqData);
  const float nyquist = freqData[size_ / 2].real();
  const bool aligned = isAligned16(in) && isAligned16(timeData);

  if (size_ <= kMaxStackSize) {
    alignas(64) float work[kMaxStackSize];
    if (aligned) {
      in[1] = nyquist;
      pffft_transform_ordered(plans_->realSetup, in, timeData, work, PFFFT_BACKWARD);
    } else {
      alignas(64) float scratch[kMaxStackSize];
      std::memcpy(scratch, in, size_ * sizeof(float));
      scratch[1] = nyquist;
      pffft_transform_ordered(plans_->realSetup, scratch, scratch, work, PFFFT_BACKWARD);
      std::memcpy(timeData, scratch, size_ * sizeof(float));
    }
  } else {
    auto* work = plans_->largeWork;
    auto* scratch = plans_->largeScratch;
    if (aligned) {
      in[1] = nyquist;
      pffft_transform_ordered(plans_->realSetup, in, timeData, work, PFFFT_BACKWARD);
    } else {
      std::memcpy(scratch, in, size_ * sizeof(float));
      scratch[1] = nyquist;
      pffft_transform_ordered(plans_->realSetup, scratch, scratch, work, PFFFT_BACKWARD);
      std::memcpy(timeData, scratch, size_ * sizeof(float));
    }
  }
}

} // namespace ardor

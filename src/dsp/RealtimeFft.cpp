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

// In-place radix-2 Cooley-Tukey fallback for tiny power-of-two sizes (< 32)
// below PFFFT's minimum real transform size of 32.
void transformSmallComplex(std::complex<float>* data, std::size_t n, bool inverse) noexcept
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
    const std::complex<float> wlen(
        static_cast<float>(std::cos(angle)),
        static_cast<float>(std::sin(angle)));
    for (std::size_t i = 0; i < n; i += len) {
      std::complex<float> w(1.0f, 0.0f);
      const std::size_t half = len >> 1;
      for (std::size_t j = 0; j < half; ++j) {
        const auto u = data[i + j];
        const auto v = data[i + j + half] * w;
        data[i + j] = u + v;
        data[i + j + half] = u - v;
        w *= wlen;
      }
    }
  }
}

struct AlignedBuffer {
  float* ptr = nullptr;
  bool owned = false;

  AlignedBuffer() = default;
  AlignedBuffer(float* p, bool own) noexcept : ptr(p), owned(own) {}
  ~AlignedBuffer() { if (owned && ptr) pffft_aligned_free(ptr); }
  AlignedBuffer(const AlignedBuffer&) = delete;
  AlignedBuffer& operator=(const AlignedBuffer&) = delete;
};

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
  // performs zero heap allocations in the uncontended case.
  float* largeWork = nullptr;
  float* largeScratch = nullptr;
  mutable std::atomic_flag largeBusy = ATOMIC_FLAG_INIT;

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

void RealtimeFft::prepare(std::size_t size)
{
  if (size == size_ && plans_) return;
  if (size >= 2 && (size & (size - 1)) != 0)
    throw std::invalid_argument("RealtimeFft requires a power-of-two size");
  size_ = size;
  plans_ = size >= 2 ? std::make_shared<Plans>(size) : nullptr;
}

void RealtimeFft::transform(std::vector<std::complex<float>>& values, bool inverse) const
{
  if (!plans_ || values.size() != size_) return;
  if (size_ < kMinPffftSize) {
    transformSmallComplex(values.data(), size_, inverse);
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
    const bool locked = !plans_->largeBusy.test_and_set(std::memory_order_acquire);
    AlignedBuffer work(
        locked ? plans_->largeWork
               : static_cast<float*>(pffft_aligned_malloc(2 * size_ * sizeof(float))),
        !locked);
    if (aligned) {
      pffft_transform_ordered(plans_->complexSetup, data, data, work.ptr, dir);
    } else {
      AlignedBuffer scratch(
          locked ? plans_->largeScratch
                 : static_cast<float*>(pffft_aligned_malloc(2 * size_ * sizeof(float))),
          !locked);
      std::memcpy(scratch.ptr, data, 2 * size_ * sizeof(float));
      pffft_transform_ordered(plans_->complexSetup, scratch.ptr, scratch.ptr, work.ptr, dir);
      std::memcpy(data, scratch.ptr, 2 * size_ * sizeof(float));
    }
    if (locked) plans_->largeBusy.clear(std::memory_order_release);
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
    transformSmallComplex(buf, size_, false);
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
    const bool locked = !plans_->largeBusy.test_and_set(std::memory_order_acquire);
    AlignedBuffer work(
        locked ? plans_->largeWork
               : static_cast<float*>(pffft_aligned_malloc(size_ * sizeof(float))),
        !locked);
    if (aligned) {
      pffft_transform_ordered(plans_->realSetup, timeData, out, work.ptr, PFFFT_FORWARD);
    } else {
      AlignedBuffer scratch(
          locked ? plans_->largeScratch
                 : static_cast<float*>(pffft_aligned_malloc(size_ * sizeof(float))),
          !locked);
      std::memcpy(scratch.ptr, timeData, size_ * sizeof(float));
      pffft_transform_ordered(plans_->realSetup, scratch.ptr, scratch.ptr, work.ptr, PFFFT_FORWARD);
      std::memcpy(out, scratch.ptr, size_ * sizeof(float));
    }
    if (locked) plans_->largeBusy.clear(std::memory_order_release);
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
    transformSmallComplex(buf, size_, true);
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
    const bool locked = !plans_->largeBusy.test_and_set(std::memory_order_acquire);
    AlignedBuffer work(
        locked ? plans_->largeWork
               : static_cast<float*>(pffft_aligned_malloc(size_ * sizeof(float))),
        !locked);
    if (aligned) {
      in[1] = nyquist;
      pffft_transform_ordered(plans_->realSetup, in, timeData, work.ptr, PFFFT_BACKWARD);
    } else {
      AlignedBuffer scratch(
          locked ? plans_->largeScratch
                 : static_cast<float*>(pffft_aligned_malloc(size_ * sizeof(float))),
          !locked);
      std::memcpy(scratch.ptr, in, size_ * sizeof(float));
      scratch.ptr[1] = nyquist;
      pffft_transform_ordered(plans_->realSetup, scratch.ptr, scratch.ptr, work.ptr, PFFFT_BACKWARD);
      std::memcpy(timeData, scratch.ptr, size_ * sizeof(float));
    }
    if (locked) plans_->largeBusy.clear(std::memory_order_release);
  }
}

} // namespace ardor

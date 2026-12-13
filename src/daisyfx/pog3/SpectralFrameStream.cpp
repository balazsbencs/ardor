#include "daisyfx/pog3/SpectralFrameStream.h"
#include "dsp/RealtimeFft.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <utility>

#include <pffft/pffft.h>

namespace ardor::pog3 {

struct SpectralPlan::PffftPlans {
  static constexpr std::size_t kMaxProductionSize = 4096;
  PFFFT_Setup* realSetup = nullptr;
  PFFFT_Setup* complexSetup = nullptr;
  float realLimit = 0;

  explicit PffftPlans(std::size_t n) {
    // Real transforms can double intermediates that the complex plan does not.
    // Keep generous headroom for all stages; extreme generic inputs retain
    // their original complex arithmetic rather than changing overflow behavior.
    realLimit = std::numeric_limits<float>::max() / (2.0f * n);
    realSetup = pffft_new_setup(static_cast<int>(n), PFFFT_REAL);
    complexSetup = pffft_new_setup(static_cast<int>(n), PFFFT_COMPLEX);
    if (!realSetup || !complexSetup) {
      destroy();
      throw std::runtime_error("POG3 PFFFT planning failed");
    }
  }
  ~PffftPlans() { destroy(); }
  PffftPlans(const PffftPlans&) = delete;
  PffftPlans& operator=(const PffftPlans&) = delete;

  void destroy() noexcept {
    if (realSetup) { pffft_destroy_setup(realSetup); realSetup = nullptr; }
    if (complexSetup) { pffft_destroy_setup(complexSetup); complexSetup = nullptr; }
  }

  bool execute(std::vector<std::complex<float>>& values, bool backwards,
               bool packedInverse = false) const noexcept {
    const auto n = values.size(), half = n / 2;
    assert(n <= kMaxProductionSize);
    bool real = true;
    if (backwards) {
      real = values[0].imag() == 0 && values[half].imag() == 0
        && std::fabs(values[0].real()) <= realLimit && std::fabs(values[half].real()) <= realLimit;
      for (std::size_t k = 1; real && k < half; ++k)
        real = values[n - k] == std::conj(values[k])
          && std::fabs(values[k].real()) <= realLimit && std::fabs(values[k].imag()) <= realLimit;
    } else {
      for (const auto value : values)
        if (value.imag() != 0 || !(std::fabs(value.real()) <= realLimit)) { real = false; break; }
    }
    const bool aligned = (reinterpret_cast<std::uintptr_t>(values.data()) & 15u) == 0;
    if (real) {
      alignas(64) float work[kMaxProductionSize];
      auto* packed = reinterpret_cast<float*>(values.data());
      if (backwards) {
        if (aligned) {
          packed[1] = values[half].real();
          pffft_transform_ordered(realSetup, packed, packed, work, PFFFT_BACKWARD);
        } else {
          alignas(64) float scratch[kMaxProductionSize];
          std::memcpy(scratch, packed, n * sizeof(float));
          scratch[1] = values[half].real();
          pffft_transform_ordered(realSetup, scratch, scratch, work, PFFFT_BACKWARD);
          std::memcpy(packed, scratch, n * sizeof(float));
        }
        const float scale = 1.0f / static_cast<float>(n);
        if (packedInverse) {
          for (std::size_t i = 0; i < n; ++i) packed[i] *= scale;
          return true;
        }
        // Descending expansion does not overwrite unread packed output.
        for (std::size_t i = n; i-- > 0;) values[i] = {packed[i] * scale, 0};
      } else {
        if (aligned) {
          for (std::size_t i = 0; i < n; ++i) packed[i] = values[i].real();
          pffft_transform_ordered(realSetup, packed, packed, work, PFFFT_FORWARD);
        } else {
          alignas(64) float scratch[kMaxProductionSize];
          for (std::size_t i = 0; i < n; ++i) scratch[i] = values[i].real();
          pffft_transform_ordered(realSetup, scratch, scratch, work, PFFFT_FORWARD);
          std::memcpy(packed, scratch, n * sizeof(float));
        }
        // PFFFT packs F(0) and F(N/2) into packed[0] and packed[1].
        const float nyquist = packed[1];
        values[0] = {packed[0], 0};
        values[half] = {nyquist, 0};
        for (std::size_t k = 1; k < half; ++k) values[n - k] = std::conj(values[k]);
      }
      return false;
    }
    alignas(64) float work[2 * kMaxProductionSize];
    auto* data = reinterpret_cast<float*>(values.data());
    const pffft_direction_t direction = backwards ? PFFFT_BACKWARD : PFFFT_FORWARD;
    if (aligned) {
      pffft_transform_ordered(complexSetup, data, data, work, direction);
    } else {
      alignas(64) float scratch[2 * kMaxProductionSize];
      std::memcpy(scratch, data, 2 * n * sizeof(float));
      pffft_transform_ordered(complexSetup, scratch, scratch, work, direction);
      std::memcpy(data, scratch, 2 * n * sizeof(float));
    }
    if (backwards) {
      const float scale = 1.0f / static_cast<float>(n);
      for (auto& value : values) value *= scale;
    }
    return false;
  }
};

SpectralPlan::SpectralPlan(std::size_t frameSize, std::size_t hopSize) : hopSize_(hopSize) {
  if (frameSize < 32 || frameSize > 32768 || (frameSize & (frameSize - 1)) != 0
      || hopSize == 0 || hopSize > frameSize / 2 || frameSize % hopSize != 0)
    throw std::invalid_argument("POG3 spectral plan requires a power-of-two frame and a dividing hop <= N/2");
  constexpr double kTwoPi = 6.2831853071795864769;
  if (frameSize == 1024 || frameSize == 2048 || frameSize == 4096)
    pffft_ = std::make_shared<const PffftPlans>(frameSize);
  else fft_.prepare(frameSize);
  window_.resize(frameSize);
  synthesis_.resize(frameSize);
  for (std::size_t i = 0; i < frameSize; ++i)
    window_[i] = static_cast<float>(.5 - .5 * std::cos(kTwoPi * static_cast<double>(i) / frameSize));
  // Derive WOLA gain, including phase-dependent normalization at N/2 hop.
  // No assumption about Hann, sqrt-Hann, or a particular overlap factor.
  for (std::size_t phase = 0; phase < hopSize; ++phase) {
    double gain = 0;
    for (std::size_t i = phase; i < frameSize; i += hopSize)
      gain += static_cast<double>(window_[i]) * window_[i];
    for (std::size_t i = phase; i < frameSize; i += hopSize)
      synthesis_[i] = static_cast<float>(window_[i] / gain);
  }
}

void SpectralPlan::transform(std::vector<std::complex<float>>& values, bool inverse) const {
  assert(values.size() == frameSize());
  if (pffft_) pffft_->execute(values, inverse);
  else fft_.transform(values, inverse);
}

bool SpectralPlan::inverseForSynthesis(std::vector<std::complex<float>>& values) const noexcept {
  assert(values.size() == frameSize());
  if (pffft_) return pffft_->execute(values, true, true);
  fft_.transform(values, true);
  return false;
}

void SpectralAnalysis::prepare(std::shared_ptr<const SpectralPlan> plan, bool deferTransform) {
  if (!plan) throw std::invalid_argument("POG3 analysis requires a spectral plan");
  if (deferTransform && plan->hopSize() < 2)
    throw std::invalid_argument("POG3 deferred analysis requires a hop of at least two samples");
  plan_ = std::move(plan);
  deferTransform_ = deferTransform;
  history_.resize(plan_->frameSize());
  spectrum_.resize(plan_->frameSize());
  reset();
}

void SpectralAnalysis::reset() noexcept {
  std::fill(history_.begin(), history_.end(), 0.0f);
  std::fill(spectrum_.begin(), spectrum_.end(), std::complex<float>{});
  write_ = frameCount_ = 0;
  pending_ = false;
  untilFrame_ = plan_ ? plan_->hopSize() : 0;
}

bool SpectralAnalysis::push(float sample) noexcept {
  if (!plan_) return false;
  bool ready = false;
  if (pending_) {
    plan_->transform(spectrum_, false);
    ++frameCount_;
    pending_ = false;
    ready = true;
  }
  // A nonfinite input is never allowed to poison future windows.
  history_[write_] = std::isfinite(sample) ? sample : 0.0f;
  write_ = (write_ + 1) & (history_.size() - 1);
  if (--untilFrame_ != 0) return ready;
  const auto window = plan_->analysisWindow();
  for (std::size_t i = 0; i < spectrum_.size(); ++i)
    spectrum_[i] = {history_[(write_ + i) & (history_.size() - 1)] * window[i], 0};
  untilFrame_ = plan_->hopSize();
  if (deferTransform_) pending_ = true;
  else {
    plan_->transform(spectrum_, false);
    ++frameCount_;
    ready = true;
  }
  return ready;
}

void SpectralSynthesis::prepare(std::shared_ptr<const SpectralPlan> plan, bool externalScratch,
                                std::size_t maximumStartOffset) {
  if (!plan) throw std::invalid_argument("POG3 synthesis requires a spectral plan");
  if (maximumStartOffset == std::numeric_limits<std::size_t>::max()) maximumStartOffset = plan->frameSize();
  if (maximumStartOffset > plan->frameSize()) throw std::invalid_argument("POG3 synthesis staging exceeds N");
  plan_ = std::move(plan);
  maximumStartOffset_ = maximumStartOffset;
  if (externalScratch) std::vector<std::complex<float>>{}.swap(scratch_);
  else scratch_.resize(plan_->frameSize());
  overlap_.resize(plan_->frameSize() + maximumStartOffset_);
  reset();
}

void SpectralSynthesis::reset() noexcept {
  std::fill(scratch_.begin(), scratch_.end(), std::complex<float>{});
  std::fill(overlap_.begin(), overlap_.end(), 0.0f);
  read_ = 0;
}

float SpectralSynthesis::pop() noexcept {
  if (!plan_) return 0;
  const float output = overlap_[read_];
  overlap_[read_] = 0;
  if (++read_ == overlap_.size()) read_ = 0;
  return std::isfinite(output) ? output : 0.0f;
}

bool SpectralSynthesis::addFrame(std::span<const std::complex<float>> spectrum, std::size_t startOffset) noexcept {
  if (!plan_ || scratch_.size() != plan_->frameSize() || spectrum.size() != scratch_.size()
      || startOffset > maximumStartOffset_) return false;
  // Validate the entire frame before touching OLA; a partially invalid frame
  // must not emit the valid part or contaminate otherwise healthy histories.
  for (const auto value : spectrum)
    if (!std::isfinite(value.real()) || !std::isfinite(value.imag())) return false;
  std::copy(spectrum.begin(), spectrum.end(), scratch_.begin());
  return synthesize(scratch_, startOffset);
}

bool SpectralSynthesis::addFrameInPlace(std::vector<std::complex<float>>& spectrum, std::size_t startOffset) noexcept {
  if (!plan_ || spectrum.size() != plan_->frameSize() || startOffset > maximumStartOffset_) return false;
  for (const auto value : spectrum)
    if (!std::isfinite(value.real()) || !std::isfinite(value.imag())) return false;
  return synthesize(spectrum, startOffset);
}

bool SpectralSynthesis::synthesize(std::vector<std::complex<float>>& scratch, std::size_t startOffset) noexcept {
  const bool packed = plan_->inverseForSynthesis(scratch);
  const auto* timeDomain = reinterpret_cast<const float*>(scratch.data());
  const auto window = plan_->synthesisWindow();
  // Finite input bins can still overflow during inverse butterflies or OLA.
  // Reject the whole frame, preserving existing output, before adding any part.
  const auto begin = read_ + startOffset < overlap_.size() ? read_ + startOffset : read_ + startOffset - overlap_.size();
  auto position = begin;
  for (std::size_t i = 0; i < scratch.size(); ++i) {
    const float sample = packed ? timeDomain[i] : scratch[i].real();
    const float candidate = overlap_[position] + sample * window[i];
    if (!std::isfinite(sample) || (!packed && !std::isfinite(scratch[i].imag()))
        || !std::isfinite(candidate)) return false;
    if (++position == overlap_.size()) position = 0;
  }
  position = begin;
  for (std::size_t i = 0; i < scratch.size(); ++i) {
    const float sample = packed ? timeDomain[i] : scratch[i].real();
    overlap_[position] += sample * window[i];
    if (++position == overlap_.size()) position = 0;
  }
  return true;
}

} // namespace ardor::pog3

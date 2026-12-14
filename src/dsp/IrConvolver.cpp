#include "dsp/PreparedAssetCache.h"
#include "IrConvolver.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <utility>

namespace ardor {

namespace {

void macSplit(const float* __restrict hr, const float* __restrict hi,
              const float* __restrict xr, const float* __restrict xi,
              float* __restrict sr, float* __restrict si,
              size_t bins) noexcept
{
  for (size_t i = 0; i < bins; ++i) {
    const float hre = hr[i];
    const float him = hi[i];
    const float xre = xr[i];
    const float xim = xi[i];
    sr[i] += hre * xre - him * xim;
    si[i] += hre * xim + him * xre;
  }
}

} // namespace

void IrConvolver::loadImpulse(std::vector<float> impulse)
{
  impulse_ = std::move(impulse);
  history_.assign(impulse_.size(), 0.0f);
  pos_ = 0;
  blockSize_ = 0;
  blockSizeMismatchCount_ = 0;
  fftSize_ = 0;
  frequencyBins_ = 0;
  writeIndex_ = 0;
  overlap_.clear();
  timeScratch_.clear();
  freqScratch_.clear();
  sum_.re.clear();
  sum_.im.clear();
  impulsePartitions_.reset();
  inputPartitions_.clear();
}

void IrConvolver::prepareBlockSize(size_t frames)
{
  if (frames == 0 || impulse_.empty() || blockSize_ == frames) {
    return;
  }
  preparePartitions(frames, true);
}

void IrConvolver::reset()
{
  std::fill(history_.begin(), history_.end(), 0.0f);
  pos_ = 0;
  writeIndex_ = 0;
  std::fill(overlap_.begin(), overlap_.end(), 0.0f);
  for (auto& partition : inputPartitions_) {
    std::fill(partition.re.begin(), partition.re.end(), 0.0f);
    std::fill(partition.im.begin(), partition.im.end(), 0.0f);
  }
}

size_t IrConvolver::tailFrames() const noexcept
{
  return impulse_.empty() ? 0 : impulse_.size() - 1;
}

uint64_t IrConvolver::blockSizeMismatchCount() const noexcept
{
  return blockSizeMismatchCount_;
}

float IrConvolver::processSample(float input)
{
  if (impulse_.empty()) {
    return input;
  }

  history_[pos_] = input;

  float out = 0.0f;
  size_t h = pos_;
  for (float tap : impulse_) {
    out += tap * history_[h];
    h = (h == 0) ? history_.size() - 1 : h - 1;
  }

  pos_ = (pos_ + 1) % history_.size();
  return out;
}

void IrConvolver::preparePartitions(size_t frames, bool cacheable)
{
  blockSize_ = frames;
  fftSize_ = nextPowerOfTwo(frames * 2);
  frequencyBins_ = fftSize_ / 2 + 1;
  writeIndex_ = 0;
  fft_.prepare(fftSize_);

  const size_t partitionCount = (impulse_.size() + frames - 1) / frames;
  overlap_.assign(frames, 0.0f);
  timeScratch_.assign(fftSize_, 0.0f);
  freqScratch_.assign(frequencyBins_, {});
  sum_.re.assign(frequencyBins_, 0.0f);
  sum_.im.assign(frequencyBins_, 0.0f);
  inputPartitions_.resize(partitionCount);
  for (auto& input : inputPartitions_) {
    input.re.assign(frequencyBins_, 0.0f);
    input.im.assign(frequencyBins_, 0.0f);
  }
  impulsePartitions_ = cachedImpulse(impulse_, frames, [&] {
    std::vector<SplitSpectrum> partitions(partitionCount);
    const float invFftSize = 1.0f / static_cast<float>(fftSize_);
    for (size_t p = 0; p < partitionCount; ++p) {
      auto& partition = partitions[p];
      partition.re.resize(frequencyBins_);
      partition.im.resize(frequencyBins_);

      std::fill(timeScratch_.begin(), timeScratch_.end(), 0.0f);
      const size_t start = p * frames;
      const size_t count = std::min(frames, impulse_.size() - start);
      std::copy_n(impulse_.data() + start, count, timeScratch_.data());
      fft_.forwardReal(timeScratch_.data(), freqScratch_.data());
      for (size_t i = 0; i < frequencyBins_; ++i) {
        partition.re[i] = freqScratch_[i].real() * invFftSize;
        partition.im[i] = freqScratch_[i].imag() * invFftSize;
      }
    }
    return partitions;
  }, cacheable);
}

void IrConvolver::processBlock(const float* input, float* output, size_t frames)
{
  if (frames == 0) return;
  if (impulse_.empty()) {
    std::copy(input, input + frames, output);
    return;
  }
  if (blockSize_ != frames) {
    if (blockSize_ == 0) {
      preparePartitions(frames, false);
    } else {
      ++blockSizeMismatchCount_;
      std::fill(output, output + frames, 0.0f);
      return;
    }
  }

  std::copy_n(input, frames, timeScratch_.data());
  std::fill(timeScratch_.begin() + static_cast<std::ptrdiff_t>(frames),
            timeScratch_.end(), 0.0f);
  fft_.forwardReal(timeScratch_.data(), freqScratch_.data());

  auto& newest = inputPartitions_[writeIndex_];
  for (size_t i = 0; i < frequencyBins_; ++i) {
    newest.re[i] = freqScratch_[i].real();
    newest.im[i] = freqScratch_[i].imag();
  }

  std::fill(sum_.re.begin(), sum_.re.end(), 0.0f);
  std::fill(sum_.im.begin(), sum_.im.end(), 0.0f);
  const size_t partitionCount = impulsePartitions_->size();
  for (size_t p = 0; p < partitionCount; ++p) {
    const size_t inputIndex = writeIndex_ >= p
        ? writeIndex_ - p
        : writeIndex_ + partitionCount - p;
    const auto& x = inputPartitions_[inputIndex];
    const auto& h = (*impulsePartitions_)[p];
    macSplit(h.re.data(), h.im.data(), x.re.data(), x.im.data(),
             sum_.re.data(), sum_.im.data(), frequencyBins_);
  }

  freqScratch_[0] = {sum_.re[0], 0.0f};
  for (size_t bin = 1; bin + 1 < frequencyBins_; ++bin) {
    freqScratch_[bin] = {sum_.re[bin], sum_.im[bin]};
  }
  freqScratch_[frequencyBins_ - 1] = {sum_.re[frequencyBins_ - 1], 0.0f};
  fft_.inverseReal(freqScratch_.data(), timeScratch_.data());

  for (size_t i = 0; i < frames; ++i) {
    output[i] = timeScratch_[i] + overlap_[i];
    overlap_[i] = timeScratch_[i + frames];
  }

  ++writeIndex_;
  if (writeIndex_ == partitionCount) writeIndex_ = 0;
}

} // namespace ardor

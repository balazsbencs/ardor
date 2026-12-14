#include "dsp/PreparedAssetCache.h"
#include "dsp/ScheduledConvolver.h"

#include <algorithm>
#include <stdexcept>

namespace ardor {

namespace {

void macSplitSpectrum(const float* __restrict hr, const float* __restrict hi,
                      const float* __restrict xr, const float* __restrict xi,
                      float* __restrict ar, float* __restrict ai,
                      std::size_t bins) noexcept
{
  for (std::size_t bin = 0; bin < bins; ++bin) {
    const float hre = hr[bin];
    const float him = hi[bin];
    const float xre = xr[bin];
    const float xim = xi[bin];
    ar[bin] += hre * xre - him * xim;
    ai[bin] += hre * xim + him * xre;
  }
}

void zeroSplitSpectrum(ScheduledConvolver::SplitSpectrum& spectrum) noexcept
{
  std::fill(spectrum.re.begin(), spectrum.re.end(), 0.0f);
  std::fill(spectrum.im.begin(), spectrum.im.end(), 0.0f);
}

} // namespace

void ScheduledConvolver::load(std::vector<float> impulse, std::size_t partitionFrames)
{
  impulse_ = std::move(impulse);
  partition_ = nextPowerOfTwo(std::max<std::size_t>(partitionFrames, 16));
  fftSize_ = partition_ * 2;
  frequencyBins_ = fftSize_ / 2 + 1;
  fft_.prepare(fftSize_);

  partitionCount_ = impulse_.empty()
      ? 0
      : (impulse_.size() + partition_ - 1) / partition_;

  impulseSpectra_ = cachedImpulse(impulse_, partition_, [&] { return prepareImpulse(impulse_); });
  timeScratch_.assign(fftSize_, 0.0f);
  freqScratch_.assign(frequencyBins_, {});

  const std::size_t historySlots = std::max<std::size_t>(partitionCount_, 1);
  inputSpectra_.resize(historySlots);
  for (auto& slot : inputSpectra_) {
    slot.re.assign(frequencyBins_, 0.0f);
    slot.im.assign(frequencyBins_, 0.0f);
  }
  accumulator_.re.assign(frequencyBins_, 0.0f);
  accumulator_.im.assign(frequencyBins_, 0.0f);
  nextAccumulator_.re.assign(frequencyBins_, 0.0f);
  nextAccumulator_.im.assign(frequencyBins_, 0.0f);
  overlap_.assign(partition_, 0.0f);
  inBuffer_.assign(partition_, 0.0f);
  outBuffer_.assign(partition_, 0.0f);
  nextOverlap_.assign(partition_, 0.0f);
  nextOutBuffer_.assign(partition_, 0.0f);
  reset();
}

void ScheduledConvolver::reset()
{
  for (auto& spectrum : inputSpectra_) {
    zeroSplitSpectrum(spectrum);
  }
  zeroSplitSpectrum(accumulator_);
  zeroSplitSpectrum(nextAccumulator_);
  std::fill(overlap_.begin(), overlap_.end(), 0.0f);
  std::fill(inBuffer_.begin(), inBuffer_.end(), 0.0f);
  std::fill(outBuffer_.begin(), outBuffer_.end(), 0.0f);
  std::fill(nextOverlap_.begin(), nextOverlap_.end(), 0.0f);
  std::fill(nextOutBuffer_.begin(), nextOutBuffer_.end(), 0.0f);
  transitioning_ = nullptr;
  fill_ = 0;
  newestInput_ = 0;
  beginPeriod();
}

ScheduledConvolver::PreparedImpulse ScheduledConvolver::prepareImpulse(
    const std::vector<float>& impulse) const
{
  if (impulse.size() != impulse_.size())
    throw std::invalid_argument("live convolution kernel must preserve impulse length");
  const auto preparationFft = fft_;
  PreparedImpulse spectra(partitionCount_);
  std::vector<float> timeWorkspace(fftSize_, 0.0f);
  std::vector<std::complex<float>> freqWorkspace(frequencyBins_);
  // Bake the inverse-FFT 1/N normalization into H[p] once at prepare time so
  // render() needs no post-IFFT scaling pass.
  const float invFftSize = 1.0f / static_cast<float>(fftSize_);
  for (std::size_t p = 0; p < partitionCount_; ++p) {
    std::fill(timeWorkspace.begin(), timeWorkspace.end(), 0.0f);
    const std::size_t start = p * partition_;
    const std::size_t count = std::min(partition_, impulse.size() - start);
    std::copy_n(impulse.data() + start, count, timeWorkspace.data());
    preparationFft.forwardReal(timeWorkspace.data(), freqWorkspace.data());
    auto& dest = spectra[p];
    dest.re.resize(frequencyBins_);
    dest.im.resize(frequencyBins_);
    for (std::size_t bin = 0; bin < frequencyBins_; ++bin) {
      dest.re[bin] = freqWorkspace[bin].real() * invFftSize;
      dest.im[bin] = freqWorkspace[bin].imag() * invFftSize;
    }
  }
  return spectra;
}

void ScheduledConvolver::finishTransition() noexcept
{
  accumulator_.re.swap(nextAccumulator_.re);
  accumulator_.im.swap(nextAccumulator_.im);
  overlap_.swap(nextOverlap_);
  outBuffer_.swap(nextOutBuffer_);
  transitioning_ = nullptr;
}

void ScheduledConvolver::accumulate(std::size_t p,
    const SplitSpectrum& x,
    const PreparedImpulse& current, const PreparedImpulse* next)
{
  const auto& h = current[p];
  macSplitSpectrum(h.re.data(), h.im.data(), x.re.data(), x.im.data(),
                   accumulator_.re.data(), accumulator_.im.data(), frequencyBins_);
  if (next) {
    const auto& hn = (*next)[p];
    macSplitSpectrum(hn.re.data(), hn.im.data(), x.re.data(), x.im.data(),
                     nextAccumulator_.re.data(), nextAccumulator_.im.data(), frequencyBins_);
  }
}

void ScheduledConvolver::beginPeriod()
{
  scheduleCursor_ = 1;
  schedulePending_ = 0;
  zeroSplitSpectrum(accumulator_);
  if (transitioning_) {
    zeroSplitSpectrum(nextAccumulator_);
  }
}

void ScheduledConvolver::advanceSchedule(const PreparedImpulse& current,
                                        const PreparedImpulse* next)
{
  if (partitionCount_ <= 1) return;

  const std::size_t historyCount = inputSpectra_.size();
  schedulePending_ += partitionCount_ - 1;
  while (schedulePending_ >= partition_ && scheduleCursor_ < partitionCount_) {
    schedulePending_ -= partition_;

    const std::size_t p = scheduleCursor_++;
    const std::size_t back = p - 1;
    const std::size_t slot = newestInput_ >= back
        ? newestInput_ - back
        : newestInput_ + historyCount - back;
    accumulate(p, inputSpectra_[slot], current, next);
  }
}

void ScheduledConvolver::closeBlock(const PreparedImpulse& current,
                                     const PreparedImpulse* next)
{
  std::copy_n(inBuffer_.data(), partition_, timeScratch_.data());
  std::fill(timeScratch_.begin() + static_cast<std::ptrdiff_t>(partition_),
            timeScratch_.end(), 0.0f);
  fft_.forwardReal(timeScratch_.data(), freqScratch_.data());

  const std::size_t historyCount = inputSpectra_.size();
  ++newestInput_;
  if (newestInput_ == historyCount) newestInput_ = 0;
  auto& newest = inputSpectra_[newestInput_];
  for (std::size_t bin = 0; bin < frequencyBins_; ++bin) {
    newest.re[bin] = freqScratch_[bin].real();
    newest.im[bin] = freqScratch_[bin].imag();
  }

  if (partitionCount_ > 0) accumulate(0, newest, current, next);

  while (scheduleCursor_ < partitionCount_) {
    const std::size_t p = scheduleCursor_++;
    const std::size_t slot = newestInput_ >= p
        ? newestInput_ - p
        : newestInput_ + historyCount - p;
    accumulate(p, inputSpectra_[slot], current, next);
  }

  render(accumulator_, overlap_, outBuffer_);
  if (next) render(nextAccumulator_, nextOverlap_, nextOutBuffer_);
  beginPeriod();
}

void ScheduledConvolver::render(const SplitSpectrum& accumulator,
                               std::vector<float>& overlap, std::vector<float>& output)
{
  const float* re = accumulator.re.data();
  const float* im = accumulator.im.data();
  freqScratch_[0] = {re[0], 0.0f};
  for (std::size_t bin = 1; bin + 1 < frequencyBins_; ++bin) {
    freqScratch_[bin] = {re[bin], im[bin]};
  }
  freqScratch_[frequencyBins_ - 1] = {re[frequencyBins_ - 1], 0.0f};

  fft_.inverseReal(freqScratch_.data(), timeScratch_.data());
  for (std::size_t i = 0; i < partition_; ++i) {
    output[i] = timeScratch_[i] + overlap[i];
    overlap[i] = timeScratch_[i + partition_];
  }
}

float ScheduledConvolver::process(float input)
{
  return processFrame(input, nullptr, nullptr).current;
}

ScheduledConvolver::Frame ScheduledConvolver::processFrame(
    float input, const PreparedImpulse* current, const PreparedImpulse* next)
{
  if (impulse_.empty() || partition_ == 0) return {input, input};
  if (next != transitioning_) {
    zeroSplitSpectrum(nextAccumulator_);
    std::fill(nextOverlap_.begin(), nextOverlap_.end(), 0.0f);
    std::fill(nextOutBuffer_.begin(), nextOutBuffer_.end(), 0.0f);
    transitioning_ = next;
  }
  const Frame out{outBuffer_[fill_], next ? nextOutBuffer_[fill_] : outBuffer_[fill_]};
  inBuffer_[fill_] = input;
  ++fill_;
  const auto& kernel = current ? *current : *impulseSpectra_;
  advanceSchedule(kernel, next);
  if (fill_ == partition_) {
    closeBlock(kernel, next);
    fill_ = 0;
  }
  return out;
}

} // namespace ardor

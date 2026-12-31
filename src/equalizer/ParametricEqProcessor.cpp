#include "equalizer/ParametricEqProcessor.h"

#include <algorithm>
#include <cmath>

namespace ardor {

namespace {

bool isFinite(const EqBandParams& band)
{
  return std::isfinite(band.frequencyHz) && std::isfinite(band.q) && std::isfinite(band.gainDb);
}

EqBandParams clampBand(EqBandParams band)
{
  band.frequencyHz = std::clamp(band.frequencyHz, kEqMinimumFrequencyHz, kEqMaximumFrequencyHz);
  band.q = std::clamp(band.q, kEqMinimumQ, kEqMaximumQ);
  band.gainDb = std::clamp(band.gainDb, kEqMinimumGainDb, kEqMaximumGainDb);
  return band;
}

bool isFinite(const EqPassFilterParams& filter)
{
  return std::isfinite(filter.frequencyHz) && std::isfinite(filter.q);
}

EqPassFilterParams clampPassFilter(EqPassFilterParams filter)
{
  filter.frequencyHz = std::clamp(filter.frequencyHz, kEqMinimumFrequencyHz, kEqMaximumFrequencyHz);
  filter.q = std::clamp(filter.q, kEqMinimumQ, kEqMaximumQ);
  filter.slopeDbPerOctave = normalizedEqPassFilterSlope(filter.slopeDbPerOctave);
  return filter;
}

} // namespace

float ParametricEqProcessor::FilterState::process(float input, const BiquadCoefficients& coefficients)
{
  const float output = coefficients.b0 * input + z1;
  z1 = coefficients.b1 * input - coefficients.a1 * output + z2;
  z2 = coefficients.b2 * input - coefficients.a2 * output;
  return output;
}

bool ParametricEqProcessor::configure(const ParametricEqParams& params, float sampleRate, std::string& error)
{
  error.clear();
  if (!std::isfinite(sampleRate) || sampleRate <= 0.0f) {
    error = "parametric EQ sample rate must be finite and positive";
    return false;
  }

  sampleRate_ = sampleRate;
  const auto highPass = isFinite(params.highPass)
    ? clampPassFilter(params.highPass) : defaultEqPassFilter(EqPassFilterKind::HighPass);
  const auto lowPass = isFinite(params.lowPass)
    ? clampPassFilter(params.lowPass) : defaultEqPassFilter(EqPassFilterKind::LowPass);
  highPassTarget_.enabled.store(highPass.enabled, std::memory_order_relaxed);
  highPassTarget_.frequencyHz.store(highPass.frequencyHz, std::memory_order_relaxed);
  highPassTarget_.q.store(highPass.q, std::memory_order_relaxed);
  highPassTarget_.slopeDbPerOctave.store(highPass.slopeDbPerOctave, std::memory_order_relaxed);
  lowPassTarget_.enabled.store(lowPass.enabled, std::memory_order_relaxed);
  lowPassTarget_.frequencyHz.store(lowPass.frequencyHz, std::memory_order_relaxed);
  lowPassTarget_.q.store(lowPass.q, std::memory_order_relaxed);
  lowPassTarget_.slopeDbPerOctave.store(lowPass.slopeDbPerOctave, std::memory_order_relaxed);
  currentHighPass_ = highPass;
  currentLowPass_ = lowPass;
  highPassCascade_ = makeHighPassCascade(
    sampleRate_, highPass.frequencyHz, highPass.q, highPass.slopeDbPerOctave);
  lowPassCascade_ = makeLowPassCascade(
    sampleRate_, lowPass.frequencyHz, lowPass.q, lowPass.slopeDbPerOctave);
  for (std::size_t i = 0; i < kParametricEqBandCount; ++i) {
    const EqBandParams band = isFinite(params.bands[i])
      ? clampBand(params.bands[i]) : defaultParametricEqBand(i);
    targets_[i].enabled.store(band.enabled, std::memory_order_relaxed);
    targets_[i].frequencyHz.store(band.frequencyHz, std::memory_order_relaxed);
    targets_[i].q.store(band.q, std::memory_order_relaxed);
    targets_[i].gainDb.store(band.gainDb, std::memory_order_relaxed);
    current_[i] = band;
    const float activeGain = band.enabled ? band.gainDb : 0.0f;
    coefficients_[i] = makePeakingEq(sampleRate_, band.frequencyHz, band.q, activeGain);
    bandActive_[i] = std::fabs(activeGain) > 1.0e-4f;
  }
  appliedRevision_ = targetRevision_.load(std::memory_order_relaxed);
  smoothingActive_ = false;
  lastBlockStereo_ = false;
  configured_ = true;
  reset();
  return true;
}

bool ParametricEqProcessor::setPassFilterTarget(EqPassFilterKind kind,
                                                const EqPassFilterParams& params)
{
  if (!isFinite(params)) {
    return false;
  }
  const auto filter = clampPassFilter(params);
  auto& target = kind == EqPassFilterKind::HighPass ? highPassTarget_ : lowPassTarget_;
  target.enabled.store(filter.enabled, std::memory_order_relaxed);
  target.frequencyHz.store(filter.frequencyHz, std::memory_order_relaxed);
  target.q.store(filter.q, std::memory_order_relaxed);
  target.slopeDbPerOctave.store(filter.slopeDbPerOctave, std::memory_order_relaxed);
  targetRevision_.fetch_add(1, std::memory_order_release);
  return true;
}

bool ParametricEqProcessor::setBandTarget(std::size_t index, const EqBandParams& params)
{
  if (index >= kParametricEqBandCount || !isFinite(params)) {
    return false;
  }

  const EqBandParams band = clampBand(params);
  targets_[index].enabled.store(band.enabled, std::memory_order_relaxed);
  targets_[index].frequencyHz.store(band.frequencyHz, std::memory_order_relaxed);
  targets_[index].q.store(band.q, std::memory_order_relaxed);
  targets_[index].gainDb.store(band.gainDb, std::memory_order_relaxed);
  targetRevision_.fetch_add(1, std::memory_order_release);
  return true;
}

void ParametricEqProcessor::updateCoefficients(std::size_t frames)
{
  if (!configured_ || frames == 0) {
    return;
  }

  const auto revision = targetRevision_.load(std::memory_order_acquire);
  if (revision == appliedRevision_ && !smoothingActive_) {
    return;
  }
  appliedRevision_ = revision;

  const float elapsed = static_cast<float>(frames) / sampleRate_;
  const float alpha = 1.0f - std::exp(-elapsed / 0.015f);
  constexpr float kFreqSnapRel = 1.0e-4f;
  constexpr float kParamSnapEps = 1.0e-4f;
  bool stillSmoothing = false;

  const auto updatePassFilter = [this, alpha, &stillSmoothing](
                                  AtomicPassFilter& target,
                                  EqPassFilterParams& current,
                                  PassFilterCascade& cascade,
                                  std::array<std::array<FilterState, 2>, 2>& states,
                                  float& mix, EqPassFilterKind kind) {
    const float targetFrequency = target.frequencyHz.load(std::memory_order_relaxed);
    const float targetQ = target.q.load(std::memory_order_relaxed);
    const bool targetEnabled = target.enabled.load(std::memory_order_relaxed);
    const int targetSlope = target.slopeDbPerOctave.load(std::memory_order_relaxed);
    const float targetMix = targetEnabled ? 1.0f : 0.0f;

    current.enabled = targetEnabled;
    bool changed = false;
    if (current.slopeDbPerOctave != targetSlope) {
      states = {};
      current.slopeDbPerOctave = targetSlope;
      changed = true;
    }
    if (std::fabs(current.frequencyHz - targetFrequency) <= targetFrequency * kFreqSnapRel) {
      if (current.frequencyHz != targetFrequency) {
        current.frequencyHz = targetFrequency;
        changed = true;
      }
    } else {
      current.frequencyHz = std::exp(std::log(current.frequencyHz)
        + (std::log(targetFrequency) - std::log(current.frequencyHz)) * alpha);
      changed = true;
      stillSmoothing = true;
    }
    if (std::fabs(current.q - targetQ) <= kParamSnapEps) {
      if (current.q != targetQ) {
        current.q = targetQ;
        changed = true;
      }
    } else {
      current.q += (targetQ - current.q) * alpha;
      changed = true;
      stillSmoothing = true;
    }
    if (std::fabs(mix - targetMix) <= kParamSnapEps) {
      mix = targetMix;
      if (mix == 0.0f) states = {};
    } else {
      mix += (targetMix - mix) * alpha;
      stillSmoothing = true;
    }
    if (changed) {
      cascade = kind == EqPassFilterKind::HighPass
        ? makeHighPassCascade(sampleRate_, current.frequencyHz, current.q, current.slopeDbPerOctave)
        : makeLowPassCascade(sampleRate_, current.frequencyHz, current.q, current.slopeDbPerOctave);
    }
  };
  updatePassFilter(highPassTarget_, currentHighPass_, highPassCascade_, highPassStates_, highPassMix_,
                   EqPassFilterKind::HighPass);
  for (std::size_t i = 0; i < kParametricEqBandCount; ++i) {
    const float targetFrequency = targets_[i].frequencyHz.load(std::memory_order_relaxed);
    const float targetQ = targets_[i].q.load(std::memory_order_relaxed);
    const bool targetEnabled = targets_[i].enabled.load(std::memory_order_relaxed);
    const float targetGain = targetEnabled
      ? targets_[i].gainDb.load(std::memory_order_relaxed) : 0.0f;
    current_[i].enabled = targetEnabled;

    bool changed = false;
    if (std::fabs(current_[i].frequencyHz - targetFrequency) <= targetFrequency * kFreqSnapRel) {
      if (current_[i].frequencyHz != targetFrequency) {
        current_[i].frequencyHz = targetFrequency;
        changed = true;
      }
    } else {
      current_[i].frequencyHz = std::exp(std::log(current_[i].frequencyHz)
        + (std::log(targetFrequency) - std::log(current_[i].frequencyHz)) * alpha);
      changed = true;
      stillSmoothing = true;
    }
    if (std::fabs(current_[i].q - targetQ) <= kParamSnapEps) {
      if (current_[i].q != targetQ) {
        current_[i].q = targetQ;
        changed = true;
      }
    } else {
      current_[i].q += (targetQ - current_[i].q) * alpha;
      changed = true;
      stillSmoothing = true;
    }
    if (std::fabs(current_[i].gainDb - targetGain) <= kParamSnapEps) {
      if (current_[i].gainDb != targetGain) {
        current_[i].gainDb = targetGain;
        changed = true;
      }
    } else {
      current_[i].gainDb += (targetGain - current_[i].gainDb) * alpha;
      changed = true;
      stillSmoothing = true;
    }
    const bool active = std::fabs(current_[i].gainDb) > kParamSnapEps;
    if (!active && bandActive_[i]) {
      states_[i][0] = {};
      states_[i][1] = {};
    }
    bandActive_[i] = active;
    if (changed && active) {
      coefficients_[i] = makePeakingEq(sampleRate_, current_[i].frequencyHz,
                                       current_[i].q, current_[i].gainDb);
    }
  }
  updatePassFilter(lowPassTarget_, currentLowPass_, lowPassCascade_, lowPassStates_, lowPassMix_,
                   EqPassFilterKind::LowPass);
  smoothingActive_ = stillSmoothing;
}

void ParametricEqProcessor::processPrepared(float& left, float& right)
{
  if (!configured_) {
    return;
  }

  if (highPassMix_ > 0.0f) {
    const float dryLeft = left;
    const float dryRight = right;
    float highLeft = left;
    float highRight = right;
    for (std::size_t section = 0; section < highPassCascade_.sectionCount; ++section) {
      highLeft = highPassStates_[section][0].process(highLeft, highPassCascade_.sections[section]);
      highRight = highPassStates_[section][1].process(highRight, highPassCascade_.sections[section]);
    }
    left = dryLeft + (highLeft - dryLeft) * highPassMix_;
    right = dryRight + (highRight - dryRight) * highPassMix_;
  }

  for (std::size_t i = 0; i < kParametricEqBandCount; ++i) {
    if (!bandActive_[i]) continue;
    left = states_[i][0].process(left, coefficients_[i]);
    right = states_[i][1].process(right, coefficients_[i]);
  }
  if (lowPassMix_ > 0.0f) {
    const float preLowLeft = left;
    const float preLowRight = right;
    float lowLeft = left;
    float lowRight = right;
    for (std::size_t section = 0; section < lowPassCascade_.sectionCount; ++section) {
      lowLeft = lowPassStates_[section][0].process(lowLeft, lowPassCascade_.sections[section]);
      lowRight = lowPassStates_[section][1].process(lowRight, lowPassCascade_.sections[section]);
    }
    left = preLowLeft + (lowLeft - preLowLeft) * lowPassMix_;
    right = preLowRight + (lowRight - preLowRight) * lowPassMix_;
  }
}

void ParametricEqProcessor::processPreparedMono(float& sample)
{
  if (!configured_) {
    return;
  }

  if (highPassMix_ > 0.0f) {
    const float dry = sample;
    float high = sample;
    for (std::size_t section = 0; section < highPassCascade_.sectionCount; ++section) {
      high = highPassStates_[section][0].process(high, highPassCascade_.sections[section]);
    }
    sample = dry + (high - dry) * highPassMix_;
  }

  for (std::size_t i = 0; i < kParametricEqBandCount; ++i) {
    if (!bandActive_[i]) continue;
    sample = states_[i][0].process(sample, coefficients_[i]);
  }
  if (lowPassMix_ > 0.0f) {
    const float preLow = sample;
    float low = sample;
    for (std::size_t section = 0; section < lowPassCascade_.sectionCount; ++section) {
      low = lowPassStates_[section][0].process(low, lowPassCascade_.sections[section]);
    }
    sample = preLow + (low - preLow) * lowPassMix_;
  }
}

void ParametricEqProcessor::syncRightFromLeft() noexcept
{
  for (std::size_t s = 0; s < 2; ++s) {
    highPassStates_[s][1] = highPassStates_[s][0];
    lowPassStates_[s][1] = lowPassStates_[s][0];
  }
  for (std::size_t i = 0; i < kParametricEqBandCount; ++i) {
    states_[i][1] = states_[i][0];
  }
}

bool ParametricEqProcessor::stereoStatesConverged() const noexcept
{
  constexpr float kStateEps = 1.0e-6f;
  const auto close = [](const FilterState& a, const FilterState& b) {
    return std::fabs(a.z1 - b.z1) <= kStateEps && std::fabs(a.z2 - b.z2) <= kStateEps;
  };
  if (highPassMix_ > 0.0f) {
    for (std::size_t s = 0; s < highPassCascade_.sectionCount; ++s) {
      if (!close(highPassStates_[s][0], highPassStates_[s][1])) return false;
    }
  }
  for (std::size_t i = 0; i < kParametricEqBandCount; ++i) {
    if (bandActive_[i] && !close(states_[i][0], states_[i][1])) return false;
  }
  if (lowPassMix_ > 0.0f) {
    for (std::size_t s = 0; s < lowPassCascade_.sectionCount; ++s) {
      if (!close(lowPassStates_[s][0], lowPassStates_[s][1])) return false;
    }
  }
  return true;
}

void ParametricEqProcessor::process(float& left, float& right)
{
  if (!lastBlockStereo_) {
    syncRightFromLeft();
    lastBlockStereo_ = true;
  }
  if (scalarSamplesUntilUpdate_ == 0) {
    updateCoefficients(64);
    scalarSamplesUntilUpdate_ = 64;
  }
  --scalarSamplesUntilUpdate_;
  processPrepared(left, right);
}

bool ParametricEqProcessor::processBlock(const float* inputLeft, const float* inputRight,
                                         float* outputLeft, float* outputRight, std::size_t frames,
                                         bool stereo)
{
  if (frames == 0) {
    return stereo || lastBlockStereo_;
  }

  updateCoefficients(frames);
  if (!stereo && !lastBlockStereo_) {
    for (std::size_t i = 0; i < frames; ++i) {
      float sample = inputLeft[i];
      processPreparedMono(sample);
      outputLeft[i] = sample;
      outputRight[i] = sample;
    }
    return false;
  }
  if (!stereo) {
    // Allow right-channel IIR ringing from a prior stereo block to settle
    // before switching to the single-channel mono path.
    for (std::size_t i = 0; i < frames; ++i) {
      float left = inputLeft[i];
      float right = left;
      processPrepared(left, right);
      outputLeft[i] = left;
      outputRight[i] = right;
    }
    if (stereoStatesConverged()) {
      syncRightFromLeft();
      lastBlockStereo_ = false;
    }
    return true;
  }
  if (!lastBlockStereo_) {
    syncRightFromLeft();
    lastBlockStereo_ = true;
  }
  for (std::size_t i = 0; i < frames; ++i) {
    float left = inputLeft[i];
    float right = inputRight[i];
    processPrepared(left, right);
    outputLeft[i] = left;
    outputRight[i] = right;
  }
  return true;
}

void ParametricEqProcessor::reset()
{
  if (configured_) {
    currentHighPass_.enabled = highPassTarget_.enabled.load(std::memory_order_relaxed);
    currentHighPass_.frequencyHz = highPassTarget_.frequencyHz.load(std::memory_order_relaxed);
    currentHighPass_.q = highPassTarget_.q.load(std::memory_order_relaxed);
    currentHighPass_.slopeDbPerOctave = highPassTarget_.slopeDbPerOctave.load(std::memory_order_relaxed);
    currentLowPass_.enabled = lowPassTarget_.enabled.load(std::memory_order_relaxed);
    currentLowPass_.frequencyHz = lowPassTarget_.frequencyHz.load(std::memory_order_relaxed);
    currentLowPass_.q = lowPassTarget_.q.load(std::memory_order_relaxed);
    currentLowPass_.slopeDbPerOctave = lowPassTarget_.slopeDbPerOctave.load(std::memory_order_relaxed);
    highPassCascade_ = makeHighPassCascade(
      sampleRate_, currentHighPass_.frequencyHz, currentHighPass_.q,
      currentHighPass_.slopeDbPerOctave);
    lowPassCascade_ = makeLowPassCascade(
      sampleRate_, currentLowPass_.frequencyHz, currentLowPass_.q,
      currentLowPass_.slopeDbPerOctave);
    highPassMix_ = currentHighPass_.enabled ? 1.0f : 0.0f;
    lowPassMix_ = currentLowPass_.enabled ? 1.0f : 0.0f;
    for (std::size_t i = 0; i < kParametricEqBandCount; ++i) {
      current_[i].enabled = targets_[i].enabled.load(std::memory_order_relaxed);
      current_[i].frequencyHz = targets_[i].frequencyHz.load(std::memory_order_relaxed);
      current_[i].q = targets_[i].q.load(std::memory_order_relaxed);
      current_[i].gainDb = current_[i].enabled
        ? targets_[i].gainDb.load(std::memory_order_relaxed) : 0.0f;
      coefficients_[i] = makePeakingEq(sampleRate_, current_[i].frequencyHz,
                                       current_[i].q, current_[i].gainDb);
      bandActive_[i] = std::fabs(current_[i].gainDb) > 1.0e-4f;
    }
    appliedRevision_ = targetRevision_.load(std::memory_order_acquire);
    smoothingActive_ = false;
  }
  lastBlockStereo_ = false;
  for (auto& channels : states_) {
    for (auto& state : channels) {
      state = {};
    }
  }
  highPassStates_ = {};
  lowPassStates_ = {};
  scalarSamplesUntilUpdate_ = 0;
}

} // namespace ardor

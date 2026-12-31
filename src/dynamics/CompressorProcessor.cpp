#include "dynamics/CompressorProcessor.h"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace ardor {

struct CompressorProcessor::LiveParameters {
  std::atomic<float> thresholdDb{-24.0f};
  std::atomic<float> ratio{4.0f};
  std::atomic<float> attackMs{10.0f};
  std::atomic<float> releaseMs{150.0f};
  std::atomic<float> kneeDb{6.0f};
  std::atomic<float> makeupDb{0.0f};
  std::atomic<float> inputGainDb{0.0f};
  std::atomic<float> mix{1.0f};
  std::atomic<float> sidechainHpfHz{80.0f};
  std::atomic<uint64_t> revision{0};
  // Telemetry travelling the other way (audio thread -> control/UI thread):
  // the current static gain reduction in dB, republished every process()
  // call. A plain relaxed store/load is enough -- the UI wants "the current
  // value", not a peak-hold, so there is no exchange/CAS involved.
  std::atomic<float> gainReductionDb{0.0f};
};

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kDbToLn = 0.1151292546497022842f; // ln(10) / 20

float dbToGain(float db)
{
  return std::exp(db * kDbToLn);
}

float configuredNumber(const nlohmann::json& params, const char* key, float fallback, float minimum, float maximum)
{
  const auto it = params.find(key);
  if (it == params.end() || !it->is_number()) {
    return fallback;
  }
  const float value = it->get<float>();
  return std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
}

} // namespace

float compressorStaticGainDb(float levelDb, float thresholdDb, float ratio, float kneeDb)
{
  float gainDb = 0.0f;
  if (kneeDb <= 0.0f) {
    if (levelDb > thresholdDb) {
      gainDb = (thresholdDb + (levelDb - thresholdDb) / ratio) - levelDb;
    }
  } else {
    const float kneeStart = thresholdDb - kneeDb * 0.5f;
    const float kneeEnd = thresholdDb + kneeDb * 0.5f;
    if (levelDb >= kneeEnd) {
      gainDb = (thresholdDb + (levelDb - thresholdDb) / ratio) - levelDb;
    } else if (levelDb > kneeStart) {
      const float distance = levelDb - kneeStart;
      gainDb = (1.0f / ratio - 1.0f) * distance * distance / (2.0f * kneeDb);
    }
  }
  return gainDb;
}

bool CompressorProcessor::configure(const nlohmann::json& params, float sampleRate, std::string& error)
{
  error.clear();
  if (!std::isfinite(sampleRate) || sampleRate <= 0.0f) {
    error = "compressor sample rate must be finite and positive";
    return false;
  }

  const std::string detector = params.value("detector", "peak");
  if (detector == "peak") {
    detector_ = Detector::Peak;
  } else if (detector == "rms") {
    detector_ = Detector::Rms;
  } else {
    error = "compressor detector must be peak or rms";
    return false;
  }

  sampleRate_ = sampleRate;
  thresholdDb_ = configuredNumber(params, "threshold_db", -24.0f, -60.0f, 0.0f);
  ratio_ = configuredNumber(params, "ratio", 4.0f, 1.0f, 20.0f);
  const float attackMs = configuredNumber(params, "attack_ms", 10.0f, 0.1f, 200.0f);
  const float releaseMs = configuredNumber(params, "release_ms", 150.0f, 10.0f, 2000.0f);
  kneeDb_ = configuredNumber(params, "knee_db", 6.0f, 0.0f, 24.0f);
  kneeStartLinear_ = dbToGain(thresholdDb_ - kneeDb_ * 0.5f);
  const float makeupDb = configuredNumber(params, "makeup_db", 0.0f, 0.0f, 24.0f);
  const float inputGainDb = configuredNumber(params, "input_gain_db", 0.0f, -24.0f, 24.0f);
  mix_ = configuredNumber(params, "mix", 1.0f, 0.0f, 1.0f);
  const float sidechainHpfHz = configuredNumber(params, "sidechain_hpf_hz", 80.0f, 20.0f, 500.0f);
  const bool autoMakeup = params.value("auto_makeup", false);

  attackCoefficient_ = std::exp(-1.0f / (attackMs * 0.001f * sampleRate));
  releaseCoefficient_ = std::exp(-1.0f / (releaseMs * 0.001f * sampleRate));
  sidechainHpfCoefficient_ = std::exp(-2.0f * kPi * sidechainHpfHz / sampleRate);
  inputGain_ = dbToGain(inputGainDb);
  const float automaticMakeupDb = autoMakeup ? std::min(24.0f, -thresholdDb_ * (1.0f - 1.0f / ratio_) * 0.5f) : 0.0f;
  makeupGain_ = dbToGain(std::min(24.0f, makeupDb + automaticMakeupDb));
  liveParameters_ = std::make_shared<LiveParameters>();
  liveParameters_->thresholdDb.store(thresholdDb_);
  liveParameters_->ratio.store(ratio_);
  liveParameters_->attackMs.store(attackMs);
  liveParameters_->releaseMs.store(releaseMs);
  liveParameters_->kneeDb.store(kneeDb_);
  liveParameters_->makeupDb.store(makeupDb);
  liveParameters_->inputGainDb.store(inputGainDb);
  liveParameters_->mix.store(mix_);
  liveParameters_->sidechainHpfHz.store(sidechainHpfHz);
  liveRevision_ = 1;
  liveParameters_->revision.store(liveRevision_, std::memory_order_release);
  reset();
  return true;
}

bool CompressorProcessor::setParameterTarget(std::string_view key, float value)
{
  if (!liveParameters_ || !std::isfinite(value)) return false;
  std::atomic<float>* target = nullptr;
  if (key == "threshold_db") { value = std::clamp(value, -60.0f, 0.0f); target = &liveParameters_->thresholdDb; }
  else if (key == "ratio") { value = std::clamp(value, 1.0f, 20.0f); target = &liveParameters_->ratio; }
  else if (key == "attack_ms") { value = std::clamp(value, 0.1f, 200.0f); target = &liveParameters_->attackMs; }
  else if (key == "release_ms") { value = std::clamp(value, 10.0f, 2000.0f); target = &liveParameters_->releaseMs; }
  else if (key == "knee_db") { value = std::clamp(value, 0.0f, 24.0f); target = &liveParameters_->kneeDb; }
  else if (key == "makeup_db") { value = std::clamp(value, 0.0f, 24.0f); target = &liveParameters_->makeupDb; }
  else if (key == "input_gain_db") { value = std::clamp(value, -24.0f, 24.0f); target = &liveParameters_->inputGainDb; }
  else if (key == "mix") { value = std::clamp(value, 0.0f, 1.0f); target = &liveParameters_->mix; }
  else if (key == "sidechain_hpf_hz") { value = std::clamp(value, 20.0f, 500.0f); target = &liveParameters_->sidechainHpfHz; }
  if (!target) return false;
  target->store(value, std::memory_order_relaxed);
  liveParameters_->revision.fetch_add(1, std::memory_order_release);
  return true;
}

void CompressorProcessor::refreshLiveParameters()
{
  if (!liveParameters_) return;
  const auto revision = liveParameters_->revision.load(std::memory_order_acquire);
  if (revision == liveRevision_) return;
  liveRevision_ = revision;
  thresholdDb_ = liveParameters_->thresholdDb.load(std::memory_order_relaxed);
  ratio_ = liveParameters_->ratio.load(std::memory_order_relaxed);
  kneeDb_ = liveParameters_->kneeDb.load(std::memory_order_relaxed);
  kneeStartLinear_ = dbToGain(thresholdDb_ - kneeDb_ * 0.5f);
  const float attackMs = liveParameters_->attackMs.load(std::memory_order_relaxed);
  const float releaseMs = liveParameters_->releaseMs.load(std::memory_order_relaxed);
  attackCoefficient_ = std::exp(-1.0f / (attackMs * 0.001f * sampleRate_));
  releaseCoefficient_ = std::exp(-1.0f / (releaseMs * 0.001f * sampleRate_));
  sidechainHpfCoefficient_ = std::exp(-2.0f * kPi * liveParameters_->sidechainHpfHz.load(std::memory_order_relaxed) / sampleRate_);
  inputGain_ = dbToGain(liveParameters_->inputGainDb.load(std::memory_order_relaxed));
  makeupGain_ = dbToGain(liveParameters_->makeupDb.load(std::memory_order_relaxed));
  mix_ = liveParameters_->mix.load(std::memory_order_relaxed);
}

void CompressorProcessor::reset()
{
  sidechainPreviousInputLeft_ = 0.0f;
  sidechainPreviousInputRight_ = 0.0f;
  sidechainPreviousOutputLeft_ = 0.0f;
  sidechainPreviousOutputRight_ = 0.0f;
  envelopeLeft_ = 0.0f;
  envelopeRight_ = 0.0f;
  gain_ = 1.0f;
  lastGainReductionDb_ = 0.0f;
  lastBlockStereo_ = false;
}

float CompressorProcessor::detectorLevel(float input, float& previousInput, float& previousOutput, float& envelope) const
{
  const float highPassed = input - previousInput + sidechainHpfCoefficient_ * previousOutput;
  previousInput = input;
  previousOutput = highPassed;
  const float detected = detector_ == Detector::Peak ? std::fabs(highPassed) : highPassed * highPassed;
  const float coefficient = detected > envelope ? attackCoefficient_ : releaseCoefficient_;
  envelope = coefficient * envelope + (1.0f - coefficient) * detected;
  return detector_ == Detector::Peak ? envelope : std::sqrt(std::max(0.0f, envelope));
}

float CompressorProcessor::gainForLevel(float level, float& outGainDb) const
{
  if (level <= kneeStartLinear_) {
    outGainDb = 0.0f;
    return 1.0f;
  }
  const float levelDb = 20.0f * std::log10(std::max(level, 1.0e-9f));
  outGainDb = compressorStaticGainDb(levelDb, thresholdDb_, ratio_, kneeDb_);
  return outGainDb == 0.0f ? 1.0f : dbToGain(outGainDb);
}

float CompressorProcessor::currentGainReductionDb() const
{
  return liveParameters_ ? liveParameters_->gainReductionDb.load(std::memory_order_relaxed) : 0.0f;
}

StereoSample CompressorProcessor::process(StereoSample input)
{
  refreshLiveParameters();
  if (!lastBlockStereo_) {
    sidechainPreviousInputRight_ = sidechainPreviousInputLeft_;
    sidechainPreviousOutputRight_ = sidechainPreviousOutputLeft_;
    envelopeRight_ = envelopeLeft_;
    lastBlockStereo_ = true;
  }
  const StereoSample driven{input.left * inputGain_, input.right * inputGain_};
  const float leftLevel = detectorLevel(driven.left, sidechainPreviousInputLeft_,
                                        sidechainPreviousOutputLeft_, envelopeLeft_);
  const float rightLevel = detectorLevel(driven.right, sidechainPreviousInputRight_,
                                         sidechainPreviousOutputRight_, envelopeRight_);
  float gainDb = 0.0f;
  gain_ = gainForLevel(std::max(leftLevel, rightLevel), gainDb);
  lastGainReductionDb_ = std::max(gainDb, -120.0f);
  if (liveParameters_) {
    liveParameters_->gainReductionDb.store(lastGainReductionDb_, std::memory_order_relaxed);
  }

  const float wetScale = gain_ * makeupGain_;
  const float dryMix = 1.0f - mix_;
  return {
    input.left * dryMix + driven.left * wetScale * mix_,
    input.right * dryMix + driven.right * wetScale * mix_,
  };
}

void CompressorProcessor::processBlock(const float* inputLeft, const float* inputRight,
                                       float* outputLeft, float* outputRight, std::size_t frames,
                                       bool stereo)
{
  if (frames == 0) return;
  refreshLiveParameters();
  const float dryMix = 1.0f - mix_;
  const float wetMixScale = makeupGain_ * mix_;
  float gainDb = 0.0f;

  if (!stereo && !lastBlockStereo_) {
    for (std::size_t i = 0; i < frames; ++i) {
      const float in = inputLeft[i];
      const float driven = in * inputGain_;
      const float level = detectorLevel(driven, sidechainPreviousInputLeft_,
                                        sidechainPreviousOutputLeft_, envelopeLeft_);
      gain_ = gainForLevel(level, gainDb);
      const float out = in * dryMix + driven * gain_ * wetMixScale;
      outputLeft[i] = out;
      outputRight[i] = out;
    }
  } else if (!stereo) {
    // Keep both detectors running across stereo->mono transitions until the
    // right-channel sidechain HPF and release envelope have converged with the
    // left channel, preventing abrupt gain jumps when right was louder.
    for (std::size_t i = 0; i < frames; ++i) {
      const float in = inputLeft[i];
      const float driven = in * inputGain_;
      const float leftLevel = detectorLevel(driven, sidechainPreviousInputLeft_,
                                            sidechainPreviousOutputLeft_, envelopeLeft_);
      const float rightLevel = detectorLevel(driven, sidechainPreviousInputRight_,
                                             sidechainPreviousOutputRight_, envelopeRight_);
      gain_ = gainForLevel(std::max(leftLevel, rightLevel), gainDb);
      const float out = in * dryMix + driven * gain_ * wetMixScale;
      outputLeft[i] = out;
      outputRight[i] = out;
    }
    if (std::fabs(envelopeLeft_ - envelopeRight_) <= 1.0e-6f
        && std::fabs(sidechainPreviousOutputLeft_ - sidechainPreviousOutputRight_) <= 1.0e-6f) {
      sidechainPreviousInputRight_ = sidechainPreviousInputLeft_;
      sidechainPreviousOutputRight_ = sidechainPreviousOutputLeft_;
      envelopeRight_ = envelopeLeft_;
      lastBlockStereo_ = false;
    }
  } else {
    if (!lastBlockStereo_) {
      sidechainPreviousInputRight_ = sidechainPreviousInputLeft_;
      sidechainPreviousOutputRight_ = sidechainPreviousOutputLeft_;
      envelopeRight_ = envelopeLeft_;
      lastBlockStereo_ = true;
    }
    for (std::size_t i = 0; i < frames; ++i) {
      const float inL = inputLeft[i];
      const float inR = inputRight[i];
      const float drivenL = inL * inputGain_;
      const float drivenR = inR * inputGain_;
      const float leftLevel = detectorLevel(drivenL, sidechainPreviousInputLeft_,
                                            sidechainPreviousOutputLeft_, envelopeLeft_);
      const float rightLevel = detectorLevel(drivenR, sidechainPreviousInputRight_,
                                             sidechainPreviousOutputRight_, envelopeRight_);
      gain_ = gainForLevel(std::max(leftLevel, rightLevel), gainDb);
      const float wetScale = gain_ * wetMixScale;
      outputLeft[i] = inL * dryMix + drivenL * wetScale;
      outputRight[i] = inR * dryMix + drivenR * wetScale;
    }
  }

  lastGainReductionDb_ = std::max(gainDb, -120.0f);
  if (liveParameters_) {
    liveParameters_->gainReductionDb.store(lastGainReductionDb_, std::memory_order_relaxed);
  }
}

} // namespace ardor

#include "NamProcessor.h"
#include "PreparedAssetCache.h"

#include "NAM/dsp.h"
#include "NAM/get_dsp.h"
#include "NAM/slimmable.h"
#include "namparam/parametric_container.h"
#include "preset/NamMetadata.h"
#ifdef ARDOR_ENABLE_RUST_NAM
#include "RustNamModel.h"
#endif

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cmath>
#include <exception>
#include <iostream>
#include <fstream>

namespace {
// Matches the NAM plugin convention; normalizes model output to a consistent level.
constexpr double kTargetLoudnessDb = -18.0;
constexpr double kMinLoudnessDb = -120.0;
constexpr double kMaxLoudnessDb = 60.0;
constexpr double kMaxNormDeltaDb = 60.0;
constexpr float kMinInputGainDb = -24.0f;
constexpr float kMaxInputGainDb = 24.0f;
constexpr float kMinOutputGainDb = -60.0f;
constexpr float kMaxOutputGainDb = 12.0f;
constexpr float kGainSmoothingSeconds = 0.005f;
constexpr float kGainSnapEpsilon = 1.0e-6f;
std::atomic<ardor::NamBackend> defaultBackend{ardor::NamBackend::Cpp};

float loudnessToNormGain(double loudnessDb) noexcept
{
  if (!std::isfinite(loudnessDb) || loudnessDb < kMinLoudnessDb || loudnessDb > kMaxLoudnessDb) {
    return 1.0f;
  }
  const double deltaDb = std::clamp(kTargetLoudnessDb - loudnessDb, -kMaxNormDeltaDb, kMaxNormDeltaDb);
  const float gain = static_cast<float>(std::pow(10.0, deltaDb / 20.0));
  return (std::isfinite(gain) && gain > 0.0f) ? gain : 1.0f;
}

float inputGainDbToLinear(float db) noexcept
{
  const float clamped = std::clamp(db, kMinInputGainDb, kMaxInputGainDb);
  return static_cast<float>(std::pow(10.0, static_cast<double>(clamped) / 20.0));
}

float outputGainDbToLinear(float db) noexcept
{
  const float clamped = std::clamp(db, kMinOutputGainDb, kMaxOutputGainDb);
  if (clamped <= kMinOutputGainDb) {
    return 0.0f;
  }
  return static_cast<float>(std::pow(10.0, static_cast<double>(clamped) / 20.0));
}

float advanceGain(float current, float target, float coeff) noexcept
{
  current += (target - current) * coeff;
  if (std::fabs(target - current) < kGainSnapEpsilon) {
    return target;
  }
  return current;
}
} // namespace

namespace ardor {

struct NamProcessor::LiveParameters {
  nam::IParametricControl* controls = nullptr;
  std::vector<nam::ParamSpec> specs;
  std::unique_ptr<std::atomic<float>[]> targets;
  std::vector<float> values; // audio-thread scratch, allocated on load
  std::atomic<std::uint64_t> revision{0};
  std::uint64_t consumedRevision = 0;
};
static_assert(std::atomic<float>::is_always_lock_free);
static_assert(std::atomic<bool>::is_always_lock_free);

NamProcessor::NamProcessor() : NamProcessor(defaultBackend.load(std::memory_order_relaxed)) {}
NamProcessor::NamProcessor(NamBackend preferredBackend) : preferredBackend_(preferredBackend) {}
NamProcessor::~NamProcessor() = default;

void NamProcessor::setDefaultBackend(NamBackend backend) { defaultBackend.store(backend, std::memory_order_relaxed); }
bool NamProcessor::rustBackendAvailable() {
#ifdef ARDOR_ENABLE_RUST_NAM
  return true;
#else
  return false;
#endif
}

bool NamProcessor::load(const std::filesystem::path& modelPath, double sampleRate, int maxBlockSize,
                        float slimmableSize, std::optional<float> inputReferenceLevelDbU,
                        const nlohmann::json& modelParameters,
                        float inputGainDb, float outputGainDb, NamOutputMode outputMode)
{
  try {
    // Stock C++ captures can retain compact float weights instead of the
    // JSON tree. NAM consumes the weights during construction, so each
    // instance gets its own copy and independent recurrent state.
    static PreparedAssetCache<AssetVersion, nam::dspData> cache;
    const auto version = assetVersion(modelPath);
    if (preferredBackend_ == NamBackend::Cpp && version && modelParameters.is_object()
        && modelParameters.empty() && std::isfinite(sampleRate) && sampleRate > 0
        && std::isfinite(inputGainDb) && std::isfinite(outputGainDb)) {
      clear();
      if (auto hit = cache.find(*version)) {
        auto config = *hit;
        model_ = nam::get_dsp(config, {.prewarm = false});
      } else {
        std::ifstream stream(modelPath);
        const auto uploaded = nlohmann::json::parse(stream);
        const auto& document = playableNamDocument(uploaded);
        if (!namParameterSpecs(document).empty()
            || document.value("architecture", std::string{}) == "SlimmableContainer")
          return loadDocument(uploaded, sampleRate, maxBlockSize, slimmableSize,
                              inputReferenceLevelDbU, modelParameters, inputGainDb, outputGainDb, outputMode);
        auto config = std::make_shared<nam::dspData>();
        model_ = nam::get_dsp(document, *config, {.prewarm = false});
        if (version->bytes <= 8 * 1024 * 1024 && assetVersion(modelPath) == version)
          cache.insert(*version, std::move(config));
      }
      return finishLoad(nullptr, sampleRate, maxBlockSize, slimmableSize,
                        inputReferenceLevelDbU, inputGainDb, outputGainDb, outputMode);
    }
    std::ifstream stream(modelPath);
    return loadDocument(nlohmann::json::parse(stream), sampleRate, maxBlockSize,
                        slimmableSize, inputReferenceLevelDbU, modelParameters,
                        inputGainDb, outputGainDb, outputMode);
  } catch (const std::exception& e) {
    clear();
    std::cerr << "Failed to read NAM model: " << e.what() << "\n";
    return false;
  }
}

bool NamProcessor::loadDocument(const nlohmann::json& uploaded, double sampleRate, int maxBlockSize,
                                float slimmableSize, std::optional<float> inputReferenceLevelDbU,
                                const nlohmann::json& modelParameters,
                                float inputGainDb, float outputGainDb, NamOutputMode outputMode)
{
  clear();
  if (!std::isfinite(sampleRate) || sampleRate <= 0.0
      || !std::isfinite(inputGainDb) || !std::isfinite(outputGainDb)) {
    return false;
  }
  bool isSlimmableContainer = false;
  const nlohmann::json* playable = nullptr;
  try {
    const auto& document = playableNamDocument(uploaded);
    playable = &document;
    isSlimmableContainer = document.value("architecture", std::string{}) == "SlimmableContainer";
    const auto specs = namParameterSpecs(document);
    if (!specs.empty()) {
#ifdef ARDOR_ENABLE_RUST_NAM
      if (preferredBackend_ == NamBackend::Rust) {
        model_ = createRustParametricNamModel(document, sampleRate, maxBlockSize, &backendFaulted_);
        if (model_) activeBackend_ = NamBackend::Rust;
      }
#endif
      if (!model_) model_ = nam::ardor_parametric::create(document);
      auto* controls = dynamic_cast<nam::IParametricControl*>(model_.get());
      if (!modelParameters.is_object()) throw std::runtime_error("modelParameters must be an object");
      auto values = std::vector<float>(controls->GetParams().begin(), controls->GetParams().end());
      for (auto it = modelParameters.begin(); it != modelParameters.end(); ++it) {
        const auto& specs = controls->GetParamSpecs();
        const auto found = std::find_if(specs.begin(), specs.end(), [&](const auto& spec) { return spec.name == it.key(); });
        if (found == specs.end() || !it.value().is_number())
          throw std::runtime_error("Unknown or invalid NAM parameter: " + it.key());
        const float value = it.value().get<float>();
        if (!std::isfinite(value) || value < found->min || value > found->max)
          throw std::runtime_error("NAM parameter out of range: " + it.key());
        values[static_cast<size_t>(found - specs.begin())] = value;
      }
      controls->SetParams(values);
    } else {
      if (!modelParameters.is_object() || !modelParameters.empty())
        throw std::runtime_error("Snapshot NAM models do not accept modelParameters");
#ifdef ARDOR_ENABLE_RUST_NAM
      if (preferredBackend_ == NamBackend::Rust) {
        model_ = createRustNamModel(document, sampleRate, maxBlockSize, &backendFaulted_);
        if (model_) activeBackend_ = NamBackend::Rust;
      }
#endif
      if (!model_) model_ = nam::get_dsp(document, {.prewarm = false});
    }
  } catch (const std::exception& e) {
    std::cerr << "Failed to load NAM model: " << e.what() << "\n";
    clear();
    return false;
  }

  return finishLoad(isSlimmableContainer ? playable : nullptr, sampleRate, maxBlockSize,
                    slimmableSize, inputReferenceLevelDbU, inputGainDb, outputGainDb, outputMode);
}

bool NamProcessor::finishLoad(const nlohmann::json* playable, double sampleRate, int maxBlockSize,
                              float slimmableSize, std::optional<float> inputReferenceLevelDbU,
                              float inputGainDb, float outputGainDb, NamOutputMode outputMode)
{
  if (model_ && (model_->NumInputChannels() != 1 || model_->NumOutputChannels() != 1)) {
    std::cerr << "Ardor NAM blocks require mono audio input and output\n";
    clear();
    return false;
  }
  if (!model_) {
    clear();
    return false;
  }

  const double expected = model_->GetExpectedSampleRate();
  if (expected > 0.0 && std::abs(expected - sampleRate) > 0.5) {
    std::cerr << "Model expects " << expected << " Hz, runtime is " << sampleRate << " Hz\n";
    clear();
    return false;
  }

  sampleRate_ = sampleRate;
  maxBlockSize_ = std::max(1, maxBlockSize);
  gainSmoothingCoefficient_ = static_cast<float>(
    1.0 - std::exp(-1.0 / (static_cast<double>(kGainSmoothingSeconds) * sampleRate_)));
  input_.assign(static_cast<size_t>(maxBlockSize_), 0.0f);
  output_.assign(static_cast<size_t>(maxBlockSize_), 0.0f);
  slimmableSize_ = std::clamp(std::isfinite(slimmableSize) ? slimmableSize : 0.0f, 0.0f, 1.0f);
  // SlimmableContainer defaults to its last/full submodel. Select the
  // requested tier before ResetAndPrewarm(), otherwise a Pi starts on the
  // expensive model even when a compact tier is available.
  if (auto* slim = dynamic_cast<nam::SlimmableModel*>(model_.get())) {
    slim->SetSlimmableSize(slimmableSize_);
  }
  try {
    model_->ResetAndPrewarm(sampleRate, maxBlockSize_);
    if (backendFaulted()) throw std::runtime_error("Rust NAM inference failed during preparation");
  } catch (const std::exception& e) {
    std::cerr << "Failed to prepare NAM model: " << e.what() << "\n";
    clear();
    return false;
  }
  // ponytail: prewarm once on load; bypass/reset calls must stay cheap in the audio callback.
  model_->SetPrewarmOnReset(false);

  outputMode_ = outputMode;
  baseNormGain_ = model_->HasLoudness() ? loudnessToNormGain(model_->GetLoudness()) : 1.0f;
  tierNormGains_.clear();
  if (playable && playable->contains("config")
      && playable->at("config").is_object()
      && playable->at("config").contains("submodels")
      && playable->at("config").at("submodels").is_array()) {
    const auto& submodels = playable->at("config").at("submodels");
    tierNormGains_.reserve(submodels.size());
    for (const auto& entry : submodels) {
      if (!entry.is_object() || !entry.contains("max_value") || !entry.at("max_value").is_number()) {
        tierNormGains_.clear();
        break;
      }
      float tierGain = baseNormGain_;
      if (entry.contains("model") && entry.at("model").is_object()) {
        const auto& child = entry.at("model");
        if (child.contains("metadata") && child.at("metadata").is_object()) {
          const auto& childMeta = child.at("metadata");
          if (childMeta.contains("loudness") && childMeta.at("loudness").is_number()) {
            tierGain = loudnessToNormGain(childMeta.at("loudness").get<double>());
          }
        }
      }
      tierNormGains_.emplace_back(entry.at("max_value").get<double>(), tierGain);
    }
  }

  modelInputLevelDbU_ = std::nullopt;
  if (model_->HasInputLevel()) {
    const double level = model_->GetInputLevel();
    if (std::isfinite(level)) {
      modelInputLevelDbU_ = static_cast<float>(level);
    }
  }
  modelOutputLevelDbU_ = std::nullopt;
  if (model_->HasOutputLevel()) {
    const double level = model_->GetOutputLevel();
    if (std::isfinite(level)) {
      modelOutputLevelDbU_ = static_cast<float>(level);
    }
  }
  inputCalibrationGain_ = 1.0f;
  if (modelInputLevelDbU_ && inputReferenceLevelDbU
      && std::isfinite(*modelInputLevelDbU_) && std::isfinite(*inputReferenceLevelDbU)) {
    // Both levels are dBu RMS for a 0 dBFS-peak 1 kHz sine. Their difference
    // maps the device ADC scale to the scale used for the model capture.
    const float deltaDb = std::clamp(
        *inputReferenceLevelDbU - *modelInputLevelDbU_, -60.0f, 60.0f);
    inputCalibrationGain_ = static_cast<float>(std::pow(10.0, deltaDb / 20.0));
  }
  calibratedOutputGain_ = 1.0f;
  if (modelOutputLevelDbU_ && inputReferenceLevelDbU
      && std::isfinite(*modelOutputLevelDbU_) && std::isfinite(*inputReferenceLevelDbU)) {
    // Scale model output from its capture output reference back to the host reference.
    const float deltaDb = std::clamp(
        *modelOutputLevelDbU_ - *inputReferenceLevelDbU, -60.0f, 60.0f);
    calibratedOutputGain_ = static_cast<float>(std::pow(10.0, deltaDb / 20.0));
  }
  updateActiveNormGain();

  currentInputGain_ = inputGainDbToLinear(inputGainDb);
  currentOutputGain_ = outputGainDbToLinear(outputGainDb);
  inputGainTarget_.store(currentInputGain_, std::memory_order_relaxed);
  outputGainTarget_.store(currentOutputGain_, std::memory_order_relaxed);

  if (auto* controls = dynamic_cast<nam::IParametricControl*>(model_.get())) {
    auto live = std::make_unique<LiveParameters>();
    live->controls = controls;
    live->specs = controls->GetParamSpecs();
    live->values.assign(controls->GetParams().begin(), controls->GetParams().end());
    live->targets = std::make_unique<std::atomic<float>[]>(live->values.size());
    for (size_t i = 0; i < live->values.size(); ++i) live->targets[i].store(live->values[i]);
    liveParameters_ = std::move(live);
  }

  return true;
}

void NamProcessor::updateActiveNormGain() noexcept
{
  if (outputMode_ == NamOutputMode::Raw) {
    normGain_ = 1.0f;
    return;
  }
  if (outputMode_ == NamOutputMode::Calibrated) {
    normGain_ = calibratedOutputGain_;
    return;
  }
  if (tierNormGains_.empty()) {
    normGain_ = baseNormGain_;
    return;
  }
  float selected = tierNormGains_.back().second;
  for (const auto& [maxValue, gain] : tierNormGains_) {
    if (static_cast<double>(slimmableSize_) < maxValue) {
      selected = gain;
      break;
    }
  }
  normGain_ = selected;
}

void NamProcessor::setOutputMode(NamOutputMode mode) noexcept
{
  outputMode_ = mode;
  updateActiveNormGain();
}

bool NamProcessor::setInputGainDb(float db) noexcept
{
  if (!std::isfinite(db)) return false;
  inputGainTarget_.store(inputGainDbToLinear(db), std::memory_order_relaxed);
  return true;
}

bool NamProcessor::setOutputGainDb(float db) noexcept
{
  if (!std::isfinite(db)) return false;
  outputGainTarget_.store(outputGainDbToLinear(db), std::memory_order_relaxed);
  return true;
}

bool NamProcessor::setBlockParameter(std::string_view key, float value) noexcept
{
  if (key == "inputGainDb") return setInputGainDb(value);
  if (key == "outputGainDb") return setOutputGainDb(value);
  return false;
}

bool NamProcessor::setParameterTarget(std::string_view name, float value)
{
  if (!liveParameters_ || !std::isfinite(value)) return false;
  auto& live = *liveParameters_;
  for (size_t i = 0; i < live.specs.size(); ++i) {
    const auto& spec = live.specs[i];
    if (spec.name != name) continue;
    if (value < spec.min || value > spec.max
        || (spec.type == "switch" && value != std::round(value))) return false;
    live.targets[i].store(value, std::memory_order_relaxed);
    live.revision.fetch_add(1, std::memory_order_release);
    return true;
  }
  return false;
}

void NamProcessor::refreshLiveParameters()
{
  if (!liveParameters_) return;
  auto& live = *liveParameters_;
  const auto revision = live.revision.load(std::memory_order_acquire);
  if (revision == live.consumedRevision) return;
  for (size_t i = 0; i < live.values.size(); ++i)
    live.values[i] = live.targets[i].load(std::memory_order_relaxed);
  live.controls->SetParams(live.values);
  live.consumedRevision = revision;
}

float NamProcessor::process(float input)
{
  if (!model_) {
    return input;
  }

  refreshLiveParameters();
  const float targetIn = inputGainTarget_.load(std::memory_order_relaxed);
  if (currentInputGain_ != targetIn) {
    currentInputGain_ = advanceGain(currentInputGain_, targetIn, gainSmoothingCoefficient_);
  }
  input_[0] = input * (currentInputGain_ * inputCalibrationGain_);
  float* in[] = {input_.data()};
  float* out[] = {output_.data()};
  model_->process(in, out, 1);
  const float targetOut = outputGainTarget_.load(std::memory_order_relaxed);
  if (currentOutputGain_ != targetOut) {
    currentOutputGain_ = advanceGain(currentOutputGain_, targetOut, gainSmoothingCoefficient_);
  }
  return output_[0] * (currentOutputGain_ * normGain_);
}

void NamProcessor::processBlock(const float* input, float* output, size_t frames)
{
  if (!model_) {
    std::copy(input, input + frames, output);
    return;
  }

  size_t offset = 0;
  while (offset < frames) {
    refreshLiveParameters();
    const size_t chunk = std::min<size_t>(static_cast<size_t>(maxBlockSize_), frames - offset);
    const float targetIn = inputGainTarget_.load(std::memory_order_relaxed);
    const float calibrationGain = inputCalibrationGain_;
    if (currentInputGain_ == targetIn) {
      const float totalIn = currentInputGain_ * calibrationGain;
      if (totalIn == 1.0f) {
        std::copy(input + offset, input + offset + chunk, input_.begin());
      } else {
        std::transform(input + offset, input + offset + chunk, input_.begin(),
                       [totalIn](float sample) { return sample * totalIn; });
      }
    } else {
      const float coeff = gainSmoothingCoefficient_;
      float gain = currentInputGain_;
      for (size_t i = 0; i < chunk; ++i) {
        gain = advanceGain(gain, targetIn, coeff);
        input_[i] = input[offset + i] * (gain * calibrationGain);
      }
      currentInputGain_ = gain;
    }

    float* in[] = {input_.data()};
    float* out[] = {output_.data()};
    model_->process(in, out, static_cast<int>(chunk));

    const float targetOut = outputGainTarget_.load(std::memory_order_relaxed);
    const float ng = normGain_;
    if (currentOutputGain_ == targetOut) {
      const float totalOut = currentOutputGain_ * ng;
      if (totalOut == 1.0f) {
        std::copy(output_.begin(), output_.begin() + static_cast<std::ptrdiff_t>(chunk),
                  output + offset);
      } else {
        std::transform(output_.begin(), output_.begin() + static_cast<std::ptrdiff_t>(chunk),
                       output + offset, [totalOut](float s) { return s * totalOut; });
      }
    } else {
      const float coeff = gainSmoothingCoefficient_;
      float gain = currentOutputGain_;
      for (size_t i = 0; i < chunk; ++i) {
        gain = advanceGain(gain, targetOut, coeff);
        output[offset + i] = output_[i] * (gain * ng);
      }
      currentOutputGain_ = gain;
    }
    offset += chunk;
  }
}

void NamProcessor::clear()
{
  backendFaulted_.store(false, std::memory_order_relaxed);
  activeBackend_ = NamBackend::Cpp;
  liveParameters_.reset();
  model_.reset();
  input_.assign(1, 0.0f);
  output_.assign(1, 0.0f);
  sampleRate_ = 0.0;
  maxBlockSize_ = 0;
  outputMode_ = NamOutputMode::Normalized;
  baseNormGain_ = 1.0f;
  calibratedOutputGain_ = 1.0f;
  normGain_ = 1.0f;
  tierNormGains_.clear();
  modelInputLevelDbU_.reset();
  modelOutputLevelDbU_.reset();
  inputCalibrationGain_ = 1.0f;
  inputGainTarget_.store(1.0f, std::memory_order_relaxed);
  outputGainTarget_.store(1.0f, std::memory_order_relaxed);
  currentInputGain_ = 1.0f;
  currentOutputGain_ = 1.0f;
  gainSmoothingCoefficient_ = 0.004157998f;
  slimmableSize_ = 1.0f;
}

void NamProcessor::reset()
{
  if (!model_) {
    return;
  }

  currentInputGain_ = inputGainTarget_.load(std::memory_order_relaxed);
  currentOutputGain_ = outputGainTarget_.load(std::memory_order_relaxed);
  refreshLiveParameters();
  model_->Reset(sampleRate_, maxBlockSize_);
}

bool NamProcessor::loaded() const
{
  return model_ != nullptr;
}

std::vector<double> NamProcessor::slimmableSizeBreakpoints() const
{
  if (!model_) return {};
  auto* slim = dynamic_cast<nam::SlimmableModel*>(model_.get());
  return slim ? slim->GetSlimmableSizeBreakpoints() : std::vector<double>{};
}

void NamProcessor::setSlimmableSize(double val)
{
  if (!model_) return;
  slimmableSize_ = static_cast<float>(std::clamp(std::isfinite(val) ? val : 0.0, 0.0, 1.0));
  auto* slim = dynamic_cast<nam::SlimmableModel*>(model_.get());
  if (slim) slim->SetSlimmableSize(slimmableSize_);
  updateActiveNormGain();
}

} // namespace ardor

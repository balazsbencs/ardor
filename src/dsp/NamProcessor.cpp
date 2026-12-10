#include "NamProcessor.h"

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
std::atomic<ardor::NamBackend> defaultBackend{ardor::NamBackend::Cpp};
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
                        const nlohmann::json& modelParameters)
{
  try {
    std::ifstream stream(modelPath);
    return loadDocument(nlohmann::json::parse(stream), sampleRate, maxBlockSize,
                        slimmableSize, inputReferenceLevelDbU, modelParameters);
  } catch (const std::exception& e) {
    clear();
    std::cerr << "Failed to read NAM model: " << e.what() << "\n";
    return false;
  }
}

bool NamProcessor::loadDocument(const nlohmann::json& uploaded, double sampleRate, int maxBlockSize,
                                float slimmableSize, std::optional<float> inputReferenceLevelDbU,
                                const nlohmann::json& modelParameters)
{
  backendFaulted_.store(false,std::memory_order_relaxed);
  liveParameters_.reset();
  model_.reset();
  activeBackend_ = NamBackend::Cpp;
  try {
    const auto& document = playableNamDocument(uploaded);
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
      if (!model_) model_ = nam::get_dsp(document);
    }
    if (model_->NumInputChannels() != 1 || model_->NumOutputChannels() != 1)
      throw std::runtime_error("Ardor NAM blocks require mono audio input and output");
  } catch (const std::exception& e) {
    std::cerr << "Failed to load NAM model: " << e.what() << "\n";
    model_.reset();
    activeBackend_ = NamBackend::Cpp;
    return false;
  }

  if (!model_) {
    return false;
  }

  const double expected = model_->GetExpectedSampleRate();
  if (expected > 0.0 && std::abs(expected - sampleRate) > 0.5) {
    std::cerr << "Model expects " << expected << " Hz, runtime is " << sampleRate << " Hz\n";
    model_.reset();
    activeBackend_ = NamBackend::Cpp;
    return false;
  }

  sampleRate_ = sampleRate;
  maxBlockSize_ = std::max(1, maxBlockSize);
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
    model_.reset();
    activeBackend_ = NamBackend::Cpp;
    return false;
  }
  // ponytail: prewarm once on load; bypass/reset calls must stay cheap in the audio callback.
  model_->SetPrewarmOnReset(false);

  normGain_ = model_->HasLoudness()
    ? static_cast<float>(std::pow(10.0, (kTargetLoudnessDb - model_->GetLoudness()) / 20.0))
    : 1.0f;
  modelInputLevelDbU_ = model_->HasInputLevel()
    ? std::optional<float>{static_cast<float>(model_->GetInputLevel())}
    : std::nullopt;
  inputCalibrationGain_ = 1.0f;
  if (modelInputLevelDbU_ && inputReferenceLevelDbU
      && std::isfinite(*modelInputLevelDbU_) && std::isfinite(*inputReferenceLevelDbU)) {
    // Both levels are dBu RMS for a 0 dBFS-peak 1 kHz sine. Their difference
    // maps the device ADC scale to the scale used for the model capture.
    const float deltaDb = std::clamp(
        *inputReferenceLevelDbU - *modelInputLevelDbU_, -60.0f, 60.0f);
    inputCalibrationGain_ = static_cast<float>(std::pow(10.0, deltaDb / 20.0));
  }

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
  input_[0] = input * inputCalibrationGain_;
  float* in[] = {input_.data()};
  float* out[] = {output_.data()};
  model_->process(in, out, 1);
  return output_[0] * normGain_;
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
    const float calibrationGain = inputCalibrationGain_;
    if (calibrationGain == 1.0f) {
      std::copy(input + offset, input + offset + chunk, input_.begin());
    } else {
      std::transform(input + offset, input + offset + chunk, input_.begin(),
                     [calibrationGain](float sample) { return sample * calibrationGain; });
    }
    float* in[] = {input_.data()};
    float* out[] = {output_.data()};
    model_->process(in, out, static_cast<int>(chunk));
    const float ng = normGain_;
    std::transform(output_.begin(), output_.begin() + static_cast<std::ptrdiff_t>(chunk),
                   output + offset, [ng](float s) { return s * ng; });
    offset += chunk;
  }
}

void NamProcessor::clear()
{
  backendFaulted_.store(false,std::memory_order_relaxed);
  activeBackend_ = NamBackend::Cpp;
  liveParameters_.reset();
  model_.reset();
  input_.assign(1, 0.0f);
  output_.assign(1, 0.0f);
  sampleRate_ = 0.0;
  maxBlockSize_ = 0;
  normGain_ = 1.0f;
  modelInputLevelDbU_.reset();
  inputCalibrationGain_ = 1.0f;
  slimmableSize_ = 1.0f;
}

void NamProcessor::reset()
{
  if (!model_) {
    return;
  }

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
  slimmableSize_ = static_cast<float>(std::clamp(val, 0.0, 1.0));
  auto* slim = dynamic_cast<nam::SlimmableModel*>(model_.get());
  if (slim) slim->SetSlimmableSize(slimmableSize_);
}

} // namespace ardor

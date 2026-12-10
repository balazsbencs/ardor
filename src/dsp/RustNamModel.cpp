#include "RustNamModel.h"
#include "NAM/dsp.h"
#include "NAM/slimmable.h"
#include <algorithm>
#include <cstdint>
#include <cmath>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <vector>

extern "C" {
struct ArdorRustNam;
ArdorRustNam* ardor_nam_rs_create(const unsigned char*, size_t, uint32_t, size_t);
void ardor_nam_rs_destroy(ArdorRustNam*);
ArdorRustNam* ardor_nam_rs_create_inner(const unsigned char*, size_t, uint32_t, size_t, size_t);
bool ardor_nam_rs_process_planar(ArdorRustNam*, const float* const*, size_t, float*, size_t);
bool ardor_nam_rs_process(ArdorRustNam*, const float*, float*, size_t);
bool ardor_nam_rs_reset(ArdorRustNam*);
bool ardor_nam_rs_can_update_weights(const ArdorRustNam*);
bool ardor_nam_rs_update_weights(ArdorRustNam*, const float*, size_t);
size_t ardor_nam_rs_modulation_size(const ArdorRustNam*);
bool ardor_nam_rs_set_modulation(ArdorRustNam*, const float*, const float*, size_t);
}

namespace ardor {
namespace {
bool requiresCpp(const nlohmann::json& value) {
  if (value.is_object()) {
    for (auto it = value.begin(); it != value.end(); ++it) {
      if ((it.key() == "slimmable" || it.key() == "condition_dsp") && !it.value().is_null()) return true;
      if (requiresCpp(it.value())) return true;
    }
  } else if (value.is_array()) {
    for (const auto& child : value) if (requiresCpp(child)) return true;
  }
  return false;
}
class RustNamInner final : public nam::DSP {
public:
  RustNamInner(ArdorRustNam* handle, int channels, double expectedRate,
               double preparedRate, int maxFrames, int prewarmSamples, std::atomic<bool>* fault)
    : nam::DSP(channels, 1, expectedRate), handle_(handle), rate_(preparedRate),
      capacity_(maxFrames), prewarmSamples_(prewarmSamples), fault_(fault) {}
  ~RustNamInner() override { ardor_nam_rs_destroy(handle_); }
  int GetPrewarmSamples() override { return prewarmSamples_; }
  bool canUpdateWeights() const { return ardor_nam_rs_can_update_weights(handle_); }
  bool updateWeights(std::span<const float> weights) {
    const bool ok=!failed_ && ardor_nam_rs_update_weights(handle_,weights.data(),weights.size());
    if(!ok) latchFault();
    return ok;
  }
  size_t modulationSize() const { return ardor_nam_rs_modulation_size(handle_); }
  bool setModulation(std::span<const float> scales,std::span<const float> shifts) {
    const bool ok=!failed_ && scales.size()==shifts.size() && ardor_nam_rs_set_modulation(handle_,scales.data(),shifts.data(),scales.size());
    if(!ok) latchFault();
    return ok;
  }
  void Reset(double rate, int frames) override {
    if (rate != rate_ || frames < 1 || frames > capacity_)
      throw std::runtime_error("Rust conditioned NAM must be reloaded to change rate or capacity");
    if (!ardor_nam_rs_reset(handle_)) latchFault();
    nam::DSP::Reset(rate, frames);
  }
  void process(NAM_SAMPLE** input, NAM_SAMPLE** output, int frames) override {
    if (frames <= 0) return;
    const bool ok=!failed_ && ardor_nam_rs_process_planar(handle_, input, static_cast<size_t>(NumInputChannels()), output[0], static_cast<size_t>(frames));
    if (!ok || !std::all_of(output[0],output[0]+frames,[](float v){return std::isfinite(v);})) {
      latchFault();
      std::fill_n(output[0], frames, 0.0f);
    }
  }
private:
  ArdorRustNam* handle_;
  double rate_;
  int capacity_;
  int prewarmSamples_;
  std::atomic<bool>* fault_;
  bool failed_=false;
  void latchFault() { failed_=true; if(fault_) fault_->store(true,std::memory_order_relaxed); }
};
void applyMetadata(nam::DSP& dsp, const nlohmann::json& document) {
  if (!document.contains("metadata") || !document["metadata"].is_object()) return;
  const auto& metadata = document["metadata"];
  if (metadata.contains("loudness") && metadata["loudness"].is_number()) {
    const double v = metadata["loudness"].get<double>();
    if (std::isfinite(v)) dsp.SetLoudness(v);
  }
  if (metadata.contains("input_level_dbu") && metadata["input_level_dbu"].is_number()) {
    const double v = metadata["input_level_dbu"].get<double>();
    if (std::isfinite(v)) dsp.SetInputLevel(v);
  }
  if (metadata.contains("output_level_dbu") && metadata["output_level_dbu"].is_number()) {
    const double v = metadata["output_level_dbu"].get<double>();
    if (std::isfinite(v)) dsp.SetOutputLevel(v);
  }
}
double expectedSampleRate(const nlohmann::json& document) {
  if (document.contains("sample_rate") && document["sample_rate"].is_number())
    return document["sample_rate"].get<double>();
  return -1.0;
}
class RustNamModel final : public nam::DSP {
public:
  RustNamModel(ArdorRustNam* handle, const nlohmann::json& document, std::atomic<bool>* fault)
    : nam::DSP(1, 1, expectedSampleRate(document)), handle_(handle), fault_(fault) {
    applyMetadata(*this, document);
  }
  ~RustNamModel() override { ardor_nam_rs_destroy(handle_); }
  void process(NAM_SAMPLE** input, NAM_SAMPLE** output, int frames) override {
    if(frames<=0) return;
    if (failed_ || !ardor_nam_rs_process(handle_, input[0], output[0], static_cast<size_t>(frames))
        || !std::all_of(output[0],output[0]+frames,[](float v){return std::isfinite(v);})) {
      failed_=true; if(fault_) fault_->store(true,std::memory_order_relaxed);
      std::fill_n(output[0], frames, 0.0f);
    }
  }
  void Reset(double rate, int maxFrames) override {
    // The constructor's bridge call already prepared and prewarmed the model.
    if (prepared_ && (rate != mExternalSampleRate || maxFrames != mMaxBufferSize))
      throw std::runtime_error("Rust NAM must be reloaded to change rate or block size");
    if (prepared_ && !ardor_nam_rs_reset(handle_)) { failed_=true; if(fault_) fault_->store(true,std::memory_order_relaxed); }
    mExternalSampleRate = rate;
    mHaveExternalSampleRate = true;
    mMaxBufferSize = maxFrames;
    prepared_ = true;
  }
private:
  ArdorRustNam* handle_;
  bool prepared_ = false;
  std::atomic<bool>* fault_;
  bool failed_=false;
};
struct RustSubmodel {
  double maxValue;
  std::unique_ptr<nam::DSP> model;
};
class RustSlimmableContainer final : public nam::DSP, public nam::SlimmableModel {
public:
  RustSlimmableContainer(std::vector<RustSubmodel> submodels, const nlohmann::json& document)
    : nam::DSP(1, 1, expectedSampleRate(document)), submodels_(std::move(submodels)) {
    applyMetadata(*this, document);
    activeIndex_.store(submodels_.size() - 1, std::memory_order_relaxed);
  }
  void process(NAM_SAMPLE** input, NAM_SAMPLE** output, int frames) override {
    const size_t idx = activeIndex_.load(std::memory_order_acquire);
    submodels_[idx].model->process(input, output, frames);
  }
  void prewarm() override {
    const size_t idx = activeIndex_.load(std::memory_order_acquire);
    submodels_[idx].model->prewarm();
  }
  int GetPrewarmSamples() override {
    const size_t idx = activeIndex_.load(std::memory_order_acquire);
    return submodels_[idx].model->GetPrewarmSamples();
  }
  void SetPrewarmOnReset(bool value) override {
    nam::DSP::SetPrewarmOnReset(value);
    for (auto& sm : submodels_) sm.model->SetPrewarmOnReset(value);
  }
  void Reset(double rate, int maxFrames) override {
    std::lock_guard<std::mutex> lock(mutex_);
    mExternalSampleRate = rate;
    mHaveExternalSampleRate = true;
    SetMaxBufferSize(maxFrames);
    prepared_ = true;
    const size_t idx = activeIndex_.load(std::memory_order_acquire);
    submodels_[idx].model->Reset(rate, maxFrames);
  }
  void SetSlimmableSize(double val) override {
    size_t idx = submodels_.size() - 1;
    for (size_t i = 0; i < submodels_.size(); ++i) {
      if (val < submodels_[i].maxValue) {
        idx = i;
        break;
      }
    }
    if (idx == activeIndex_.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (idx == activeIndex_.load(std::memory_order_acquire)) return;
    if (prepared_) {
      submodels_[idx].model->Reset(mExternalSampleRate, GetMaxBufferSize());
    }
    activeIndex_.store(idx, std::memory_order_release);
  }
  std::vector<double> GetSlimmableSizeBreakpoints() const override {
    std::vector<double> breakpoints;
    breakpoints.reserve(submodels_.size() > 0 ? submodels_.size() - 1 : 0);
    for (size_t i = 0; i + 1 < submodels_.size(); ++i)
      breakpoints.push_back(submodels_[i].maxValue);
    return breakpoints;
  }
private:
  std::vector<RustSubmodel> submodels_;
  std::atomic<size_t> activeIndex_{0};
  std::mutex mutex_;
  bool prepared_ = false;
};
}
std::unique_ptr<nam::DSP> createRustNamModel(const nlohmann::json& document, double sampleRate, int maxBlockSize, std::atomic<bool>* fault) {
  const auto architecture = document.value("architecture", std::string{});
  if (architecture == "SlimmableContainer") {
    if (!document.contains("config") || !document["config"].is_object()) return {};
    const auto& cfg = document["config"];
    if (!cfg.contains("submodels") || !cfg["submodels"].is_array() || cfg["submodels"].empty()) return {};
    const double parentRate = expectedSampleRate(document);
    std::vector<RustSubmodel> submodels;
    submodels.reserve(cfg["submodels"].size());
    for (const auto& entry : cfg["submodels"]) {
      if (!entry.is_object() || !entry.contains("max_value") || !entry["max_value"].is_number()
          || !entry.contains("model") || !entry["model"].is_object()) return {};
      const double maxVal = entry["max_value"].get<double>();
      if (!std::isfinite(maxVal) || (!submodels.empty() && maxVal <= submodels.back().maxValue)) return {};
      auto child = createRustNamModel(entry["model"], sampleRate, maxBlockSize, fault);
      if (!child) return {};
      const double childRate = child->GetExpectedSampleRate();
      if (childRate > 0.0 && parentRate > 0.0 && std::abs(childRate - parentRate) > 0.5) return {};
      submodels.push_back({maxVal, std::move(child)});
    }
    if (submodels.back().maxValue < 1.0) return {};
    return std::make_unique<RustSlimmableContainer>(std::move(submodels), document);
  }
  if (architecture != "WaveNet" && architecture != "LSTM") return {};
  // Channel-slicing and nested condition DSPs retain their established C++ path.
  if (requiresCpp(document.at("config")) || !std::isfinite(sampleRate) || sampleRate < 1
      || sampleRate > std::numeric_limits<uint32_t>::max() || std::floor(sampleRate) != sampleRate) return {};
  const auto text = document.dump();
  auto* handle = ardor_nam_rs_create(reinterpret_cast<const unsigned char*>(text.data()), text.size(),
                                    static_cast<uint32_t>(sampleRate), static_cast<size_t>(std::max(1, maxBlockSize)));
  if (!handle) return {};
  try { return std::make_unique<RustNamModel>(handle, document, fault); }
  catch (...) { ardor_nam_rs_destroy(handle); throw; }
}
std::unique_ptr<nam::DSP> createRustNamInner(const nlohmann::json& document,
    double sampleRate, int maxBlockSize, int inputChannels, int prewarmSamples, std::atomic<bool>* fault) {
  if (!std::isfinite(sampleRate) || sampleRate < 1 || sampleRate > std::numeric_limits<uint32_t>::max()
      || std::floor(sampleRate) != sampleRate || maxBlockSize < 1 || inputChannels < 1
      || inputChannels > 1024 || prewarmSamples < 0 || requiresCpp(document.at("config"))) return {};
  const auto text = document.dump();
  auto* handle = ardor_nam_rs_create_inner(reinterpret_cast<const unsigned char*>(text.data()), text.size(),
      static_cast<uint32_t>(sampleRate), static_cast<size_t>(maxBlockSize), static_cast<size_t>(inputChannels));
  if (!handle) return {};
  try { return std::make_unique<RustNamInner>(handle, inputChannels, document.value("sample_rate", -1.0),
      sampleRate, maxBlockSize, prewarmSamples, fault); }
  catch (...) { ardor_nam_rs_destroy(handle); throw; }
}

bool rustNamCanUpdateWeights(const nam::DSP& model) noexcept {
  const auto* inner=dynamic_cast<const RustNamInner*>(&model);
  return inner && inner->canUpdateWeights();
}
bool updateRustNamWeights(nam::DSP& model,std::span<const float> weights) noexcept {
  auto* inner=dynamic_cast<RustNamInner*>(&model);
  return inner && inner->updateWeights(weights);
}
size_t rustNamModulationSize(const nam::DSP& model) noexcept {
  const auto* inner=dynamic_cast<const RustNamInner*>(&model);
  return inner ? inner->modulationSize() : 0;
}
bool setRustNamModulation(nam::DSP& model,std::span<const float> scales,std::span<const float> shifts) noexcept {
  auto* inner=dynamic_cast<RustNamInner*>(&model);
  return inner && inner->setModulation(scales,shifts);
}

}

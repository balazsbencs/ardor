#include "RustNamModel.h"
#include "namparam/concat_model.h"
#include "namparam/film_wavenet.h"
#include "namparam/wavenet/hyperwavenet.h"
#include "namparam/concat_lstm.h"
#include "namparam/parametric_container.h"
#include "namparam/wavenet/concat_wavenet.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace ardor {
namespace {
bool parametricTree(const nlohmann::json& document) {
  const auto architecture = document.value("architecture", std::string{});
  if (architecture == "ConcatWaveNet" || architecture == "ConcatLSTM" || architecture == "ParametricWaveNet"
      || architecture == "HyperWaveNet" || architecture == "ParametricSlimmableContainer") return true;
  if (architecture != "SlimmableContainer") return false;
  const auto& children = document.at("config").at("submodels");
  return !children.empty() && std::all_of(children.begin(), children.end(), [](const auto& child) {
    return parametricTree(child.at("model"));
  });
}
int waveNetPrewarm(const nam::wavenet::WaveNetConfig& config) {
  int64_t prewarm=1;
  const auto add=[&](int64_t count) {
    if (count<0 || count>std::numeric_limits<int>::max()-prewarm) throw std::runtime_error("Rust NAM prewarm is too large");
    prewarm+=count;
  };
  for (const auto& a:config.layer_array_params) {
    for (size_t i=0;i<a.dilations.size();++i) add(int64_t(a.dilations[i])*(a.kernel_sizes[i]-1));
    add(int64_t(a.head_dilation)*(a.head_kernel_size-1));
  }
  if(config.head_params) for(int k:config.head_params->kernel_sizes) add(k-1);
  return static_cast<int>(prewarm);
}
std::vector<float> finiteWeights(const nlohmann::json& document) {
  auto weights=document.at("weights").get<std::vector<float>>();
  if(!std::all_of(weights.begin(),weights.end(),[](float v){return std::isfinite(v);}))
    throw std::runtime_error("Rust NAM nonfinite weights");
  return weights;
}
std::unique_ptr<nam::DSP> concat(const nlohmann::json& document, double rate, int frames, std::atomic<bool>* fault) {
  const bool lstm = document.at("architecture") == "ConcatLSTM";
  const auto& config = document.at("config");
  const double expectedRate = document.at("sample_rate").get<double>();
  if (!std::isfinite(expectedRate) || expectedRate < 1 || expectedRate > std::numeric_limits<uint32_t>::max())
    throw std::runtime_error("Unsupported Rust concat sample rate");
  std::vector<nam::ParamSpec> params;
  size_t expectedWeights = 0;
  int prewarmSamples = 0;
  if (lstm) {
    auto parsed = nam::lstm::create_concat_lstm_config(config, expectedRate);
    auto& typed = dynamic_cast<nam::lstm::ConcatLSTMConfig&>(*parsed);
    expectedWeights = nam::lstm::concat_lstm_weight_count(typed.inner);
    params = std::move(typed.params);
    prewarmSamples = std::max(1, static_cast<int>(0.5 * expectedRate));
  } else {
    auto parsed = nam::wavenet::create_concat_wavenet_config(config, expectedRate);
    auto& typed = dynamic_cast<nam::wavenet::ConcatWaveNetConfig&>(*parsed);
    expectedWeights = nam::wavenet::wave_net_weight_count(typed.inner);
    params = std::move(typed.params);
    prewarmSamples = waveNetPrewarm(typed.inner);
  }
  const auto& weights = document.at("weights");
  if (weights.size() != expectedWeights) throw std::runtime_error("Rust concat weight count mismatch");
  for (const auto& weight : weights) if (!std::isfinite(weight.get<float>())) throw std::runtime_error("Rust concat nonfinite weight");
  const int channels = 1 + nam::encoded_param_dim(params);
  auto inner = document;
  inner["version"] = "0.7.0";
  inner["architecture"] = lstm ? "LSTM" : "WaveNet";
  auto& innerConfig = inner["config"];
  innerConfig.erase("params");
  innerConfig["in_channels"] = channels;
  if (lstm) innerConfig["input_size"] = channels;
  else for (size_t i=0; i<innerConfig["layers"].size(); ++i) {
    if (i==0) innerConfig["layers"][i]["input_size"] = channels;
    innerConfig["layers"][i]["condition_size"] = channels;
  }
  auto dsp = createRustNamInner(inner, rate, frames, channels, prewarmSamples, fault);
  if (!dsp) throw std::runtime_error("Unsupported Rust concat inner network");
  return std::make_unique<nam::ConcatModel>(std::move(dsp), std::move(params), expectedRate,
      lstm ? "Rust ConcatLSTM" : "Rust ConcatWaveNet");
}
std::unique_ptr<nam::DSP> film(const nlohmann::json& document,double rate,int frames,std::atomic<bool>* fault) {
  const int ch=document.at("config").at("layers").get<int>();
  const int params=document.at("config").at("parametric").at("condition_size").get<int>();
  if(ch<3 || ch>9 || params<1 || params>16) throw std::runtime_error("Unsupported Rust FiLM geometry");
  const std::array<int,23> kernels{6,6,6,6,6,6,6,6,6,6,6,6,6,6,15,15,6,6,6,6,6,6,6};
  const std::array<int,23> dilations{1,3,7,17,41,101,239,1,3,7,17,41,101,239,1,13,1,3,7,17,41,101,239};
  const auto source=finiteWeights(document);
  size_t expected=ch+16*ch+2;
  int prewarm=15;
  for(int k:kernels) expected+=ch*ch*k+3*ch+ch*ch+2*ch*params+2*ch;
  if(source.size()!=expected) throw std::runtime_error("Rust FiLM weight count mismatch");
  std::vector<float> weights; size_t pos=0;
  auto copy=[&](size_t n){ weights.insert(weights.end(),source.begin()+pos,source.begin()+pos+n); pos+=n; };
  copy(ch);
  for(size_t i=0;i<kernels.size();++i) {
    copy(ch*ch*kernels[i]+3*ch+ch*ch);
    pos+=2*ch*params+2*ch;
    weights.insert(weights.end(),2*ch,0.0f);
    weights.insert(weights.end(),ch,1.0f); weights.insert(weights.end(),ch,0.0f);
    prewarm+=(kernels[i]-1)*dilations[i];
  }
  copy(16*ch+2);
  nlohmann::json layer{{"input_size",1},{"condition_size",1},{"channels",ch},{"bottleneck",ch},
      {"kernel_sizes",kernels},{"dilations",dilations},{"activation",nlohmann::json::array()},
      {"head",{{"out_channels",1},{"kernel_size",16},{"bias",true}}},
      {"activation_pre_film",{{"active",true},{"shift",true},{"groups",1}}}};
  for(int i=0;i<23;++i) layer["activation"].push_back({{"type","LeakyReLU"},{"negative_slope",0.01}});
  auto inner=document; inner["architecture"]="WaveNet"; inner["version"]="0.7.0";
  inner["config"]={{"layers",nlohmann::json::array({layer})},{"head",nullptr},{"head_scale",1.0}};
  inner["weights"]=weights;
  auto dsp=createRustNamInner(inner,rate,frames,1,prewarm,fault);
  if(!dsp || rustNamModulationSize(*dsp)!=size_t(23*ch)) throw std::runtime_error("Unsupported Rust FiLM preparation");
  return nam::ardor_film::create(document,std::move(dsp),setRustNamModulation);
}
std::unique_ptr<nam::DSP> hyper(const nlohmann::json& document,double rate,int frames,std::atomic<bool>* fault) {
  const double expectedRate=document.at("sample_rate").get<double>();
  auto parsed=nam::wavenet::create_hyperwavenet_config(document.at("config"),expectedRate);
  auto& typed=dynamic_cast<nam::wavenet::HyperWaveNetConfig&>(*parsed);
  const size_t count=nam::wavenet::wave_net_weight_count(typed.inner);
  auto weights=finiteWeights(document);
  if(weights.size()<count) throw std::runtime_error("Rust HyperWaveNet weights are short");
  auto inner=document; inner["architecture"]="WaveNet"; inner["version"]="0.7.0";
  inner["config"].erase("hypernet"); inner["config"].erase("params");
  inner["weights"]=std::vector<float>(weights.begin(),weights.begin()+count);
  auto dsp=createRustNamInner(inner,rate,frames,1,waveNetPrewarm(typed.inner),fault);
  if(!dsp || !rustNamCanUpdateWeights(*dsp)) throw std::runtime_error("Unsupported Rust HyperWaveNet topology");
  auto outer=parsed->create(std::move(weights),expectedRate);
  dynamic_cast<nam::wavenet::HyperWaveNet&>(*outer).SetInference(std::move(dsp),updateRustNamWeights);
  return outer;
}
}
std::unique_ptr<nam::DSP> createRustParametricNamModel(const nlohmann::json& document,
    double sampleRate, int maxBlockSize, std::atomic<bool>* fault) {
  if (!parametricTree(document)) return {};
  try {
    return nam::ardor_parametric::create(document, [&](const auto& leaf) {
      const auto architecture=leaf.at("architecture").template get<std::string>();
      if(architecture=="ParametricWaveNet") return film(leaf,sampleRate,maxBlockSize,fault);
      if(architecture=="HyperWaveNet") return hyper(leaf,sampleRate,maxBlockSize,fault);
      return concat(leaf,sampleRate,maxBlockSize,fault);
    });
  } catch (const std::exception&) {
    // Any failed tier rejects the entire Rust construction, so backend reporting
    // can never identify a mixed C++/Rust tree as fully Rust.
    return {};
  }
}
}

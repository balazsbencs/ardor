#pragma once
#include "json.hpp"
#include <memory>
#include <span>
#include <atomic>
namespace nam { class DSP; }
namespace ardor {
// Control thread only. Returns null when outside this prototype's supported scope.
std::unique_ptr<nam::DSP> createRustNamModel(const nlohmann::json& document,
                                          double sampleRate, int maxBlockSize, std::atomic<bool>* fault = nullptr);
// Prepared multichannel inner network; the outer conditioner owns prewarming.
std::unique_ptr<nam::DSP> createRustNamInner(const nlohmann::json& document,
    double sampleRate, int maxBlockSize, int inputChannels, int prewarmSamples, std::atomic<bool>* fault = nullptr);
bool rustNamCanUpdateWeights(const nam::DSP& model) noexcept;
bool updateRustNamWeights(nam::DSP& model, std::span<const float> weights) noexcept;
size_t rustNamModulationSize(const nam::DSP& model) noexcept;
bool setRustNamModulation(nam::DSP& model, std::span<const float> scales, std::span<const float> shifts) noexcept;
std::unique_ptr<nam::DSP> createRustParametricNamModel(const nlohmann::json& document,
    double sampleRate, int maxBlockSize, std::atomic<bool>* fault = nullptr);
}

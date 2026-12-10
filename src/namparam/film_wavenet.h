// SPDX-License-Identifier: MIT
#pragma once
#include "parametric_control.h"
#include "NAM/dsp.h"
#include <functional>
#include <memory>
#include <span>
namespace nam::ardor_film {
using ModulationSetter = std::function<bool(DSP&, std::span<const float>, std::span<const float>)>;
// Optional prepared inference; encoding/smoothing/DC state remain in this model.
std::unique_ptr<DSP> create(const nlohmann::json& document,
    std::unique_ptr<DSP> inference = {}, ModulationSetter setter = {});
}

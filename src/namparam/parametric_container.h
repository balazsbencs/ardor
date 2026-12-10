// SPDX-License-Identifier: MIT
#pragma once
#include "NAM/dsp.h"
#include <functional>
#include "parametric_control.h"
namespace nam::ardor_parametric {
// Optional control-thread leaf replacement; containers retain their control,
// normalization and tier lifecycle around the supplied DSPs.
using LeafFactory = std::function<std::unique_ptr<DSP>(const nlohmann::json&)>;
std::unique_ptr<DSP> create(const nlohmann::json& document, const LeafFactory& leafFactory = {});
}

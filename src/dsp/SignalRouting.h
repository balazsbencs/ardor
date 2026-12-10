#pragma once

namespace ardor {

enum class NamInputMode {
  Sum,
  Left,
  Right
};

enum class NamOutputMode {
  Normalized, // normalize output to -18 dB using model loudness metadata
  Raw,        // unity model output (0 dB compensation)
  Calibrated, // match model output_level_dbu to host input reference dBu
};

enum class DualRigJoin { Stereo, MonoSum };

inline float routeNamInput(NamInputMode mode, float left, float right) noexcept
{
  if (mode == NamInputMode::Left) return left;
  if (mode == NamInputMode::Right) return right;
  return (left + right) * 0.5f;
}

} // namespace ardor

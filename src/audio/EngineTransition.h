#pragma once

#include "dsp/PedalEngine.h"

#include <algorithm>
#include <vector>

namespace ardor {

// One audio-thread owner. Both engines remain control-thread owned until
// render() returns true. Scratch storage is allocated before audio starts.
class EngineTransition {
public:
  void prepare(unsigned blockSize, unsigned sampleRate)
  {
    frames_ = blockSize;
    duration_ = std::max(1u, sampleRate / 100);
    left_.assign(frames_, 0.0f);
    right_.assign(frames_, 0.0f);
    reset();
  }

  void reset() noexcept { phase_ = Phase::Idle; position_ = 0; }

  bool render(PedalEngine& current, PedalEngine* next, const float* input,
              float* left, float* right, bool allowOverlap = true)
  {
    if (phase_ == Phase::Idle && next) {
      phase_ = allowOverlap ? Phase::Overlap : Phase::Out;
    }
    current.processBlock(input, left, right, frames_);
    if (phase_ == Phase::Idle) return false;
    if (phase_ == Phase::Overlap)
      next->processBlock(input, left_.data(), right_.data(), frames_);
    for (unsigned i = 0; i < frames_; ++i) {
      const float t = static_cast<float>(std::min(++position_, duration_)) / duration_;
      if (phase_ == Phase::Overlap) {
        left[i] += t * (left_[i] - left[i]);
        right[i] += t * (right_[i] - right[i]);
      } else {
        const float gain = phase_ == Phase::Out ? 1.0f - t : t;
        left[i] *= gain;
        right[i] *= gain;
      }
    }
    if (position_ < duration_) return false;
    const bool adopted = phase_ != Phase::In;
    phase_ = phase_ == Phase::Out ? Phase::In : Phase::Idle;
    position_ = 0;
    return adopted;
  }

private:
  enum class Phase { Idle, Overlap, Out, In } phase_ = Phase::Idle;
  unsigned frames_ = 0, duration_ = 0, position_ = 0;
  std::vector<float> left_, right_;
};

} // namespace ardor

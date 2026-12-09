#pragma once
#include <cstddef>
#include <cstring>

namespace pedal {

class DelayLineSdram {
public:
    DelayLineSdram() = default;

    // buf must point to caller-owned storage; size is number of floats.
    void Init(float* buf, size_t size);
    // Clear audio history while preserving the configured tap position.
    void Reset();

    void  SetDelay(float delay_samples); // fractional delay; Hermite cubic interpolation
    void  Write(float sample);
    float Read() const;
    float ReadAt(float delay_samples) const;      // read arbitrary tap (Hermite, 4 reads)
    // 16-tap, 256-phase Blackman-windowed sinc interpolation. Intended for
    // audible moving/modulated delay taps; static taps should prefer nearest
    // sample reads for a perfectly flat magnitude response.
    float ReadHighQuality() const;
    float ReadAtHighQuality(float delay_samples) const;
    // A moving tap whose read position advances faster than one stored sample
    // per output sample needs a correspondingly lower reconstruction bandwidth.
    float ReadAtResampled(float delay_samples, float playback_rate) const;
    float ReadLinear(float delay_samples) const;  // read arbitrary tap (linear, 2 reads)
    float ReadNearest(float delay_samples) const; // read arbitrary tap (nearest, 1 read)
    // Exact integer tap read with no float conversion or interpolation.
    float ReadInt(size_t delay_samples) const {
        if (delay_samples < 1U) delay_samples = 1U;
        if (delay_samples >= size_) delay_samples = size_ - 1U;
        size_t idx = write_ + delay_samples;
        if (idx >= size_) idx -= size_;
        return buf_[idx];
    }

private:
    float*  buf_   = nullptr;
    size_t  size_  = 0;
    size_t  write_ = 0;
    size_t  delay_ = 2;
    float   frac_  = 0.0f;
};

} // namespace pedal

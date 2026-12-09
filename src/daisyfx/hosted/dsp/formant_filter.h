#pragma once
#include "../config/constants.h"
#include "fast_math.h"
#include <algorithm>
#include <cmath>

namespace pedal {

namespace detail {
// [vowel][band]: formant frequencies in Hz
// AAHH, OH, OO, EE, AY, AAHHOH, OOOHOH
constexpr float kFormants[7][5] = {
    { 800, 1150, 2800, 3500, 4950 },
    { 400,  750, 2400, 2675, 2950 },
    { 270,  530, 2140, 2950, 3900 },
    { 730, 2058, 2979, 3600, 4100 },
    { 570, 1670, 2700, 3290, 4200 },
    { 600,  950, 2600, 3100, 4000 },
    { 330,  640, 2280, 2800, 3400 },
};
// Relative formant levels of a sung vowel, F1 to F5, in linear gain:
// 0, -6, -12, -16 and -22 dB. Real voices put most energy in the first two
// formants; equal levels make a thin, hard vowel.
constexpr float kNaturalLevels[5] = {1.0f, 0.501f, 0.251f, 0.158f, 0.0794f};
} // namespace detail

// 5-band biquad bandpass formant filter bank for vowel shaping.
class FormantFilter {
public:
    static constexpr int BANDS   = 5;
    static constexpr int VOWELS  = 7;

    void Init(float sample_rate = SAMPLE_RATE) {
        sample_rate_ = sample_rate;
        for (auto& b : bands_) b = {};
        dirty_ = true;
        SetVowel(0);
        ComputeCoeffs();
    }

    void Reset() {
        for (auto& b : bands_) { b.w1 = 0.0f; b.w2 = 0.0f; }
    }

    void SetVowel(int index) {
        if (index < 0 || index >= VOWELS) index = 0;
        const float next = static_cast<float>(index);
        if (next != vowel_position_) {
            vowel_position_ = next;
            dirty_ = true;
        }
    }

    // Continuous position for an automated vowel morph. Integer positions
    // retain the original formant presets used by other effects.
    void SetVowelPosition(float position) {
        if (!std::isfinite(position)) return;
        const float next = std::clamp(position, 0.0f, float(VOWELS - 1));
        if (next != vowel_position_) {
            vowel_position_ = next;
            dirty_ = true;
        }
    }

    // Q: Mild=2, Medium=5, High=10
    void SetResonance(float Q) {
        if (Q != Q_) {
            Q_ = Q;
            dirty_ = true;
        }
    }

    // Opt-in: weight the bands by a sung vowel's formant levels and skip the
    // 1/BANDS normalisation, leaving the overall level to the caller. Off by
    // default, so Chorale Reverb keeps the response its output trim was
    // fitted to.
    void SetNaturalLevels(bool natural) {
        if (natural != natural_) {
            natural_ = natural;
            dirty_ = true;
        }
    }

    void Prepare() {
        if (!dirty_) return;
        ComputeCoeffs();
        dirty_ = false;
    }

    float Process(float input) {
        float out = 0.0f;
        for (int i = 0; i < BANDS; ++i) {
            auto& b = bands_[i];
            // True Direct Form II Transposed (b1 = 0, b2 = -b0): numerically
            // stable at high Q (Q=10) and click-free during vowel morphing.
            const float y = b.b0 * input + b.w1;
            b.w1 = -b.a1 * y + b.w2;
            b.w2 = -b.b0 * input - b.a2 * y;
            out += y;
        }
        return natural_ ? out : out * (1.0f / BANDS);
    }

private:
    struct Biquad {
        float b0 = 0.0f;
        float a1 = 0.0f;
        float a2 = 0.0f;
        float w1 = 0.0f;
        float w2 = 0.0f;
    };

    void ComputeCoeffs() {
        const int lower = static_cast<int>(vowel_position_);
        const int upper = std::min(lower + 1, VOWELS - 1);
        const float blend = vowel_position_ - float(lower);
        for (int i = 0; i < BANDS; ++i) {
            const float f0    = detail::kFormants[lower][i]
                              + blend * (detail::kFormants[upper][i] - detail::kFormants[lower][i]);
            const float w0    = 2.0f * 3.14159265f * f0 / sample_rate_;
            const float sw0   = std::sin(w0);
            const float cw0   = std::cos(w0);
            const float alpha = sw0 / (2.0f * Q_);
            const float a0    = 1.0f + alpha;
            bands_[i].b0 = alpha / a0 * (natural_ ? detail::kNaturalLevels[i] : 1.0f);
            bands_[i].a1 = -2.0f * cw0 / a0;
            bands_[i].a2 = (1.0f - alpha) / a0;
        }
    }

    Biquad bands_[BANDS]{};
    float  sample_rate_ = SAMPLE_RATE;
    float  vowel_position_ = 0.0f;
    float  Q_           = 5.0f;
    bool   natural_     = false;
    bool   dirty_       = true;
};

} // namespace pedal

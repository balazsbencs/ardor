#include "magneto_reverb.h"
#include "../config/constants.h"

#include <algorithm>
#include <cmath>

using namespace pedal::reverb_fx;

namespace pedal {

void MagnetoReverb::Init() {
    delay_l_.Init(buf_main_l_, kMainDelaySize);
    delay_r_.Init(buf_main_r_, kMainDelaySize);
    delay_l_.SetDelay(240.0f);
    delay_r_.SetDelay(240.0f);

    float* diff_bufs_l[Diffuser::STAGES] = {
        buf_diff_l0_, buf_diff_l1_, buf_diff_l2_, buf_diff_l3_
    };
    float* diff_bufs_r[Diffuser::STAGES] = {
        buf_diff_r0_, buf_diff_r1_, buf_diff_r2_, buf_diff_r3_
    };
    const size_t diff_sizes_l[Diffuser::STAGES] = {
        sizeof(buf_diff_l0_) / sizeof(float), sizeof(buf_diff_l1_) / sizeof(float),
        sizeof(buf_diff_l2_) / sizeof(float), sizeof(buf_diff_l3_) / sizeof(float) };
    const size_t diff_sizes_r[Diffuser::STAGES] = {
        sizeof(buf_diff_r0_) / sizeof(float), sizeof(buf_diff_r1_) / sizeof(float),
        sizeof(buf_diff_r2_) / sizeof(float), sizeof(buf_diff_r3_) / sizeof(float) };
    diffuser_l_.Init(diff_bufs_l, diff_sizes_l, diffuser_delays::MAGNETO_L);
    diffuser_r_.Init(diff_bufs_r, diff_sizes_r, diffuser_delays::MAGNETO_R);
    diffuser_l_.SetDiffusion(0.6f);
    diffuser_r_.SetDiffusion(0.6f);

    // Slow drift on the long allpass stages breaks up the fixed
    // ringing a static cascade produces. Well below chorus depth.
    diffuser_l_.SetModulationRate(0.1900f, REVERB_SAMPLE_RATE);
    diffuser_l_.SetModulation(2.5f);
    diffuser_r_.SetModulationRate(0.2223f, REVERB_SAMPLE_RATE);
    diffuser_r_.SetModulation(2.5f);

    tone_[0].Init(REVERB_SAMPLE_RATE, ToneGain::Loudness);
    tone_[1].Init(REVERB_SAMPLE_RATE, ToneGain::Loudness);
    dc_fb_l_.Init(REVERB_SAMPLE_RATE, DcBlocker::FEEDBACK_LOOP_CUTOFF_HZ);
    dc_fb_r_.Init(REVERB_SAMPLE_RATE, DcBlocker::FEEDBACK_LOOP_CUTOFF_HZ);

    n_heads_ = 4;
    prev_n_heads_ = 4;
    heads_seeded_ = false;
    golden_spacing_ = false;
    for (int i = 0; i < 6; ++i) {
        head_delays_l_[i] = 240.0f;
        head_delays_r_[i] = 240.0f;
        head_target_l_[i] = 240.0f;
        head_target_r_[i] = 240.0f;
        head_gain_[i] = i < n_heads_ ? 1.0f : 0.0f;
    }
    fb_lp_l_ = 0.0f;
    fb_lp_r_ = 0.0f;
}

void MagnetoReverb::Reset() {
    delay_l_.Reset();
    delay_r_.Reset();
    diffuser_l_.Reset();
    diffuser_r_.Reset();
    tone_[0].Reset();
    tone_[1].Reset();
    dc_fb_l_.Init(REVERB_SAMPLE_RATE, DcBlocker::FEEDBACK_LOOP_CUTOFF_HZ);
    dc_fb_r_.Init(REVERB_SAMPLE_RATE, DcBlocker::FEEDBACK_LOOP_CUTOFF_HZ);
    fb_lp_l_ = 0.0f;
    fb_lp_r_ = 0.0f;
    // The line is empty again, so land on the targets rather than gliding
    // heads across a cleared buffer.
    heads_seeded_ = false;
}

void MagnetoReverb::Prepare(const ParamSet& params) {
    // Param1 is physical (1…6), not a normalized control. Select the three
    // supported head layouts from that physical range.
    const float head_setting = std::clamp(params.param1, 1.0f, 6.0f);
    if (n_heads_ == 3) {
        if (head_setting > 3.6f) n_heads_ = 4;
    } else if (n_heads_ == 4) {
        if (head_setting < 3.4f) n_heads_ = 3;
        else if (head_setting > 5.1f) n_heads_ = 6;
    } else if (head_setting < 4.9f) {
        n_heads_ = 4;
    }

    // Period based on decay (200ms – 1.5s range)
    const float decay_clamped = params.decay < 0.2f ? 0.2f
                              : (params.decay > 1.5f ? 1.5f : params.decay);
    const float period = decay_clamped * REVERB_SAMPLE_RATE;

    if (golden_spacing_) {
        if (params.param2 < 0.45f) golden_spacing_ = false;
    } else if (params.param2 > 0.55f) {
        golden_spacing_ = true;
    }

    if (!golden_spacing_) {
        // Even spacing
        for (int i = 0; i < n_heads_; ++i) {
            head_target_l_[i] = period * (float)(i + 1) / (float)n_heads_;
        }
    } else {
        // Golden-ratio uneven spacing
        static constexpr float kPhi = 0.618033988f;
        float d = period * kPhi;
        for (int i = 0; i < n_heads_; ++i) {
            head_target_l_[i] = d < 1.0f ? 1.0f : d;
            d *= kPhi;
        }
    }

    static constexpr float kRightRatios[6] = {1.017f, 0.983f, 1.029f, 0.971f, 1.041f, 0.959f};
    const float max_head_delay = static_cast<float>(kMainDelaySize - 9U);
    for (int i = 0; i < n_heads_; ++i) {
        head_target_l_[i] = std::clamp(head_target_l_[i], 7.0f, max_head_delay);
        head_target_r_[i] = std::clamp(head_target_l_[i] * kRightRatios[i], 7.0f, max_head_delay);
    }

    // First control block lands on the targets directly; there is no previous
    // position to glide from and no audio in the line yet.
    if (!heads_seeded_) {
        heads_seeded_ = true;
        prev_n_heads_ = n_heads_;
        for (int i = 0; i < 6; ++i) {
            const int src = i < n_heads_ ? i : (n_heads_ - 1);
            head_delays_l_[i] = head_target_l_[src];
            head_delays_r_[i] = head_target_r_[src];
            head_gain_[i] = i < n_heads_ ? 1.0f : 0.0f;
        }
    } else if (n_heads_ > prev_n_heads_) {
        // Snap newly activated heads straight to their targets while their gain
        // fades in from zero, preventing a pitch swoop from stale positions.
        for (int i = prev_n_heads_; i < n_heads_; ++i) {
            if (head_gain_[i] < 1.0e-4f) {
                head_delays_l_[i] = head_target_l_[i];
                head_delays_r_[i] = head_target_r_[i];
            }
        }
        prev_n_heads_ = n_heads_;
    } else {
        prev_n_heads_ = n_heads_;
    }

    diffuser_l_.SetDiffusion(0.4f + params.mod * 0.4f);
    diffuser_r_.SetDiffusion(0.4f + params.mod * 0.4f);
    tone_[0].SetKnob(params.tone);
    tone_[1].SetKnob(params.tone);
}

StereoFrame MagnetoReverb::Process(float input, const ParamSet& params) {
    return Process(StereoFrame{input, input}, params);
}

StereoFrame MagnetoReverb::Process(StereoFrame input, const ParamSet& params) {
    // Read multi-tap outputs before writing (avoids feedback from current input)
    float l_even = 0.0f, l_odd = 0.0f;
    float r_even = 0.0f, r_odd = 0.0f;
    float fb_sum_l = 0.0f, fb_sum_r = 0.0f;

    // Glide each head toward its target instead of stepping to it per control
    // block, then read band-limited. These taps feed the recirculation path, so
    // linear interpolation compounded its passband droop on every repeat.
    const auto glide = [](float& position, float target) {
        float step = kHeadSlew * (target - position);
        if (step >  kHeadSlewMaxStep) step =  kHeadSlewMaxStep;
        if (step < -kHeadSlewMaxStep) step = -kHeadSlewMaxStep;
        position += step;
    };

    static constexpr float kHeadGainStep = 1.0f / (0.015f * REVERB_SAMPLE_RATE);
    float gain_sum = 0.0f;
    for (int i = 0; i < 6; ++i) {
        const float target_gain = i < n_heads_ ? 1.0f : 0.0f;
        head_gain_[i] += std::clamp(target_gain - head_gain_[i], -kHeadGainStep, kHeadGainStep);
        if (head_gain_[i] <= 0.0f) continue;
        if (i < n_heads_) {
            glide(head_delays_l_[i], head_target_l_[i]);
            glide(head_delays_r_[i], head_target_r_[i]);
        }
        const float g = head_gain_[i];
        const float tap_l = delay_l_.ReadAtHighQuality(head_delays_l_[i]) * g;
        const float tap_r = delay_r_.ReadAtHighQuality(head_delays_r_[i]) * g;
        fb_sum_l += tap_l;
        fb_sum_r += tap_r;
        gain_sum += g;
        if ((i & 1) == 0) { l_even += tap_l; r_even += tap_r; }
        else              { l_odd  += tap_l; r_odd  += tap_r; }
    }

    // Mirror the right-input head field to retain the source stereo image.
    float left  = l_even + r_odd;
    float right = l_odd + r_even;
    const float diffuse_l = diffuser_l_.Process(0.5f * (l_even + l_odd));
    const float diffuse_r = diffuser_r_.Process(0.5f * (r_even + r_odd));
    left  = left  * 0.50f + diffuse_l * 0.40f + diffuse_r * 0.10f;
    right = right * 0.50f + diffuse_r * 0.40f - diffuse_l * 0.10f;

    // Both stereo outputs sum the same total head weight (`l_even + r_odd` and
    // `l_odd + r_even`), so normalize L and R symmetrically by `gain_sum`.
    // Matches the prior 0.35 / 0.233 scaling at 4 and 6 heads while fixing the
    // +6 dB right-channel bias at 3 heads.
    const float active_heads = gain_sum > 0.5f ? gain_sum : static_cast<float>(n_heads_);
    const float out_scale = 1.4f / active_heads;
    left  *= out_scale;
    right *= out_scale;

    // Write input + feedback into delay with loop DC blocking and soft ceiling.
    const float fb = std::clamp(params.pre_delay, 0.0f, 0.95f);
    const float fb_in_l = fb_sum_l / active_heads;
    const float fb_in_r = fb_sum_r / active_heads;
    fb_lp_l_ += 0.4f * (fb_in_l - fb_lp_l_);
    fb_lp_r_ += 0.4f * (fb_in_r - fb_lp_r_);
    const float write_l = soft_limit_above(
        input.left + dc_fb_l_.Process(fb * (0.78f * fb_lp_l_ + 0.22f * fb_lp_r_)), 0.7f);
    const float write_r = soft_limit_above(
        input.right + dc_fb_r_.Process(fb * (0.78f * fb_lp_r_ + 0.22f * fb_lp_l_)), 0.7f);
    delay_l_.Write(write_l);
    delay_r_.Write(write_r);

    return StereoFrame{tone_[0].Process(left), tone_[1].Process(right)};
}

} // namespace pedal

#include "spring_reverb.h"
#include "../config/constants.h"
#include <cmath>

using namespace pedal::reverb_fx;

namespace pedal {

// Base allpass delays (spring 0)
static constexpr size_t kApDelays0[6] = { 85, 115, 155, 215, 295, 395 };
// g values descending
static constexpr float  kApG[6]       = { 0.70f, 0.65f, 0.60f, 0.55f, 0.50f, 0.45f };
// Spring 1 allpass delays (×1.07, rounded)
static constexpr size_t kApDelays1[6] = { 91, 124, 166, 231, 316, 423 };
// Spring 2 allpass delays (×1.13, rounded)
static constexpr size_t kApDelays2[6] = { 96, 130, 175, 243, 334, 447 };

void SpringReverb::Init() {
    pre_delay_[0].Init(pre_l_, kPreDelaySize);
    pre_delay_[1].Init(pre_r_, kPreDelaySize);
    pre_delay_[0].SetDelay(2.0f);
    pre_delay_[1].SetDelay(2.0f);

    // Spring 0
    float* sp0_bufs[6] = { s0_ap0_, s0_ap1_, s0_ap2_, s0_ap3_, s0_ap4_, s0_ap5_ };
    const size_t sp0_sizes[6] = { 171, 231, 311, 431, 591, 795 };
    for (int s = 0; s < 6; ++s) {
        ap_[0][s].Init(sp0_bufs[s], sp0_sizes[s]);
        ap_[0][s].SetDelay(kApDelays0[s]);
    }
    comb_[0].Init(s0_comb_, 4001);
    comb_[0].SetDelay(2000);

    // Spring 1
    float* sp1_bufs[6] = { s1_ap0_, s1_ap1_, s1_ap2_, s1_ap3_, s1_ap4_, s1_ap5_ };
    const size_t sp1_sizes[6] = { 183, 248, 333, 462, 633, 850 };
    for (int s = 0; s < 6; ++s) {
        ap_[1][s].Init(sp1_bufs[s], sp1_sizes[s]);
        ap_[1][s].SetDelay(kApDelays1[s]);
    }
    comb_[1].Init(s1_comb_, 4281);
    comb_[1].SetDelay(2140);

    // Spring 2
    float* sp2_bufs[6] = { s2_ap0_, s2_ap1_, s2_ap2_, s2_ap3_, s2_ap4_, s2_ap5_ };
    const size_t sp2_sizes[6] = { 193, 261, 351, 487, 668, 898 };
    for (int s = 0; s < 6; ++s) {
        ap_[2][s].Init(sp2_bufs[s], sp2_sizes[s]);
        ap_[2][s].SetDelay(kApDelays2[s]);
    }
    comb_[2].Init(s2_comb_, 4521);
    comb_[2].SetDelay(2260);

    sat_.Init();
    for (int sp = 0; sp < 3; ++sp) { sat_up_[sp].Reset(); sat_down_[sp].Reset(); }
    tone_[0].Init(REVERB_SAMPLE_RATE, ToneGain::Loudness);
    tone_[1].Init(REVERB_SAMPLE_RATE, ToneGain::Loudness);
    hold_ = false;
    active_springs_ = 1;
    spring_gain_[0] = 1.0f;
    spring_gain_[1] = spring_gain_[2] = 0.0f;
    for (auto& state : pickup_state_) state = 0.0f;
    for (auto& previous : input_previous_) previous = 0.0f;
    for (auto& fb : comb_fb_) fb = 0.8f;
    for (auto& makeup : comb_makeup_) makeup = 0.6f;

    spring_lfo_[0].Init(0.60f, LfoWave::SmoothRandom, REVERB_SAMPLE_RATE);
    spring_lfo_[1].Init(0.74f, LfoWave::SmoothRandom, REVERB_SAMPLE_RATE);
    spring_lfo_[2].Init(0.88f, LfoWave::SmoothRandom, REVERB_SAMPLE_RATE);
    spring_lfo_[0].SetJitter(0.3f);
    spring_lfo_[1].SetJitter(0.3f);
    spring_lfo_[2].SetJitter(0.3f);
}

void SpringReverb::Reset() {
    pre_delay_[0].Reset();
    pre_delay_[1].Reset();
    for (int sp = 0; sp < 3; ++sp) {
        for (int s = 0; s < 6; ++s) ap_[sp][s].Reset();
        comb_[sp].Reset();
    }
    // DelayLineSdram::Reset() resets delay_ to 2; re-apply configured delays.
    for (int s = 0; s < 6; ++s) {
        ap_[0][s].SetDelay(kApDelays0[s]);
        ap_[1][s].SetDelay(kApDelays1[s]);
        ap_[2][s].SetDelay(kApDelays2[s]);
    }
    comb_[0].SetDelay(2000);
    comb_[1].SetDelay(2140);
    comb_[2].SetDelay(2260);
    tone_[0].Init(REVERB_SAMPLE_RATE, ToneGain::Loudness);
    tone_[1].Init(REVERB_SAMPLE_RATE, ToneGain::Loudness);
    hold_ = false;
    active_springs_ = 1;
    spring_gain_[0] = 1.0f;
    spring_gain_[1] = spring_gain_[2] = 0.0f;
    for (auto& state : pickup_state_) state = 0.0f;
    for (auto& previous : input_previous_) previous = 0.0f;
    spring_lfo_[0].Reset();
    spring_lfo_[1].Reset();
    spring_lfo_[2].Reset();
    for (int sp = 0; sp < 3; ++sp) { sat_up_[sp].Reset(); sat_down_[sp].Reset(); }
}

void SpringReverb::Prepare(const ParamSet& params) {
    const float delay_samples = params.pre_delay * REVERB_SAMPLE_RATE;
    const float rounded = (delay_samples < 2.0f ? 2.0f : delay_samples) + 0.5f;
    pre_delay_[0].SetDelay(static_cast<float>(static_cast<size_t>(rounded)));
    pre_delay_[1].SetDelay(static_cast<float>(static_cast<size_t>(rounded)));

    // Comb feedback from decay: g = exp(-6.9078 * comb_delay_s / decay_s)
    // Comb delays execute in the 24 kHz reverb stage.
    // The allpass cascade is inside the loop, so its delay contributes to the
    // round-trip time used to derive feedback gain.
    static constexpr float kLoopDelayS[3] = {
        (2000.0f + 85.0f + 115.0f + 155.0f + 215.0f + 295.0f + 395.0f) / REVERB_SAMPLE_RATE,
        (2140.0f + 91.0f + 124.0f + 166.0f + 231.0f + 316.0f + 423.0f) / REVERB_SAMPLE_RATE,
        (2260.0f + 96.0f + 130.0f + 175.0f + 243.0f + 334.0f + 447.0f) / REVERB_SAMPLE_RATE,
    };
    // The dispersive allpass/pickup path loses energy in addition to the comb
    // loop. Compensate so broadband decay follows the displayed spring time.
    const float decay = params.decay < 0.01f ? 0.01f : params.decay * 2.0f;
    for (int sp = 0; sp < 3; ++sp) {
        const float nominal_fb = std::exp(-6.9078f * kLoopDelayS[sp] / decay);
        comb_fb_[sp] = hold_ ? 1.0f : nominal_fb;
        float makeup = sqrtf(1.0f - nominal_fb * nominal_fb);
        if (makeup < 0.12f) makeup = 0.12f;
        comb_makeup_[sp] = makeup;
    }

    const float damp = 0.15f + params.tone * 0.3f;
    for (int sp = 0; sp < 3; ++sp) {
        comb_[sp].SetFeedback(comb_fb_[sp]);
        comb_[sp].SetDamping(damp);
    }

    // Saturation drive from param1 (Dwell)
    // 0→1.0, 0.25→2.0, 0.5→4.0, 0.75→8.0 → desired_drive = 2^(3*param1)
    // Divide out small-signal drive so Dwell adds spring saturation and drip
    // rather than an +18 dB level jump, and blend cleanly from Dwell=0.
    const float desired_drive = std::exp(params.param1 * 3.0f * 0.693147f); // 2^(3*p1)
    sat_.SetDrive(sqrtf((desired_drive - 1.0f) * (1.0f / 15.0f)));
    sat_inv_drive_ = 1.0f / desired_drive;
    sat_blend_ = params.param1 * 10.0f > 1.0f ? 1.0f : (params.param1 < 0.0f ? 0.0f : params.param1 * 10.0f);
    // Dwell also controls the short high-frequency launch transient that
    // produces a spring tank's characteristic splash/drip.
    drip_amount_ = 0.12f + params.param1 * 0.38f;
    pickup_coefficient_ = 0.18f + params.tone * 0.52f;

    tone_[0].SetKnob(params.tone);
    tone_[1].SetKnob(params.tone);

    mod_depth_ = params.mod * 4.0f;  // 0 = no modulation, 1 = ±4 samples wobble

    // Keep a small dead band around the spring-count boundaries so automated
    // controls cannot repeatedly add/remove an entire resonator path.
    if (active_springs_ == 1) {
        if (params.param2 > 1.60f) active_springs_ = 2;
    } else if (active_springs_ == 2) {
        if (params.param2 < 1.40f) active_springs_ = 1;
        else if (params.param2 > 2.60f) active_springs_ = 3;
    } else {
        if (params.param2 < 2.40f) active_springs_ = 2;
    }
}

StereoFrame SpringReverb::Process(float input, const ParamSet& params) {
    return Process(StereoFrame{input, input}, params);
}

StereoFrame SpringReverb::Process(StereoFrame input, const ParamSet& params) {
    pre_delay_[0].Write(input.left);
    pre_delay_[1].Write(input.right);
    const StereoFrame delayed{pre_delay_[0].Read(), pre_delay_[1].Read()};

    float out_l = 0.0f;
    float out_r = 0.0f;
    float gain_sum = 0.0f;

    // Every resonator keeps running even while inaudible, so adding a spring
    // never reveals a frozen or stale tail. Gains slew over roughly 20 ms.
    for (int sp = 0; sp < 3; ++sp) {
        const float target_gain = sp < active_springs_ ? 1.0f : 0.0f;
        spring_gain_[sp] += 0.002f * (target_gain - spring_gain_[sp]);
        gain_sum += spring_gain_[sp];

        // Allpass dispersion chain
        // Per-spring delay table pointer for modulated last stage
        const size_t* ap_delays = (sp == 0) ? kApDelays0 : (sp == 1) ? kApDelays1 : kApDelays2;

        // The lone spring hears both channels equally. As the second spring
        // fades in, steer the first toward left and the second toward right.
        const float first_left = 0.5f + 0.35f * spring_gain_[1];
        float source = sp == 0 ? first_left * delayed.left + (1.0f - first_left) * delayed.right
                     : sp == 1 ? 0.15f * delayed.left + 0.85f * delayed.right
                                     : 0.5f * (delayed.left + delayed.right);
        const float launch_transient = source - input_previous_[sp];
        input_previous_[sp] = source;
        source += launch_transient * drip_amount_;
        // 2x oversampled saturation with unity small-signal gain. At Dwell=0
        // stay cleanly bypassed; above Dwell=0 blend in compensated saturation
        // so harmonics and compression grow without boosting quiet notes by 18 dB.
        float s = source;
        if (sat_blend_ > 0.0f) {
            const auto up = sat_up_[sp].Process(source);
            float folded = 0.0f;
            sat_down_[sp].Push(sat_.Process(up[0]) * sat_inv_drive_, folded);
            if (sat_down_[sp].Push(sat_.Process(up[1]) * sat_inv_drive_, folded)) {
                s = source + sat_blend_ * (folded - source);
            }
        }
        // Put the dispersive allpasses inside the recirculating path. Passing
        // only the launch transient through them produces a comb with a spring-
        // like attack but no increasing dispersion on later round trips.
        const float resonator = comb_[sp].Read();
        float feedback_path = s + comb_[sp].Feedback(resonator);
        for (int st = 0; st < 5; ++st) {
            feedback_path = ap_[sp][st].Process(feedback_path, kApG[st]);
        }
        // Last stage is modulated for organic pitch wobble; skip the 16-tap
        // band-limited reader when modulation depth is zero.
        const float lfo_val = spring_lfo_[sp].Process();
        if (mod_depth_ > 0.0f) {
            const float mod_delay = static_cast<float>(ap_delays[5]) + lfo_val * mod_depth_;
            feedback_path = ap_[sp][5].ProcessMod(feedback_path, kApG[5], mod_delay);
        } else {
            feedback_path = ap_[sp][5].Process(feedback_path, kApG[5]);
        }
        comb_[sp].WriteRaw(feedback_path);
        const float pickup = resonator * comb_makeup_[sp];
        pickup_state_[sp] += pickup_coefficient_ * (pickup - pickup_state_[sp]);
        // Blend direct wire vibration with a lossier pickup response. The
        // slightly different paths reduce static comb coloration.
        const float c = 0.65f * pickup + 0.35f * pickup_state_[sp];
        // The first spring is centred while it is alone, then opens left as a
        // complementary second resonator fades in. This avoids the old hard
        // left bias without collapsing multi-spring presets to mono.
        const float gain = spring_gain_[sp];
        if (sp == 0)      { out_l += c * gain; out_r += c * gain * (1.0f - 0.82f * spring_gain_[1]); }
        else if (sp == 1) { out_l += c * gain * 0.12f; out_r += c * gain; }
        else              { out_l += c * gain * 0.65f; out_r -= c * gain * 0.65f; }
    }

    const float scale = gain_sum > 0.0001f ? 1.0f / gain_sum : 1.0f;
    return StereoFrame{
        tone_[0].Process(out_l * scale),
        tone_[1].Process(out_r * scale)
    };
}

void SpringReverb::SetHold(bool h) {
    hold_ = h;
    if (h) {
        for (auto& c : comb_) c.SetFeedback(1.0f);
    } else {
        for (int sp = 0; sp < 3; ++sp) comb_[sp].SetFeedback(comb_fb_[sp]);
    }
}

} // namespace pedal

// Dattorro (1997) plate reverb.
// Reference: Jon Dattorro, "Effect Design Part 1: Reverberator and Other Filters",
// JAES Vol. 45 No. 9, September 1997.
// All delay lengths are from the original 29761 Hz design, scaled ×1.61289
// for native 48000 Hz execution.

#include "plate_reverb.h"
#include "../config/constants.h"
#include <cmath>
#include <algorithm>

using namespace pedal::reverb_fx;

namespace pedal {

// ---------------------------------------------------------------------------
// Native 48 kHz delay and output-tap constants.
// ---------------------------------------------------------------------------
namespace {

// Input diffuser delays
constexpr size_t kIdif0 = 230;
constexpr size_t kIdif1 = 174;
constexpr size_t kIdif2 = 612;
constexpr size_t kIdif3 = 448;

// AP5/AP6 modulated allpass centre delays; LFO depth set per-block from param1
constexpr float kAp5Centre  = 1084.0f;
constexpr float kAp6Centre  = 1465.0f;

// Tank A delays
constexpr size_t kD5Delay = 7181;
constexpr size_t kAp7     = 2904;
constexpr size_t kD6Delay = 6000;

// Tank B delays
constexpr size_t kD7Delay = 6800;
constexpr size_t kAp8     = 4284;
constexpr size_t kD8Delay = 5099;

// Output tap read positions — read BEFORE the corresponding Write() this sample.
// Includes interior taps inside AP7/AP8 (Dattorro Fig. 13, scaled to 48 kHz)
// rather than the immediate allpass outputs, avoiding undelayed feedforward.
constexpr size_t kD5TapL0  = 429;
constexpr size_t kD5TapL1  = 4797;
constexpr size_t kAp7TapL  = 302;
constexpr size_t kD6TapL   = 3086;
constexpr size_t kD7TapL0  = 3210;
constexpr size_t kD7TapL1  = 302;
constexpr size_t kAp8TapL  = 1933;

constexpr size_t kD7TapR0  = 569;
constexpr size_t kD7TapR1  = 5852;
constexpr size_t kAp8TapR  = 540;
constexpr size_t kD8TapR   = 1981;
constexpr size_t kD5TapR0  = 4311;
constexpr size_t kD5TapR1  = 3210;
constexpr size_t kAp7TapR  = 1749;

// Output normalisation: sum of 7 taps per channel, empirically tuned to ~0dB
constexpr float kOutGain = 0.35f;

// RT60 -> decay: use the actual reverb processing rate.
constexpr float kAvgTankSec = static_cast<float>(kD5Delay + kD6Delay + kD7Delay + kD8Delay) / (4.0f * SAMPLE_RATE);

} // namespace

// ---------------------------------------------------------------------------
void PlateReverb::Init() {
    pre_delay_l_.Init(buf_pre_l_, 24003);
    pre_delay_r_.Init(buf_pre_r_, 24003);

    idif_[0].Init(buf_idif0_, 231);  idif_[0].SetDelay(kIdif0);
    idif_[1].Init(buf_idif1_, 175);  idif_[1].SetDelay(kIdif1);
    idif_[2].Init(buf_idif2_, 613);  idif_[2].SetDelay(kIdif2);
    idif_[3].Init(buf_idif3_, 449);  idif_[3].SetDelay(kIdif3);

    sdif_[0].Init(buf_sdif0_, 149);  sdif_[0].SetDelay(131);
    sdif_[1].Init(buf_sdif1_, 269);  sdif_[1].SetDelay(251);

    ap5_.Init(buf_ap5_, 1130);
    d5_ .Init(buf_d5_,  7184);
    ap7_.Init(buf_ap7_, 2905);  ap7_.SetDelay(kAp7);
    d6_ .Init(buf_d6_,  6003);

    ap6_.Init(buf_ap6_, 1510);
    d7_ .Init(buf_d7_,  6803);
    ap8_.Init(buf_ap8_, 4285);  ap8_.SetDelay(kAp8);
    d8_ .Init(buf_d8_,  5102);

    // Quadrature LFOs: A at 0°, B at 90°
    lfo_a_.Init(1.0f, LfoWave::Sine, SAMPLE_RATE);
    lfo_b_.Init(1.0f, LfoWave::Sine, SAMPLE_RATE);
    lfo_b_.SetPhaseOffset(1.5707963f);  // π/2
    lfo_b_.Reset();
    tone_[0].Init(SAMPLE_RATE, ToneGain::Loudness);
    tone_[1].Init(SAMPLE_RATE, ToneGain::Loudness);

    lp_a_ = lp_b_ = 0.0f;
    dc_a_.Init(SAMPLE_RATE, DcBlocker::FEEDBACK_LOOP_CUTOFF_HZ);
    dc_b_.Init(SAMPLE_RATE, DcBlocker::FEEDBACK_LOOP_CUTOFF_HZ);
    last_ap7_ = last_ap8_ = 0.0f;
    bw_mid_ = bw_side_ = 0.0f;
    decay_ = 0.5f;
    hold_  = false;
}

void PlateReverb::Reset() {
    pre_delay_l_.Reset();
    pre_delay_r_.Reset();
    for (auto& a : idif_) a.Reset();
    for (auto& a : sdif_) a.Reset();
    bw_mid_ = bw_side_ = 0.0f;
    ap5_.Reset();  d5_.Reset();  ap7_.Reset();  d6_.Reset();
    ap6_.Reset();  d7_.Reset();  ap8_.Reset();  d8_.Reset();
    lfo_a_.Reset();
    lfo_b_.Reset();
    tone_[0].Reset();
    tone_[1].Reset();
    lp_a_ = lp_b_ = 0.0f;
    dc_a_.Init(SAMPLE_RATE, DcBlocker::FEEDBACK_LOOP_CUTOFF_HZ);
    dc_b_.Init(SAMPLE_RATE, DcBlocker::FEEDBACK_LOOP_CUTOFF_HZ);
    last_ap7_ = last_ap8_ = 0.0f;
    hold_ = false;
}

void PlateReverb::Prepare(const ParamSet& params) {
    const float pre_delay_samples = std::min(params.pre_delay * SAMPLE_RATE, 23999.0f) + 1.0f;
    const float rounded = static_cast<float>(static_cast<size_t>(pre_delay_samples + 0.5f));
    pre_delay_l_.SetDelay(rounded);
    pre_delay_r_.SetDelay(rounded);

    // RT60 → feedback coefficient
    const float calibrated_decay = params.decay * 0.90f;
    decay_ = hold_ ? 1.0f
                   : std::min(0.97f, std::exp(-6.9078f * kAvgTankSec / calibrated_decay));

    // One-pole LP coefficient: tone=0 → dark (0.90), tone=1 → bright (0.05)
    lp_coef_ = std::sqrt(0.90f - params.tone * 0.85f);
    tone_[0].SetKnob(params.tone);
    tone_[1].SetKnob(params.tone);

    // Input bandwidth tracks Tone: 6 kHz dark, about 20 kHz bright. Kept
    // deliberately open — the reference design's default bandwidth is near
    // transparent, and closing this down costs broadband level rather than just
    // softening the attack. Its job is to keep full-band content off the input
    // diffusers, not to be a tone control; lp_coef_ shapes the tail.
    const float bw_hz = 6000.0f * std::exp2(params.tone * 1.74f);
    bandwidth_ = 1.0f - std::exp(-6.2831853f * bw_hz / SAMPLE_RATE);
    if (bandwidth_ > 1.0f) bandwidth_ = 1.0f;
    if (bandwidth_ < 0.02f) bandwidth_ = 0.02f;

    // LFO rate from mod param: 0.3..2.0 Hz
    const float mod_rate = 0.3f + params.mod * 1.7f;
    // Preserve the original 0.17..0.83 ms excursion at the native rate.
    mod_depth_ = 8.0f + params.param1 * 32.0f;
    lfo_a_.SetRate(mod_rate);
    lfo_b_.SetRate(mod_rate);

    // Param2: 0 = smooth (lower g, more transparent), 1 = raw (higher g, more direct)
    in_g_hi_ = 0.65f + params.param2 * 0.15f;  // 0.65 – 0.80
    in_g_lo_ = 0.50f + params.param2 * 0.15f;  // 0.50 – 0.65
}

StereoFrame PlateReverb::Process(float input, const ParamSet& params) {
    return Process(StereoFrame{input, input}, params);
}

StereoFrame PlateReverb::Process(StereoFrame input, const ParamSet& params) {
    // --- Pre-delay ---
    const float pre_l = pre_delay_l_.Read();
    const float pre_r = pre_delay_r_.Read();
    pre_delay_l_.Write(input.left);
    pre_delay_r_.Write(input.right);

    float mid = 0.5f * (pre_l + pre_r);
    float side = 0.5f * (pre_l - pre_r);

    // --- Input bandwidth (Dattorro figure 13) ---
    // The reference design low-passes the input before the diffusers, setting
    // how much high frequency enters the tank at all. Without it the tank runs
    // full-band and the early diffusion reads harder than a plate should; the
    // in-tank damping filters only shape the tail, not this.
    bw_mid_  += bandwidth_ * (mid  - bw_mid_);
    bw_side_ += bandwidth_ * (side - bw_side_);
    mid  = bw_mid_;
    side = bw_side_;

    // --- Input diffusion (4 series Schroeder allpasses) ---
    float s = mid;
    s = idif_[0].Process(s, in_g_hi_);
    s = idif_[1].Process(s, in_g_hi_);
    s = idif_[2].Process(s, in_g_lo_);
    s = idif_[3].Process(s, in_g_lo_);

    // Side energy gets its own short diffusion rather than entering the tanks
    // raw. Injecting it undiffused let any stereo content arrive as a bare
    // transient while the mid had been through four allpasses.
    side = sdif_[0].Process(side, in_g_lo_);
    side = sdif_[1].Process(side, in_g_lo_);

    // --- Read all output & feedback taps BEFORE any tank writes this sample ---
    // Feedback cross-coupling (exact integer delays — avoid Hermite cubic overhead)
    const float d6_fb = d6_.ReadInt(kD6Delay);
    const float d8_fb = d8_.ReadInt(kD8Delay);

    // Output taps — left channel
    const float d5_l0  = d5_.ReadInt(kD5TapL0);
    const float d5_l1  = d5_.ReadInt(kD5TapL1);
    const float ap7_l  = ap7_.ReadInt(kAp7TapL);
    const float d6_l   = d6_.ReadInt(kD6TapL);
    const float d7_l0  = d7_.ReadInt(kD7TapL0);
    const float d7_l1  = d7_.ReadInt(kD7TapL1);
    const float ap8_l  = ap8_.ReadInt(kAp8TapL);

    // Output taps — right channel
    const float d7_r0  = d7_.ReadInt(kD7TapR0);
    const float d7_r1  = d7_.ReadInt(kD7TapR1);
    const float ap8_r  = ap8_.ReadInt(kAp8TapR);
    const float d8_r   = d8_.ReadInt(kD8TapR);
    const float d5_r0  = d5_.ReadInt(kD5TapR0);
    const float d5_r1  = d5_.ReadInt(kD5TapR1);
    const float ap7_r  = ap7_.ReadInt(kAp7TapR);

    // --- Tank A: (s + decay*D8) → AP5(mod) → D5 → LP_A → DC_A → AP7 → D6 ---
    {
        const float lfo_a   = lfo_a_.Process();
        const float ap5_d   = kAp5Centre + mod_depth_ * lfo_a;
        const float ta_in   = (hold_ ? 0.0f : s + side) + decay_ * d8_fb;
        const float y_ap5   = ap5_.ProcessMod(ta_in, 0.70f, ap5_d);
        d5_.Write(y_ap5);

        // Read main D5 output (written this sample → already at ReadInt(1); full delay reads past it)
        const float d5_out  = d5_.ReadInt(kD5Delay);
        const float d5_dc   = dc_a_.Process(d5_out);
        lp_a_ = hold_ ? d5_dc : ((1.0f - lp_coef_) * d5_dc + lp_coef_ * lp_a_);

        last_ap7_ = ap7_.Process(decay_ * lp_a_, 0.50f);
        d6_.Write(last_ap7_);
    }

    // --- Tank B: (s + decay*D6) → AP6(mod) → D7 → LP_B → DC_B → AP8 → D8 ---
    {
        const float lfo_b   = lfo_b_.Process();
        const float ap6_d   = kAp6Centre + mod_depth_ * lfo_b;
        const float tb_in   = (hold_ ? 0.0f : s - side) + decay_ * d6_fb;
        const float y_ap6   = ap6_.ProcessMod(tb_in, 0.70f, ap6_d);
        d7_.Write(y_ap6);

        const float d7_out  = d7_.ReadInt(kD7Delay);
        const float d7_dc   = dc_b_.Process(d7_out);
        lp_b_ = hold_ ? d7_dc : ((1.0f - lp_coef_) * d7_dc + lp_coef_ * lp_b_);

        last_ap8_ = ap8_.Process(decay_ * lp_b_, 0.50f);
        d8_.Write(last_ap8_);
    }

    // --- Output tap mix (Dattorro Figure 13) ---
    const float wet_l = kOutGain * (  d5_l0 + d5_l1 - ap7_l
                                     - d6_l  + d7_l0 - d7_l1 - ap8_l);
    const float wet_r = kOutGain * (  d7_r0 + d7_r1 - ap8_r
                                     - d8_r  + d5_r0 - d5_r1 - ap7_r);

    return StereoFrame{ tone_[0].Process(wet_l), tone_[1].Process(wet_r) };
}

void PlateReverb::SetHold(bool h) {
    hold_  = h;
    decay_ = h ? 1.0f : decay_;
}

} // namespace pedal

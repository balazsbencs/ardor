#include "shimmer_reverb.h"
#include "../config/constants.h"

using namespace pedal::reverb_fx;

namespace pedal {

void ShimmerReverb::Init() {
    pre_delay_l_.Init(buf_pre_delay_l_, 24000);
    pre_delay_r_.Init(buf_pre_delay_r_, 24000);
    pre_delay_l_.SetDelay(1.0f);
    pre_delay_r_.SetDelay(1.0f);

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
    diffuser_l_.Init(diff_bufs_l, diff_sizes_l, diffuser_delays::SHIMMER_L);
    diffuser_r_.Init(diff_bufs_r, diff_sizes_r, diffuser_delays::SHIMMER_R);
    diffuser_l_.SetDiffusion(0.65f);
    diffuser_r_.SetDiffusion(0.65f);


    // Slow drift on the long allpass stages breaks up the fixed
    // ringing a static cascade produces. Well below chorus depth.
    diffuser_l_.SetModulationRate(0.1300f, REVERB_SAMPLE_RATE);
    diffuser_l_.SetModulation(2.5f);
    diffuser_r_.SetModulationRate(0.1521f, REVERB_SAMPLE_RATE);
    diffuser_r_.SetModulation(2.5f);

    Fdn::Config fdn_cfg{};
    fdn_cfg.n_lines     = 8;
    fdn_cfg.sample_rate = REVERB_SAMPLE_RATE;
    fdn_cfg.bufs[0]     = buf_fdn0_;
    fdn_cfg.bufs[1]     = buf_fdn1_;
    fdn_cfg.bufs[2]     = buf_fdn2_;
    fdn_cfg.bufs[3]     = buf_fdn3_;
    fdn_cfg.delays[0]   = 1365;
    fdn_cfg.delays[1]   = 1626;
    fdn_cfg.delays[2]   = 1932;
    fdn_cfg.delays[3]   = 2254;
    fdn_cfg.bufs[4]     = buf_fdn4_; fdn_cfg.delays[4] = 1481;
    fdn_cfg.bufs[5]     = buf_fdn5_; fdn_cfg.delays[5] = 1777;
    fdn_cfg.bufs[6]     = buf_fdn6_; fdn_cfg.delays[6] = 2099;
    fdn_cfg.bufs[7]     = buf_fdn7_; fdn_cfg.delays[7] = 2423;
    const size_t fdn_sizes[8] = {2730, 3252, 3864, 4508, 2962, 3554, 4198, 4846};
    for (int i = 0; i < 8; ++i) fdn_cfg.buffer_sizes[i] = fdn_sizes[i];
    fdn_.Init(fdn_cfg);
    fdn_.SetDecay(3.0f);
    fdn_.SetDamping(0.2f);

    // 1024-sample grain at 24 kHz matches the 42.7 ms grain duration used at
    // 48 kHz instead of doubling to 85.3 ms.
    pitch_shifter_[0].Init(buf_pitch0_, 8192, REVERB_SAMPLE_RATE, 1024);
    pitch_shifter_[1].Init(buf_pitch1_, 8192, REVERB_SAMPLE_RATE, 1024);
    pitch_shifter_[0].SetShift(12.0f);
    pitch_shifter_[1].SetShift(7.0f);

    tone_[0].Init(REVERB_SAMPLE_RATE, ToneGain::Loudness);
    tone_[1].Init(REVERB_SAMPLE_RATE, ToneGain::Loudness);
    hold_           = false;
    shimmer_idle_   = true;
    pitch_fb_l_     = 0.0f;
    pitch_fb_r_     = 0.0f;
}

void ShimmerReverb::Reset() {
    pre_delay_l_.Reset();
    pre_delay_r_.Reset();
    diffuser_l_.Reset();
    diffuser_r_.Reset();
    fdn_.Reset();
    pitch_shifter_[0].Reset();
    pitch_shifter_[1].Reset();
    tone_[0].Init(REVERB_SAMPLE_RATE, ToneGain::Loudness);
    tone_[1].Init(REVERB_SAMPLE_RATE, ToneGain::Loudness);
    hold_           = false;
    shimmer_idle_   = true;
    pitch_fb_l_     = 0.0f;
    pitch_fb_r_     = 0.0f;
}

void ShimmerReverb::Prepare(const ParamSet& params) {
    const float delay_samples = params.pre_delay * REVERB_SAMPLE_RATE;
    const float rounded = (delay_samples < 1.0f ? 1.0f : delay_samples) + 0.5f;
    pre_delay_l_.SetDelay(static_cast<float>(static_cast<size_t>(rounded)));
    pre_delay_r_.SetDelay(static_cast<float>(static_cast<size_t>(rounded)));
    fdn_.SetDecay(params.decay);
    fdn_.SetDampFromRt60Ratio(params.decay, 0.25f + params.tone * 0.75f);
    // The Mod control is the audible shimmer send. Keep the tank's subtle
    // decorrelation independent so raising shimmer does not also add chorus.
    fdn_.SetModulation(2.5f);
    // The pitched return is another loop; bound its injection by the tank's
    // remaining headroom. The audible pitched output still uses full Mod.
    shimmer_return_gain_ = std::min(0.5f * params.mod,
                                    0.7f * fdn_.FeedbackHeadroom() * params.mod);
    tone_[0].SetKnob(params.tone);
    tone_[1].SetKnob(params.tone);

    // Stagger Left and Right pitch shifts by +/-10 cents (0.10 semitones) for stereo width
    pitch_shifter_[0].SetShift(params.param1 - 0.10f);
    pitch_shifter_[1].SetShift(params.param2 + 0.10f);
    fdn_.PrepareBlock();
}

StereoFrame ShimmerReverb::Process(float input, const ParamSet& params) {
    return Process(StereoFrame{input, input}, params);
}

StereoFrame ShimmerReverb::Process(StereoFrame input, const ParamSet& params) {
    pre_delay_l_.Write(input.left);
    pre_delay_r_.Write(input.right);
    const StereoFrame diffused{
        diffuser_l_.Process(pre_delay_l_.Read()),
        diffuser_r_.Process(pre_delay_r_.Read())
    };

    // Combine dry diffused input with previous shimmer feedback in stereo
    const float shimmer_amount = hold_ ? 0.0f : params.mod;
    StereoFrame fdn_in;
    const float return_gain = hold_ ? 0.0f : shimmer_return_gain_;
    fdn_in.left  = diffused.left + return_gain * pitch_fb_l_;
    fdn_in.right = diffused.right + return_gain * pitch_fb_r_;

    const StereoFrame late = fdn_.Process(fdn_in);

    // Skip both pitch shifters (and their grain-restart correlation searches)
    // whenever shimmer is silent or held; reset on re-entry to avoid stale audio.
    if (shimmer_amount <= 0.0f && return_gain <= 0.0f) {
        shimmer_idle_ = true;
        pitch_fb_l_ = 0.0f;
        pitch_fb_r_ = 0.0f;
        return StereoFrame{
            tone_[0].Process(late.left),
            tone_[1].Process(late.right)
        };
    }
    if (shimmer_idle_) {
        shimmer_idle_ = false;
        pitch_shifter_[0].Reset();
        pitch_shifter_[1].Reset();
    }

    // Pitch-shift FDN output for the next sample's feedback.
    // Feed Left channel output to shifter 0, and Right channel output to shifter 1.
    pitch_fb_l_ = pitch_shifter_[0].Process(late.left);
    pitch_fb_r_ = pitch_shifter_[1].Process(late.right);

    // Blend pitch-shifted outputs directly into the left and right output channels
    const StereoFrame out{
        tone_[0].Process(late.left  + shimmer_amount * pitch_fb_l_ * 0.5f),
        tone_[1].Process(late.right + shimmer_amount * pitch_fb_r_ * 0.5f)
    };
    return out;
}

void ShimmerReverb::SetHold(bool h) {
    hold_ = h;
    fdn_.SetHold(h);
}

} // namespace pedal

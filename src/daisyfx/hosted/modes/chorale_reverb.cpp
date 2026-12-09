#include "chorale_reverb.h"
#include "../config/constants.h"

#include <algorithm>
#include <cmath>

using namespace pedal::reverb_fx;

namespace pedal {

void ChoraleReverb::Init() {
    pre_delay_l_.Init(buf_pre_delay_l_, 24000);
    pre_delay_r_.Init(buf_pre_delay_r_, 24000);
    pre_delay_l_.SetDelay(1.0f);
    pre_delay_r_.SetDelay(1.0f);

    formant_l_.Init(REVERB_SAMPLE_RATE);
    formant_r_.Init(REVERB_SAMPLE_RATE);
    formant_l_.SetNaturalLevels(true);
    formant_r_.SetNaturalLevels(true);
    formant_l_.SetVowel(0);
    formant_r_.SetVowel(0);
    formant_l_.SetResonance(5.0f);
    formant_r_.SetResonance(5.0f);

    Fdn::Config fdn_cfg{};
    fdn_cfg.n_lines     = 4;
    fdn_cfg.sample_rate = REVERB_SAMPLE_RATE;
    fdn_cfg.bufs[0]     = buf_fdn0_;
    fdn_cfg.bufs[1]     = buf_fdn1_;
    fdn_cfg.bufs[2]     = buf_fdn2_;
    fdn_cfg.bufs[3]     = buf_fdn3_;
    fdn_cfg.delays[0]   = 1367;
    fdn_cfg.delays[1]   = 1627;
    fdn_cfg.delays[2]   = 1933;
    fdn_cfg.delays[3]   = 2251;
    const size_t fdn_sizes[4] = {2732, 3252, 3878, 4494};
    for (int i = 0; i < 4; ++i) fdn_cfg.buffer_sizes[i] = fdn_sizes[i];
    for (int i = 4; i < Fdn::MAX_LINES; ++i) {
        fdn_cfg.bufs[i]   = nullptr;
        fdn_cfg.delays[i] = 0;
    }
    fdn_.Init(fdn_cfg);
    fdn_.SetDecay(3.0f);
    fdn_.SetDamping(0.25f);

    tone_[0].Init(REVERB_SAMPLE_RATE, ToneGain::Loudness);
    tone_[1].Init(REVERB_SAMPLE_RATE, ToneGain::Loudness);
    resonance_mode_ = 1;
}

void ChoraleReverb::Reset() {
    pre_delay_l_.Reset();
    pre_delay_r_.Reset();
    formant_l_.Reset();
    formant_r_.Reset();
    fdn_.Reset();
    tone_[0].Init(REVERB_SAMPLE_RATE, ToneGain::Loudness);
    tone_[1].Init(REVERB_SAMPLE_RATE, ToneGain::Loudness);
    resonance_mode_ = 1;
}

void ChoraleReverb::Prepare(const ParamSet& params) {
    const float delay_samples = params.pre_delay * REVERB_SAMPLE_RATE;
    const float rounded = (delay_samples < 1.0f ? 1.0f : delay_samples) + 0.5f;
    pre_delay_l_.SetDelay(static_cast<float>(static_cast<size_t>(rounded)));
    pre_delay_r_.SetDelay(static_cast<float>(static_cast<size_t>(rounded)));
    fdn_.SetDecay(params.decay);
    fdn_.SetDampFromRt60Ratio(params.decay, 0.25f + params.tone * 0.75f);
    fdn_.SetModulation(params.mod * 4.0f);
    tone_[0].SetKnob(params.tone);
    tone_[1].SetKnob(params.tone);

    // Morph the formant frequencies between the seven physical vowel presets
    // so automation does not switch all five filter coefficients at once.
    formant_l_.SetVowelPosition(params.param1);
    formant_r_.SetVowelPosition(params.param1);

    if (resonance_mode_ == 0) {
        if (params.param2 > 0.36f) resonance_mode_ = 1;
    } else if (resonance_mode_ == 1) {
        if (params.param2 < 0.30f) resonance_mode_ = 0;
        else if (params.param2 > 0.69f) resonance_mode_ = 2;
    } else if (params.param2 < 0.63f) {
        resonance_mode_ = 1;
    }
    const float Q = resonance_mode_ == 0 ? 2.0f : resonance_mode_ == 1 ? 5.0f : 10.0f;
    formant_l_.SetResonance(Q);
    formant_r_.SetResonance(Q);
    formant_l_.Prepare();
    formant_r_.Prepare();
    fdn_.PrepareBlock();
}

StereoFrame ChoraleReverb::Process(float input, const ParamSet& /*params*/) {
    return Process(StereoFrame{input, input}, ParamSet{});
}

StereoFrame ChoraleReverb::Process(StereoFrame input, const ParamSet& /*params*/) {
    pre_delay_l_.Write(input.left);
    pre_delay_r_.Write(input.right);
    const StereoFrame shaped{
        formant_l_.Process(pre_delay_l_.Read()),
        formant_r_.Process(pre_delay_r_.Read())
    };
    const StereoFrame late = fdn_.Process(shaped);

    const StereoFrame out{
        tone_[0].Process(late.left),
        tone_[1].Process(late.right)
    };
    return out;
}

} // namespace pedal

#pragma once
#include "reverb_mode.h"
#include "../dsp/clickless_delay_line.h"
#include "../dsp/early_reflections.h"
#include "../dsp/diffuser.h"
#include "../dsp/fdn.h"
#include "../dsp/tone_filter.h"

namespace pedal {

class RoomReverb : public ReverbMode {
public:
    void Init() override;
    void Reset() override;
    void Prepare(const reverb_fx::ParamSet& params) override;
    StereoFrame Process(float input, const reverb_fx::ParamSet& params) override;
    StereoFrame Process(StereoFrame input, const reverb_fx::ParamSet& params) override;
    const char* Name() const override { return "Room"; }
    void SetHold(bool h) override { fdn_.SetHold(h); }
    bool SupportsHold() const override { return true; }

private:
    float buf_pre_delay_l_[24000];
    float buf_pre_delay_r_[24000];
    float buf_er_l_[4096];
    float buf_er_r_[4096];
    float buf_diff_l0_[pedal::diffuser_delays::ROOM_L[0] + Diffuser::MOD_HEADROOM];
    float buf_diff_l1_[pedal::diffuser_delays::ROOM_L[1] + Diffuser::MOD_HEADROOM];
    float buf_diff_l2_[pedal::diffuser_delays::ROOM_L[2] + Diffuser::MOD_HEADROOM];
    float buf_diff_l3_[pedal::diffuser_delays::ROOM_L[3] + Diffuser::MOD_HEADROOM];
    float buf_diff_r0_[pedal::diffuser_delays::ROOM_R[0] + Diffuser::MOD_HEADROOM];
    float buf_diff_r1_[pedal::diffuser_delays::ROOM_R[1] + Diffuser::MOD_HEADROOM];
    float buf_diff_r2_[pedal::diffuser_delays::ROOM_R[2] + Diffuser::MOD_HEADROOM];
    float buf_diff_r3_[pedal::diffuser_delays::ROOM_R[3] + Diffuser::MOD_HEADROOM];
    float buf_fdn0_[1907];
    float buf_fdn4_[2219];
    float buf_fdn1_[2593];
    float buf_fdn5_[2979];
    float buf_fdn2_[3697];
    float buf_fdn6_[4127];
    float buf_fdn3_[4799];
    float buf_fdn7_[5463];
    ClicklessDelayLine pre_delay_l_;
    ClicklessDelayLine pre_delay_r_;
    EarlyReflections er_l_;
    EarlyReflections er_r_;
    Diffuser diffuser_l_;
    Diffuser diffuser_r_;
    Fdn fdn_;
    ToneFilter tone_[2];
    float early_mix_ = 0.4f;
    float last_size_scale_ = -1.0f;
};

} // namespace pedal

#pragma once
#include "delay_line_sdram.h"
#include "dc_blocker.h"
#include "../audio/stereo_frame.h"
#include <cstddef>

namespace pedal {

// Feedback Delay Network: 4-line or 8-line with Hadamard mixing.
// Buffers are caller-owned arrays.
class Fdn {
public:
    static constexpr int MAX_LINES = 8;
    static constexpr float MAX_MOD_DEPTH_SAMPLES = 8.0f;

    struct Config {
        // Must be 4 or 8; other values fall back to 4-line Hadamard mixing.
        int    n_lines;
        // bufs[i]: caller-owned float array with at least delays[i] elements,
        // or buffer_sizes[i] elements when geometry scaling is enabled.
        // Indices >= n_lines must be nullptr (unused lines are not touched).
        float* bufs[MAX_LINES];
        // Optional actual buffer capacities. Zero preserves the legacy
        // fixed-delay behavior where delays[i] is also the accessible size.
        size_t buffer_sizes[MAX_LINES];
        // delays[i]: delay length in samples; must be >= 1 for active lines.
        // delays[i] is the nominal acoustic delay when buffer_sizes[i] is set.
        // Otherwise it retains the legacy buffer-size interpretation.
        // Indices >= n_lines must be 0.
        size_t delays[MAX_LINES];
        float  sample_rate;
    };

    void Init(const Config& cfg);
    void Reset();

    // Sets per-line feedback gains for the target RT60 decay time.
    void SetDecay(float decay_s);

    // Scale the physical delay geometry around each configured nominal line.
    // Tap movement is ramped by PrepareBlock(), avoiding discontinuities.
    void SetSize(float scale);

    // One-pole LP coefficient in feedback path (1=bright/bypass, lower=more damping).
    void SetDamping(float damp);

    // Compute damping from RT60 targets. hf_ratio: HF RT60 = rt60_lf_s * hf_ratio.
    // 0.3 = very dark (HF decays 3× faster), 1.0 = uniform (all frequencies decay equally).
    void SetDampFromRt60Ratio(float rt60_lf_s, float hf_ratio);

    // Per-line LFO modulation depth in samples (0 = no modulation).
    void SetModulation(float depth_samples);

    // Remaining gain before the strongest feedback line reaches unity.
    float FeedbackHeadroom() const;

    // Advance LFO phases one block and ramp modulated tap positions across the
    // following block. Must be called once per block (e.g. at end of Prepare()).
    void PrepareBlock();

    // Hold: freeze feedback gains at 1.0 (infinite sustain).
    void SetHold(bool hold);

    StereoFrame Process(float input);
    StereoFrame Process(StereoFrame input);

private:
    void hadamard4(float v[4]) const;
    void hadamard8(float v[8]) const;
    void readModulatedDelays(float v[MAX_LINES]);

    DelayLineSdram lines_[MAX_LINES];
    DcBlocker      dc_[MAX_LINES];               // per-line DC blocker in feedback path
    float          delay_s_[MAX_LINES]{};        // per-line delay in seconds
    float          nominal_delay_samples_[MAX_LINES]{};
    float          configured_delay_samples_[MAX_LINES]{};
    float          max_delay_samples_[MAX_LINES]{};
    float          delay_samples_[MAX_LINES]{};  // per-line delay in samples (for modulated ReadAt)
    float          feedback_[MAX_LINES]{};       // nominal feedback gains
    float          lp_state_[MAX_LINES]{};       // one-pole LP state
    float          lfo_phase_[MAX_LINES]{};
    float          modulated_delay_[MAX_LINES]{};  // current, sample-rate tap positions
    float          modulated_delay_step_[MAX_LINES]{};
    float          damp_[MAX_LINES]{};            // per-line one-pole coefficients
    float          mod_depth_   = 0.0f;
    float          input_gain_  = 0.25f;
    float          last_decay_s_ = -1.0f;
    float          last_size_ = 1.0f;
    float          last_rt60_lf_s_ = -1.0f;
    float          last_hf_ratio_ = -1.0f;
    float          last_mod_depth_ = -1.0f;
    float          sample_rate_ = 48000.0f;
    int            n_lines_     = 4;
    bool           hold_        = false;
};

} // namespace pedal

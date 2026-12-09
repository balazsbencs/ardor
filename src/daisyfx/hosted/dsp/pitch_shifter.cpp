#include "pitch_shifter.h"
#include "fast_math.h"
#include <cmath>
#include <cstring>

namespace pedal {

void PitchShifter::Init(float* buf, size_t buf_size, float sample_rate,
                        size_t grain_size)
{
    sample_rate_ = (sample_rate > 0.0f && std::isfinite(sample_rate)) ? sample_rate : 48000.0f;
    grain_size_  = grain_size > 16 ? grain_size : 16;
    buf_      = buf;
    buf_size_ = buf_size > 0 ? buf_size : grain_size_ * 2;
    buf_mask_ = (buf_size_ & (buf_size_ - 1)) == 0 ? (buf_size_ - 1) : 0;
    if (grain_size_ > buf_size_ / 2) grain_size_ = buf_size_ / 2;
    if (buf_) std::memset(buf_, 0, buf_size_ * sizeof(float));
    write_pos_ = 0;
    for (int g = 0; g < GRAINS; ++g) {
        const float offset = static_cast<float>(g) / static_cast<float>(GRAINS);
        read_pos_[g]    = static_cast<float>(grain_size_) * offset;
        grain_phase_[g] = offset;
    }
    ratio_     = 1.0f;
    has_last_semitones_ = false;
    aa_[0].Reset();
    aa_[1].Reset();
    UpdateAntiAlias();
}

void PitchShifter::Reset() {
    if (buf_) std::memset(buf_, 0, buf_size_ * sizeof(float));
    write_pos_ = 0;
    for (int g = 0; g < GRAINS; ++g) {
        const float offset = static_cast<float>(g) / static_cast<float>(GRAINS);
        read_pos_[g]    = static_cast<float>(grain_size_) * offset;
        grain_phase_[g] = offset;
    }
    aa_[0].Reset();
    aa_[1].Reset();
}

float PitchShifter::clampRatio(float ratio) const {
    if (!std::isfinite(ratio) || ratio <= 0.0f) return 1.0f;
    // The reader must not lap the writer within one grain.
    const float maximum = static_cast<float>(buf_size_) / static_cast<float>(grain_size_);
    if (ratio > maximum) return maximum;
    if (ratio < 0.05f) return 0.05f;
    return ratio;
}

void PitchShifter::SetShift(float semitones) {
    if (has_last_semitones_ && semitones == last_semitones_) return;
    last_semitones_ = semitones;
    has_last_semitones_ = std::isfinite(semitones);
    ratio_ = clampRatio(std::pow(2.0f, semitones / 12.0f));
    UpdateAntiAlias();
}

// Fourth-order Butterworth low-pass at 90% of the post-shift Nyquist limit.
void PitchShifter::UpdateAntiAlias() {
    aa_active_ = ratio_ > 1.0f;
    if (!aa_active_) return;
    const float cutoff = 0.45f * sample_rate_ / ratio_;
    const float w0 = 6.28318530718f * cutoff / sample_rate_;
    const float cw = std::cos(w0);
    const float sw = std::sin(w0);
    static constexpr float q[2] = {0.5411961001f, 1.3065629649f};
    for (int i = 0; i < 2; ++i) {
        const float alpha = sw / (2.0f * q[i]);
        const float inv_a0 = 1.0f / (1.0f + alpha);
        aa_[i].b0 = (1.0f - cw) * 0.5f * inv_a0;
        aa_[i].b1 = (1.0f - cw) * inv_a0;
        aa_[i].b2 = aa_[i].b0;
        aa_[i].a1 = -2.0f * cw * inv_a0;
        aa_[i].a2 = (1.0f - alpha) * inv_a0;
    }
}

float PitchShifter::At(long index) const {
    if (buf_mask_ != 0) {
        return buf_[static_cast<size_t>(index) & buf_mask_];
    }
    const long size = static_cast<long>(buf_size_);
    long i = index % size;
    if (i < 0) i += size;
    return buf_[static_cast<size_t>(i)];
}

// Waveform-similarity overlap-add. Compares the kMatchWindow samples leading
// into each candidate restart position against those leading into the point the
// outgoing grain reached, and returns the best match.
//
// The search only ever moves the restart EARLIER. Moving it later would shrink
// the gap to the write head, and for a small upward ratio the reader would
// overtake the writer partway through the grain and read samples that have not
// been written yet.
float PitchShifter::FindRestart(float nominal, float trailing_from) const {
    const long target = static_cast<long>(trailing_from);
    const long start  = static_cast<long>(nominal);

    // Reference energy of the outgoing context.
    float reference[kMatchWindow / kMatchStride];
    int taps = 0;
    for (int i = kMatchWindow; i > 0; i -= kMatchStride) {
        reference[taps++] = At(target - i);
    }

    // Normalise by the candidate's energy so a loud region cannot win on level
    // alone; this is a similarity measure, not a raw correlation peak.
    const auto score_at = [&](long candidate) {
        float dot = 0.0f;
        float energy = 1.0e-9f;
        int t = 0;
        for (int i = kMatchWindow; i > 0; i -= kMatchStride) {
            const float b = At(candidate - i);
            dot += reference[t++] * b;
            energy += b * b;
        }
        return dot / std::sqrt(energy);
    };

    // Coarse pass then a local refine. Scanning every candidate put ~45k
    // multiply-accumulates into the single sample where a grain restarts, which
    // showed up as a p99 seven times the median. The correlation peak is at
    // least a quarter-period wide, so a stride of 8 cannot step over it for any
    // pitch this is used at, and the refine recovers the exact position.
    float best_score = -1.0e30f;
    long  best_offset = 0;
    // Search from kMinBack so the sub-sample refinement below can never land
    // the restart later than nominal.
    for (long back = kMinBack; back <= kSearchSpan; back += kCoarseStride) {
        const float score = score_at(start - back);
        if (score > best_score) {
            best_score = score;
            best_offset = back;
        }
    }
    const long lo = best_offset - kCoarseStride + 1;
    const long hi = best_offset + kCoarseStride - 1;
    for (long back = lo; back <= hi; ++back) {
        if (back < kMinBack || back > kSearchSpan) continue;
        const float score = score_at(start - back);
        if (score > best_score) {
            best_score = score;
            best_offset = back;
        }
    }

    // Sub-sample alignment. The scores compare whole-sample positions, but the
    // partner reads between samples. Fit a parabola through the best score and
    // its neighbours for the fractional offset, and carry the partner's own
    // fraction, so the two grains overlap in phase to a fraction of a sample.
    // Keeping the nominal position's fraction instead left up to half a sample
    // of error at every restart, which showed as sidebands around the note.
    float fraction = 0.0f;
    if (best_offset > kMinBack && best_offset < kSearchSpan) {
        const float left  = score_at(start - (best_offset - 1));
        const float right = score_at(start - (best_offset + 1));
        const float curvature = left - 2.0f * best_score + right;
        if (curvature < -1.0e-12f) {
            fraction = 0.5f * (left - right) / curvature;
            if (fraction > 0.5f) fraction = 0.5f;
            if (fraction < -0.5f) fraction = -0.5f;
        }
    }
    const float partner_fraction = trailing_from - static_cast<float>(target);
    return static_cast<float>(start - best_offset) - fraction + partner_fraction;
}

float PitchShifter::ReadInterp(float pos) const {
    const float sz = static_cast<float>(buf_size_);
    while (pos < 0.0f) pos += sz;
    // Adding the ring size to a tiny negative fraction can round to sz.
    // Normalize the upper edge after that addition before indexing the ring.
    while (pos >= sz) pos -= sz;

    // 4-point Catmull-Rom / Hermite cubic — same kernel as DelayLineSdram.
    // Stencil: [i-1, i, i+1, i+2] — all wrapped circularly.
    const size_t i    = static_cast<size_t>(pos);
    const float  frac = pos - static_cast<float>(i);

    const float xm1 = buf_[(i == 0)             ? buf_size_ - 1 : i - 1];
    const float x0  = buf_[i];
    const float x1  = buf_[(i + 1 < buf_size_)  ? i + 1 : 0];
    const float x2  = buf_[(i + 2 < buf_size_)  ? i + 2 : i + 2 - buf_size_];

    // Horner's method evaluation of the cubic.
    const float c1 =  0.5f * (x1 - xm1);
    const float c2 =  xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
    const float c3 = -0.5f * xm1 + 1.5f * x0 - 1.5f * x1 + 0.5f * x2;
    return x0 + frac * (c1 + frac * (c2 + frac * c3));
}

float PitchShifter::Process(float input) {
    if (!buf_) return input;

    if (aa_active_) {
        input = aa_[1].Process(aa_[0].Process(input));
    }

    buf_[write_pos_] = input;
    write_pos_ = (write_pos_ + 1 < buf_size_) ? write_pos_ + 1 : 0;

    float out = 0.0f;
    const float grain = static_cast<float>(grain_size_);
    const float phase_inc = 1.0f / grain;

    for (int g = 0; g < GRAINS; ++g) {
        // Hann window: peaks at phase=0.5, zero at phase=0 and 1.
        // Trig identity: 0.5 * (1 - cos(2*pi*x)) = sin(pi*x)^2.
        const float sin_val = fast_sin(grain_phase_[g] * 3.14159265359f);
        const float w = sin_val * sin_val;
        out += w * ReadInterp(read_pos_[g]);

        read_pos_[g]    += ratio_;
        grain_phase_[g] += phase_inc;

        if (grain_phase_[g] >= 1.0f) {
            grain_phase_[g] -= 1.0f;
            // Align the restarting grain with the partner it is about to overlap,
            // not with its own history. A grain restarts as the other one passes
            // its window peak, and the two then advance at the same rate, so
            // matching the partner's current read position keeps them coherent
            // for the whole overlap. Matching a grain against itself leaves the
            // pair free to land in anti-phase, which cancels the carrier and
            // leaves the output as a pair of sidebands at +/- the grain rate.
            //
            // Align with the partner where it will read NEXT sample, which is
            // where this grain first reads too. Grain 1 is updated after grain
            // 0 in this loop, so when grain 0 restarts its partner has not yet
            // advanced this sample. Using that stale position put every other
            // restart `ratio` samples late, always the same way: the output ran
            // flat (1.4 to 4.5 cents) and the error pattern cycled slowly,
            // making sidebands around the note.
            const float partner = (g == 0) ? read_pos_[1] + ratio_ : read_pos_[0];
            // Stay a few samples behind the writer: the cubic read looks two
            // samples ahead, and the sub-sample alignment may move it later.
            float restart = static_cast<float>(write_pos_) - kWriteMargin;
            if (ratio_ > 1.0f) {
                restart -= (ratio_ - 1.0f) * grain;
            }
            //
            // Search at every ratio except unison. A small shift makes only a
            // small jump, but skipping the search for it (as a jump threshold
            // once did) restarts each grain relative to the write head, which
            // gives back the offset the grain built up: at 8 cents on a 196 Hz
            // note the restarts cancelled the shift almost exactly, leaving the
            // average pitch unshifted with a warble at the grain rate.
            read_pos_[g] = (ratio_ != 1.0f)
                ? FindRestart(restart, partner)
                : restart;
        }
    }
    return out;
}

} // namespace pedal

// Objective quality checks for the hosted reverbs, IR reverb, and bucket-brigade
// tone balance. Each check pins one measured defect fixed in the reverb quality pass.

#include "daisyfx/DaisyFxCatalog.h"
#include "daisyfx/DaisyFxProcessor.h"
#include "dsp/DenormalGuard.h"
#include "dsp/IrReverbProcessor.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr double kTwoPi = 6.283185307179586;
constexpr float kRate = 48000.0f;

void require(bool condition, const std::string& message)
{
  if (!condition) throw std::runtime_error(message);
}

double db(double value) { return 20.0 * std::log10(std::max(value, 1e-12)); }

nlohmann::json defaults(const std::string& blockType, const std::string& mode)
{
  const auto* descriptor = ardor::findDaisyFxDescriptor(blockType, mode);
  require(descriptor != nullptr, blockType + "/" + mode + " descriptor exists");
  return ardor::defaultDaisyFxParams(*descriptor);
}

double rms(const std::vector<float>& x, std::size_t begin, std::size_t end)
{
  double sum = 0.0;
  for (std::size_t i = begin; i < end; ++i) sum += static_cast<double>(x[i]) * x[i];
  return std::sqrt(sum / static_cast<double>(end - begin));
}

double toneAmplitude(const std::vector<float>& x, std::size_t begin, std::size_t count, double hz)
{
  std::complex<double> acc = 0.0;
  for (std::size_t i = 0; i < count; ++i) {
    const double w = 0.5 - 0.5 * std::cos(kTwoPi * static_cast<double>(i) / static_cast<double>(count - 1));
    acc += w * static_cast<double>(x[begin + i])
         * std::polar(1.0, -kTwoPi * hz * static_cast<double>(i) / kRate);
  }
  return 4.0 * std::abs(acc) / static_cast<double>(count);
}

// --- R1: dry stays at unity up to 50 % Mix (hosted reverbs + IR reverb) ---
void verifyReverbDryStaysAtUnity()
{
  for (const char* mode : {"room", "hall", "plate", "spring"}) {
    for (const float mix : {0.25f, 0.50f}) {
      auto params = defaults("reverb", mode);
      params["mix"] = mix;
      params["pre_delay"] = 0.5f; // push wet well past the initial dry burst
      ardor::DaisyFxProcessor processor;
      std::string error;
      require(processor.configure("reverb", params, kRate, error), error);

      const std::size_t latency = processor.latencyFrames();
      std::vector<float> out;
      out.reserve(4096);
      for (std::size_t n = 0; n < latency + 4096; ++n) {
        const float x = 0.3f * static_cast<float>(std::sin(kTwoPi * 440.0 * n / kRate));
        const auto y = processor.process({x, x});
        if (n >= latency) out.push_back(y.left);
      }
      const double gainDb = db(rms(out, 256, 2048) / (0.3 / std::sqrt(2.0)));
      require(std::fabs(gainDb) < 0.1,
              std::string(mode) + " dry signal changed by " + std::to_string(gainDb)
              + " dB at mix " + std::to_string(mix));
    }
  }

  // IR reverb: pre-delay keeps wet silent during the first 100 ms so we measure pure dry.
  for (const float mix : {0.25f, 0.50f}) {
    ardor::IrReverbProcessor ir;
    std::string error;
    require(ir.load(std::vector<float>(4096, 0.0f), {}, kRate, error), error);
    ir.setMix(mix);
    ir.setPreDelayMs(100.0f);
    ir.reset();
    std::vector<float> out(2048);
    for (std::size_t n = 0; n < out.size(); ++n) {
      const float x = 0.3f * static_cast<float>(std::sin(kTwoPi * 440.0 * n / kRate));
      out[n] = ir.process({x, x}).left;
    }
    const double gainDb = db(rms(out, 256, 2048) / (0.3 / std::sqrt(2.0)));
    require(std::fabs(gainDb) < 0.1,
            "IR reverb dry signal changed by " + std::to_string(gainDb)
            + " dB at mix " + std::to_string(mix));
  }
}

// --- R3: Magneto 3-head stereo balance, 4->6 switch smoothness, DC rejection ---
void verifyMagnetoQuality()
{
  // 1) 3-head L/R balance: previously Right was +6 dB louder than Left.
  {
    auto params = defaults("reverb", "magneto");
    params["mix"] = 1.0f;
    params["param1"] = 0.0f; // 3 heads
    ardor::DaisyFxProcessor processor;
    std::string error;
    require(processor.configure("reverb", params, kRate, error), error);

    std::vector<float> left(48000), right(48000);
    for (std::size_t n = 0; n < left.size(); ++n) {
      const float x = n < 2400 ? 0.25f * static_cast<float>(std::sin(kTwoPi * 330.0 * n / kRate)) : 0.0f;
      const auto y = processor.process({x, x});
      left[n] = y.left;
      right[n] = y.right;
    }
    const double balanceDb = db(rms(right, 0, right.size()) / rms(left, 0, left.size()));
    require(std::fabs(balanceDb) < 1.0,
            "Magneto 3-head L/R imbalance was " + std::to_string(balanceDb) + " dB");
  }

  // 2) Switching from 4 heads to 6 heads while ringing must not click.
  {
    auto params = defaults("reverb", "magneto");
    params["mix"] = 1.0f;
    params["param1"] = 0.5f; // 4 heads
    ardor::DaisyFxProcessor processor;
    std::string error;
    require(processor.configure("reverb", params, kRate, error), error);

    float prevL = 0.0f, maxStep = 0.0f;
    for (int n = 0; n < 96000; ++n) {
      if (n == 48000) require(processor.setParameterTarget("param1", 1.0f), "set param1 failed");
      const float x = 0.2f * static_cast<float>(std::sin(kTwoPi * 220.0 * n / kRate));
      const auto y = processor.process({x, x});
      if (n > 48000) maxStep = std::max(maxStep, std::fabs(y.left - prevL));
      prevL = y.left;
    }
    require(maxStep < 0.04f,
            "Magneto 4->6 head transition clicked: maxStep=" + std::to_string(maxStep));
  }

  // 3) Feedback DC rejection at high feedback.
  {
    auto params = defaults("reverb", "magneto");
    params["mix"] = 1.0f;
    params["pre_delay"] = 0.95f; // Feedback on Magneto
    ardor::DaisyFxProcessor processor;
    std::string error;
    require(processor.configure("reverb", params, kRate, error), error);

    double lateDc = 0.0;
    for (int n = 0; n < 6 * 48000; ++n) {
      const float x = n < 4800 ? 0.3f : 0.0f;
      const auto y = processor.process({x, x});
      if (n >= 5 * 48000) lateDc += y.left;
    }
    lateDc /= 48000.0;
    require(std::fabs(lateDc) < 0.01,
            "Magneto loop failed to reject DC: late mean=" + std::to_string(lateDc));
  }
}

// --- R4: Bloom re-trigger smooth dip (no hard-zero click) ---
void verifyBloomRetriggerNoClick()
{
  auto params = defaults("reverb", "bloom");
  params["mix"] = 1.0f;
  params["pre_delay"] = 0.0f;
  params["param1"] = 0.1f; // quick bloom so tail is loud before second pick
  ardor::DaisyFxProcessor processor;
  std::string error;
  require(processor.configure("reverb", params, kRate, error), error);

  float prevL = 0.0f;
  float maxStepAtRetrigger = 0.0f;
  float tailBeforeRetrigger = 0.0f;
  for (int n = 0; n < 4 * 48000; ++n) {
    // First burst at 0..0.1 s, let bloom rise, second sharp onset at 1.5 s.
    const bool firstNote = n < 4800;
    const bool secondNote = n >= 72000 && n < 76800;
    const float x = (firstNote || secondNote)
        ? 0.35f * static_cast<float>(std::sin(kTwoPi * 330.0 * n / kRate))
        : 0.0f;
    const auto y = processor.process({x, x});
    if (n >= 68000 && n < 72000) tailBeforeRetrigger = std::max(tailBeforeRetrigger, std::fabs(y.left));
    if (n >= 72000 && n < 76000) maxStepAtRetrigger = std::max(maxStepAtRetrigger, std::fabs(y.left - prevL));
    prevL = y.left;
  }
  require(tailBeforeRetrigger > 0.05f, "Bloom tail must be audible before re-trigger");
  require(maxStepAtRetrigger < 0.06f,
          "Bloom onset re-trigger clicked: maxStep=" + std::to_string(maxStepAtRetrigger));
}

// --- R5: Chorale TDF-II vowel morph smoothness ---
void verifyChoraleVowelMorph()
{
  auto params = defaults("reverb", "chorale");
  params["mix"] = 1.0f;
  params["param1"] = 0.0f;
  params["param2"] = 1.0f; // high resonance (Q = 10)
  ardor::DaisyFxProcessor processor;
  std::string error;
  require(processor.configure("reverb", params, kRate, error), error);

  float peak = 0.0f;
  float prevL = 0.0f, maxStep = 0.0f;
  for (int n = 0; n < 3 * 48000; ++n) {
    if ((n % 96) == 0) {
      const float phase = static_cast<float>(n) / static_cast<float>(3 * 48000);
      require(processor.setParameterTarget("param1", phase), "vowel sweep failed");
    }
    const float x = 0.2f * static_cast<float>(std::sin(kTwoPi * 220.0 * n / kRate)
                                             + 0.5 * std::sin(kTwoPi * 660.0 * n / kRate));
    const auto y = processor.process({x, x});
    require(std::isfinite(y.left) && std::isfinite(y.right), "Chorale morph produced non-finite");
    peak = std::max(peak, std::fabs(y.left));
    if (n > 24000) maxStep = std::max(maxStep, std::fabs(y.left - prevL));
    prevL = y.left;
  }
  require(peak < 2.0f && maxStep < 0.15f,
          "Chorale high-Q vowel morph unstable: peak=" + std::to_string(peak)
          + " maxStep=" + std::to_string(maxStep));
}

// --- R6: Plate DC rejection ---
void verifyPlateDcRejection()
{
  auto params = defaults("reverb", "plate");
  params["mix"] = 1.0f;
  params["decay"] = 0.85f;
  ardor::DaisyFxProcessor processor;
  std::string error;
  require(processor.configure("reverb", params, kRate, error), error);

  double lateDc = 0.0;
  for (int n = 0; n < 6 * 48000; ++n) {
    const float x = n < 4800 ? 0.4f : 0.0f;
    const auto y = processor.process({x, x});
    if (n >= 5 * 48000) lateDc += y.left;
  }
  lateDc /= 48000.0;
  require(std::fabs(lateDc) < 0.005,
          "Plate tank failed to reject DC: late mean=" + std::to_string(lateDc));
}

// --- R7: Shimmer 24 kHz pitch tracking on upper-register tone ---
void verifyShimmerHighRegisterTracking()
{
  auto params = defaults("reverb", "shimmer");
  params["mix"] = 1.0f;
  params["pre_delay"] = 0.0f;
  params["mod"] = 0.8f;              // strong shimmer send
  params["param1"] = 24.0f / 36.0f;  // +12 st
  params["param2"] = 24.0f / 36.0f;  // +12 st
  ardor::DaisyFxProcessor processor;
  std::string error;
  require(processor.configure("reverb", params, kRate, error), error);

  std::vector<float> outL(96000), outR(96000);
  for (std::size_t n = 0; n < outL.size(); ++n) {
    const float x = 0.25f * static_cast<float>(std::sin(kTwoPi * 1000.0 * n / kRate));
    const auto y = processor.process({x, x});
    outL[n] = y.left;
    outR[n] = y.right;
  }
  // Shimmer intentionally staggers L/R by -/+10 cents around +12 st:
  // 1000 * 2^(11.9/12) = 1988.48 Hz (L), 1000 * 2^(12.1/12) = 2011.58 Hz (R).
  const double expectedL = 1000.0 * std::pow(2.0, 11.9 / 12.0);
  const double expectedR = 1000.0 * std::pow(2.0, 12.1 / 12.0);
  const double octUpL = toneAmplitude(outL, 48000, 32768, expectedL);
  const double octUpR = toneAmplitude(outR, 48000, 32768, expectedR);
  const double fundamental = toneAmplitude(outL, 48000, 32768, 1000.0);
  require(octUpL > fundamental * 0.15 && octUpR > fundamental * 0.15,
          "Shimmer failed to track +12 st (+/-10c) on 1 kHz tone: octUpL=" + std::to_string(octUpL)
          + " octUpR=" + std::to_string(octUpR) + " fundamental=" + std::to_string(fundamental));
}

// --- R8: Spring Dwell clean at 0 and gain-compensated across Dwell 0..1 ---
void verifySpringDwellBehavior()
{
  // Clean at Dwell = 0
  {
    auto params = defaults("reverb", "spring");
    params["mix"] = 1.0f;
    params["pre_delay"] = 0.0f;
    params["param1"] = 0.0f; // Dwell = 0
    ardor::DaisyFxProcessor processor;
    std::string error;
    require(processor.configure("reverb", params, kRate, error), error);

    std::vector<float> out(96000);
    for (std::size_t n = 0; n < out.size(); ++n) {
      const float x = 0.3f * static_cast<float>(std::sin(kTwoPi * 500.0 * n / kRate));
      out[n] = processor.process({x, x}).left;
    }
    const double h1 = toneAmplitude(out, 48000, 32768, 500.0);
    const double h3 = toneAmplitude(out, 48000, 32768, 1500.0);
    const double h3Dbc = db(h3 / std::max(h1, 1e-12));
    require(h3Dbc < -60.0,
            "Spring at Dwell=0 had excessive H3: " + std::to_string(h3Dbc) + " dBc");
  }

  // Quiet-note level consistency across Dwell = 0 vs Dwell = 1
  auto measureQuietRms = [](float dwell) {
    auto params = defaults("reverb", "spring");
    params["mix"] = 1.0f;
    params["pre_delay"] = 0.0f;
    params["param1"] = dwell;
    ardor::DaisyFxProcessor processor;
    std::string error;
    require(processor.configure("reverb", params, kRate, error), error);
    std::vector<float> out(96000);
    for (std::size_t n = 0; n < out.size(); ++n) {
      const float x = 0.02f * static_cast<float>(std::sin(kTwoPi * 440.0 * n / kRate));
      out[n] = processor.process({x, x}).left;
    }
    return rms(out, 48000, 96000);
  };
  const double levelDiffDb = db(measureQuietRms(1.0f) / measureQuietRms(0.0f));
  require(std::fabs(levelDiffDb) < 3.5,
          "Spring Dwell changed quiet-signal loudness by " + std::to_string(levelDiffDb) + " dB");
}

// --- R9: DbucketDelay Tone loudness + IrReverb 12 dB/oct filter slope ---
void verifyDbucketToneBalanceAndIrFilterSlope()
{
  auto measureDbucket = [](float filterKnob) {
    auto params = defaults("delay", "dbucket");
    params["mix"] = 1.0f;
    params["time"] = 0.0f;
    params["repeats"] = 0.0f;
    params["filter"] = filterKnob;
    ardor::DaisyFxProcessor processor;
    std::string error;
    require(processor.configure("delay", params, kRate, error), error);
    std::vector<float> out(48000);
    for (std::size_t n = 0; n < out.size(); ++n) {
      const float x = 0.2f * static_cast<float>(std::sin(kTwoPi * 400.0 * n / kRate));
      out[n] = processor.process({x, x}).left;
    }
    return rms(out, 24000, 48000);
  };
  const double darkDb = db(measureDbucket(0.0f) / measureDbucket(0.5f));
  const double brightDb = db(measureDbucket(1.0f) / measureDbucket(0.5f));
  require(std::fabs(darkDb) < 2.0 && std::fabs(brightDb) < 2.0,
          "DbucketDelay Tone shifted 400 Hz level too far: dark=" + std::to_string(darkDb)
          + " dB bright=" + std::to_string(brightDb) + " dB");

  // IR reverb HighCut at 1 kHz: 2nd-order Butterworth drops ~24 dB at 4 kHz (2 octaves).
  ardor::IrReverbProcessor ir;
  std::string error;
  require(ir.load({1.0f}, {}, kRate, error), error);
  ir.setMix(1.0f);
  ir.setHighCutHz(1000.0f);
  ir.reset();
  std::vector<float> out4k(24000);
  for (std::size_t n = 0; n < out4k.size(); ++n) {
    const float x = 0.25f * static_cast<float>(std::sin(kTwoPi * 4000.0 * n / kRate));
    out4k[n] = ir.process({x, x}).left;
  }
  const double attenDb = db(rms(out4k, 8000, 24000) / (0.25 / std::sqrt(2.0)));
  require(attenDb < -20.0,
          "IR reverb 2nd-order HighCut at 1 kHz must attenuate 4 kHz by >20 dB; got "
          + std::to_string(attenDb) + " dB");
}

} // namespace

int main()
{
  ardor::ScopedDenormalGuard guard;
  verifyReverbDryStaysAtUnity();
  verifyMagnetoQuality();
  verifyBloomRetriggerNoClick();
  verifyChoraleVowelMorph();
  verifyPlateDcRejection();
  verifyShimmerHighRegisterTracking();
  verifySpringDwellBehavior();
  verifyDbucketToneBalanceAndIrFilterSlope();
  std::printf("reverb effect quality checks passed\n");
  return 0;
}

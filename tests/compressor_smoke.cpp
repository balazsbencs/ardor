#include "dynamics/CompressorProcessor.h"

#include <array>
#include <cmath>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const std::string& message)
{
  if (!condition) {
    throw std::runtime_error(message);
  }
}

float renderSteady(ardor::CompressorProcessor& compressor, float input, int frames)
{
  ardor::StereoSample sample{};
  for (int i = 0; i < frames; ++i) {
    const float alternating = (i % 2 == 0) ? input : -input;
    sample = compressor.process({alternating, alternating});
  }
  return std::fabs(sample.left);
}

} // namespace

int main()
{
  ardor::CompressorProcessor compressor;
  std::string error;
  const nlohmann::json settings{
    {"threshold_db", -24.0f}, {"ratio", 8.0f}, {"attack_ms", 1.0f},
    {"release_ms", 100.0f}, {"knee_db", 6.0f}, {"makeup_db", 0.0f},
    {"input_gain_db", 0.0f}, {"mix", 1.0f}, {"sidechain_hpf_hz", 80.0f},
    {"detector", "peak"}, {"auto_makeup", false},
  };
  require(compressor.configure(settings, 48000.0f, error), error);
  require(compressor.currentGainReductionDb() == 0.0f,
          "no reduction should be reported before any audio is processed");

  const float compressed = renderSteady(compressor, 1.0f, 48000);
  require(std::isfinite(compressed), "compressed output finite");
  require(compressed < 0.7f, "compressor reduces above-threshold steady signal");
  require(compressor.currentGainReductionDb() < -1.0f,
          "currentGainReductionDb should report the reduction that shrank the steady signal");

  const float staticGainDb = ardor::compressorStaticGainDb(-10.0f, -20.0f, 4.0f, 0.0f);
  require(std::fabs(staticGainDb - (-7.5f)) < 0.01f,
          "compressorStaticGainDb should match the hard-knee ratio law "
          "(10 dB over threshold at 4:1 reduces by 7.5 dB)");
  require(ardor::compressorStaticGainDb(-30.0f, -20.0f, 4.0f, 0.0f) == 0.0f,
          "compressorStaticGainDb should report no reduction below threshold");

  ardor::CompressorProcessor stepResponse;
  require(stepResponse.configure(settings, 48000.0f, error), error);
  const float attackStart = std::fabs(stepResponse.process({1.0f, 1.0f}).left);
  const float attackSettled = renderSteady(stepResponse, 1.0f, 480);
  require(attackSettled < attackStart, "attack should reduce gain over its configured interval");
  const float releaseStart = std::fabs(stepResponse.process({0.01f, 0.01f}).left);
  float releaseSettled = releaseStart;
  for (int i = 0; i < 4800; ++i) {
    releaseSettled = std::fabs(stepResponse.process({0.01f, 0.01f}).left);
  }
  require(releaseSettled > releaseStart, "release should restore gain over its configured interval");

  nlohmann::json rmsSettings = settings;
  rmsSettings["detector"] = "rms";
  ardor::CompressorProcessor rmsStepResponse;
  require(rmsStepResponse.configure(rmsSettings, 48000.0f, error), error);
  const float rmsAttackStart = std::fabs(rmsStepResponse.process({1.0f, 1.0f}).left);
  const float rmsAttackSettled = renderSteady(rmsStepResponse, 1.0f, 480);
  require(rmsAttackSettled < rmsAttackStart, "RMS attack should reduce gain over its configured interval");
  const float rmsReleaseStart = std::fabs(rmsStepResponse.process({0.01f, 0.01f}).left);
  float rmsReleaseSettled = rmsReleaseStart;
  for (int i = 0; i < 4800; ++i) {
    rmsReleaseSettled = std::fabs(rmsStepResponse.process({0.01f, 0.01f}).left);
  }
  require(rmsReleaseSettled > rmsReleaseStart, "RMS release should restore gain over its configured interval");
  require(compressor.setParameterTarget("mix", 0.5f), "publish live compressor target");
  require(!compressor.setParameterTarget("detector", 0.0f), "detector is not a live target");

  compressor.reset();
  ardor::StereoSample linked{};
  for (int i = 0; i < 48000; ++i) {
    const float polarity = i % 2 == 0 ? 1.0f : -1.0f;
    linked = compressor.process({polarity, polarity * 0.1f});
  }
  require(std::fabs(std::fabs(linked.left) - std::fabs(linked.right) * 10.0f) < 0.001f,
          "linked compressor must apply the same gain to both channels");

  compressor.reset();
  const float firstAfterReset = compressor.process({1.0f, 1.0f}).left;
  compressor.reset();
  require(firstAfterReset == compressor.process({1.0f, 1.0f}).left, "reset deterministic");

  nlohmann::json invalid = settings;
  invalid["detector"] = "unknown";
  require(!compressor.configure(invalid, 48000.0f, error), "invalid detector rejected");

  // Switching from stereo (with a louder right channel driving gain reduction)
  // to mono blocks must preserve the right channel's release envelope instead
  // of snapping gain immediately to the quieter left channel.
  for (const char* detectorName : {"peak", "rms"}) {
    nlohmann::json releaseSettings = settings;
    releaseSettings["detector"] = detectorName;
    releaseSettings["release_ms"] = 120.0f;

    ardor::CompressorProcessor blockComp;
    ardor::CompressorProcessor refComp;
    require(blockComp.configure(releaseSettings, 48000.0f, error), error);
    require(refComp.configure(releaseSettings, 48000.0f, error), error);

    std::array<float, 64> inL{};
    std::array<float, 64> inR{};
    std::array<float, 64> outL{};
    std::array<float, 64> outR{};

    // Charge right detector heavily while left stays silent.
    for (int blk = 0; blk < 16; ++blk) {
      for (std::size_t i = 0; i < inL.size(); ++i) {
        inL[i] = 0.0f;
        inR[i] = ((blk * 64 + static_cast<int>(i)) % 2 == 0) ? 1.0f : -1.0f;
        (void)refComp.process({inL[i], inR[i]});
      }
      blockComp.processBlock(inL.data(), inR.data(), outL.data(), outR.data(), inL.size(), true);
    }
    require(blockComp.currentGainReductionDb() < -10.0f,
            std::string(detectorName) + " right-heavy stereo input must engage heavy gain reduction");

    // Switch to quiet mono blocks and verify release matches the scalar
    // stereo-linked reference across the entire release and after settling.
    float firstMonoGr = 0.0f;
    float settledMonoGr = 0.0f;
    for (int blk = 0; blk < 250; ++blk) {
      for (std::size_t i = 0; i < inL.size(); ++i) {
        const float sample = ((blk * 64 + static_cast<int>(i)) % 2 == 0) ? 0.01f : -0.01f;
        inL[i] = sample;
        inR[i] = sample;
      }
      blockComp.processBlock(inL.data(), inR.data(), outL.data(), outR.data(), inL.size(), false);
      for (std::size_t i = 0; i < inL.size(); ++i) {
        const auto ref = refComp.process({inL[i], inR[i]});
        require(std::fabs(outL[i] - ref.left) < 1.0e-4f
                  && std::fabs(outR[i] - ref.right) < 1.0e-4f,
                std::string(detectorName)
                  + " stereo-to-mono release must match stereo-linked reference on block "
                  + std::to_string(blk));
      }
      if (blk == 0) firstMonoGr = blockComp.currentGainReductionDb();
      if (blk == 249) settledMonoGr = blockComp.currentGainReductionDb();
    }
    require(firstMonoGr < -10.0f,
            std::string(detectorName)
              + " first mono block after stereo must preserve right-channel gain reduction");
    require(settledMonoGr > firstMonoGr + 8.0f,
            std::string(detectorName)
              + " mono release must smoothly restore gain after stereo-to-mono switch");
  }
}

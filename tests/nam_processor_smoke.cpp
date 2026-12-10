#include "dsp/NamProcessor.h"
#include "json.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <vector>

namespace {

int require(bool condition, const char* message)
{
  if (!condition) {
    std::cerr << message << '\n';
    return 1;
  }
  return 0;
}

} // namespace

int main()
{
  ardor::NamProcessor processor;
  const float input[] = {0.1f, -0.2f, 0.3f};
  float output[] = {0.0f, 0.0f, 0.0f};

  processor.processBlock(input, output, 3);

  for (size_t i = 0; i < 3; ++i) {
    if (require(std::fabs(input[i] - output[i]) < 0.0001f, "unloaded NAM block should pass through")) return 1;
  }

  // NAM's input_level_dbu metadata describes the analog level represented by
  // 0 dBFS during capture. A device reference 6.0206 dB below that must apply
  // exactly half-scale before the neural model.
  {
    const std::filesystem::path metadataModel = ARDOR_NAM_EXAMPLE_MODEL;
    ardor::NamProcessor metadataProbe;
    if (require(metadataProbe.load(metadataModel, 48000.0, 64),
                "metadata NAM model should load")) return 1;
    if (require(metadataProbe.modelInputLevelDbU().has_value(),
                "metadata NAM model should expose its input reference")) return 1;

    const float deviceReference = *metadataProbe.modelInputLevelDbU() - 6.0205999f;
    ardor::NamProcessor calibrated;
    ardor::NamProcessor manual;
    if (require(calibrated.load(metadataModel, 48000.0, 64, 1.0f, deviceReference),
                "calibrated NAM model should load")) return 1;
    if (require(manual.load(metadataModel, 48000.0, 64),
                "manual-reference NAM model should load")) return 1;
    if (require(std::fabs(calibrated.inputCalibrationGain() - 0.5f) < 0.0001f,
                "NAM device/model reference delta should become input gain")) return 1;

    std::vector<float> source(128);
    std::vector<float> calibratedOut(source.size());
    std::vector<float> manualOut(source.size());
    for (std::size_t i = 0; i < source.size(); ++i) {
      source[i] = 0.2f * std::sin(static_cast<float>(i) * 0.11f);
    }
    calibrated.processBlock(source.data(), calibratedOut.data(), source.size());
    for (auto& sample : source) sample *= 0.5f;
    manual.processBlock(source.data(), manualOut.data(), source.size());
    for (std::size_t i = 0; i < source.size(); ++i) {
      if (require(std::fabs(calibratedOut[i] - manualOut[i]) < 0.0001f,
                  "calibrated NAM drive should match explicit input scaling")) return 1;
    }

    // Per-block inputGainDb and outputGainDb (load-time and live smoothed).
    {
      ardor::NamProcessor gained;
      ardor::NamProcessor reference;
      if (require(gained.load(metadataModel, 48000.0, 64, 1.0f, std::nullopt,
                              nlohmann::json::object(), -6.0205999f, -6.0205999f),
                  "NAM model with input/output gain should load")) return 1;
      if (require(reference.load(metadataModel, 48000.0, 64),
                  "reference NAM model should load")) return 1;
      std::vector<float> raw(128), scaledIn(128), gainedOut(128), refOut(128);
      for (std::size_t i = 0; i < raw.size(); ++i) {
        raw[i] = 0.25f * std::sin(static_cast<float>(i) * 0.09f);
        scaledIn[i] = raw[i] * 0.5f;
      }
      gained.processBlock(raw.data(), gainedOut.data(), raw.size());
      reference.processBlock(scaledIn.data(), refOut.data(), scaledIn.size());
      for (std::size_t i = 0; i < raw.size(); ++i) {
        if (require(std::fabs(gainedOut[i] - refOut[i] * 0.5f) < 0.0001f,
                    "NAM block input/output gain should match explicit pre/post scaling")) return 1;
      }

      if (require(!gained.setInputGainDb(std::numeric_limits<float>::quiet_NaN())
                  && !gained.setOutputGainDb(std::numeric_limits<float>::infinity())
                  && !gained.setBlockParameter("unknown", 0.0f),
                  "NAM gain setters must reject non-finite and unknown keys")) return 1;
      if (require(gained.setBlockParameter("inputGainDb", 99.0f)
                  && std::fabs(gained.inputGainTarget() - static_cast<float>(std::pow(10.0, 24.0 / 20.0))) < 0.001f,
                  "NAM input gain must clamp high at +24 dB")) return 1;
      if (require(gained.setBlockParameter("outputGainDb", -60.0f)
                  && gained.outputGainTarget() == 0.0f,
                  "NAM output gain at -60 dB must target exact mute")) return 1;
      std::vector<float> ramp(4096, 0.2f), rampOut(4096, 0.0f);
      gained.processBlock(ramp.data(), rampOut.data(), ramp.size());
      if (require(rampOut.back() == 0.0f, "smoothed NAM output gain should settle to exact mute")) return 1;
    }

    // Output modes: Normalized (-18 dB), Raw (unity), and Calibrated (output_level_dbu - hostRef).
    {
      std::ifstream in(metadataModel);
      nlohmann::json doc = nlohmann::json::parse(in);
      doc["metadata"]["loudness"] = -24.0;          // Normalized: +6 dB (~1.9953x)
      doc["metadata"]["output_level_dbu"] = 18.0205999; // Calibrated w/ ref 12 dBu: +6.0206 dB (2.0x)
      ardor::NamProcessor rawMode;
      ardor::NamProcessor calMode;
      ardor::NamProcessor calMissingRef;
      if (require(rawMode.loadDocument(doc, 48000.0, 64, 1.0f, 12.0f,
                                       nlohmann::json::object(), 0.0f, 0.0f,
                                       ardor::NamOutputMode::Raw),
                  "raw output mode should load")) return 1;
      if (require(rawMode.normGain() == 1.0f,
                  "raw output mode must keep unity output compensation")) return 1;
      if (require(calMode.loadDocument(doc, 48000.0, 64, 1.0f, 12.0f,
                                       nlohmann::json::object(), 0.0f, 0.0f,
                                       ardor::NamOutputMode::Calibrated),
                  "calibrated output mode should load")) return 1;
      if (require(std::fabs(calMode.normGain() - 2.0f) < 0.0005f,
                  "calibrated output mode must apply output_level_dbu - hostReference")) return 1;
      if (require(calMissingRef.loadDocument(doc, 48000.0, 64, 1.0f, std::nullopt,
                                             nlohmann::json::object(), 0.0f, 0.0f,
                                             ardor::NamOutputMode::Calibrated),
                  "calibrated output mode without host ref should load")) return 1;
      if (require(calMissingRef.normGain() == 1.0f,
                  "calibrated output mode without host ref must fall back to unity")) return 1;
    }

    // Extreme/corrupted loudness metadata must remain bounded and finite (never NaN/Inf).
    {
      std::ifstream in(metadataModel);
      nlohmann::json doc = nlohmann::json::parse(in);
      doc["metadata"]["loudness"] = -1000.0;
      ardor::NamProcessor extreme;
      if (require(extreme.loadDocument(doc, 48000.0, 64),
                  "extreme loudness metadata should load safely with unity fallback")) return 1;
      if (require(extreme.normGain() == 1.0f,
                  "out-of-range loudness metadata should fall back to unity normGain")) return 1;
      std::vector<float> zeros(64, 0.0f), out(64, 1.0f);
      extreme.processBlock(zeros.data(), out.data(), zeros.size());
      for (float s : out) {
        if (require(std::isfinite(s), "extreme loudness must never produce NaN/Inf")) return 1;
      }
    }

    // Failed loadDocument must clear previous calibration and gain metadata.
    {
      if (require(calibrated.modelInputLevelDbU().has_value()
                  && std::fabs(calibrated.inputCalibrationGain() - 0.5f) < 0.0001f,
                  "calibrated processor starts with calibration state")) return 1;
      nlohmann::json invalid = {{"version", "99.0.0"}, {"architecture", "Invalid"}};
      if (require(!calibrated.loadDocument(invalid, 48000.0, 64),
                  "invalid document must fail to load")) return 1;
      if (require(!calibrated.loaded()
                  && !calibrated.modelInputLevelDbU().has_value()
                  && !calibrated.modelOutputLevelDbU().has_value()
                  && calibrated.inputCalibrationGain() == 1.0f
                  && calibrated.normGain() == 1.0f,
                  "failed reload must clear stale calibration and normGain")) return 1;
    }

    // Stock SlimmableContainer must apply per-submodel loudness on load and tier switch.
    {
      std::ifstream in(metadataModel);
      nlohmann::json childA = nlohmann::json::parse(in);
      nlohmann::json childB = childA;
      childA["metadata"]["loudness"] = -24.0; // +6 dB normalization
      childB["metadata"]["loudness"] = -12.0; // -6 dB normalization
      nlohmann::json container = {
        {"version", "0.7.0"},
        {"architecture", "SlimmableContainer"},
        {"sample_rate", 48000},
        {"metadata", {{"loudness", -12.0}}},
        {"config", {
          {"submodels", nlohmann::json::array({
            {{"max_value", 0.5}, {"model", childA}},
            {{"max_value", 1.0}, {"model", childB}},
          })}
        }},
        {"weights", nlohmann::json::array()},
      };
      ardor::NamProcessor slim;
      if (require(slim.loadDocument(container, 48000.0, 64, 0.0f),
                  "stock SlimmableContainer should load on nano tier")) return 1;
      const float expectedNano = static_cast<float>(std::pow(10.0, 6.0 / 20.0));
      const float expectedFull = static_cast<float>(std::pow(10.0, -6.0 / 20.0));
      if (require(std::fabs(slim.normGain() - expectedNano) < 0.0005f,
                  "nano tier must use nano submodel loudness")) return 1;
      slim.setSlimmableSize(1.0);
      if (require(std::fabs(slim.normGain() - expectedFull) < 0.0005f,
                  "tier switch must update normGain to full submodel loudness")) return 1;
    }
  }

  // Block-vs-sample equivalence with a real model. models/test.nam is a local
  // asset (not committed), so this section self-gates on its presence.
  const std::filesystem::path namPath = std::filesystem::path{ARDOR_SOURCE_DIR} / "models/test.nam";
  if (!std::filesystem::exists(namPath)) {
    std::cerr << "nam_processor_smoke: models/test.nam not present, skipping model equivalence\n";
    return 0;
  }

  ardor::NamProcessor perSample;
  ardor::NamProcessor perBlock;
  ardor::NamProcessor chunked;
  ardor::NamProcessor nanoTier;
  if (require(perSample.load(namPath, 48000.0, 64), "per-sample model should load")) return 1;
  if (require(perBlock.load(namPath, 48000.0, 64), "per-block model should load")) return 1;
  if (require(chunked.load(namPath, 48000.0, 64), "chunked model should load")) return 1;
  if (require(nanoTier.load(namPath, 48000.0, 64, 0.0f), "nano-tier model should load")) return 1;
  if (require(perBlock.slimmableSize() == 1.0f, "default NAM tier must be the full model")) return 1;
  if (require(nanoTier.slimmableSize() == 0.0f, "explicit NAM nano tier must be retained")) return 1;

  std::vector<float> namIn(256, 0.0f);
  for (size_t i = 0; i < namIn.size(); ++i) {
    namIn[i] = 0.5f * std::sin(static_cast<float>(i) * 0.13f);
  }

  std::vector<float> outSample(namIn.size(), 0.0f);
  std::vector<float> outBlock(namIn.size(), 0.0f);
  std::vector<float> outChunked(namIn.size(), 0.0f);
  for (size_t i = 0; i < namIn.size(); ++i) {
    outSample[i] = perSample.process(namIn[i]);
  }
  for (size_t offset = 0; offset < namIn.size(); offset += 64) {
    perBlock.processBlock(namIn.data() + offset, outBlock.data() + offset, 64);
  }
  // frames > maxBlockSize exercises the internal chunk loop.
  chunked.processBlock(namIn.data(), outChunked.data(), namIn.size());

  for (size_t i = 0; i < namIn.size(); ++i) {
    if (require(std::fabs(outSample[i] - outBlock[i]) < 0.0001f, "block output should match per-sample")) return 1;
    if (require(std::fabs(outSample[i] - outChunked[i]) < 0.0001f, "chunked output should match per-sample")) return 1;
  }
  return 0;
}

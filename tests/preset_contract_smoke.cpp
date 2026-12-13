#include "preset/Preset.h"

#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include <nlohmann/json.hpp>

#ifndef ARDOR_PRESET_CONTRACT_CORPUS
#define ARDOR_PRESET_CONTRACT_CORPUS "tests/fixtures/preset-contract/corpus.json"
#endif

int main(int argc, char** argv)
{
  const std::filesystem::path corpusPath = argc > 1
    ? std::filesystem::path(argv[1])
    : std::filesystem::path(ARDOR_PRESET_CONTRACT_CORPUS);

  std::ifstream input(corpusPath);
  if (!input) {
    std::cerr << "Could not open preset contract corpus: " << corpusPath << '\n';
    return 1;
  }

  nlohmann::json corpus;
  try {
    input >> corpus;
  } catch (const std::exception& error) {
    std::cerr << "Invalid preset contract corpus JSON: " << error.what() << '\n';
    return 1;
  }

  if (!corpus.contains("cases") || !corpus["cases"].is_array() || corpus["cases"].empty()) {
    std::cerr << "Preset contract corpus has no cases\n";
    return 1;
  }

  int failures = 0;
  for (const auto& entry : corpus["cases"]) {
    const std::string name = entry.at("name").get<std::string>();
    const bool expectValid = entry.at("expectValid").get<bool>();
    const auto& presetJson = entry.at("preset");

    bool valid = false;
    std::string errorMessage;
    try {
      const auto parsed = ardor::presetFromJson(presetJson);
      const auto roundTripped = ardor::presetFromJson(ardor::toJson(parsed));
      (void)roundTripped;
      valid = true;
    } catch (const std::exception& error) {
      errorMessage = error.what();
    }

    if (valid != expectValid) {
      ++failures;
      std::cerr << "[FAIL] " << name << ": expected "
                << (expectValid ? "valid" : "invalid") << ", got "
                << (valid ? "valid" : ("invalid (" + errorMessage + ")")) << '\n';
    }
  }

  if (failures > 0) {
    std::cerr << "Preset contract failed with " << failures << " mismatch(es)\n";
    return 1;
  }
  std::cout << "Preset contract passed (" << corpus["cases"].size() << " cases)\n";
  return 0;
}

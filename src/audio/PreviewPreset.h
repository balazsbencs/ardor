#pragma once
#include "dsp/PedalEngine.h"
#include "preset/Preset.h"
#include <filesystem>
#include <map>

namespace ardor {
struct PreviewControl {
  std::string blockId;
  std::string parameter;
  float minimum = 0;
  float maximum = 1;
  bool integral = false;
};

// A catalog is built once on acquisition, including sparse preset defaults.
class PreviewPreset {
public:
  PreviewPreset(const Preset& baseline, const std::filesystem::path& dataRoot);
  nlohmann::json normalize(const Preset& preset) const;
  bool validate(const nlohmann::json& baseline, const nlohmann::json& candidate,
                std::string& error) const;
  bool apply(PedalEngine& engine, const Preset& from, const Preset& to,
             std::size_t scene, std::string& error, const Preset* sceneAddresses = nullptr) const;
  nlohmann::json controls() const;
private:
  std::map<std::string, PreviewControl> controls_;
  nlohmann::json defaults_;
};
} // namespace ardor

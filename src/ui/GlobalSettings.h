#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace ardor {

enum class PaletteId : std::uint8_t { Slate, Ink, Sodium, Nord };

struct DeviceSettings {
  PaletteId paletteId = PaletteId::Slate;
  std::uint32_t audioBlockSize = 64;
  bool wifiConfigured = false;
  std::string wifiSSID;
  std::string wifiCountry = "HU";
  int midiChannel = -1;
  int midiTunerCc = 20;
  bool sceneLayerChordEnabled = true;
  int expressionMinimumRaw = 0;
  int expressionMaximumRaw = 26400;
  float expressionSmoothing = 0.25f;
  float expressionDeadband = 0.002f;
  std::optional<float> inputReferenceLevelDbU;
};

class GlobalSettingsStore {
public:
  explicit GlobalSettingsStore(std::filesystem::path dataRoot);

  DeviceSettings load() const;
  bool savePalette(PaletteId palette, std::string& error) const;
  bool saveAudioBlockSize(std::uint32_t blockSize, std::string& error) const;
  bool saveInputReferenceLevelDbU(std::optional<float> levelDbU, std::string& error) const;
  bool saveWifi(const std::string& ssid, const std::string& password,
                const std::string& country, std::string& error) const;
  bool saveControlInputs(const DeviceSettings& settings, std::string& error) const;

private:
  std::filesystem::path dataRoot_;
};

} // namespace ardor

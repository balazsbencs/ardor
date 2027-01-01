#include "ui/GlobalSettings.h"

#include <filesystem>
#include <fstream>
#include <iostream>

namespace {

bool require(bool condition, const char* message)
{
  if (condition) return true;
  std::cerr << "FAIL: " << message << "\n";
  return false;
}

} // namespace

int main()
{
  const auto root = std::filesystem::temp_directory_path() / "ardor-global-settings-smoke";
  std::filesystem::remove_all(root);
  ardor::GlobalSettingsStore store(root);
  std::string error;

  if (!require(store.savePalette(ardor::PaletteId::Ink, error), error.c_str())) return 1;
  if (!require(store.saveAudioBlockSize(32, error), error.c_str())) return 1;
  ardor::DeviceSettings controls;
  controls.midiChannel = 4;
  controls.midiTunerCc = 64;
  controls.sceneLayerChordEnabled = false;
  controls.expressionMinimumRaw = 123;
  controls.expressionMaximumRaw = 24567;
  controls.expressionSmoothing = 0.4f;
  controls.expressionDeadband = 0.01f;
  if (!require(store.saveControlInputs(controls, error), error.c_str())) return 1;
  if (!require(store.saveWifi("Stage Network", "pedal-secret", "hu", error), error.c_str())) return 1;

  const auto settings = store.load();
  if (!require(settings.paletteId == ardor::PaletteId::Ink, "palette should persist")) return 1;
  if (!require(settings.audioBlockSize == 32, "audio block size should persist")) return 1;
  if (!require(settings.wifiConfigured && settings.wifiSSID == "Stage Network",
               "Wi-Fi SSID should persist")) return 1;
  if (!require(settings.wifiCountry == "HU", "country should be normalized")) return 1;
  if (!require(settings.midiChannel == 4 && settings.midiTunerCc == 64,
               "MIDI settings should persist")) return 1;
  if (!require(!settings.sceneLayerChordEnabled,
               "scene layer chord setting should persist")) return 1;
  if (!require(settings.expressionMinimumRaw == 123
                && settings.expressionMaximumRaw == 24567,
               "expression calibration should persist")) return 1;
  if (!require(settings.paletteId == ardor::PaletteId::Ink,
               "saving control inputs must preserve appearance settings")) return 1;
  error.clear();
  if (!require(!store.saveAudioBlockSize(16, error) && !error.empty(),
               "unsupported audio block sizes should be rejected")) return 1;

  if (!require(!store.load().inputReferenceLevelDbU.has_value(),
               "input reference level should be unset by default")) return 1;
  error.clear();
  if (!require(!store.saveInputReferenceLevelDbU(100.0f, error) && !error.empty(),
               "out-of-range input reference level should be rejected")) return 1;
  error.clear();
  if (!require(store.saveInputReferenceLevelDbU(12.2f, error), error.c_str())) return 1;
  const auto calibrated = store.load();
  if (!require(calibrated.inputReferenceLevelDbU.has_value()
                && *calibrated.inputReferenceLevelDbU == 12.2f,
               "input reference level should persist")) return 1;
  if (!require(store.saveInputReferenceLevelDbU(std::nullopt, error), error.c_str())) return 1;
  if (!require(!store.load().inputReferenceLevelDbU.has_value(),
               "clearing input reference level should remove it")) return 1;

  std::ifstream wifi(root / "wifi" / "wpa_supplicant.conf");
  const std::string body((std::istreambuf_iterator<char>(wifi)), std::istreambuf_iterator<char>());
  if (!require(body.find("pedal-secret") != std::string::npos,
               "Wi-Fi config should contain the supplied password")) return 1;
  if (!require(store.load().wifiSSID != "pedal-secret",
               "loaded settings must never expose the password")) return 1;

  // The Wi-Fi file holds a password. Only the owner may read it, also after a
  // second save replaces the file.
#ifndef _WIN32
  using std::filesystem::perms;
  const auto wifiFile = root / "wifi" / "wpa_supplicant.conf";
  const auto settingsFile = root / "settings" / "global.json";
  if (!require(std::filesystem::status(wifiFile).permissions() == (perms::owner_read | perms::owner_write),
               "the Wi-Fi file must have the mode 0600")) return 1;
  if (!require(store.saveWifi("Stage Network", "", "hu", error), error.c_str())) return 1;
  if (!require(std::filesystem::status(wifiFile).permissions() == (perms::owner_read | perms::owner_write),
               "the replaced Wi-Fi file must have the mode 0600")) return 1;
  {
    // A process can hold the temporary file of an interrupted save open. It must
    // not see the next password.
    const auto temporary = root / "wifi" / "wpa_supplicant.conf.tmp";
    { std::ofstream output(temporary); output << "old"; }
    std::ifstream reader(temporary);
    if (!require(store.saveWifi("Stage Network", "next-secret", "hu", error), error.c_str())) return 1;
    const std::string seen((std::istreambuf_iterator<char>(reader)), std::istreambuf_iterator<char>());
    if (!require(seen.find("next-secret") == std::string::npos,
                 "the password was written to a file that another process has open")) return 1;
  }
  if (!require(std::filesystem::status(settingsFile).permissions()
                 == (perms::owner_read | perms::owner_write | perms::group_read | perms::others_read),
               "the settings file must have the mode 0644")) return 1;
#endif

  // One value with a wrong type must not reset the values after it.
  const auto settingsPath = root / "settings" / "global.json";
  {
    std::ofstream output(settingsPath, std::ios::trunc);
    output << R"({"paletteId": 2, "midiChannel": "all", "midiTunerCc": 33, "expressionMaximumRaw": 20000})";
  }
  const auto partial = store.load();
  if (!require(partial.midiChannel == -1 && partial.midiTunerCc == 33 && partial.expressionMaximumRaw == 20000,
               "a value with a wrong type must reset only itself")) return 1;

  {
    std::ofstream output(settingsPath);
    output << R"({"midiChannel":true,"midiTunerCc":11.9,"audioBlockSize":32.5,"expressionMinimumRaw":4294967297,"expressionMaximumRaw":12000,"expressionSmoothing":true})";
  }
  const auto invalid = store.load();
  if (!require(invalid.midiChannel == -1 && invalid.midiTunerCc == 20 && invalid.audioBlockSize == 64
                 && invalid.expressionMinimumRaw == 0 && invalid.expressionMaximumRaw == 12000
                 && invalid.expressionSmoothing == 0.25f, "numeric settings must not coerce damaged values")) return 1;

  // A damaged file cannot be merged. The next save must keep a copy of it.
  const std::string damaged = R"({"paletteId": 2, "midiTunerCc": 33, "expr)";
  { std::ofstream output(settingsPath, std::ios::trunc); output << damaged; }
  if (!require(store.load().midiTunerCc == 20, "a damaged file must give the defaults")) return 1;
  if (!require(store.savePalette(ardor::PaletteId::Ink, error), error.c_str())) return 1;
  if (!require(store.load().paletteId == ardor::PaletteId::Ink, "a save must repair a damaged file")) return 1;
  std::ifstream copy(root / "settings" / "global.json.damaged");
  const std::string kept((std::istreambuf_iterator<char>(copy)), std::istreambuf_iterator<char>());
  if (!require(kept == damaged, "the damaged settings file was not kept")) return 1;
  copy.close();

  // A failed save must report the error and keep the old file.
  std::filesystem::create_directories(root / "settings" / "global.json.tmp" / "blocked");
  error.clear();
  if (!require(!store.savePalette(ardor::PaletteId::Slate, error) && !error.empty(),
               "a failed save must report an error")) return 1;
  if (!require(store.load().paletteId == ardor::PaletteId::Ink, "a failed save changed the settings")) return 1;

  std::filesystem::remove_all(root);
  return 0;
}

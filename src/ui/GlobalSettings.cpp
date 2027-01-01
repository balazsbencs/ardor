#include "ui/GlobalSettings.h"

#include "preset/DurableFile.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <system_error>
#include <cmath>
#include <type_traits>
#include <utility>

#include <nlohmann/json.hpp>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/stat.h>
#endif

namespace ardor {
namespace {

std::string trim(std::string value)
{
  const auto first = std::find_if_not(value.begin(), value.end(), [](unsigned char c) {
    return std::isspace(c) != 0;
  });
  const auto last = std::find_if_not(value.rbegin(), value.rend(), [](unsigned char c) {
    return std::isspace(c) != 0;
  }).base();
  if (first >= last) return {};
  return std::string(first, last);
}

std::string unquote(const std::string& value)
{
  if (value.size() < 2 || value.front() != '"' || value.back() != '"') return value;
  std::string result;
  result.reserve(value.size() - 2);
  bool escaped = false;
  for (std::size_t i = 1; i + 1 < value.size(); ++i) {
    const char c = value[i];
    if (escaped) {
      result.push_back(c);
      escaped = false;
    } else if (c == '\\') {
      escaped = true;
    } else {
      result.push_back(c);
    }
  }
  return result;
}

std::string quote(const std::string& value)
{
  std::string result = "\"";
  for (const char c : value) {
    if (c == '\\' || c == '"') result.push_back('\\');
    result.push_back(c);
  }
  result.push_back('"');
  return result;
}

bool containsControl(const std::string& value)
{
  return std::any_of(value.begin(), value.end(), [](unsigned char c) {
    return std::iscntrl(c) != 0;
  });
}

bool validHexKey(const std::string& password)
{
  return password.size() == 64
    && std::all_of(password.begin(), password.end(), [](unsigned char c) {
      return std::isxdigit(c) != 0;
    });
}

bool validAudioBlockSize(std::uint32_t blockSize)
{
  return blockSize == 32 || blockSize == 64 || blockSize == 128;
}

std::filesystem::path settingsPath(const std::filesystem::path& root)
{
  return root / "settings" / "global.json";
}

std::filesystem::path wifiPath(const std::filesystem::path& root)
{
  return root / "wifi" / "wpa_supplicant.conf";
}

bool writeAtomically(const std::filesystem::path& path, const std::string& body,
                     std::filesystem::perms permissions, std::string& error)
{
  try {
    replaceFileDurably(path, body, permissions);
    return true;
  } catch (const std::exception& failure) {
    error = std::string("cannot save the settings: ") + failure.what();
    return false;
  }
}

// Returns the document that the next save changes. A damaged document has no
// usable values, but keep it beside the new one: a person can still read it.
nlohmann::json loadSettingsDocument(const std::filesystem::path& root)
{
  const auto path = settingsPath(root);
  std::ifstream input(path);
  if (!input) return nlohmann::json::object();
  auto json = nlohmann::json::parse(input, nullptr, false);
  if (json.is_object()) return json;
  input.close();
  auto damaged = path;
  damaged += ".damaged";
  std::error_code ec;
  std::filesystem::copy_file(path, damaged, std::filesystem::copy_options::overwrite_existing, ec);
  std::cerr << "The settings file is damaged; "
            << (ec ? "could not keep a copy: " + ec.message() : "copy: " + damaged.string()) << "\n";
  return nlohmann::json::object();
}

// A value with a wrong type gives the default for that value only.
template <typename Value>
Value readSetting(const nlohmann::json& json, const char* key, Value fallback)
{
  const auto found = json.find(key);
  if (found == json.end()) return fallback;
  if constexpr (std::is_same_v<Value, bool>) {
    if (!found->is_boolean()) return fallback;
  } else if constexpr (std::is_integral_v<Value>) {
    if (!found->is_number_integer()) return fallback;
    if (found->is_number_unsigned()) {
      if (!std::in_range<Value>(found->get<std::uint64_t>())) return fallback;
    } else if (!std::in_range<Value>(found->get<std::int64_t>())) {
      return fallback;
    }
  } else if (!found->is_number()) {
    return fallback;
  }
  return found->get<Value>();
}

bool saveSettingsDocument(const std::filesystem::path& root, const nlohmann::json& json,
                          std::string& error)
{
  return writeAtomically(settingsPath(root), json.dump(2) + "\n",
                         std::filesystem::perms::owner_read
                           | std::filesystem::perms::owner_write
                           | std::filesystem::perms::group_read
                           | std::filesystem::perms::others_read,
                         error);
}

} // namespace

GlobalSettingsStore::GlobalSettingsStore(std::filesystem::path dataRoot)
  : dataRoot_(std::move(dataRoot))
{
}

DeviceSettings GlobalSettingsStore::load() const
{
  DeviceSettings settings;
  {
    std::ifstream input(settingsPath(dataRoot_));
    if (input) {
      try {
        const auto json = nlohmann::json::parse(input);
        const auto palette = readSetting(json, "paletteId", static_cast<int>(PaletteId::Slate));
        if (palette >= static_cast<int>(PaletteId::Slate)
            && palette <= static_cast<int>(PaletteId::Nord)) {
          settings.paletteId = static_cast<PaletteId>(palette);
        }
        const auto audioBlockSize = readSetting(json, "audioBlockSize", std::uint32_t{64});
        if (validAudioBlockSize(audioBlockSize)) {
          settings.audioBlockSize = audioBlockSize;
        }
        settings.midiChannel = std::clamp(readSetting(json, "midiChannel", -1), -1, 15);
        settings.midiTunerCc = std::clamp(readSetting(json, "midiTunerCc", 20), 0, 127);
        settings.sceneLayerChordEnabled = readSetting(json, "sceneLayerChordEnabled", true);
        settings.expressionMinimumRaw = readSetting(json, "expressionMinimumRaw", 0);
        settings.expressionMaximumRaw = readSetting(json, "expressionMaximumRaw", 26400);
        settings.expressionSmoothing = readSetting(json, "expressionSmoothing", 0.25f);
        settings.expressionDeadband = readSetting(json, "expressionDeadband", 0.002f);
        if (settings.expressionMaximumRaw <= settings.expressionMinimumRaw) {
          settings.expressionMinimumRaw = 0;
          settings.expressionMaximumRaw = 26400;
        }
        if (!std::isfinite(settings.expressionSmoothing)
            || settings.expressionSmoothing <= 0.0f || settings.expressionSmoothing > 1.0f) {
          settings.expressionSmoothing = 0.25f;
        }
        if (!std::isfinite(settings.expressionDeadband)
            || settings.expressionDeadband < 0.0f || settings.expressionDeadband > 1.0f) {
          settings.expressionDeadband = 0.002f;
        }
        if (json.contains("inputReferenceLevelDbU") && json["inputReferenceLevelDbU"].is_number()) {
          const float refDbU = json["inputReferenceLevelDbU"].get<float>();
          if (std::isfinite(refDbU) && refDbU >= -30.0f && refDbU <= 40.0f) {
            settings.inputReferenceLevelDbU = refDbU;
          }
        }
      } catch (...) {
        // Keep safe defaults when a partial write or manual edit is invalid.
      }
    }
  }
  {
    std::ifstream input(wifiPath(dataRoot_));
    std::string line;
    while (std::getline(input, line)) {
      const auto separator = line.find('=');
      if (separator == std::string::npos) continue;
      const auto key = trim(line.substr(0, separator));
      const auto value = trim(line.substr(separator + 1));
      if (key == "ssid") settings.wifiSSID = unquote(value);
      if (key == "country" && value.size() == 2) settings.wifiCountry = value;
    }
    settings.wifiConfigured = !settings.wifiSSID.empty();
  }
  return settings;
}

bool GlobalSettingsStore::savePalette(PaletteId palette, std::string& error) const
{
  if (palette < PaletteId::Slate || palette > PaletteId::Nord) {
    error = "palette is out of range";
    return false;
  }
  auto json = loadSettingsDocument(dataRoot_);
  json["paletteId"] = static_cast<int>(palette);
  return saveSettingsDocument(dataRoot_, json, error);
}

bool GlobalSettingsStore::saveAudioBlockSize(std::uint32_t blockSize, std::string& error) const
{
  if (!validAudioBlockSize(blockSize)) {
    error = "audio block size must be 32, 64, or 128 samples";
    return false;
  }
  auto json = loadSettingsDocument(dataRoot_);
  json["audioBlockSize"] = blockSize;
  return saveSettingsDocument(dataRoot_, json, error);
}

bool GlobalSettingsStore::saveInputReferenceLevelDbU(std::optional<float> levelDbU,
                                                     std::string& error) const
{
  auto json = loadSettingsDocument(dataRoot_);
  if (levelDbU.has_value()) {
    if (!std::isfinite(*levelDbU) || *levelDbU < -30.0f || *levelDbU > 40.0f) {
      error = "input reference level must be between -30 and +40 dBu";
      return false;
    }
    json["inputReferenceLevelDbU"] = *levelDbU;
  } else {
    json.erase("inputReferenceLevelDbU");
  }
  return saveSettingsDocument(dataRoot_, json, error);
}

bool GlobalSettingsStore::saveControlInputs(const DeviceSettings& settings, std::string& error) const
{
  if (settings.midiChannel < -1 || settings.midiChannel > 15
      || settings.midiTunerCc < 0 || settings.midiTunerCc > 127
      || settings.expressionMaximumRaw <= settings.expressionMinimumRaw
      || !std::isfinite(settings.expressionSmoothing)
      || settings.expressionSmoothing <= 0.0f || settings.expressionSmoothing > 1.0f
      || !std::isfinite(settings.expressionDeadband)
      || settings.expressionDeadband < 0.0f || settings.expressionDeadband > 1.0f) {
    error = "control input settings are out of range";
    return false;
  }
  auto json = loadSettingsDocument(dataRoot_);
  json["midiChannel"] = settings.midiChannel;
  json["midiTunerCc"] = settings.midiTunerCc;
  json["sceneLayerChordEnabled"] = settings.sceneLayerChordEnabled;
  json["expressionMinimumRaw"] = settings.expressionMinimumRaw;
  json["expressionMaximumRaw"] = settings.expressionMaximumRaw;
  json["expressionSmoothing"] = settings.expressionSmoothing;
  json["expressionDeadband"] = settings.expressionDeadband;
  return saveSettingsDocument(dataRoot_, json, error);
}

bool GlobalSettingsStore::saveWifi(const std::string& ssid, const std::string& password,
                                   const std::string& requestedCountry, std::string& error) const
{
  const auto cleanSSID = trim(ssid);
  std::string effectivePassword = password;
  if (effectivePassword.empty()) {
    std::ifstream existing(wifiPath(dataRoot_));
    std::string line;
    while (std::getline(existing, line)) {
      const auto separator = line.find('=');
      if (separator == std::string::npos) continue;
      if (trim(line.substr(0, separator)) == "psk") {
        effectivePassword = unquote(trim(line.substr(separator + 1)));
        break;
      }
    }
  }
  auto country = trim(requestedCountry);
  std::transform(country.begin(), country.end(), country.begin(), [](unsigned char c) {
    return static_cast<char>(std::toupper(c));
  });
  if (cleanSSID.empty() || cleanSSID.size() > 32 || containsControl(cleanSSID)) {
    error = "Network name must be 1-32 characters";
    return false;
  }
  if ((effectivePassword.size() < 8 || effectivePassword.size() > 63)
      && !validHexKey(effectivePassword)) {
    error = "Password must be 8-63 characters";
    return false;
  }
  if (containsControl(effectivePassword)) {
    error = "Password contains an unsupported character";
    return false;
  }
  const bool validCountry = country == "00"
    || (country.size() == 2
        && std::all_of(country.begin(), country.end(), [](unsigned char c) {
          return c >= 'A' && c <= 'Z';
        }));
  if (!validCountry) {
    error = "Country must be a two-letter ISO code or 00";
    return false;
  }

  const auto formattedPassword = validHexKey(effectivePassword)
    ? effectivePassword : quote(effectivePassword);
  std::ostringstream config;
  config << "ctrl_interface=/run/wpa_supplicant\n"
         << "update_config=0\n"
         << "country=" << country << "\n\n"
         << "network={\n"
         << "    ssid=" << quote(cleanSSID) << "\n"
         << "    psk=" << formattedPassword << "\n"
         << "}\n";
  return writeAtomically(wifiPath(dataRoot_), config.str(),
                         std::filesystem::perms::owner_read
                           | std::filesystem::perms::owner_write,
                         error);
}

} // namespace ardor

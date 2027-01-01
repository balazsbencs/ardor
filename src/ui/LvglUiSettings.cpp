#include "ui/LvglUi.h"

#include "ui/LampBlack.h"
#include "ui/LvglUiStyle.h"

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace ardor {
namespace {

using namespace lvgl_ui;

constexpr std::array<std::pair<const char*, PaletteId>, 4> kPalettes = {{
  {"Slate", PaletteId::Slate},
  {"Ink", PaletteId::Ink},
  {"Sodium", PaletteId::Sodium},
  {"Nord", PaletteId::Nord},
}};
// Setup layout: a 220 px section list and a content plate between the
// 64 px header and the 108 px rail.
constexpr std::array<const char*, 6> kSettingsSections = {
  "Appearance", "Wi-Fi", "Audio", "Control I/O", "Updates", "Advanced"
};
constexpr std::size_t kWifiSection = 1;
constexpr std::size_t kUpdatesSection = 4;
constexpr std::size_t kAdvancedSection = 5;
constexpr int kSettingsNavTop = 80;
constexpr int kSettingsNavWidth = 220;
constexpr int kSettingsContentX = lb::kGutter + kSettingsNavWidth + lb::kGap;
constexpr int kSettingsContentY = 80;
constexpr int kSettingsContentWidth = kDesignWidth - lb::kGutter - kSettingsContentX;
constexpr int kSettingsContentHeight = lb::kRailY - 12 - kSettingsContentY;
constexpr int kSettingsPad = 27;
struct WifiCountryEntry {
  const char* code;
  const char* name;
};

// Complete ISO 3166-1 alpha-2 regulatory domains supported by Linux wireless-regdb,
// ordered strictly alphabetically by country name (no country prioritized).
constexpr std::array<WifiCountryEntry, 194> kWifiCountries = {{
  {"AF", "Afghanistan"}, {"AL", "Albania"}, {"DZ", "Algeria"}, {"AD", "Andorra"},
  {"AO", "Angola"}, {"AG", "Antigua & Barbuda"}, {"AR", "Argentina"}, {"AM", "Armenia"},
  {"AU", "Australia"}, {"AT", "Austria"}, {"AZ", "Azerbaijan"}, {"BS", "Bahamas"},
  {"BH", "Bahrain"}, {"BD", "Bangladesh"}, {"BB", "Barbados"}, {"BY", "Belarus"},
  {"BE", "Belgium"}, {"BZ", "Belize"}, {"BJ", "Benin"}, {"BT", "Bhutan"},
  {"BO", "Bolivia"}, {"BA", "Bosnia & Herzegovina"}, {"BW", "Botswana"}, {"BR", "Brazil"},
  {"BN", "Brunei"}, {"BG", "Bulgaria"}, {"BF", "Burkina Faso"}, {"BI", "Burundi"},
  {"KH", "Cambodia"}, {"CM", "Cameroon"}, {"CA", "Canada"}, {"CV", "Cape Verde"},
  {"CF", "Central African Rep."}, {"TD", "Chad"}, {"CL", "Chile"}, {"CN", "China"},
  {"CO", "Colombia"}, {"KM", "Comoros"}, {"CG", "Congo"}, {"CR", "Costa Rica"},
  {"HR", "Croatia"}, {"CU", "Cuba"}, {"CY", "Cyprus"}, {"CZ", "Czechia"},
  {"DK", "Denmark"}, {"DJ", "Djibouti"}, {"DM", "Dominica"}, {"DO", "Dominican Rep."},
  {"EC", "Ecuador"}, {"EG", "Egypt"}, {"SV", "El Salvador"}, {"GQ", "Equatorial Guinea"},
  {"ER", "Eritrea"}, {"EE", "Estonia"}, {"SZ", "Eswatini"}, {"ET", "Ethiopia"},
  {"FJ", "Fiji"}, {"FI", "Finland"}, {"FR", "France"}, {"GA", "Gabon"},
  {"GM", "Gambia"}, {"GE", "Georgia"}, {"DE", "Germany"}, {"GH", "Ghana"},
  {"GR", "Greece"}, {"GD", "Grenada"}, {"GT", "Guatemala"}, {"GN", "Guinea"},
  {"GW", "Guinea-Bissau"}, {"GY", "Guyana"}, {"HT", "Haiti"}, {"HN", "Honduras"},
  {"HK", "Hong Kong"}, {"HU", "Hungary"}, {"IS", "Iceland"}, {"IN", "India"},
  {"ID", "Indonesia"}, {"IR", "Iran"}, {"IQ", "Iraq"}, {"IE", "Ireland"},
  {"IL", "Israel"}, {"IT", "Italy"}, {"CI", "Ivory Coast"}, {"JM", "Jamaica"},
  {"JP", "Japan"}, {"JO", "Jordan"}, {"KZ", "Kazakhstan"}, {"KE", "Kenya"},
  {"KI", "Kiribati"}, {"KW", "Kuwait"}, {"KG", "Kyrgyzstan"}, {"LA", "Laos"},
  {"LV", "Latvia"}, {"LB", "Lebanon"}, {"LS", "Lesotho"}, {"LR", "Liberia"},
  {"LY", "Libya"}, {"LI", "Liechtenstein"}, {"LT", "Lithuania"}, {"LU", "Luxembourg"},
  {"MO", "Macau"}, {"MG", "Madagascar"}, {"MW", "Malawi"}, {"MY", "Malaysia"},
  {"MV", "Maldives"}, {"ML", "Mali"}, {"MT", "Malta"}, {"MH", "Marshall Islands"},
  {"MR", "Mauritania"}, {"MU", "Mauritius"}, {"MX", "Mexico"}, {"FM", "Micronesia"},
  {"MD", "Moldova"}, {"MC", "Monaco"}, {"MN", "Mongolia"}, {"ME", "Montenegro"},
  {"MA", "Morocco"}, {"MZ", "Mozambique"}, {"MM", "Myanmar"}, {"NA", "Namibia"},
  {"NR", "Nauru"}, {"NP", "Nepal"}, {"NL", "Netherlands"}, {"NZ", "New Zealand"},
  {"NI", "Nicaragua"}, {"NE", "Niger"}, {"NG", "Nigeria"}, {"KP", "North Korea"},
  {"MK", "North Macedonia"}, {"NO", "Norway"}, {"OM", "Oman"}, {"PK", "Pakistan"},
  {"PW", "Palau"}, {"PA", "Panama"}, {"PG", "Papua New Guinea"}, {"PY", "Paraguay"},
  {"PE", "Peru"}, {"PH", "Philippines"}, {"PL", "Poland"}, {"PT", "Portugal"},
  {"PR", "Puerto Rico"}, {"QA", "Qatar"}, {"RO", "Romania"}, {"RU", "Russia"},
  {"RW", "Rwanda"}, {"KN", "Saint Kitts & Nevis"}, {"LC", "Saint Lucia"}, {"WS", "Samoa"},
  {"SM", "San Marino"}, {"SA", "Saudi Arabia"}, {"SN", "Senegal"}, {"RS", "Serbia"},
  {"SC", "Seychelles"}, {"SL", "Sierra Leone"}, {"SG", "Singapore"}, {"SK", "Slovakia"},
  {"SI", "Slovenia"}, {"SB", "Solomon Islands"}, {"SO", "Somalia"}, {"ZA", "South Africa"},
  {"KR", "South Korea"}, {"SS", "South Sudan"}, {"ES", "Spain"}, {"LK", "Sri Lanka"},
  {"SD", "Sudan"}, {"SR", "Suriname"}, {"SE", "Sweden"}, {"CH", "Switzerland"},
  {"SY", "Syria"}, {"TW", "Taiwan"}, {"TJ", "Tajikistan"}, {"TZ", "Tanzania"},
  {"TH", "Thailand"}, {"TL", "Timor-Leste"}, {"TG", "Togo"}, {"TO", "Tonga"},
  {"TT", "Trinidad & Tobago"}, {"TN", "Tunisia"}, {"TR", "Turkey"}, {"TM", "Turkmenistan"},
  {"TV", "Tuvalu"}, {"UG", "Uganda"}, {"UA", "Ukraine"}, {"AE", "United Arab Emirates"},
  {"GB", "United Kingdom"}, {"US", "United States"}, {"UY", "Uruguay"}, {"UZ", "Uzbekistan"},
  {"VU", "Vanuatu"}, {"VE", "Venezuela"}, {"VN", "Vietnam"}, {"YE", "Yemen"},
  {"ZM", "Zambia"}, {"ZW", "Zimbabwe"},
}};

struct WifiCountryGroup {
  const char* label;
  char first;
  char last;
};

constexpr std::array<WifiCountryGroup, 6> kWifiCountryGroups = {{
  {"A-C", 'A', 'C'},
  {"D-G", 'D', 'G'},
  {"H-L", 'H', 'L'},
  {"M-P", 'M', 'P'},
  {"Q-S", 'Q', 'S'},
  {"T-Z", 'T', 'Z'},
}};

std::size_t countryGroupForCode(std::string_view code)
{
  for (const auto& entry : kWifiCountries) {
    if (code == entry.code) {
      const char initial = entry.name[0];
      for (std::size_t g = 0; g < kWifiCountryGroups.size(); ++g) {
        if (initial >= kWifiCountryGroups[g].first && initial <= kWifiCountryGroups[g].last) {
          return g;
        }
      }
    }
  }
  return 0;
}
constexpr std::array<std::uint32_t, 3> kAudioBlockSizes = {32, 64, 128};
constexpr std::array<const char*, 3> kAudioBlockTimes = {"0.67 ms", "1.33 ms", "2.67 ms"};

int wifiSignalBars(int dbm)
{
  if (dbm >= 0) return 0;
  if (dbm >= -52) return 4;
  if (dbm >= -62) return 3;
  if (dbm >= -74) return 2;
  return 1;
}

const char* wifiSignalQuality(int dbm)
{
  if (dbm >= 0) return "NO SIGNAL";
  if (dbm >= -52) return "EXCELLENT";
  if (dbm >= -62) return "GOOD";
  if (dbm >= -74) return "FAIR";
  return "WEAK";
}

std::string wifiBandLabel(int frequencyMhz)
{
  if (frequencyMhz >= 4900) return "5 GHz";
  if (frequencyMhz > 0) return "2.4 GHz";
  return {};
}

void drawWifiSignalMeter(lv_obj_t* parent, int x, int y, int litBars, std::uint32_t litColor)
{
  constexpr std::array<int, 4> kHeights = {10, 18, 26, 34};
  constexpr int kBarW = 10;
  constexpr int kBarGap = 5;
  constexpr int kTotalH = 34;
  for (int i = 0; i < 4; ++i) {
    const int h = kHeights[static_cast<std::size_t>(i)];
    lb::box(parent, x + i * (kBarW + kBarGap), y + kTotalH - h, kBarW, h,
            i < litBars ? litColor : plateHi);
  }
}

const char* updatePhaseMessage(const std::string& phase)
{
  if (phase == "downloading") return "Downloading update...";
  if (phase == "verifying") return "Verifying update...";
  if (phase == "staged") return "Preparing to restart...";
  if (phase == "restarting") return "Restarting Ardor...";
  if (phase == "validating") return "Validating the installation...";
  return nullptr;
}

void onSettingsClosed(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->closeSettings(*context->state);
}

void onSettingsSectionClicked(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->showSettingsSection(*context->state, context->index);
}

void onPaletteClicked(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->selectPalette(*context->state, context->index);
}

void onAudioBlockSizeSelected(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->selectAudioBlockSize(*context->state, context->index);
}

void onAudioBlockSizeApplied(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->applyAudioBlockSize(*context->state);
}

void onWifiFieldFocused(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  if (context->controlledObject) {
    lv_keyboard_set_textarea(context->controlledObject, lv_event_get_target_obj(event));
  }
}

void onWifiSaveClicked(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->saveWifiSettings(*context->state);
}

void onWifiPasswordVisibilityClicked(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->toggleWifiPassword();
}

void onWifiScanOpenClicked(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->openWifiScan(*context->state);
}

void onWifiRescanClicked(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->triggerWifiScan(*context->state);
}

void onWifiManualEditorClicked(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->openWifiEditor(*context->state, true);
}

void onWifiCountryPickerClicked(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->openWifiCountryPicker(*context->state);
}

void onWifiOverlayCloseClicked(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->closeWifiOverlay(*context->state);
}

void onWifiNetworkPicked(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->selectWifiScannedNetwork(*context->state, context->index);
}

void onWifiCountrySelected(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->selectWifiCountry(*context->state, context->index);
}

void onWifiCountryWorldSelected(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->selectWifiCountry(*context->state, kWifiCountries.size());
}

void onWifiCountryGroupSelected(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->selectWifiCountryGroup(*context->state, context->index);
}

void onWifiReconnectClicked(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->reconnectWifi(*context->state);
}

void onWifiForgetClicked(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->forgetWifi(*context->state);
}

void onWifiNextField(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->advanceWifiField();
}

void onMidiChannelAdjusted(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->adjustMidiChannel(*context->state, context->index == 0 ? -1 : 1);
}

void onMidiTunerCcAdjusted(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->adjustMidiTunerCc(*context->state, context->index == 0 ? -1 : 1);
}

void onSceneLayerChordToggled(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->toggleSceneLayerChord(*context->state);
}

void onExpressionEndpointCaptured(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->captureExpressionEndpoint(*context->state, context->index == 0);
}

void onUpdateCheckClicked(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->checkForUpdate(*context->state);
}

void onUpdateInstallClicked(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->installUpdate(*context->state);
}

void onBetaBuildsClicked(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->toggleBetaBuilds();
}

void onRebootClicked(lv_event_t* event)
{
  auto* context = static_cast<UiEventContext*>(lv_event_get_user_data(event));
  context->ui->rebootDevice();
}

} // namespace

struct LvglUi::UpdateWorker {
  std::mutex mutex;
  std::condition_variable cv;
  std::deque<std::function<void()>> queue;
  bool stopping = false;
  std::thread thread;

  UpdateWorker()
    : thread([this] { run(); })
  {
  }

  ~UpdateWorker()
  {
    {
      std::lock_guard lock(mutex);
      stopping = true;
      queue.clear();
    }
    cv.notify_one();
    if (thread.joinable()) thread.join();
  }

  void post(std::function<void()> task)
  {
    {
      std::lock_guard lock(mutex);
      queue.push_back(std::move(task));
    }
    cv.notify_one();
  }

  std::future<UpdateResult> enqueue(UpdateAction action, DeviceUpdateStatus status)
  {
    auto promise = std::make_shared<std::promise<UpdateResult>>();
    auto future = promise->get_future();
    post([action = std::move(action), status = std::move(status), promise]() mutable {
      UpdateResult result{std::move(status), {}, false};
      try {
        result.success = action && action(result.status, result.error);
      } catch (const std::exception& error) {
        result.error = error.what();
      } catch (...) {
        result.error = "Update request failed";
      }
      promise->set_value(std::move(result));
    });
    return future;
  }

private:
  void run()
  {
    for (;;) {
      std::function<void()> task;
      {
        std::unique_lock lock(mutex);
        cv.wait(lock, [this] { return stopping || !queue.empty(); });
        if (stopping) return;
        task = std::move(queue.front());
        queue.pop_front();
      }
      if (task) task();
    }
  }
};

LvglUi::LvglUi(UiActions actions)
  : actions_(std::move(actions))
{
}

LvglUi::~LvglUi() = default;

void LvglUi::rebuildSettingsView(UiState& state)
{
  if (!settingsLayer_) return;
  lv_obj_clean(settingsLayer_);
  contexts_.remove_if([](const UiEventContext& context) {
    return context.region == UiContextRegion::Settings;
  });
  contextRegion_ = UiContextRegion::Settings;
  renderSettingsView(settingsLayer_, state);
  contextRegion_ = UiContextRegion::None;
  settingsDirty_ = false;
}

void LvglUi::openSettings(UiState& state)
{
  if (actions_.openHostSettings) {
    actions_.openHostSettings();
    return;
  }
  settingsOpen_ = true;
  settingsSection_ = 0;
  updateInstallArmed_ = false;
  rebootArmed_ = false;
  wifiOverlay_ = WifiOverlay::None;
  wifiForgetArmed_ = false;
  wifiPasswordVisible_ = false;
  audioBlockSizeDraft_ = state.settings.audioBlockSize;
  settingsMessage_.clear();
  if (actions_.readUpdateStatus && !updateRequest_.valid()) {
    startUpdateRequest("status", actions_.readUpdateStatus);
  }
  nextWifiPoll_ = {};
  settingsDirty_ = true;
}

void LvglUi::closeSettings(UiState&)
{
  settingsOpen_ = false;
  updateInstallArmed_ = false;
  rebootArmed_ = false;
  wifiOverlay_ = WifiOverlay::None;
  wifiForgetArmed_ = false;
  settingsMessage_.clear();
  wifiPasswordVisible_ = false;
  settingsDirty_ = true;
}

void LvglUi::showSettingsSection(UiState&, std::size_t section)
{
  settingsSection_ = std::min(section, kSettingsSections.size() - 1);
  updateInstallArmed_ = false;
  rebootArmed_ = false;
  wifiOverlay_ = WifiOverlay::None;
  wifiForgetArmed_ = false;
  settingsMessage_.clear();
  wifiPasswordVisible_ = false;
  if (settingsSection_ == kWifiSection) nextWifiPoll_ = {};
  settingsDirty_ = true;
}

std::future<LvglUi::UpdateResult> LvglUi::requestUpdate(UpdateAction action)
{
  if (!updateWorker_) {
    updateWorker_ = std::make_unique<UpdateWorker>();
  }
  return updateWorker_->enqueue(std::move(action), updateStatus_);
}

void LvglUi::startUpdateRequest(std::string kind, UpdateAction action)
{
  if (updateRequest_.valid() || !action) return;
  // An older poll may finish after this request changes the update state.
  updateStatusPollSuperseded_ = true;
  updateRequestKind_ = std::move(kind);
  updateRequest_ = requestUpdate(std::move(action));
  settingsDirty_ = true;
}

void LvglUi::pollUpdateRequest()
{
  if (updateRequest_.valid()
      && updateRequest_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    auto result = updateRequest_.get();
    // A status read may fail briefly while Manager restarts. Keep the last
    // known installation state and retry, without touching LVGL on the worker.
    if (result.success) updateStatus_ = std::move(result.status);
    settingsMessageIsError_ = !result.success;
    if (!result.success) {
      settingsMessage_ = result.error.empty() ? "Could not contact update service" : result.error;
    } else if (updateRequestKind_ == "reboot") {
      settingsMessage_ = "Rebooting the pedal...";
    } else if (updateRequestKind_ == "beta") {
      settingsMessage_ = updateStatus_.betaEnabled ? "Beta builds enabled" : "Beta builds disabled";
    } else if (!updateStatus_.errorMessage.empty()) {
      settingsMessage_ = updateStatus_.errorMessage;
      settingsMessageIsError_ = true;
    } else if (updateRequestKind_ == "check") {
      settingsMessage_ = updateStatus_.availableVersion.empty()
        ? "This pedal is up to date" : "A new Ardor release is available";
    } else if (updateRequestKind_ == "install") {
      settingsMessage_ = "Update started - keep the pedal powered";
    } else if (updateStatus_.state == "succeeded") {
      settingsMessage_ = "Update installed successfully";
    }
    nextUpdatePoll_ = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    settingsDirty_ = true;
  }
  if (updateStatusPoll_.valid()
      && updateStatusPoll_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    auto result = updateStatusPoll_.get();
    if (!updateStatusPollSuperseded_ && result.success && result.status != updateStatus_) {
      const bool wasInstalling = updatePhaseMessage(updateStatus_.state) != nullptr;
      updateStatus_ = std::move(result.status);
      if (settingsOpen_ && (settingsSection_ == kUpdatesSection || settingsSection_ == kAdvancedSection)) {
        if (settingsSection_ == kUpdatesSection && (wasInstalling || !updateStatus_.errorMessage.empty())) {
          settingsMessage_ = updateStatus_.state == "succeeded"
            ? "Update installed successfully" : updateStatus_.errorMessage;
          settingsMessageIsError_ = !updateStatus_.errorMessage.empty();
        }
        settingsDirty_ = true;
      }
    }
  }

  const auto now = std::chrono::steady_clock::now();
  if (actions_.readUpdateStatus && !updateRequest_.valid() && !updateStatusPoll_.valid()
      && now >= nextUpdatePoll_) {
    updateStatusPollSuperseded_ = false;
    updateStatusPoll_ = requestUpdate(actions_.readUpdateStatus);
    nextUpdatePoll_ = now + std::chrono::seconds(1);
  }
}

void LvglUi::buildUpdateOverlay(lv_obj_t* canvas)
{
  constexpr int width = 660;
  updateOverlay_ = lb::createOverlay(canvas);
  auto* dialog = lb::createDialog(updateOverlay_, width, 220, "UPDATING ARDOR");
  lb::dialogBody(dialog, "Keep the pedal powered until the update finishes.", width);
  updatePhaseLabel_ = lb::textLabel(dialog, lb::type::itemTitle, "", text,
                                   lb::kDialogInset - 1, 150);
  syncUpdateOverlay();
}

void LvglUi::syncUpdateOverlay()
{
  if (!updateOverlay_) return;
  const char* phase = updateRequest_.valid() && updateRequestKind_ == "install"
    ? "Starting update..." : updatePhaseMessage(updateStatus_.state);
  if (phase) {
    if (std::string_view(lv_label_get_text(updatePhaseLabel_)) != phase) {
      lv_label_set_text(updatePhaseLabel_, phase);
    }
    if (lv_obj_has_flag(updateOverlay_, LV_OBJ_FLAG_HIDDEN)) {
      lv_obj_remove_flag(updateOverlay_, LV_OBJ_FLAG_HIDDEN);
    }
    if (lv_obj_get_child(lv_obj_get_parent(updateOverlay_), -1) != updateOverlay_) {
      lv_obj_move_foreground(updateOverlay_);
    }
  } else if (!lv_obj_has_flag(updateOverlay_, LV_OBJ_FLAG_HIDDEN)) {
    lv_obj_add_flag(updateOverlay_, LV_OBJ_FLAG_HIDDEN);
  }
}

void LvglUi::checkForUpdate(UiState&)
{
  if (updateRequest_.valid() || updatePhaseMessage(updateStatus_.state)
      || updateStatus_.state == "rebooting") return;
  updateInstallArmed_ = false;
  settingsMessage_ = "Checking for updates...";
  settingsMessageIsError_ = false;
  startUpdateRequest("check", actions_.checkForUpdate);
}

void LvglUi::installUpdate(UiState&)
{
  if (updateRequest_.valid() || updateStatus_.state != "available"
      || updateStatus_.availableVersion.empty() || updateStatus_.reflashRequired) return;
  if (!updateInstallArmed_) {
    updateInstallArmed_ = true;
    settingsMessage_ = "Audio will mute and the pedal will restart. Tap confirm to continue.";
    settingsMessageIsError_ = false;
    settingsDirty_ = true;
    return;
  }
  updateInstallArmed_ = false;
  const auto action = actions_.installUpdate;
  const auto version = updateStatus_.availableVersion;
  startUpdateRequest("install", [action, version](DeviceUpdateStatus& status, std::string& error) {
    return action && action(version, status, error);
  });
}

void LvglUi::toggleBetaBuilds()
{
  if (!actions_.setBetaEnabled || !updateStatus_.enabled || updateRequest_.valid()
      || updatePhaseMessage(updateStatus_.state) || updateStatus_.state == "rebooting") return;
  const auto action = actions_.setBetaEnabled;
  const bool enabled = !updateStatus_.betaEnabled;
  rebootArmed_ = false;
  settingsMessage_.clear();
  startUpdateRequest("beta", [action, enabled](DeviceUpdateStatus& status, std::string& error) {
    return action(enabled, status, error);
  });
}

void LvglUi::rebootDevice()
{
  if (!actions_.rebootDevice || updateRequest_.valid()
      || updatePhaseMessage(updateStatus_.state) || updateStatus_.state == "rebooting") return;
  if (!rebootArmed_) {
    rebootArmed_ = true;
    settingsMessage_ = "Audio will stop. Save any changes before rebooting.";
    settingsMessageIsError_ = false;
    settingsDirty_ = true;
    return;
  }
  rebootArmed_ = false;
  settingsMessage_.clear();
  startUpdateRequest("reboot", actions_.rebootDevice);
}

void LvglUi::selectAudioBlockSize(UiState&, std::size_t optionIndex)
{
  if (optionIndex >= kAudioBlockSizes.size()) return;
  audioBlockSizeDraft_ = kAudioBlockSizes[optionIndex];
  settingsMessage_.clear();
  settingsDirty_ = true;
}

void LvglUi::applyAudioBlockSize(UiState& state)
{
  if (audioBlockSizeDraft_ == state.settings.audioBlockSize) {
    settingsMessage_ = "This buffer size is already active";
    settingsMessageIsError_ = false;
    settingsDirty_ = true;
    return;
  }
  std::string error;
  if (actions_.saveAudioBlockSize
      && actions_.saveAudioBlockSize(audioBlockSizeDraft_, error)) {
    state.settings.audioBlockSize = audioBlockSizeDraft_;
    settingsMessage_ = "Buffer saved - restarting audio";
    settingsMessageIsError_ = false;
    invalidate(UiChange::Header | UiChange::Telemetry);
  } else {
    settingsMessage_ = error.empty() ? "Could not save audio buffer" : error;
    settingsMessageIsError_ = true;
  }
  settingsDirty_ = true;
}

void LvglUi::adjustMidiChannel(UiState& state, int delta)
{
  state.settings.midiChannel = std::clamp(state.settings.midiChannel + delta, -1, 15);
  std::string error;
  if (actions_.saveControlInputSettings
      && actions_.saveControlInputSettings(state.settings, error)) {
    settingsMessage_ = "MIDI channel saved and applied";
    settingsMessageIsError_ = false;
  } else {
    settingsMessage_ = error.empty() ? "Could not save MIDI channel" : error;
    settingsMessageIsError_ = true;
  }
  settingsDirty_ = true;
}

void LvglUi::adjustMidiTunerCc(UiState& state, int delta)
{
  state.settings.midiTunerCc = std::clamp(state.settings.midiTunerCc + delta, 0, 127);
  std::string error;
  if (actions_.saveControlInputSettings
      && actions_.saveControlInputSettings(state.settings, error)) {
    settingsMessage_ = "Tuner CC saved and applied";
    settingsMessageIsError_ = false;
  } else {
    settingsMessage_ = error.empty() ? "Could not save tuner CC" : error;
    settingsMessageIsError_ = true;
  }
  settingsDirty_ = true;
}

void LvglUi::toggleSceneLayerChord(UiState& state)
{
  const bool previous = state.settings.sceneLayerChordEnabled;
  state.settings.sceneLayerChordEnabled = !previous;
  std::string error;
  if (actions_.saveControlInputSettings
      && actions_.saveControlInputSettings(state.settings, error)) {
    settingsMessage_ = state.settings.sceneLayerChordEnabled
      ? "Scene layer chord enabled" : "Scene layer chord disabled";
    settingsMessageIsError_ = false;
  } else {
    state.settings.sceneLayerChordEnabled = previous;
    settingsMessage_ = error.empty() ? "Could not save scene layer chord" : error;
    settingsMessageIsError_ = true;
  }
  settingsDirty_ = true;
}

void LvglUi::captureExpressionEndpoint(UiState& state, bool heel)
{
  if (!state.controlInputs.expressionRawKnown) {
    settingsMessage_ = "No expression pedal reading is available";
    settingsMessageIsError_ = true;
    settingsDirty_ = true;
    return;
  }
  const int previous = heel ? state.settings.expressionMinimumRaw
                            : state.settings.expressionMaximumRaw;
  if (heel) state.settings.expressionMinimumRaw = state.controlInputs.expressionRaw;
  else state.settings.expressionMaximumRaw = state.controlInputs.expressionRaw;
  if (state.settings.expressionMaximumRaw <= state.settings.expressionMinimumRaw) {
    if (heel) state.settings.expressionMinimumRaw = previous;
    else state.settings.expressionMaximumRaw = previous;
    settingsMessage_ = "Toe must read higher than heel";
    settingsMessageIsError_ = true;
    settingsDirty_ = true;
    return;
  }
  std::string error;
  if (actions_.saveControlInputSettings
      && actions_.saveControlInputSettings(state.settings, error)) {
    settingsMessage_ = std::string(heel ? "Heel" : "Toe") + " position captured";
    settingsMessageIsError_ = false;
  } else {
    settingsMessage_ = error.empty() ? "Could not save expression calibration" : error;
    settingsMessageIsError_ = true;
  }
  settingsDirty_ = true;
}

void LvglUi::selectPalette(UiState& state, std::size_t paletteIndex)
{
  if (paletteIndex >= kPalettes.size()) return;
  const auto selected = kPalettes[paletteIndex].second;
  state.settings.paletteId = selected;
  setPalette(selected);
  std::string error;
  if (actions_.savePalette && !actions_.savePalette(selected, error)) {
    settingsMessage_ = "Palette changed, but could not be saved: " + error;
    settingsMessageIsError_ = true;
  } else {
    settingsMessage_ = "Palette saved";
    settingsMessageIsError_ = false;
  }
  viewsInitialized_ = false;
}

void LvglUi::pollWifiRequests(UiState& state)
{
  if (wifiActionRequest_.valid()
      && wifiActionRequest_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    auto result = wifiActionRequest_.get();
    if (result.success) {
      wifiStatus_ = std::move(result.status);
      wifiStatus_.known = true;
      state.settings.wifiConfigured = wifiStatus_.configured;
      state.settings.wifiSSID = wifiStatus_.ssid;
      if (!wifiStatus_.country.empty()) state.settings.wifiCountry = wifiStatus_.country;
      settingsMessage_ = wifiActionKind_ == "forget"
        ? "Saved Wi-Fi credentials removed"
        : "Reconnecting Wi-Fi...";
      settingsMessageIsError_ = false;
    } else {
      settingsMessage_ = result.error.empty() ? "Wi-Fi request failed" : result.error;
      settingsMessageIsError_ = true;
    }
    nextWifiPoll_ = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    if (settingsOpen_ && settingsSection_ == kWifiSection && wifiOverlay_ == WifiOverlay::None) {
      settingsDirty_ = true;
    }
  }

  if (wifiScanRequest_.valid()
      && wifiScanRequest_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    auto result = wifiScanRequest_.get();
    wifiScanInFlight_ = false;
    if (result.success) {
      wifiScannedNetworks_ = std::move(result.networks);
    } else {
      settingsMessage_ = result.error.empty() ? "Could not scan Wi-Fi networks" : result.error;
      settingsMessageIsError_ = true;
    }
    if (settingsOpen_ && settingsSection_ == kWifiSection && wifiOverlay_ == WifiOverlay::Scan) {
      settingsDirty_ = true;
    }
  }

  if (wifiStatusPoll_.valid()
      && wifiStatusPoll_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    auto result = wifiStatusPoll_.get();
    if (result.success) {
      result.status.known = true;
      const bool changed = result.status != wifiStatus_;
      wifiStatus_ = std::move(result.status);
      if (wifiStatus_.configured && !wifiStatus_.ssid.empty()) {
        state.settings.wifiConfigured = true;
        state.settings.wifiSSID = wifiStatus_.ssid;
      }
      if (!wifiStatus_.country.empty()) state.settings.wifiCountry = wifiStatus_.country;
      if (changed && settingsOpen_ && settingsSection_ == kWifiSection
          && wifiOverlay_ == WifiOverlay::None) {
        settingsDirty_ = true;
      }
    }
  }

  const auto now = std::chrono::steady_clock::now();
  if (settingsOpen_ && settingsSection_ == kWifiSection && actions_.readWifiStatus
      && !wifiStatusPoll_.valid() && !wifiActionRequest_.valid() && now >= nextWifiPoll_) {
    if (!updateWorker_) updateWorker_ = std::make_unique<UpdateWorker>();
    auto action = actions_.readWifiStatus;
    auto promise = std::make_shared<std::promise<WifiStatusResult>>();
    wifiStatusPoll_ = promise->get_future();
    updateWorker_->post([action = std::move(action), promise]() mutable {
      WifiStatusResult result{};
      try {
        result.success = action && action(result.status, result.error);
      } catch (const std::exception& error) {
        result.error = error.what();
      } catch (...) {
        result.error = "Wi-Fi status request failed";
      }
      promise->set_value(std::move(result));
    });
    nextWifiPoll_ = now + std::chrono::seconds(2);
  }
}

void LvglUi::openWifiScan(UiState& state)
{
  wifiForgetArmed_ = false;
  wifiOverlay_ = WifiOverlay::Scan;
  settingsMessage_.clear();
  triggerWifiScan(state);
  settingsDirty_ = true;
}

void LvglUi::triggerWifiScan(UiState&)
{
  if (!actions_.scanWifiNetworks || wifiScanRequest_.valid()) return;
  if (!updateWorker_) updateWorker_ = std::make_unique<UpdateWorker>();
  wifiScanInFlight_ = true;
  auto action = actions_.scanWifiNetworks;
  auto promise = std::make_shared<std::promise<WifiScanResult>>();
  wifiScanRequest_ = promise->get_future();
  updateWorker_->post([action = std::move(action), promise]() mutable {
    WifiScanResult result{};
    try {
      result.success = action && action(result.networks, result.error);
    } catch (const std::exception& error) {
      result.error = error.what();
    } catch (...) {
      result.error = "Wi-Fi scan failed";
    }
    promise->set_value(std::move(result));
  });
  settingsDirty_ = true;
}

void LvglUi::openWifiEditor(UiState& state, bool manual)
{
  wifiForgetArmed_ = false;
  wifiEditorPickedNetwork_ = !manual;
  if (manual) {
    wifiDraftSsid_ = state.settings.wifiSSID;
    wifiDraftPassword_.clear();
  }
  wifiPasswordVisible_ = false;
  wifiOverlay_ = WifiOverlay::Editor;
  settingsMessage_.clear();
  settingsDirty_ = true;
}

void LvglUi::openWifiCountryPicker(UiState& state)
{
  wifiForgetArmed_ = false;
  const std::string active = !state.settings.wifiCountry.empty()
    ? state.settings.wifiCountry : wifiStatus_.country;
  wifiCountryGroup_ = countryGroupForCode(active);
  wifiOverlay_ = WifiOverlay::Country;
  settingsMessage_.clear();
  settingsDirty_ = true;
}

void LvglUi::selectWifiCountryGroup(UiState&, std::size_t group)
{
  if (group >= kWifiCountryGroups.size()) return;
  wifiCountryGroup_ = group;
  settingsDirty_ = true;
}

void LvglUi::closeWifiOverlay(UiState&)
{
  wifiOverlay_ = WifiOverlay::None;
  wifiPasswordVisible_ = false;
  settingsDirty_ = true;
}

void LvglUi::selectWifiScannedNetwork(UiState&, std::size_t index)
{
  if (index >= wifiScannedNetworks_.size()) return;
  wifiDraftSsid_ = wifiScannedNetworks_[index].ssid;
  wifiDraftPassword_.clear();
  wifiEditorPickedNetwork_ = true;
  wifiPasswordVisible_ = false;
  wifiOverlay_ = WifiOverlay::Editor;
  settingsMessage_.clear();
  settingsDirty_ = true;
}

void LvglUi::selectWifiCountry(UiState& state, std::size_t index)
{
  const std::string chosen = index < kWifiCountries.size() ? kWifiCountries[index].code : "00";
  state.settings.wifiCountry = chosen;
  wifiStatus_.country = chosen;
  wifiOverlay_ = WifiOverlay::None;
  if (state.settings.wifiConfigured && actions_.saveWifiSettings) {
    std::string error;
    if (actions_.saveWifiSettings(state.settings.wifiSSID, "", chosen, error)) {
      wifiStatus_.status = "connecting";
      settingsMessage_ = "Region set to " + chosen + " - reconnecting";
      settingsMessageIsError_ = false;
    } else {
      settingsMessage_ = error.empty() ? "Could not update Wi-Fi region" : error;
      settingsMessageIsError_ = true;
    }
  } else {
    settingsMessage_ = "Wi-Fi region set to " + chosen;
    settingsMessageIsError_ = false;
  }
  settingsDirty_ = true;
}

void LvglUi::reconnectWifi(UiState&)
{
  wifiForgetArmed_ = false;
  if (!actions_.reconnectWifi || wifiActionRequest_.valid()) {
    wifiStatus_.status = "connecting";
    settingsMessage_ = "Reconnecting Wi-Fi...";
    settingsMessageIsError_ = false;
    settingsDirty_ = true;
    return;
  }
  if (!updateWorker_) updateWorker_ = std::make_unique<UpdateWorker>();
  wifiActionKind_ = "reconnect";
  wifiStatus_.status = "connecting";
  settingsMessage_ = "Reconnecting Wi-Fi...";
  settingsMessageIsError_ = false;
  auto action = actions_.reconnectWifi;
  auto promise = std::make_shared<std::promise<WifiStatusResult>>();
  wifiActionRequest_ = promise->get_future();
  updateWorker_->post([action = std::move(action), promise]() mutable {
    WifiStatusResult result{};
    try {
      result.success = action && action(result.status, result.error);
    } catch (const std::exception& error) {
      result.error = error.what();
    } catch (...) {
      result.error = "Wi-Fi reconnect failed";
    }
    promise->set_value(std::move(result));
  });
  settingsDirty_ = true;
}

void LvglUi::forgetWifi(UiState& state)
{
  if (!wifiForgetArmed_) {
    wifiForgetArmed_ = true;
    settingsMessage_ = "Tap Confirm Forget to remove saved Wi-Fi credentials";
    settingsMessageIsError_ = false;
    settingsDirty_ = true;
    return;
  }
  wifiForgetArmed_ = false;
  if (!actions_.forgetWifi) {
    state.settings.wifiConfigured = false;
    state.settings.wifiSSID.clear();
    wifiStatus_.configured = false;
    wifiStatus_.ssid.clear();
    wifiStatus_.ipAddress.clear();
    wifiStatus_.status = "disconnected";
    settingsMessage_ = "Saved Wi-Fi credentials removed";
    settingsMessageIsError_ = false;
    settingsDirty_ = true;
    return;
  }
  if (wifiActionRequest_.valid()) return;
  if (!updateWorker_) updateWorker_ = std::make_unique<UpdateWorker>();
  wifiActionKind_ = "forget";
  auto action = actions_.forgetWifi;
  auto promise = std::make_shared<std::promise<WifiStatusResult>>();
  wifiActionRequest_ = promise->get_future();
  updateWorker_->post([action = std::move(action), promise]() mutable {
    WifiStatusResult result{};
    try {
      result.success = action && action(result.status, result.error);
    } catch (const std::exception& error) {
      result.error = error.what();
    } catch (...) {
      result.error = "Could not forget Wi-Fi";
    }
    promise->set_value(std::move(result));
  });
  settingsDirty_ = true;
}

void LvglUi::advanceWifiField()
{
  if (!wifiKeyboard_ || !wifiSSIDField_ || !wifiPasswordField_) return;
  lv_obj_t* current = lv_keyboard_get_textarea(wifiKeyboard_);
  lv_obj_t* next = (current == wifiSSIDField_) ? wifiPasswordField_ : wifiSSIDField_;
  lv_obj_remove_state(current, LV_STATE_FOCUSED);
  lv_obj_add_state(next, LV_STATE_FOCUSED);
  lv_keyboard_set_textarea(wifiKeyboard_, next);
}

void LvglUi::setWifiStatusForTesting(const DeviceWifiStatus& status)
{
  wifiStatus_ = status;
  wifiStatus_.known = true;
  settingsDirty_ = true;
}

void LvglUi::setWifiScannedNetworksForTesting(std::vector<WifiScannedNetwork> networks)
{
  wifiScannedNetworks_ = std::move(networks);
  wifiScanInFlight_ = false;
  settingsDirty_ = true;
}

void LvglUi::saveWifiSettings(UiState& state)
{
  if (!wifiSSIDField_ || !wifiPasswordField_) return;
  const std::string ssid = lv_textarea_get_text(wifiSSIDField_);
  const std::string password = lv_textarea_get_text(wifiPasswordField_);
  const std::string country = state.settings.wifiCountry.empty() ? "00" : state.settings.wifiCountry;
  wifiDraftSsid_ = ssid;
  wifiDraftPassword_ = password;
  std::string error;
  if (!actions_.saveWifiSettings) {
    error = "Wi-Fi service is unavailable";
  } else if (actions_.saveWifiSettings(ssid, password, country, error)) {
    state.settings.wifiConfigured = true;
    state.settings.wifiSSID = ssid;
    state.settings.wifiCountry = country;
    wifiStatus_.configured = true;
    wifiStatus_.ssid = ssid;
    wifiStatus_.country = country;
    wifiStatus_.status = "connecting";
    wifiStatus_.ipAddress.clear();
    wifiStatus_.known = true;
    wifiOverlay_ = WifiOverlay::None;
    settingsMessage_ = "Wi-Fi saved - reconnecting now";
    settingsMessageIsError_ = false;
    wifiPasswordVisible_ = false;
    nextWifiPoll_ = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    settingsDirty_ = true;
    return;
  }
  settingsMessage_ = error.empty() ? "Could not save Wi-Fi" : error;
  settingsMessageIsError_ = true;
  settingsDirty_ = true;
}

void LvglUi::toggleWifiPassword()
{
  if (!wifiPasswordField_) return;
  wifiPasswordVisible_ = !wifiPasswordVisible_;
  lv_textarea_set_password_mode(wifiPasswordField_, !wifiPasswordVisible_);
  if (wifiPasswordToggleButton_) {
    lb::setButtonText(wifiPasswordToggleButton_, wifiPasswordVisible_ ? "HIDE" : "SHOW");
    lv_obj_set_style_border_color(wifiPasswordToggleButton_,
      lv_color_hex(wifiPasswordVisible_ ? text : rule), 0);
    if (lv_obj_t* lbl = lb::buttonLabel(wifiPasswordToggleButton_)) {
      lv_obj_set_style_text_color(lbl, lv_color_hex(wifiPasswordVisible_ ? text : muted), 0);
    }
  }
}

void LvglUi::renderSettingsView(lv_obj_t* root, UiState& state)
{
  wifiSSIDField_ = nullptr;
  wifiPasswordField_ = nullptr;
  wifiKeyboard_ = nullptr;
  wifiPasswordToggleButton_ = nullptr;
  if (!settingsOpen_) {
    lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  lv_obj_remove_flag(root, LV_OBJ_FLAG_HIDDEN);

  lb::box(root, 0, 0, kDesignWidth, kDesignHeight, bg);
  lb::header(root);
  lb::textLabel(root, lb::type::headerTitle, "SETUP", text, 28, 9);
  lb::textLabel(root, lb::type::headerSub, "PEDAL PREFERENCES AND CONNECTIVITY", muted,
                28 + lb::textWidth(lb::type::headerTitle, "SETUP") + 20, 13);

  // Live Wi-Fi summary pill in header right when Wi-Fi state is known or configured.
  {
    const bool configured = wifiStatus_.known ? wifiStatus_.configured : state.settings.wifiConfigured;
    const bool connected = wifiStatus_.known && wifiStatus_.status == "connected"
      && !wifiStatus_.ipAddress.empty();
    const bool connecting = wifiStatus_.known && wifiStatus_.status == "connecting";
    if (wifiStatus_.known || configured) {
      const std::string pillText = connected ? wifiStatus_.ipAddress
        : (connecting ? "CONNECTING..." : (configured ? "OFFLINE" : "NOT CONFIGURED"));
      const std::uint32_t dotColor = connected ? palette().family[3]
        : (connecting ? warning : (configured ? dangerText : disabled));
      const int textW = lb::textWidth(lb::type::headerRight, pillText);
      const int rightX = kDesignWidth - lb::kGutter - textW;
      lb::box(root, rightX - 20, 27, 10, 10, dotColor);
      lb::textLabel(root, lb::type::headerRight, pillText, muted, rightX, 17);
    }
  }

  for (std::size_t i = 0; i < kSettingsSections.size(); ++i) {
    lv_obj_t* section = lb::button(root, kSettingsSections[i],
      i == settingsSection_ ? lb::ButtonKind::Primary : lb::ButtonKind::Normal,
      lb::kGutter, kSettingsNavTop + static_cast<int>(i) * (lb::kButtonHeight + lb::kGap),
      kSettingsNavWidth);
    lv_obj_add_event_cb(section, onSettingsSectionClicked, LV_EVENT_PRESSED,
                        remember(state, i));
  }

  lv_obj_t* activeWifiOverlay = nullptr;
  lv_obj_t* content = lb::box(root, kSettingsContentX, kSettingsContentY, kSettingsContentWidth,
                              kSettingsContentHeight, panel, rule, 1);
  lv_obj_add_flag(content, LV_OBJ_FLAG_CLICKABLE);
  const int inner = kSettingsContentWidth - 2 - 2 * kSettingsPad;
  const auto heading = [&](const std::string& title, const std::string& description) {
    lb::textLabel(content, lb::type::drawerTitle, uppercase(title), text, kSettingsPad, 22);
    lv_obj_t* body = lb::textLabel(content, lb::type::itemSubtitle, description, muted,
                                   kSettingsPad, 66);
    lv_obj_set_width(body, inner);
    lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
  };
  // A ground card with a ruled frame and a small-caps legend.
  const auto card = [&](int x, int y, int width, int height, const std::string& title) {
    lv_obj_t* result = lb::box(content, x, y, width, height, bg, rule, 1);
    if (!title.empty()) lb::textLabel(result, lb::type::controlLabel, uppercase(title), muted, 19, 14);
    return result;
  };
  const auto selectCard = [](lv_obj_t* object, bool selected) {
    lv_obj_set_style_border_width(object, selected ? 3 : 1, 0);
    lv_obj_set_style_border_color(object, lv_color_hex(selected ? text : rule), 0);
    lv_obj_set_style_bg_color(object, lv_color_hex(selected ? plateHi : bg), 0);
  };

  if (settingsSection_ == 0) {
    heading("Panel palette",
            "Each named palette keeps the plate, lettering, LIVE lamp and family colours in balance.");
    const int tileWidth = (inner - 3 * lb::kGap) / 4;
    for (std::size_t i = 0; i < kPalettes.size(); ++i) {
      const int x = kSettingsPad + static_cast<int>(i) * (tileWidth + lb::kGap);
      const bool selected = state.settings.paletteId == kPalettes[i].second;
      const auto& candidate = palette(kPalettes[i].second);
      lv_obj_t* choice = lv_button_create(content);
      lv_obj_remove_style_all(choice);
      lv_obj_set_pos(choice, x, 110);
      lv_obj_set_size(choice, tileWidth, 166);
      lv_obj_set_style_bg_opa(choice, LV_OPA_COVER, 0);
      lv_obj_set_style_bg_color(choice, lv_color_hex(candidate.plate), 0);
      lb::setBorder(choice, selected ? text : rule, selected ? 3 : 1);
      const int border = selected ? 3 : 1;
      // Swatch: the candidate's plate, its lamp as a flooded bar, and its
      // six family colours as a chain strip.
      lb::box(choice, 16 - border, 16 - border, tileWidth - 32, 56, candidate.plate2, candidate.rule, 1);
      lb::box(choice, 16 - border, 16 - border, 56, 56, candidate.lamp);
      const int familyWidth = (tileWidth - 32 - 5 * 4) / 6;
      for (int family = 0; family < 6; ++family) {
        lb::box(choice, 16 - border + family * (familyWidth + 4), 84 - border, familyWidth, 16,
                candidate.family[family]);
      }
      lv_obj_t* name = lb::textLabel(choice, lb::type::footswitch, uppercase(kPalettes[i].first),
                                     candidate.engrave, 16 - border, 118 - border);
      lv_obj_remove_flag(name, LV_OBJ_FLAG_CLICKABLE);
      for (uint32_t child = 0; child < lv_obj_get_child_count(choice); ++child) {
        lv_obj_remove_flag(lv_obj_get_child(choice, static_cast<int32_t>(child)), LV_OBJ_FLAG_CLICKABLE);
      }
      lv_obj_add_event_cb(choice, onPaletteClicked, LV_EVENT_PRESSED, remember(state, i));
    }

    lv_obj_t* preview = card(kSettingsPad, 296, inner, 130, "");
    lv_obj_t* live = lb::box(preview, 19, 24, lb::textWidth(lb::type::liveTag, "LIVE") + 24, 37, lamp);
    lb::textLabel(live, lb::type::liveTag, "LIVE", lampInk, 12, 2);
    lv_obj_t* note = lb::textLabel(preview, lb::type::itemSubtitle,
      "Reserved for the running preset, the recording loop track and the selected parameter.",
      muted, 19, 78);
    lv_obj_set_width(note, inner - 40);
  } else if (settingsSection_ == kWifiSection) {
    const bool configured = wifiStatus_.known ? wifiStatus_.configured : state.settings.wifiConfigured;
    const std::string activeSsid = !wifiStatus_.ssid.empty() ? wifiStatus_.ssid : state.settings.wifiSSID;
    const std::string country = !state.settings.wifiCountry.empty() ? state.settings.wifiCountry
      : (!wifiStatus_.country.empty() ? wifiStatus_.country : "00");
    const bool connected = wifiStatus_.known && wifiStatus_.status == "connected"
      && !wifiStatus_.ipAddress.empty();
    const bool connecting = wifiStatus_.known && wifiStatus_.status == "connecting";
    const bool failed = configured && wifiStatus_.known && !connected && !connecting;

    const std::string subtitle = connected
      ? "Live status from wlan0. Scan the QR code or open the URL on the same network."
      : connecting
      ? "Associating with the access point and requesting a DHCP lease."
      : failed
      ? "Saved credentials could not join the network."
      : "Connect Ardor to Wi-Fi for the web Manager, preset sync, and software updates.";
    lb::textLabel(content, lb::type::drawerTitle, "WI-FI", text, kSettingsPad, 16);
    lv_obj_t* sub = lb::textLabel(content, lb::type::controlUnit, subtitle, muted, kSettingsPad, 56);
    lv_obj_set_width(sub, inner - 230);
    lv_label_set_long_mode(sub, LV_LABEL_LONG_MODE_DOTS);

    // Status badge (top-right of Wi-Fi plate).
    const std::string badgeText = connected ? "CONNECTED"
      : connecting ? "CONNECTING..."
      : failed ? "CONNECTION FAILED"
      : configured ? "SAVED" : "NOT CONFIGURED";
    const std::uint32_t badgeColor = connected ? palette().family[3]
      : connecting ? warning
      : failed ? dangerText : muted;
    const std::uint32_t badgeBorder = connected ? palette().family[3]
      : connecting ? warning
      : failed ? dangerRule : rule;
    const int badgeW = lb::textWidth(lb::type::filter, badgeText) + 46;
    lv_obj_t* badge = lb::box(content, kSettingsPad + inner - badgeW, 18, badgeW, 40,
                              bg, badgeBorder, 1);
    lb::box(badge, 14, 14, 10, 10, badgeColor);
    lb::textLabel(badge, lb::type::filter, badgeText, badgeColor, 32, 6);

    const int bodyTop = 94;
    const int actionY = kSettingsContentHeight - 2 - 20 - lb::kButtonHeight;

    if (connected) {
      constexpr int kQrCardW = 236;
      const int leftW = inner - kQrCardW - lb::kGap;

      // Hero network card (left top).
      lv_obj_t* hero = card(kSettingsPad, bodyTop, leftW, 114, "Connected network");
      lv_obj_t* ssidLabel = lb::textLabel(hero, lb::type::drawerTitle,
        activeSsid.empty() ? "WI-FI" : activeSsid, text, 19, 40);
      lv_obj_set_width(ssidLabel, leftW - 180);
      lv_label_set_long_mode(ssidLabel, LV_LABEL_LONG_MODE_DOTS);

      std::string meta;
      if (!wifiStatus_.security.empty()) meta += wifiStatus_.security + "  \xC2\xB7  ";
      const std::string band = wifiBandLabel(wifiStatus_.frequencyMhz);
      if (!band.empty()) meta += band + "  \xC2\xB7  ";
      meta += "Region " + country;
      lb::textLabel(hero, lb::type::itemSubtitle, meta, muted, 19, 82);

      const int bars = wifiStatus_.signalDbm < 0 ? wifiSignalBars(wifiStatus_.signalDbm) : 3;
      drawWifiSignalMeter(hero, leftW - 2 - 20 - 55, 22, bars, palette().family[3]);
      const std::string sigText = wifiStatus_.signalDbm < 0
        ? (std::string(wifiSignalQuality(wifiStatus_.signalDbm)) + " (" + std::to_string(wifiStatus_.signalDbm) + " dBm)")
        : "SIGNAL OK";
      lb::textLabel(hero, lb::type::footer, uppercase(sigText), muted,
        leftW - 2 - 20 - lb::textWidth(lb::type::footer, uppercase(sigText)), 72);

      // IP Address & Manager URL card (left bottom).
      const int ipY = bodyTop + 114 + 10;
      const int ipH = actionY - 14 - ipY;
      lv_obj_t* ipCard = card(kSettingsPad, ipY, leftW, ipH, "IP address");
      lb::textLabel(ipCard, lb::type::add, wifiStatus_.ipAddress, text, 19, 36);
      lb::textLabel(ipCard, lb::type::itemSubtitle, "DHCP  \xC2\xB7  wlan0", muted,
        leftW - 2 - 19 - lb::textWidth(lb::type::itemSubtitle, "DHCP  \xC2\xB7  wlan0"), 46);
      lb::box(ipCard, 19, 80, leftW - 2 - 38, 1, rule);
      lb::textLabel(ipCard, lb::type::controlLabel, "ARDOR MANAGER", muted, 19, 90);
      const std::string managerUrl = "http://" + wifiStatus_.ipAddress + ":8080";
      lv_obj_t* urlLbl = lb::textLabel(ipCard, lb::type::plus, managerUrl, text, 19, 114);
      lv_obj_set_width(urlLbl, leftW - 40);
      lv_label_set_long_mode(urlLbl, LV_LABEL_LONG_MODE_DOTS);
      lb::textLabel(ipCard, lb::type::itemSubtitle, "Also reachable at http://ardor.local:8080",
                    muted, 19, 148);

      // Right QR code card.
      const int qrH = actionY - 14 - bodyTop;
      lv_obj_t* qrCard = lb::box(content, kSettingsPad + leftW + lb::kGap, bodyTop, kQrCardW, qrH,
                                 bg, rule, 1);
      lb::centeredText(qrCard, lb::type::subtitle, "OPEN MANAGER", muted, 0, 12, kQrCardW - 2, 24);
      lv_obj_t* qrPlate = lb::box(qrCard, (kQrCardW - 2 - 172) / 2, 52, 172, 172, text);
#if LV_USE_QRCODE
      lv_obj_t* qr = lv_qrcode_create(qrPlate);
      lv_qrcode_set_size(qr, 152);
      lv_qrcode_set_dark_color(qr, lv_color_hex(bg));
      lv_qrcode_set_light_color(qr, lv_color_hex(text));
      lv_qrcode_update(qr, managerUrl.c_str(), static_cast<uint32_t>(managerUrl.size()));
      lv_obj_center(qr);
#else
      lb::centeredText(qrPlate, lb::type::subtitle, "QR", bg, 0, 0, 172, 172);
#endif
      lb::centeredText(qrCard, lb::type::footer, "SCAN ON SAME WI-FI", muted,
                       0, qrH - 42, kQrCardW - 2, 24);
    } else {
      // Non-connected states: full-width hero + diagnostics/status card.
      lv_obj_t* hero = card(kSettingsPad, bodyTop, inner, 118,
                            connecting ? "Joining network" : (configured ? "Saved network" : "Network"));
      const std::string heroTitle = configured && !activeSsid.empty()
        ? activeSsid : "No Wi-Fi network saved";
      lb::textLabel(hero, lb::type::drawerTitle, heroTitle,
                    configured ? text : disabled, 19, 42);
      const std::string heroMeta = (connecting ? "Authenticating" : (configured ? "No active link" : "wlan0 idle"))
        + std::string("  \xC2\xB7  Region ") + country;
      lb::textLabel(hero, lb::type::itemSubtitle, heroMeta, muted, 19, 86);
      drawWifiSignalMeter(hero, inner - 2 - 22 - 55, 24, connecting ? 1 : 0, warning);
      const std::string sigCaption = connecting ? "WAITING FOR LINK" : (configured ? "NO LINK" : "OFFLINE");
      lb::textLabel(hero, lb::type::footer, sigCaption, muted,
        inner - 2 - 22 - lb::textWidth(lb::type::footer, sigCaption), 74);

      const int infoY = bodyTop + 118 + 12;
      const int infoH = actionY - 14 - infoY;
      if (failed) {
        lv_obj_t* errCard = lb::box(content, kSettingsPad, infoY, inner, infoH, bg, dangerRule, 1);
        lb::textLabel(errCard, lb::type::itemTitle,
          uppercase("Could not authenticate with \"" + activeSsid + "\""), dangerText, 20, 20);
        lv_obj_t* errBody = lb::textLabel(errCard, lb::type::controlUnit,
          "Check the password or make sure the network is in range, then tap Retry or Change Network.",
          muted, 20, 62);
        lv_obj_set_width(errBody, inner - 44);
        lv_label_set_long_mode(errBody, LV_LABEL_LONG_WRAP);
      } else {
        lv_obj_t* ipCard = card(kSettingsPad, infoY, inner, infoH, "IP address");
        lb::textLabel(ipCard, lb::type::add, connecting ? "---.---.---.---" : "Not connected",
                      disabled, 19, 46);
        lv_obj_t* ipNote = lb::textLabel(ipCard, lb::type::controlUnit,
          connecting
            ? "Waiting for DHCP lease on wlan0... The Manager URL and QR code appear once connected."
            : "Tap Connect to Wi-Fi to scan nearby networks or enter an SSID manually.",
          muted, 19, 92);
        lv_obj_set_width(ipNote, inner - 44);
        lv_label_set_long_mode(ipNote, LV_LABEL_LONG_WRAP);
      }
    }

    // Bottom action row.
    int leftX = kSettingsPad;
    if (configured) {
      const std::string recLabel = failed ? "Retry" : "Reconnect";
      const int recW = lb::buttonWidth(recLabel);
      lv_obj_t* reconnect = lb::button(content, recLabel, lb::ButtonKind::Normal, leftX, actionY, recW);
      lv_obj_add_event_cb(reconnect, onWifiReconnectClicked, LV_EVENT_CLICKED, remember(state));
      leftX += recW + lb::kGap;
    }
    const std::string regionLabel = "Region: " + country;
    const int regionW = lb::buttonWidth(regionLabel);
    lv_obj_t* regionBtn = lb::button(content, regionLabel, lb::ButtonKind::Normal, leftX, actionY, regionW);
    lv_obj_add_event_cb(regionBtn, onWifiCountryPickerClicked, LV_EVENT_CLICKED, remember(state));
    leftX += regionW + lb::kGap;

    if (configured) {
      const std::string forgetLabel = wifiForgetArmed_ ? "Confirm forget" : "Forget";
      const int forgetW = lb::buttonWidth(forgetLabel);
      lv_obj_t* forget = lb::button(content, forgetLabel, lb::ButtonKind::Danger, leftX, actionY, forgetW);
      lv_obj_add_event_cb(forget, onWifiForgetClicked, LV_EVENT_CLICKED, remember(state));
    }

    const std::string changeLabel = configured ? "Change network" : "Connect to Wi-Fi";
    const int changeW = lb::buttonWidth(changeLabel);
    lv_obj_t* changeBtn = lb::button(content, changeLabel, lb::ButtonKind::Primary,
                                     kSettingsPad + inner - changeW, actionY, changeW);
    lv_obj_add_event_cb(changeBtn, onWifiScanOpenClicked, LV_EVENT_CLICKED, remember(state));

    // Full-screen / modal overlays for Scan, Country Picker, and Keyboard Editor.
    if (wifiOverlay_ == WifiOverlay::Scan) {
      constexpr int kSheetW = 1232;
      constexpr int kSheetH = 672;
      constexpr int kInset = lb::kDialogInset;
      lv_obj_t* overlay = lb::createOverlay(root);
      activeWifiOverlay = overlay;
      lv_obj_t* sheet = lb::createDialog(overlay, kSheetW, kSheetH, "SELECT WI-FI NETWORK");
      const std::string scanSub = wifiScanInFlight_
        ? "Scanning wlan0..."
        : (wifiScannedNetworks_.empty()
            ? "No networks found - tap Rescan or enter an SSID manually."
            : std::to_string(wifiScannedNetworks_.size())
              + (wifiScannedNetworks_.size() == 1 ? " network found on wlan0" : " networks found on wlan0"));
      lb::textLabel(sheet, lb::type::controlUnit, scanSub, muted, kInset - 1, 68);

      const int cancelW = lb::buttonWidth("Cancel");
      const int manualW = lb::buttonWidth("Enter SSID manually");
      const int rescanW = lb::buttonWidth("Rescan");
      int btnX = kSheetW - 2 - kInset - cancelW;
      lv_obj_t* cancelBtn = lb::button(sheet, "Cancel", lb::ButtonKind::Normal, btnX, 24, cancelW);
      lv_obj_add_event_cb(cancelBtn, onWifiOverlayCloseClicked, LV_EVENT_CLICKED, remember(state));
      btnX -= lb::kGap + manualW;
      lv_obj_t* manualBtn = lb::button(sheet, "Enter SSID manually", lb::ButtonKind::Normal,
                                       btnX, 24, manualW);
      lv_obj_add_event_cb(manualBtn, onWifiManualEditorClicked, LV_EVENT_CLICKED, remember(state));
      btnX -= lb::kGap + rescanW;
      lv_obj_t* rescanBtn = lb::button(sheet, "Rescan", lb::ButtonKind::Normal, btnX, 24, rescanW);
      lv_obj_add_event_cb(rescanBtn, onWifiRescanClicked, LV_EVENT_CLICKED, remember(state));

      const int listW = kSheetW - 2 - 2 * kInset;
      const int listH = kSheetH - 2 - 114 - kInset;
      lv_obj_t* list = lv_obj_create(sheet);
      lv_obj_remove_style_all(list);
      lv_obj_set_pos(list, kInset - 1, 114);
      lv_obj_set_size(list, listW, listH);
      lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
      lv_obj_set_style_pad_row(list, 10, 0);
      lv_obj_set_scroll_dir(list, LV_DIR_VER);

      if (wifiScannedNetworks_.empty()) {
        lv_obj_t* emptyBox = lb::box(list, 0, 0, listW, 120, bg, rule, 1);
        lb::centeredText(emptyBox, lb::type::itemTitle,
          wifiScanInFlight_ ? "SCANNING NEARBY NETWORKS..." : "NO NETWORKS REPORTED",
          muted, 0, 0, listW, 120);
      } else {
        for (std::size_t i = 0; i < wifiScannedNetworks_.size(); ++i) {
          const auto& net = wifiScannedNetworks_[i];
          const bool isCurrent = connected && net.ssid == activeSsid;
          lv_obj_t* row = lv_button_create(list);
          lv_obj_remove_style_all(row);
          lv_obj_set_size(row, listW, 76);
          lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
          lv_obj_set_style_bg_color(row, lv_color_hex(bg), 0);
          lv_obj_set_style_bg_color(row, lv_color_hex(plateHi), LV_STATE_PRESSED);
          lb::setBorder(row, isCurrent ? palette().family[3] : rule, 1);
          lv_obj_add_event_cb(row, onWifiNetworkPicked, LV_EVENT_CLICKED, remember(state, i));

          lv_obj_t* nameLbl = lb::textLabel(row, lb::type::headerTitle, net.ssid, text, 22, 16);
          lv_obj_remove_flag(nameLbl, LV_OBJ_FLAG_CLICKABLE);

          std::string tagText = net.security.empty() ? "WPA2" : net.security;
          const std::string band = wifiBandLabel(net.frequencyMhz);
          if (!band.empty()) tagText += "  \xC2\xB7  " + band;
          const int tagX = 22 + std::min(lb::textWidth(lb::type::headerTitle, net.ssid), 480) + 18;
          lv_obj_t* tagLbl = lb::textLabel(row, lb::type::footer, uppercase(tagText), muted, tagX, 26);
          lv_obj_remove_flag(tagLbl, LV_OBJ_FLAG_CLICKABLE);

          if (isCurrent) {
            const int curX = tagX + lb::textWidth(lb::type::footer, uppercase(tagText)) + 16;
            lv_obj_t* curLbl = lb::textLabel(row, lb::type::footer, "CONNECTED",
                                             palette().family[3], curX, 26);
            lv_obj_remove_flag(curLbl, LV_OBJ_FLAG_CLICKABLE);
          }

          const std::string joinText = isCurrent ? "EDIT" : "JOIN";
          const int joinX = listW - 24 - lb::textWidth(lb::type::filter, joinText);
          lv_obj_t* joinLbl = lb::textLabel(row, lb::type::filter, joinText, text, joinX, 24);
          lv_obj_remove_flag(joinLbl, LV_OBJ_FLAG_CLICKABLE);

          const int meterX = joinX - 24 - 55;
          drawWifiSignalMeter(row, meterX, 20, wifiSignalBars(net.signalDbm), palette().family[3]);

          const std::string dbmText = std::to_string(net.signalDbm) + " dBm";
          lv_obj_t* dbmLbl = lb::textLabel(row, lb::type::itemSubtitle, dbmText, muted,
            meterX - 20 - lb::textWidth(lb::type::itemSubtitle, dbmText), 26);
          lv_obj_remove_flag(dbmLbl, LV_OBJ_FLAG_CLICKABLE);
        }
      }
    } else if (wifiOverlay_ == WifiOverlay::Country) {
      constexpr int kPickerW = 960;
      constexpr int kPickerH = 600;
      constexpr int kInset = lb::kDialogInset;
      lv_obj_t* overlay = lb::createOverlay(root);
      activeWifiOverlay = overlay;
      lv_obj_t* dialog = lb::createDialog(overlay, kPickerW, kPickerH, "WI-FI REGION");
      lb::textLabel(dialog, lb::type::controlUnit,
                    "Alphabetical ISO 3166-1 regulatory domains for wlan0 (2.4 / 5 GHz).",
                    muted, kInset - 1, 68);
      const int closeW = lb::buttonWidth("Close");
      const int worldW = lb::buttonWidth("World (00)");
      lv_obj_t* closeBtn = lb::button(dialog, "Close", lb::ButtonKind::Normal,
                                      kPickerW - 2 - kInset - closeW, 24, closeW);
      lv_obj_add_event_cb(closeBtn, onWifiOverlayCloseClicked, LV_EVENT_CLICKED, remember(state));
      lv_obj_t* worldBtn = lb::button(dialog, "World (00)",
        country == "00" ? lb::ButtonKind::Primary : lb::ButtonKind::Normal,
        kPickerW - 2 - kInset - closeW - lb::kGap - worldW, 24, worldW);
      lv_obj_add_event_cb(worldBtn, onWifiCountryWorldSelected, LV_EVENT_CLICKED, remember(state));

      // Alphabetical quick-jump tabs (A-C, D-G, H-L, M-P, Q-S, T-Z).
      const int gridW = kPickerW - 2 - 2 * kInset;
      const int tabW = (gridW - static_cast<int>(kWifiCountryGroups.size() - 1) * lb::kGap)
        / static_cast<int>(kWifiCountryGroups.size());
      for (std::size_t g = 0; g < kWifiCountryGroups.size(); ++g) {
        const bool active = g == wifiCountryGroup_;
        lv_obj_t* tab = lb::button(dialog, kWifiCountryGroups[g].label,
          active ? lb::ButtonKind::Primary : lb::ButtonKind::Normal,
          kInset - 1 + static_cast<int>(g) * (tabW + lb::kGap), 108, tabW, 48, lb::type::filter);
        lv_obj_add_event_cb(tab, onWifiCountryGroupSelected, LV_EVENT_CLICKED, remember(state, g));
      }

      // Scrollable 3-column grid for the active alphabetical group.
      const int listTop = 172;
      const int listH = kPickerH - 2 - listTop - kInset;
      lv_obj_t* scroller = lv_obj_create(dialog);
      lv_obj_remove_style_all(scroller);
      lv_obj_set_pos(scroller, kInset - 1, listTop);
      lv_obj_set_size(scroller, gridW, listH);
      lv_obj_set_scroll_dir(scroller, LV_DIR_VER);

      const auto& group = kWifiCountryGroups[std::min(wifiCountryGroup_, kWifiCountryGroups.size() - 1)];
      const int tileW = (gridW - 2 * lb::kGap) / 3;
      const int tileH = 76;
      int slot = 0;
      for (std::size_t i = 0; i < kWifiCountries.size(); ++i) {
        const char initial = kWifiCountries[i].name[0];
        if (initial < group.first || initial > group.last) continue;
        const int col = slot % 3;
        const int row = slot / 3;
        ++slot;
        const bool selected = country == kWifiCountries[i].code;
        lv_obj_t* tile = lv_button_create(scroller);
        lv_obj_remove_style_all(tile);
        lv_obj_set_pos(tile, col * (tileW + lb::kGap), row * (tileH + lb::kGap));
        lv_obj_set_size(tile, tileW, tileH);
        lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
        selectCard(tile, selected);
        const int border = selected ? 3 : 1;
        lv_obj_t* codeLbl = lb::textLabel(tile, lb::type::itemTitle, kWifiCountries[i].code,
                                          text, 16 - border, 10 - border);
        lv_obj_t* nameLbl = lb::textLabel(tile, lb::type::itemSubtitle, kWifiCountries[i].name,
                                          muted, 16 - border, 44 - border);
        lv_obj_set_width(nameLbl, tileW - 32);
        lv_label_set_long_mode(nameLbl, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_remove_flag(codeLbl, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(nameLbl, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(tile, onWifiCountrySelected, LV_EVENT_CLICKED, remember(state, i));
      }
    } else if (wifiOverlay_ == WifiOverlay::Editor) {
      constexpr int kSheetW = 1232;
      constexpr int kSheetH = 672;
      constexpr int kInset = lb::kDialogInset;
      lv_obj_t* overlay = lb::createOverlay(root);
      activeWifiOverlay = overlay;
      const std::string sheetTitle = wifiEditorPickedNetwork_ && !wifiDraftSsid_.empty()
        ? ("JOIN " + uppercase(wifiDraftSsid_)) : "CONNECT TO WI-FI";
      lv_obj_t* sheet = lb::createDialog(overlay, kSheetW, kSheetH, sheetTitle);
      const std::string hint = wifiEditorPickedNetwork_
        ? ("Region " + country + "  \xC2\xB7  Enter password, or tap SSID to edit.")
        : ("Region " + country + "  \xC2\xB7  Leave password blank to keep the saved key.");
      lb::textLabel(sheet, lb::type::controlUnit, hint, muted, kInset - 1, 68);

      const int connectW = lb::buttonWidth("Connect");
      const int backW = lb::buttonWidth("Networks");
      lv_obj_t* connectBtn = lb::button(sheet, "Connect", lb::ButtonKind::Primary,
                                        kSheetW - 2 - kInset - connectW, 24, connectW);
      lv_obj_add_event_cb(connectBtn, onWifiSaveClicked, LV_EVENT_CLICKED, remember(state));
      lv_obj_t* backBtn = lb::button(sheet, "Networks", lb::ButtonKind::Normal,
                                     kSheetW - 2 - kInset - connectW - lb::kGap - backW, 24, backW);
      lv_obj_add_event_cb(backBtn, onWifiScanOpenClicked, LV_EVENT_CLICKED, remember(state));

      const int fullW = kSheetW - 2 - 2 * kInset;
      const int ssidW = (fullW - 16) * 46 / 100;
      const int passW = fullW - 16 - ssidW;
      const int labelY = 104;
      const int fieldY = 132;

      lb::textLabel(sheet, lb::type::controlLabel, "NETWORK NAME (SSID)", muted, kInset - 1, labelY);
      wifiSSIDField_ = lv_textarea_create(sheet);
      lv_obj_set_pos(wifiSSIDField_, kInset - 1, fieldY);
      lv_obj_set_size(wifiSSIDField_, ssidW, 64);
      lv_textarea_set_one_line(wifiSSIDField_, true);
      lv_textarea_set_max_length(wifiSSIDField_, 32);
      lv_textarea_set_placeholder_text(wifiSSIDField_, "Wi-Fi network name");
      lv_textarea_set_text(wifiSSIDField_, wifiDraftSsid_.c_str());
      lb::styleField(wifiSSIDField_);

      const int passX = kInset - 1 + ssidW + 16;
      lb::textLabel(sheet, lb::type::controlLabel, "PASSWORD", muted, passX, labelY);
      wifiPasswordField_ = lv_textarea_create(sheet);
      lv_obj_set_pos(wifiPasswordField_, passX, fieldY);
      lv_obj_set_size(wifiPasswordField_, passW, 64);
      lv_textarea_set_one_line(wifiPasswordField_, true);
      lv_textarea_set_max_length(wifiPasswordField_, 64);
      lv_textarea_set_placeholder_text(wifiPasswordField_,
        configured && !wifiEditorPickedNetwork_ ? "Leave blank to keep current" : "8 characters minimum");
      lv_textarea_set_text(wifiPasswordField_, wifiDraftPassword_.c_str());
      lv_textarea_set_password_mode(wifiPasswordField_, !wifiPasswordVisible_);
      lb::styleField(wifiPasswordField_);
      lv_obj_set_style_pad_right(wifiPasswordField_, 108, 0);

      wifiPasswordToggleButton_ = lb::button(sheet, wifiPasswordVisible_ ? "HIDE" : "SHOW",
        lb::ButtonKind::Normal, passX + passW - 96, fieldY + 10, 86, 44, lb::type::subtitleBold);
      lv_obj_set_style_border_color(wifiPasswordToggleButton_,
        lv_color_hex(wifiPasswordVisible_ ? text : rule), 0);
      if (lv_obj_t* lbl = lb::buttonLabel(wifiPasswordToggleButton_)) {
        lv_obj_set_style_text_color(lbl, lv_color_hex(wifiPasswordVisible_ ? text : muted), 0);
      }
      lv_obj_add_event_cb(wifiPasswordToggleButton_, onWifiPasswordVisibilityClicked,
                          LV_EVENT_CLICKED, remember(state));

      if (!settingsMessage_.empty() && settingsMessageIsError_) {
        lb::textLabel(sheet, lb::type::legend, uppercase(settingsMessage_), dangerText,
                      kInset - 1, 204);
      }

      const int kbdY = 232;
      wifiKeyboard_ = lv_keyboard_create(sheet);
      lv_obj_set_size(wifiKeyboard_, fullW, kSheetH - 2 - kbdY - 26);
      lv_obj_align(wifiKeyboard_, LV_ALIGN_TOP_LEFT, kInset - 1, kbdY);
      lb::styleKeyboard(wifiKeyboard_, true, "CONNECT");
      lv_obj_add_event_cb(wifiKeyboard_, onWifiSaveClicked, LV_EVENT_READY, remember(state));
      lv_obj_add_event_cb(wifiKeyboard_, onWifiNextField, lb::keyboardNextEvent(), remember(state));

      for (lv_obj_t* field : {wifiSSIDField_, wifiPasswordField_}) {
        auto* context = remember(state);
        context->controlledObject = wifiKeyboard_;
        lv_obj_add_event_cb(field, onWifiFieldFocused, LV_EVENT_FOCUSED, context);
        lv_obj_add_event_cb(field, onWifiFieldFocused, LV_EVENT_CLICKED, context);
      }
      lv_obj_t* initialFocus = wifiEditorPickedNetwork_ ? wifiPasswordField_ : wifiSSIDField_;
      lv_obj_add_state(initialFocus, LV_STATE_FOCUSED);
      lv_keyboard_set_textarea(wifiKeyboard_, initialFocus);
    }
  } else if (settingsSection_ == 2) {
    heading("Audio", "Choose how much audio the engine processes at once.");
    const int choiceWidth = (inner - 2 * lb::kGap) / 3;
    for (std::size_t i = 0; i < kAudioBlockSizes.size(); ++i) {
      const bool selected = audioBlockSizeDraft_ == kAudioBlockSizes[i];
      lv_obj_t* choice = lv_button_create(content);
      lv_obj_remove_style_all(choice);
      lv_obj_set_pos(choice, kSettingsPad + static_cast<int>(i) * (choiceWidth + lb::kGap), 110);
      lv_obj_set_size(choice, choiceWidth, 132);
      lv_obj_set_style_bg_opa(choice, LV_OPA_COVER, 0);
      selectCard(choice, selected);
      const int border = selected ? 3 : 1;
      lv_obj_t* sizeLabel = lb::textLabel(choice, lb::type::controlValue,
                                          std::to_string(kAudioBlockSizes[i]), text,
                                          20 - border, 18 - border);
      lv_obj_t* unit = lb::textLabel(choice, lb::type::controlUnit, "samples", muted,
        20 - border + lb::textWidth(lb::type::controlValue, std::to_string(kAudioBlockSizes[i])) + 6,
        48 - border);
      lv_obj_t* timeLabel = lb::textLabel(choice, lb::type::controlLabel,
                                          uppercase(std::string(kAudioBlockTimes[i]) + " block time"),
                                          selected ? text : muted, 20 - border, 92 - border);
      for (lv_obj_t* child : {sizeLabel, unit, timeLabel}) lv_obj_remove_flag(child, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_add_event_cb(choice, onAudioBlockSizeSelected, LV_EVENT_PRESSED,
                          remember(state, i));
    }

    lv_obj_t* explanation = card(kSettingsPad, 262, inner, 112, "Latency and stability");
    lv_obj_t* detail = lb::textLabel(explanation, lb::type::itemSubtitle,
      "Smaller blocks respond sooner but leave less DSP time. If audio crackles, choose 64 or 128 samples.",
      muted, 19, 50);
    lv_obj_set_width(detail, inner - 40);
    lv_label_set_long_mode(detail, LV_LABEL_LONG_WRAP);

    lv_obj_t* footnote = lb::textLabel(content, lb::type::itemSubtitle,
      "Block time excludes audio-interface and driver delay; it is not total round-trip latency.",
      disabled, kSettingsPad, 394);
    lv_obj_set_width(footnote, inner);

    const std::string applyLegend = "Apply & restart audio";
    const int applyWidth = lb::buttonWidth(applyLegend);
    lv_obj_t* apply = lb::button(content, applyLegend, lb::ButtonKind::Primary,
                                 kSettingsPad + inner - applyWidth,
                                 kSettingsContentHeight - 2 - kSettingsPad - lb::kButtonHeight,
                                 applyWidth);
    if (audioBlockSizeDraft_ == state.settings.audioBlockSize) {
      lv_obj_add_state(apply, LV_STATE_DISABLED);
    }
    lv_obj_add_event_cb(apply, onAudioBlockSizeApplied, LV_EVENT_PRESSED, remember(state));
  } else if (settingsSection_ == 3) {
    heading("Control I/O", "MIDI over 3.5 mm TRS Type A and expression-pedal calibration.");

    const int stepperWidth = (inner - lb::kGap) / 2;
    const auto makeStepper = [&](const std::string& title, const std::string& value, int x,
                                 lv_event_cb_t callback) {
      lv_obj_t* stepper = card(x, 110, stepperWidth, 120, title);
      const int buttonY = 120 - 2 - 16 - lb::kButtonHeight + 4;
      // Child order: title, minus, value, plus.
      lv_obj_t* minus = lb::button(stepper, "-", lb::ButtonKind::Normal, 19, buttonY - 4, 72,
                                   lb::kButtonHeight, lb::type::stepButton);
      lv_obj_add_event_cb(minus, callback, LV_EVENT_CLICKED, remember(state, 0));
      const std::string legend = uppercase(value);
      lb::centeredText(stepper, lb::type::contextValueSmall, legend, text, 19 + 72, buttonY - 4,
                       stepperWidth - 2 - 38 - 144, lb::kButtonHeight);
      lv_obj_t* plus = lb::button(stepper, "+", lb::ButtonKind::Normal,
                                  stepperWidth - 2 - 19 - 72, buttonY - 4, 72, lb::kButtonHeight,
                                  lb::type::stepButton);
      lv_obj_add_event_cb(plus, callback, LV_EVENT_CLICKED, remember(state, 1));
    };

    const std::string channel = state.settings.midiChannel < 0
      ? "Omni" : "Channel " + std::to_string(state.settings.midiChannel + 1);
    makeStepper("MIDI receive channel", channel, kSettingsPad, onMidiChannelAdjusted);
    makeStepper("Tuner on/off CC", "CC " + std::to_string(state.settings.midiTunerCc),
                kSettingsPad + stepperWidth + lb::kGap, onMidiTunerCcAdjusted);

    lv_obj_t* expression = card(kSettingsPad, 242, inner, 238, "Expression pedal");
    const std::string liveRaw = state.controlInputs.expressionRawKnown
      ? "LIVE ADC  " + std::to_string(state.controlInputs.expressionRaw)
      : "LIVE ADC  --";
    lb::textLabel(expression, lb::type::controlTag, liveRaw,
                  state.controlInputs.expressionConnected ? palette().family[3] : disabled,
                  inner - 2 - 19 - lb::textWidth(lb::type::controlTag, liveRaw), 16);
    lb::textLabel(expression, lb::type::itemSubtitle,
                  "Move to heel, capture; then move to toe and capture.", muted, 19, 46);
    const int endpointWidth = (inner - 2 - 38 - lb::kGap) / 2;
    const auto endpoint = [&](const char* name, int raw, bool heel, int x) {
      lv_obj_t* capture = lb::button(expression,
        std::string("Capture ") + name + ":  " + std::to_string(raw), lb::ButtonKind::Normal,
        x, 80, endpointWidth);
      lv_obj_add_event_cb(capture, onExpressionEndpointCaptured, LV_EVENT_CLICKED,
                          remember(state, heel ? 0 : 1));
    };
    endpoint("heel", state.settings.expressionMinimumRaw, true, 19);
    endpoint("toe", state.settings.expressionMaximumRaw, false, 19 + endpointWidth + lb::kGap);
    lv_obj_t* sceneChord = lb::button(expression,
      std::string("Scene layer chord:  ") + (state.settings.sceneLayerChordEnabled ? "On" : "Off"),
      lb::ButtonKind::Normal, 19, 152, endpointWidth);
    lv_obj_add_event_cb(sceneChord, onSceneLayerChordToggled, LV_EVENT_CLICKED,
                        remember(state));
    lv_obj_t* stored = lb::textLabel(expression, lb::type::itemSubtitle,
      "Calibration is stored globally; parameter assignment is stored per preset.", disabled,
      19 + endpointWidth + lb::kGap, 170);
    lv_obj_set_width(stored, endpointWidth);
    lv_label_set_long_mode(stored, LV_LABEL_LONG_WRAP);
  } else if (settingsSection_ == kAdvancedSection) {
    lb::textLabel(content, lb::type::drawerTitle, "ADVANCED", text, kSettingsPad, 22);
    const bool busy = updateRequest_.valid() || updatePhaseMessage(updateStatus_.state)
      || updateStatus_.state == "rebooting";
    auto* betaCard = card(kSettingsPad, 88, inner, 148, "Beta builds");
    auto* betaText = lb::textLabel(betaCard, lb::type::itemSubtitle,
      "Include prereleases when checking for updates.", muted, 19, 52);
    lv_obj_set_width(betaText, inner - 215);
    lv_label_set_long_mode(betaText, LV_LABEL_LONG_WRAP);
    auto* beta = lb::button(betaCard, updateStatus_.betaEnabled ? "Enabled" : "Disabled",
      updateStatus_.betaEnabled ? lb::ButtonKind::Primary : lb::ButtonKind::Normal,
      inner - 177, 42, 156);
    lv_obj_add_event_cb(beta, onBetaBuildsClicked, LV_EVENT_PRESSED, remember(state));
    if (busy || !updateStatus_.enabled || !actions_.setBetaEnabled) {
      lv_obj_add_state(beta, LV_STATE_DISABLED);
    }

    auto* rebootCard = card(kSettingsPad, 248, inner, 148, "Power");
    auto* rebootText = lb::textLabel(rebootCard, lb::type::itemSubtitle,
      "Restart the pedal and interrupt audio briefly.", muted, 19, 52);
    lv_obj_set_width(rebootText, inner - 250);
    lv_label_set_long_mode(rebootText, LV_LABEL_LONG_WRAP);
    auto* reboot = lb::button(rebootCard, rebootArmed_ ? "Confirm reboot" : "Reboot pedal",
      rebootArmed_ ? lb::ButtonKind::Primary : lb::ButtonKind::Normal,
      inner - 215, 42, 194);
    lv_obj_add_event_cb(reboot, onRebootClicked, LV_EVENT_PRESSED, remember(state));
    if (busy || !actions_.rebootDevice) lv_obj_add_state(reboot, LV_STATE_DISABLED);
  } else {
    heading("Device software", updateStatus_.betaEnabled
      ? "Check for stable releases and beta builds."
      : "Check for stable releases.");

    const int versionWidth = (inner - lb::kGap) / 2;
    const auto versionCard = [&](const char* title, const std::string& value, int x) {
      lv_obj_t* result = card(x, 110, versionWidth, 104, title);
      lb::textLabel(result, lb::type::contextValueSmall,
                    uppercase(value.empty() ? "Unknown" : value), value.empty() ? disabled : text,
                    19, 50);
    };
    versionCard("Installed version", updateStatus_.installedVersion, kSettingsPad);
    versionCard("Base image", updateStatus_.baseVersion, kSettingsPad + versionWidth + lb::kGap);

    lv_obj_t* release = card(kSettingsPad, 226, inner, 150, "");
    const bool updateInProgress = updatePhaseMessage(updateStatus_.state) != nullptr;
    std::string releaseTitle;
    std::string releaseDetail;
    std::uint32_t detailColor = muted;
    if (!updateStatus_.enabled) {
      releaseTitle = "Updates require a bootstrap image";
      releaseDetail = "Flash an OTA-capable Ardor image before installing releases here.";
    } else if (updateInProgress) {
      releaseTitle = "Update in progress";
      releaseDetail = "Keep the pedal powered. Audio and Manager may disconnect during restart.";
    } else if (!updateStatus_.availableVersion.empty()) {
      releaseTitle = "Ardor " + updateStatus_.availableVersion
        + (updateStatus_.availablePrerelease ? " Beta" : "");
      releaseDetail = updateStatus_.reflashRequired
        ? (updateStatus_.incompatibility.empty() ? "This release requires reflashing the SD card."
                                                : updateStatus_.incompatibility)
        : "Compatible signed application update. Presets, assets and settings are preserved.";
      if (updateStatus_.reflashRequired) detailColor = dangerText;
    } else {
      releaseTitle = "No update check yet";
      releaseDetail = "Updates are manual. Nothing downloads or installs until you choose it.";
    }
    lb::textLabel(release, lb::type::itemTitle, uppercase(releaseTitle), text, 19, 18);
    lv_obj_t* releaseBody = lb::textLabel(release, lb::type::itemSubtitle, releaseDetail,
                                          detailColor, 19, 58);
    lv_obj_set_width(releaseBody, inner - 40);
    lv_label_set_long_mode(releaseBody, LV_LABEL_LONG_WRAP);

    const int actionY = kSettingsContentHeight - 2 - kSettingsPad - lb::kButtonHeight;
    lv_obj_t* check = lb::button(content, "Check for updates", lb::ButtonKind::Normal,
                                 kSettingsPad, actionY);
    lv_obj_add_event_cb(check, onUpdateCheckClicked, LV_EVENT_PRESSED, remember(state));
    if (!updateStatus_.enabled || !actions_.checkForUpdate || updateRequest_.valid() || updateInProgress || updateStatus_.state == "rebooting") lv_obj_add_state(check, LV_STATE_DISABLED);

    if (!updateStatus_.availableVersion.empty() && !updateStatus_.reflashRequired
        && updateStatus_.state == "available" && !updateRequest_.valid()) {
      const std::string installLegend = updateInstallArmed_ ? "Confirm install" : "Install & restart";
      const int installWidth = lb::buttonWidth("Install & restart");
      lv_obj_t* install = lb::button(content, installLegend, lb::ButtonKind::Primary,
                                     kSettingsPad + inner - installWidth, actionY, installWidth);
      lv_obj_add_event_cb(install, onUpdateInstallClicked, LV_EVENT_PRESSED, remember(state));
    }
  }

  if (!settingsMessage_.empty()) {
    lv_obj_t* message = lb::textLabel(root, lb::type::legend, uppercase(settingsMessage_),
                                      settingsMessageIsError_ ? dangerText : text, 0, 653);
    lv_obj_set_width(message, 700);
    lv_obj_set_x(message, kDesignWidth - lb::kGutter - lb::kButtonMinWidth - lb::kGap - 700);
    lv_obj_set_style_text_align(message, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(message, LV_LABEL_LONG_MODE_DOTS);
  }

  lb::rail(root);
  lv_obj_t* close = lb::button(root, "DONE", lb::ButtonKind::Primary,
                               kDesignWidth - lb::kGutter - lb::kButtonMinWidth, lb::kRailButtonY);
  lv_obj_add_event_cb(close, onSettingsClosed, LV_EVENT_PRESSED, remember(state));
  if (activeWifiOverlay) lv_obj_move_foreground(activeWifiOverlay);
}

} // namespace ardor

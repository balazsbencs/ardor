#include "ui/LvglUi.h"
#include <atomic>
#include <chrono>
#include <iostream>
#include <thread>

using namespace std::chrono_literals;

lv_obj_t* findLabel(lv_obj_t* root, const std::string& text)
{
  if (lv_obj_has_flag(root, LV_OBJ_FLAG_HIDDEN)) return nullptr;
  if (lv_obj_check_type(root, &lv_label_class) && text == lv_label_get_text(root)) return root;
  for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
    if (auto* found = findLabel(lv_obj_get_child(root, i), text)) return found;
  }
  return nullptr;
}

int main()
{
  lv_init();
  auto* display = lv_display_create(1280, 720);
  auto state = ardor::makeDemoUiState();
  std::atomic<int> reads{0}, checks{0}, installs{0}, reboots{0};
  std::atomic<bool> betaEnabled{false};
  ardor::UiActions actions;
  actions.readUpdateStatus = [&](ardor::DeviceUpdateStatus& status, std::string& error) {
    const int read = ++reads;
    std::this_thread::sleep_for(250ms);
    if (read == 2) { error = "Manager restarting"; return false; }
    status.enabled = true;
    status.betaEnabled = betaEnabled;
    status.installedVersion = "1.2.3";
    status.state = reboots ? "rebooting" : installs ? "failed" : "idle";
    status.errorMessage = installs ? "Simulated download failure" : "";
    return true;
  };
  actions.checkForUpdate = [&](ardor::DeviceUpdateStatus& status, std::string&) {
    ++checks;
    std::this_thread::sleep_for(250ms);
    status.state = "available";
    status.availableVersion = "1.3.0";
    return true;
  };
  actions.installUpdate = [&](const std::string&, ardor::DeviceUpdateStatus& status, std::string&) {
    ++installs;
    std::this_thread::sleep_for(250ms);
    status.state = "downloading";
    return true;
  };
  actions.setBetaEnabled = [&](bool enabled, ardor::DeviceUpdateStatus& status, std::string&) {
    betaEnabled = enabled;
    status.betaEnabled = enabled;
    return true;
  };
  actions.rebootDevice = [&](ardor::DeviceUpdateStatus& status, std::string&) {
    ++reboots;
    status.state = "rebooting";
    status.errorMessage.clear();
    return true;
  };
  ardor::LvglUi ui(actions);
  ui.build(lv_screen_active(), state);
  const auto timed = [&](auto action, const char* name) {
    auto start = std::chrono::steady_clock::now();
    action();
    const auto elapsed = std::chrono::steady_clock::now() - start;
    std::cout << name << ": " << std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() << "ms\n";
    return elapsed < 100ms;
  };
  const auto pump = [&](ardor::LvglUi& view, auto done) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (std::chrono::steady_clock::now() < deadline) {
      view.refresh(lv_screen_active(), state);
      if (done()) return true;
      std::this_thread::sleep_for(5ms);
    }
    return false;
  };
  // Manager can start an installation while the pedal is on its preset screen.
  {
    std::atomic<int> remoteReads{0};
    std::atomic<bool> complete{false};
    ardor::UiActions remoteActions;
    remoteActions.readUpdateStatus = [&](ardor::DeviceUpdateStatus& status, std::string& error) {
      const auto read = ++remoteReads;
      if (read == 3) {
        error = "Manager restarting";
        return false;
      }
      status.enabled = true;
      status.state = complete ? "succeeded" : read == 1 ? "idle" : "verifying";
      return true;
    };
    ardor::LvglUi remoteUi(remoteActions);
    remoteUi.build(lv_screen_active(), state);
    // Another modal moving to foreground must not cover a later OTA overlay.
    remoteUi.openPresetNameEditor(state);
    remoteUi.refresh(lv_screen_active(), state);
    const auto overlayVisible = []{return findLabel(lv_screen_active(), "UPDATING ARDOR");};
    if (overlayVisible()) return 7;
    if (!pump(remoteUi, []{return findLabel(lv_screen_active(), "Verifying update...");})) {
      std::cerr << "OTA overlay missing for a Manager-started update on the preset screen\n";
      return 8;
    }
    lv_obj_t* title = overlayVisible();
    lv_obj_t* overlay = title ? lv_obj_get_parent(lv_obj_get_parent(title)) : nullptr;
    lv_obj_t* canvas = overlay ? lv_obj_get_parent(overlay) : nullptr;
    if (!canvas || lv_obj_get_child(canvas, -1) != overlay) {
      std::cerr << "OTA overlay was not moved above other overlays\n";
      return 15;
    }
    if (!pump(remoteUi, [&]{return remoteReads >= 3;})) return 9;
    remoteUi.refresh(lv_screen_active(), state);
    if (!overlayVisible()) return 10;
    complete = true;
    if (!pump(remoteUi, [&]{return !overlayVisible();})) return 11;
  }
  ui.build(lv_screen_active(), state);
  if (!timed([&]{ui.openSettings(state);}, "open settings")) return 1;
  ui.showSettingsSection(state, 4);
  if (!pump(ui, [&]{return findLabel(lv_screen_active(), "1.2.3");})) return 5;
  if (!timed([&]{ui.checkForUpdate(state);}, "check update")) return 1;
  ui.checkForUpdate(state); // A second press must not create another worker.
  if (!pump(ui, [&]{return findLabel(lv_screen_active(), "INSTALL & RESTART");})) return 6;
  ui.installUpdate(state); // Arm only.
  if (installs != 0) return 2;
  if (!timed([&]{ui.installUpdate(state);}, "confirm install")) return 1;
  ui.refresh(lv_screen_active(), state);
  if (!findLabel(lv_screen_active(), "UPDATING ARDOR")) return 12;
  if (!pump(ui, [&]{return findLabel(lv_screen_active(), "Downloading update...");})) return 13;
  if (!pump(ui, [&]{return findLabel(lv_screen_active(), "SIMULATED DOWNLOAD FAILURE");})) return 3;
  if (findLabel(lv_screen_active(), "UPDATING ARDOR")) return 14;
  if (checks != 1 || installs != 1) return 4;
  ui.showSettingsSection(state, 5);
  if (!pump(ui, []{return findLabel(lv_screen_active(), "BETA BUILDS");})) return 16;
  ui.toggleBetaBuilds();
  if (!pump(ui, []{return findLabel(lv_screen_active(), "BETA BUILDS ENABLED");}) || !betaEnabled) return 17;
  ui.rebootDevice();
  ui.refresh(lv_screen_active(), state);
  if (reboots != 0 || !findLabel(lv_screen_active(), "CONFIRM REBOOT")) return 18;
  ui.rebootDevice();
  if (!pump(ui, []{return findLabel(lv_screen_active(), "REBOOTING THE PEDAL...");}) || reboots != 1) return 19;
  // Navigating away while a read is in flight must remain safe.
  ui.openSettings(state);
  ui.closeSettings(state);
  ui.refresh(lv_screen_active(), state);
  lv_display_delete(display);
  std::cout << "OTA UI remains responsive and polls the installation\n";
}

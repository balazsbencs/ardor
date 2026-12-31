#include "ui/CloudClaimOverlay.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

#if defined(__linux__)
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <lvgl.h>
#include <nlohmann/json.hpp>

int main()
{
  const auto root = std::filesystem::temp_directory_path() / "ardor-cloud-claim-overlay-smoke";
  std::error_code ec;
  std::filesystem::remove_all(root, ec);
  std::filesystem::create_directories(root / "runtime" / "cloud-claim");
  {
    std::ofstream pending(root / "runtime" / "cloud-claim" / "pending.json");
    pending << nlohmann::json{
      {"version", 1}, {"claimFlowId", "flow-id"}, {"correlationId", "message-id"},
      {"accountId", "account-id"}, {"accountDisplayName", "Alice"}, {"nonce", "nonce"},
      {"nextClaimEpoch", 1}, {"expiresAt", "2030-01-01T00:00:00Z"},
    }.dump(2);
  }
  ardor::CloudClaimOverlay overlay(root);
  std::string error;
  if (!overlay.recordPhysicalDecision(true, error)) {
    std::cerr << error << "\n";
    return 1;
  }
  std::ifstream decisionFile(root / "runtime" / "cloud-claim" / "decision.json");
  const auto decision = nlohmann::json::parse(decisionFile);
  if (decision.value("claimFlowId", "") != "flow-id" || !decision.value("approved", false)) {
    std::cerr << "physical decision was not persisted\n";
    return 1;
  }

  std::filesystem::remove(root / "runtime" / "cloud-claim" / "pending.json", ec);
  std::filesystem::create_directories(root / "runtime" / "local-access");
  {
    std::ofstream pending(root / "runtime" / "local-access" / "factory-reset.json");
    pending << nlohmann::json{
      {"version", 1}, {"resetId", "reset-id"}, {"expiresAt", "2030-01-01T00:00:00Z"},
    }.dump(2);
  }
  if (!overlay.recordPhysicalDecision(false, error)) {
    std::cerr << error << "\n";
    return 1;
  }
  std::ifstream resetDecisionFile(root / "runtime" / "local-access" / "factory-reset-decision.json");
  const auto resetDecision = nlohmann::json::parse(resetDecisionFile);
  if (resetDecision.value("resetId", "") != "reset-id" || resetDecision.value("approved", true)) {
    std::cerr << "factory reset decision was not persisted\n";
    return 1;
  }

#if defined(__linux__)
  if (::geteuid() != 0) {
    lv_init();
    lv_display_create(800, 480);

    const auto watchRoot = root / "watch-fallback";
    const auto cloudDir = watchRoot / "runtime" / "cloud-claim";
    std::filesystem::create_directories(cloudDir);
    // Write+execute without read makes inotify_add_watch fail with EACCES
    // while still allowing direct file creation and reads inside cloudDir.
    if (::chmod(cloudDir.c_str(), 0311) != 0) {
      std::cerr << "failed to set execute+write-only mode on test directory\n";
      std::filesystem::remove_all(root, ec);
      return 1;
    }
    bool fallbackDetected = false;
    {
      ardor::CloudClaimOverlay fallbackOverlay(watchRoot);
      fallbackOverlay.poll();
      if (fallbackOverlay.active()) {
        ::chmod(cloudDir.c_str(), 0755);
        std::filesystem::remove_all(root, ec);
        std::cerr << "overlay should start hidden when no request exists\n";
        return 1;
      }
      {
        std::ofstream pending(cloudDir / "pending.json");
        pending << nlohmann::json{
          {"version", 1}, {"claimFlowId", "fallback-flow"}, {"correlationId", "corr-1"},
          {"accountId", "acc-1"}, {"accountDisplayName", "Bob"}, {"nonce", "n1"},
          {"nextClaimEpoch", 2}, {"expiresAt", "2030-01-01T00:00:00Z"},
        }.dump(2);
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(275));
      fallbackOverlay.poll();
      fallbackDetected = fallbackOverlay.active();
    }
    ::chmod(cloudDir.c_str(), 0755);
    if (!fallbackDetected) {
      std::filesystem::remove_all(root, ec);
      std::cerr << "overlay failed to fall back to periodic polling when inotify watch failed\n";
      return 1;
    }
  }
#endif

  std::filesystem::remove_all(root, ec);
  return 0;
}

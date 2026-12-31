#include "preset/RuntimeCommands.h"

#include <filesystem>
#include <fstream>
#include <iostream>

#if defined(__linux__)
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <nlohmann/json.hpp>

int main()
{
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / "ardor-runtime-command-smoke";
  fs::remove_all(root);
  const fs::path commands = root / "runtime" / "commands";
  fs::create_directories(commands);

  {
    std::ofstream out(commands / "command-0001.json");
    out << R"({"type":"reload_assets"})";
  }
  {
    std::ofstream out(commands / "command-0002.json");
    out << R"({"type":"apply_preset","id":"apply-123","bank":2,"slot":3,"sceneId":"solo","revision":"rev-1"})";
  }
  {
    std::ofstream out(commands / "command-invalid.json");
    out << "not json";
  }
  const fs::path liveCommands = root / "runtime" / "live-commands";
  fs::create_directories(liveCommands);
  {
    std::ofstream out(liveCommands / "command-0001.json");
    out << R"({"type":"recall_scene","generation":91,"sceneId":"solo","requestId":"browser-1"})";
  }

  const auto consumed = ardor::consumeRuntimeCommands(root);
  if (consumed.size() != 3 || consumed[0].type != ardor::RuntimeCommandType::ReloadAssets ||
      consumed[1].type != ardor::RuntimeCommandType::ApplyPreset || consumed[1].bank != 2 ||
      consumed[1].slot != 3 || consumed[1].id != "apply-123" || consumed[1].sceneId != "solo" ||
      consumed[1].revision != "rev-1" ||
      consumed[2].type != ardor::RuntimeCommandType::RecallScene ||
      consumed[2].generation != 91 || consumed[2].sceneId != "solo" ||
      consumed[2].requestId != "browser-1") {
    std::cerr << "runtime command parse failed\n";
    return 1;
  }
  if (fs::directory_iterator(commands) != fs::directory_iterator{}) {
    std::cerr << "commands were not consumed\n";
    return 1;
  }
  if (fs::directory_iterator(liveCommands) != fs::directory_iterator{}) {
    std::cerr << "live commands were not consumed\n";
    return 1;
  }

  std::string error;
  if (!ardor::writeRuntimeApplyResult(root, "apply-123", "applied", 2, 3, "", error)) {
    std::cerr << "runtime apply result write failed: " << error << '\n';
    return 1;
  }
  if (!ardor::writeRuntimeActivePreset(root, 2, 3, "Applied", error, 91, "solo", 2, "rev-1")) {
    std::cerr << "runtime active preset write failed: " << error << '\n';
    return 1;
  }
  {
    std::ifstream input(root / "runtime" / "active-preset.json");
    nlohmann::json state;
    input >> state;
    if (state.value("generation", 0) != 91 || state.value("liveSceneId", "") != "solo"
        || state.value("liveSceneIndex", -1) != 2 || state.value("revision", "") != "rev-1") {
      std::cerr << "runtime scene state was not published\n";
      return 1;
    }
  }
  if (!fs::exists(root / "runtime" / "apply-results" / "apply-123.json")
      || !fs::exists(root / "runtime" / "active-preset.json")) {
    std::cerr << "runtime state was not published\n";
    return 1;
  }
  if (!ardor::clearRuntimeActivePreset(root, error)
      || fs::exists(root / "runtime" / "active-preset.json")) {
    std::cerr << "runtime active preset state was not cleared\n";
    return 1;
  }

  // Verify explicit tmpfs-style runtimeDir operates completely outside dataRoot.
  const fs::path explicitRuntime = root / "tmpfs-runtime";
  fs::create_directories(explicitRuntime / "commands");
  {
    std::ofstream out(explicitRuntime / "commands" / "command-0001.json");
    out << R"({"type":"reload_assets"})";
  }
  const auto explicitConsumed = ardor::consumeRuntimeCommandsAt(explicitRuntime);
  if (explicitConsumed.size() != 1
      || explicitConsumed[0].type != ardor::RuntimeCommandType::ReloadAssets) {
    std::cerr << "explicit runtimeDir command consume failed\n";
    return 1;
  }
  if (!ardor::writeRuntimeApplyResultAt(explicitRuntime, "apply-456", "applied", 1, 2, "", error)
      || !fs::exists(explicitRuntime / "apply-results" / "apply-456.json")
      || fs::exists(root / "runtime" / "apply-results" / "apply-456.json")) {
    std::cerr << "explicit runtimeDir apply result leaked or failed\n";
    return 1;
  }
  if (!ardor::writeRuntimeActivePresetAt(explicitRuntime, 1, 2, "Tmpfs", error)
      || !fs::exists(explicitRuntime / "active-preset.json")
      || !ardor::clearRuntimeActivePresetAt(explicitRuntime, error)
      || fs::exists(explicitRuntime / "active-preset.json")) {
    std::cerr << "explicit runtimeDir active preset lifecycle failed\n";
    return 1;
  }

#if defined(__linux__)
  {
    const fs::path watchDir = root / "watcher-smoke";
    fs::create_directories(watchDir);
    // Neither commands/ nor live-commands/ exists yet: parent watch must be
    // sufficient so an idle pedal stays out of fallback polling.
    ardor::RuntimeCommandWatcher watcher(watchDir);
    if (!watcher.fullyWatched()) {
      std::cerr << "watcher should be fullyWatched when runtimeDir is watched and subdirs are absent\n";
      return 1;
    }
    if (!watcher.shouldConsume()) {
      std::cerr << "watcher should trigger initial scan once\n";
      return 1;
    }
    if (watcher.shouldConsume()) {
      std::cerr << "idle watcher should not trigger without events\n";
      return 1;
    }

    // Creating commands/ on demand must wake the watcher via runtimeWatch_ and
    // attach commandsWatch_ for subsequent command files.
    fs::create_directories(watchDir / "commands");
    {
      std::ofstream out(watchDir / "commands" / "command-0001.json");
      out << R"({"type":"reload_assets"})";
    }
    if (!watcher.shouldConsume()) {
      std::cerr << "watcher did not wake when commands/ was created on demand\n";
      return 1;
    }
    if (!watcher.fullyWatched() || watcher.shouldConsume()) {
      std::cerr << "watcher should stay quiet after draining on-demand command events\n";
      return 1;
    }
    {
      std::ofstream out(watchDir / "commands" / "command-0002.json");
      out << R"({"type":"reload_assets"})";
    }
    if (!watcher.shouldConsume()) {
      std::cerr << "watcher did not receive event from newly attached commandsWatch_\n";
      return 1;
    }

    // Actual inotify_add_watch failure must drop fullyWatched() so periodic
    // fallback polling remains active until retryWatches() succeeds.
    if (::geteuid() != 0) {
      const fs::path blockedDir = root / "watcher-blocked";
      const fs::path blockedCmds = blockedDir / "commands";
      fs::create_directories(blockedCmds);
      if (::chmod(blockedCmds.c_str(), 0311) != 0) {
        std::cerr << "failed to chmod blocked commands dir\n";
        return 1;
      }
      ardor::RuntimeCommandWatcher blockedWatcher(blockedDir);
      const bool watchedWhileBlocked = blockedWatcher.fullyWatched();
      ::chmod(blockedCmds.c_str(), 0755);
      if (watchedWhileBlocked) {
        std::cerr << "watcher must fall back to polling when inotify_add_watch fails\n";
        return 1;
      }
      if (!blockedWatcher.retryWatches() || !blockedWatcher.fullyWatched()) {
        std::cerr << "watcher should recover fullyWatched() once retryWatches() succeeds\n";
        return 1;
      }
    }
  }
#endif

  fs::remove_all(root);
  return 0;
}

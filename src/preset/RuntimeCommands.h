#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace ardor {

enum class RuntimeCommandType {
  ReloadAssets,
  ApplyPreset,
  RecallScene,
};

struct RuntimeCommand {
  RuntimeCommandType type = RuntimeCommandType::ReloadAssets;
  std::string id;
  int bank = 0;
  int slot = 0;
  std::uint64_t generation = 0;
  std::string sceneId;
  std::string requestId;
  std::string revision;
};

struct RuntimeSceneRecall {
  std::string requestId;
  std::string sceneId;
  std::string state;
  std::string message;
  bool operator==(const RuntimeSceneRecall&) const = default;
};

struct RuntimeSceneStatus {
  std::vector<std::string> sceneIds;
  std::string destinationSceneId;
  std::string recallBlocked;
  int transitionPercent = 100;
  bool transitioning = false;
  bool altered = false;
  std::vector<RuntimeSceneRecall> recalls;
  bool operator==(const RuntimeSceneStatus&) const = default;
};

// Default runtime IPC directory for dev/desktop/test hosts that do not pass an
// explicit tmpfs runtime directory.
std::filesystem::path defaultRuntimeDir(const std::filesystem::path& dataRoot);

// Commands are created with an atomic rename by managerd. These functions run
// only on the pedal management loop, never on the audio callback.
std::vector<RuntimeCommand> consumeRuntimeCommandsAt(const std::filesystem::path& runtimeDir);
std::vector<RuntimeCommand> consumeRuntimeCommands(const std::filesystem::path& dataRoot);

// These functions run on the pedal management thread. They publish control
// plane state atomically so managerd never observes a partially-written JSON
// document.
bool writeRuntimeApplyResultAt(const std::filesystem::path& runtimeDir,
                               const std::string& id, const std::string& state,
                               int bank, int slot, const std::string& message,
                               std::string& error);
bool writeRuntimeApplyResult(const std::filesystem::path& dataRoot,
                             const std::string& id, const std::string& state,
                             int bank, int slot, const std::string& message,
                             std::string& error);
bool writeRuntimeActivePresetAt(const std::filesystem::path& runtimeDir,
                                int bank, int slot, const std::string& name,
                                std::string& error,
                                std::uint64_t generation = 0,
                                const std::string& liveSceneId = {},
                                int liveSceneIndex = -1,
                                const std::string& revision = {},
                                const RuntimeSceneStatus* scenes = nullptr,
                                const std::string& activationId = {},
                                bool previewAvailable = false, bool previewActive = false);
bool writeRuntimeActivePreset(const std::filesystem::path& dataRoot,
                              int bank, int slot, const std::string& name,
                              std::string& error,
                              std::uint64_t generation = 0,
                              const std::string& liveSceneId = {},
                              int liveSceneIndex = -1,
                              const std::string& revision = {},
                              const RuntimeSceneStatus* scenes = nullptr,
                              const std::string& activationId = {},
                              bool previewAvailable = false, bool previewActive = false);
bool clearRuntimeActivePresetAt(const std::filesystem::path& runtimeDir,
                                std::string& error);
bool clearRuntimeActivePreset(const std::filesystem::path& dataRoot,
                              std::string& error);

#if defined(__linux__)
class RuntimeCommandWatcher {
public:
  explicit RuntimeCommandWatcher(const std::filesystem::path& runtimeDir);
  ~RuntimeCommandWatcher();
  RuntimeCommandWatcher(const RuntimeCommandWatcher&) = delete;
  RuntimeCommandWatcher& operator=(const RuntimeCommandWatcher&) = delete;

  bool shouldConsume();
  bool retryWatches();
  bool fullyWatched() const noexcept;

private:
  bool attachWatches();

  std::filesystem::path runtimeDir_;
  std::filesystem::path commandsDir_;
  std::filesystem::path liveCommandsDir_;
  int fd_ = -1;
  int runtimeWatch_ = -1;
  int commandsWatch_ = -1;
  int liveCommandsWatch_ = -1;
  bool initialScan_ = true;
  bool watchAttachmentFailed_ = false;
};
#endif

} // namespace ardor

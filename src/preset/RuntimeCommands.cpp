#include "preset/RuntimeCommands.h"

#include <algorithm>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <nlohmann/json.hpp>

namespace ardor {

namespace {

bool validApplyId(const std::string& id)
{
  constexpr std::string_view prefix = "apply-";
  if (id.size() <= prefix.size() || id.compare(0, prefix.size(), prefix) != 0) {
    return false;
  }
  return std::all_of(id.begin() + static_cast<std::ptrdiff_t>(prefix.size()), id.end(),
                     [](char character) { return character >= '0' && character <= '9'; });
}

bool writeJsonAtomically(const std::filesystem::path& path, const nlohmann::json& value,
                         std::string& error)
{
  error.clear();
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  if (ec) {
    error = "could not create runtime state directory: " + ec.message();
    return false;
  }

  auto temporary = path;
  temporary += ".tmp";
  {
    std::ofstream output(temporary, std::ios::trunc);
    if (!output) {
      error = "could not open runtime state temporary file: " + temporary.string();
      return false;
    }
    output << value.dump() << '\n';
    output.flush();
    if (!output) {
      error = "could not write runtime state temporary file: " + temporary.string();
      return false;
    }
  }
  std::filesystem::rename(temporary, path, ec);
  if (ec) {
    std::filesystem::remove(temporary, ec);
    error = "could not publish runtime state: " + path.string();
    return false;
  }
  return true;
}

} // namespace

std::filesystem::path defaultRuntimeDir(const std::filesystem::path& dataRoot)
{
  return dataRoot / "runtime";
}

std::vector<RuntimeCommand> consumeRuntimeCommandsAt(const std::filesystem::path& runtimeDir)
{
  namespace fs = std::filesystem;
  std::vector<RuntimeCommand> commands;
  const auto consume = [&](const fs::path& directory, bool liveOnly) {
    std::error_code ec;
    if (!fs::is_directory(directory, ec)) return;
    std::vector<fs::path> paths;
    for (fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)) {
      std::error_code entryEc;
      if (it->is_regular_file(entryEc) && it->path().extension() == ".json") {
        paths.push_back(it->path());
      }
      if (entryEc) return;
    }
    if (ec) return;
    std::sort(paths.begin(), paths.end());
    for (const auto& path : paths) {
      try {
        std::ifstream input(path);
        nlohmann::json json;
        input >> json;
        const std::string type = json.value("type", "");
        if (!liveOnly && type == "reload_assets") {
          commands.push_back({RuntimeCommandType::ReloadAssets});
        } else if (!liveOnly && type == "apply_preset") {
          const int bank = json.value("bank", -1);
          const int slot = json.value("slot", -1);
          if (bank >= 0 && bank < 100 && slot >= 0 && slot < 4) {
            RuntimeCommand command;
            command.type = RuntimeCommandType::ApplyPreset;
            command.id = json.value("id", std::string{});
            command.bank = bank;
            command.slot = slot;
            command.sceneId = json.value("sceneId", std::string{});
            command.revision = json.value("revision", std::string{});
            commands.push_back(std::move(command));
          }
        } else if (liveOnly && type == "recall_scene") {
          const auto generation = json.value("generation", std::uint64_t{0});
          const auto sceneId = json.value("sceneId", std::string{});
          const auto requestId = json.value("requestId", std::string{});
          if (generation != 0 && !sceneId.empty() && !requestId.empty()) {
            RuntimeCommand command;
            command.type = RuntimeCommandType::RecallScene;
            command.generation = generation;
            command.sceneId = sceneId;
            command.requestId = requestId;
            commands.push_back(std::move(command));
          }
        }
      } catch (const std::exception&) {
        // Bad commands are discarded so a malformed file cannot stall runtime
        // command processing indefinitely.
      }
      fs::remove(path, ec);
    }
  };
  consume(runtimeDir / "commands", false);
  consume(runtimeDir / "live-commands", true);
  return commands;
}

std::vector<RuntimeCommand> consumeRuntimeCommands(const std::filesystem::path& dataRoot)
{
  return consumeRuntimeCommandsAt(defaultRuntimeDir(dataRoot));
}

bool writeRuntimeApplyResultAt(const std::filesystem::path& runtimeDir,
                               const std::string& id, const std::string& state,
                               int bank, int slot, const std::string& message,
                               std::string& error)
{
  if (!validApplyId(id)) {
    error = "invalid runtime apply id";
    return false;
  }
  const auto path = runtimeDir / "apply-results" / (id + ".json");
  return writeJsonAtomically(path, nlohmann::json{
    {"id", id}, {"state", state}, {"bank", bank}, {"slot", slot},
    {"message", message},
  }, error);
}

bool writeRuntimeApplyResult(const std::filesystem::path& dataRoot,
                             const std::string& id, const std::string& state,
                             int bank, int slot, const std::string& message,
                             std::string& error)
{
  return writeRuntimeApplyResultAt(defaultRuntimeDir(dataRoot), id, state, bank, slot,
                                   message, error);
}

bool writeRuntimeActivePresetAt(const std::filesystem::path& runtimeDir,
                                int bank, int slot, const std::string& name,
                                std::string& error, std::uint64_t generation,
                                const std::string& liveSceneId, int liveSceneIndex,
                                const std::string& revision, const RuntimeSceneStatus* scenes,
                                const std::string& activationId, bool previewAvailable, bool previewActive)
{
  const auto path = runtimeDir / "active-preset.json";
  nlohmann::json state{
    {"bank", bank}, {"slot", slot}, {"name", name},
  };
  state["activationId"] = activationId;
  state["liveParameterPreview"] = previewAvailable;
  state["previewActive"] = previewActive;
  if (generation != 0) state["generation"] = generation;
  if (!liveSceneId.empty()) state["liveSceneId"] = liveSceneId;
  if (liveSceneIndex >= 0) state["liveSceneIndex"] = liveSceneIndex;
  if (!revision.empty()) state["revision"] = revision;
  if (scenes) {
    state["sceneIds"] = scenes->sceneIds;
    state["destinationSceneId"] = scenes->destinationSceneId;
    state["sceneRecallBlocked"] = scenes->recallBlocked;
    state["sceneTransitioning"] = scenes->transitioning;
    state["sceneTransitionPercent"] = scenes->transitionPercent;
    state["sceneAltered"] = scenes->altered;
    auto& recalls = state["sceneRecalls"] = nlohmann::json::array();
    for (const auto& recall : scenes->recalls) {
      recalls.push_back({{"requestId", recall.requestId}, {"sceneId", recall.sceneId},
                         {"state", recall.state}, {"message", recall.message}});
    }
  }
  return writeJsonAtomically(path, state, error);
}

bool writeRuntimeActivePreset(const std::filesystem::path& dataRoot,
                              int bank, int slot, const std::string& name,
                              std::string& error, std::uint64_t generation,
                              const std::string& liveSceneId, int liveSceneIndex,
                              const std::string& revision, const RuntimeSceneStatus* scenes,
                              const std::string& activationId, bool previewAvailable, bool previewActive)
{
  return writeRuntimeActivePresetAt(defaultRuntimeDir(dataRoot), bank, slot, name, error,
                                    generation, liveSceneId, liveSceneIndex, revision, scenes,
                                    activationId, previewAvailable, previewActive);
}

bool clearRuntimeActivePresetAt(const std::filesystem::path& runtimeDir,
                                std::string& error)
{
  error.clear();
  std::error_code ec;
  std::filesystem::remove(runtimeDir / "active-preset.json", ec);
  if (ec) {
    error = "could not clear active preset state: " + ec.message();
    return false;
  }
  return true;
}

bool clearRuntimeActivePreset(const std::filesystem::path& dataRoot,
                              std::string& error)
{
  return clearRuntimeActivePresetAt(defaultRuntimeDir(dataRoot), error);
}

} // namespace ardor

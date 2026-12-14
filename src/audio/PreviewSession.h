#pragma once
#include "audio/EngineLoader.h"
#include "audio/LivePreview.h"
#include "audio/PreviewPreset.h"
#include <memory>

namespace ardor {
class PreviewSession {
public:
  PreviewSession(const std::filesystem::path& dataRoot, const EngineLoadOptions& options,
                 const std::filesystem::path& runtimeDir = {});
  void poll(PedalEngine& engine, Preset& preset, std::string& revision,
            int bank, int slot, std::size_t scene, const std::string& blocked,
            const std::vector<PresetSceneTarget>& performance = {});
  void interrupt(const std::string& reason);
  std::vector<PresetSceneTarget> performanceTargets() const;
  bool active() const { return active_; }
  bool available() const { return socket_.available(); }
  const std::string& activationId() const { return activationId_; }
private:
  nlohmann::json handle(const nlohmann::json& request, Preset& preset, std::string& revision,
                        int bank, int slot, const std::string& blocked);
  void restore();
  Preset soundFor(const Preset& draft) const;
  std::filesystem::path root_;
  EngineLoadOptions options_;
  LivePreview socket_;
  PedalEngine* engine_ = nullptr;
  std::size_t scene_ = 0;
  std::string activationId_;
  std::string sessionId_;
  std::string ended_;
  bool active_ = false;
  std::uint64_t sequence_ = 0;
  nlohmann::json lastRequest_;
  std::unique_ptr<PreviewPreset> catalog_;
  Preset baseline_;
  Preset audible_;
  Preset baseSound_;
  Preset audibleSound_;
  std::vector<PresetSceneTarget> performance_;
};
} // namespace ardor

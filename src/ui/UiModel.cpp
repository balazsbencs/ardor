#include "ui/UiModel.h"
#include "equalizer/ConsoleEqProcessor.h"

#include "daisyfx/DaisyFxCatalog.h"
#include "preset/ScenePlan.h"
#include "preset/NamMetadata.h"
#include "ui/ParameterControls.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <filesystem>
#include <fstream>
#include <unordered_set>
#include <iomanip>
#include <limits>
#include <sstream>
#include <system_error>
#include <utility>

namespace ardor {

void markUiChanged(UiState& state, UiChange changes)
{
  if (hasUiChange(changes, UiChange::Navigation)) ++state.revisions.navigation;
  if (hasUiChange(changes, UiChange::Header)) ++state.revisions.header;
  if (hasUiChange(changes, UiChange::Presets)) ++state.revisions.presets;
  if (hasUiChange(changes, UiChange::Chain)) ++state.revisions.chain;
  if (hasUiChange(changes, UiChange::Parameters)) ++state.revisions.parameters;
  if (hasUiChange(changes, UiChange::Assets)) ++state.revisions.assets;
  if (hasUiChange(changes, UiChange::Drawers)) ++state.revisions.drawers;
  if (hasUiChange(changes, UiChange::Status)) ++state.revisions.status;
  if (hasUiChange(changes, UiChange::Telemetry)) ++state.revisions.telemetry;
  if (hasUiChange(changes, UiChange::Looper)) ++state.revisions.looper;
}

namespace {

std::string labelForBlockType(const std::string& type)
{
  if (type == "namPedal") return "Neural Pedal";
  if (type == "nam") {
    return "Neural Amp";
  }
  if (type == "cab") {
    return "Cab";
  }
  if (type == "dualAmp") {
    return "Dual Amp";
  }
  if (type == "dualRig") {
    return "Dual Rig";
  }
  if (type == "mod") {
    return "Modulation";
  }
  if (type == "modulation") {
    return "Modulation";
  }
  if (type == "delay") {
    return "Delay";
  }
  if (type == "reverb") {
    return "Reverb";
  }
  if (type == "time") {
    return "Time";
  }
  if (type == "dynamics") {
    return "Dynamics";
  }
  if (type == "eq") {
    return "EQ";
  }
  if (type == "wah") {
    return "Wah";
  }
  if (type == "distortion") {
    return "Drive";
  }
  if (type == "irreverb") {
    return "Reverb";
  }
  if (type == "stereo") {
    return "Stereo";
  }
  return type;
}

std::string categoryForDaisyKind(DaisyFxKind kind)
{
  switch (kind) {
  case DaisyFxKind::Mod:
    return "modulation";
  case DaisyFxKind::Delay:
    return "delay";
  case DaisyFxKind::Reverb:
    return "reverb";
  }
  return "all";
}

std::string assetNameForPath(const UiState& state, const std::string& path, const std::string& type)
{
  if (path.empty()) {
    return type;
  }
  for (const auto& asset : state.assets) {
    if (asset.path == path) {
      return asset.name;
    }
  }
  return path.empty() ? type : path;
}

std::string assetNameForBlock(const UiState& state, const PresetBlock& block)
{
  if (block.type == "dualRig") {
    if (block.params.value("routing", std::string{}) == "wdw") {
      return "Dry " + std::to_string(block.lanes[0].size())
        + " blocks  /  Wet " + std::to_string(block.lanes[1].size()) + " blocks";
    }
    return "Left " + std::to_string(block.lanes[0].size())
      + " blocks  /  Right " + std::to_string(block.lanes[1].size()) + " blocks";
  }
  if (block.type == "dualAmp") {
    const auto left = block.params.value("leftNamAsset", std::string{});
    const auto right = block.params.value("rightNamAsset", std::string{});
    const auto shortName = [](const std::string& path) {
      return path.empty() ? std::string{"Choose model"} : std::filesystem::path{path}.filename().string();
    };
    return "L " + shortName(left) + " / R " + shortName(right);
  }
  if (const auto* descriptor = findDaisyFxDescriptor(block.type, block.params.value("mode", ""))) {
    return descriptor->name;
  }
  if (block.type == "dynamics" && block.params.value("mode", "") == "compressor") {
    return "Compressor";
  }
  if (block.type == "dynamics" && block.params.value("mode", "") == "noise_gate") {
    return "Noise Gate";
  }
  if (block.type == "eq" && isConsoleEqMode(block.params)) return "1073 EQ";
  if (block.type == "eq" && isParametricEqMode(block.params)) {
    return "Five Band EQ";
  }
  if (block.type == "dynamics" && block.params.value("mode", "") == "transient_shaper") {
    return "Transient Shaper";
  }
  if (block.type == "wah" && block.params.value("mode", "") == "gcb95") {
    return "GCB-95 Wah";
  }
  if (block.type == "stereo") {
    return "Stereo Widener";
  }
  if (block.type == "distortion" && block.params.value("mode", "") == "rat") {
    return "RAT Distortion";
  }
  if (block.type == "distortion" && block.params.value("mode", "") == "tape") {
    return "Tape Machine";
  }
  if (block.type == "distortion" && block.params.value("mode", "") == "big_cheese") {
    return "Big Cheese Fuzz";
  }
  return assetNameForPath(state, block.asset, block.type);
}

float clampFloat(float value, float low, float high)
{
  return std::clamp(value, low, high);
}

nlohmann::json defaultCompressorParams()
{
  return {
    {"mode", "compressor"},
    {"threshold_db", -24.0f},
    {"ratio", 4.0f},
    {"attack_ms", 10.0f},
    {"release_ms", 150.0f},
    {"knee_db", 6.0f},
    {"makeup_db", 0.0f},
    {"input_gain_db", 0.0f},
    {"mix", 1.0f},
    {"sidechain_hpf_hz", 80.0f},
    {"detector", "peak"},
    {"auto_makeup", false},
  };
}

nlohmann::json defaultNoiseGateParams()
{
  return {
    {"mode", "noise_gate"},
    {"threshold_db", -55.0f},
    {"reduction_db", 80.0f},
    {"attack_ms", 2.0f},
    {"hold_ms", 50.0f},
    {"release_ms", 150.0f},
    {"hysteresis_db", 6.0f},
    {"sidechain_hpf_hz", 80.0f},
  };
}

nlohmann::json defaultTransientShaperParams()
{
  return {
    {"mode", "transient_shaper"},
    {"attack", 0.0f},
    {"sustain", 0.0f},
    {"mix", 1.0f},
    {"output_db", 0.0f},
  };
}

nlohmann::json defaultTapeParams()
{
  return {
    {"mode", "tape"},
    {"drive", 0.0f},
    {"saturation", 0.5f},
    {"bias", 0.5f},
    {"speed", "15"},
    {"head_bump", 0.5f},
    // Flutter and hiss ship inert. Adding tape saturation should give
    // saturation; the pitch movement and the noise floor are reached for
    // deliberately.
    {"flutter", 0.0f},
    {"hiss_db", -120.0f},
    {"mix", 1.0f},
    {"output_db", 0.0f},
  };
}

nlohmann::json defaultRatParams()
{
  return {
    {"mode", "rat"},
    {"distortion", 0.5f},
    {"filter", 0.5f},
    {"volume", 0.7f},
  };
}

nlohmann::json defaultCheeseParams()
{
  return {
    {"mode", "big_cheese"},
    {"fuzz", 0.7f},
    {"tone", 0.5f},
    {"volume", 0.7f},
  };
}

nlohmann::json defaultStereoWidenerParams()
{
  return {
    {"width", 1.0f},
    {"delayMs", 0.0f},
    {"bassMonoHz", 0.0f},
    {"levelDb", 0.0f},
  };
}

nlohmann::json defaultIrReverbParams()
{
  return {
    {"mix", 0.35f},
    {"levelDb", 0.0f},
    {"reverbTimeRatio", 1.0f},
    {"preDelayMs", 0.0f},
    {"lowCutHz", 20.0f},
    {"highCutHz", 20000.0f},
  };
}

nlohmann::json paramsWithKnownDefaults(const std::string& type, const nlohmann::json& supplied)
{
  nlohmann::json params = supplied.is_object() ? supplied : nlohmann::json::object();
  nlohmann::json defaults = nlohmann::json::object();
  if (const auto* descriptor = findDaisyFxDescriptor(type, params.value("mode", ""))) {
    defaults = defaultDaisyFxParams(*descriptor);
  } else if (type == "namPedal") {
    defaults = {{"inputMode", "sum"}, {"outputMode", "normalized"}, {"inputGainDb", 0.0f}, {"outputGainDb", 0.0f}};
  } else if (type == "nam" && !params.contains("quality")) {
    defaults = {{"inputMode", "sum"}, {"outputMode", "normalized"}, {"useNano", false}, {"inputGainDb", 0.0f}, {"outputGainDb", 0.0f}};
  } else if (type == "nam") {
    defaults = {{"inputMode", "sum"}, {"outputMode", "normalized"}, {"inputGainDb", 0.0f}, {"outputGainDb", 0.0f}};
  } else if (type == "dualAmp") {
    defaults = {
      {"inputMode", "sum"},
      {"leftNamAsset", ""}, {"leftUseNano", false},
      {"leftIrAsset", ""}, {"leftCabLevelDb", 0.0f}, {"leftCabMix", 1.0f},
      {"leftPolarityInvert", false},
      {"rightNamAsset", ""}, {"rightUseNano", false},
      {"rightIrAsset", ""}, {"rightCabLevelDb", 0.0f}, {"rightCabMix", 1.0f},
      {"rightPolarityInvert", false},
    };
  } else if (type == "dualRig") {
    defaults = {
      {"inputMode", "sum"},
      {"leftLevelDb", 0.0f}, {"leftPolarityInvert", false},
      {"rightLevelDb", 0.0f}, {"rightPolarityInvert", false},
    };
  } else if (type == "dynamics" && params.value("mode", "") == "compressor") {
    defaults = defaultCompressorParams();
  } else if (type == "dynamics" && params.value("mode", "") == "noise_gate") {
    defaults = defaultNoiseGateParams();
  } else if (type == "dynamics" && params.value("mode", "") == "transient_shaper") {
    defaults = defaultTransientShaperParams();
  } else if (type == "distortion" && params.value("mode", std::string{"rat"}) == "rat") {
    defaults = defaultRatParams();
  } else if (type == "distortion" && params.value("mode", "") == "tape") {
    defaults = defaultTapeParams();
  } else if (type == "distortion" && params.value("mode", "") == "big_cheese") {
    defaults = defaultCheeseParams();
  } else if (type == "stereo") {
    defaults = defaultStereoWidenerParams();
  } else if (type == "irreverb") {
    defaults = defaultIrReverbParams();
  } else if (type == "eq" && isConsoleEqMode(params)) {
    defaults = defaultConsoleEqParams();
  } else if (type == "eq" && isParametricEqMode(params)) {
    return parametricEqParamsToJson(parametricEqParamsFromJson(params));
  } else if (type == "wah" && params.value("mode", std::string{"gcb95"}) == "gcb95") {
    defaults = {{"mode", "gcb95"}, {"position", 0.0f}, {"level", 0.0f}};
  }
  for (auto it = defaults.begin(); it != defaults.end(); ++it) {
    if (!params.contains(it.key())) {
      params[it.key()] = it.value();
    }
  }
  return params;
}

std::string nextBlockId(const std::vector<UiBlock>& blocks)
{
  int maxId = 0;
  const auto inspect = [&](const auto& self, const UiBlock& block) -> void {
    if (block.id.rfind("block-", 0) != 0) {
      for (const auto& lane : block.lanes) {
        for (const auto& child : lane) self(self, child);
      }
      return;
    }
    try {
      maxId = std::max(maxId, std::stoi(block.id.substr(6)));
    } catch (const std::exception&) {
    }
    for (const auto& lane : block.lanes) {
      for (const auto& child : lane) self(self, child);
    }
  };
  for (const auto& block : blocks) {
    inspect(inspect, block);
  }
  return "block-" + std::to_string(maxId + 1);
}

UiBlock blockFromAsset(const UiState& state, const UiAsset& asset,
                       const std::vector<UiBlock>& allBlocks)
{
  std::string type = asset.type;
  std::string label = asset.name;
  nlohmann::json params = nlohmann::json::object();
  if (asset.type == "amps") {
    type = asset.blockType == "namPedal" ? "namPedal" : "nam";
    label = labelForBlockType(type);
  } else if (asset.type == "cabs") {
    type = "cab";
    label = "Cab";
  } else if (!asset.blockType.empty()) {
    type = asset.blockType;
    label = labelForBlockType(asset.blockType);
    if (const auto* descriptor = findDaisyFxDescriptor(asset.blockType, asset.mode)) {
      params = defaultDaisyFxParams(*descriptor);
    } else if (asset.blockType == "dynamics" && asset.mode == "compressor") {
      params = defaultCompressorParams();
    } else if (asset.blockType == "dynamics" && asset.mode == "noise_gate") {
      params = defaultNoiseGateParams();
    } else if (asset.blockType == "dynamics" && asset.mode == "transient_shaper") {
      params = defaultTransientShaperParams();
    } else if (asset.blockType == "distortion" && asset.mode == "rat") {
      params = defaultRatParams();
    } else if (asset.blockType == "distortion" && asset.mode == "tape") {
      params = defaultTapeParams();
    } else if (asset.blockType == "distortion" && asset.mode == "big_cheese") {
      params = defaultCheeseParams();
    } else if (asset.blockType == "stereo") {
      params = defaultStereoWidenerParams();
    } else if (asset.blockType == "irreverb") {
      params = defaultIrReverbParams();
    } else if (asset.blockType == "eq" && asset.mode == kConsoleEqMode) {
      params = defaultConsoleEqParams();
    } else if (asset.blockType == "eq" && asset.mode == "parametric_eq_5") {
      params = parametricEqParamsToJson(defaultParametricEqParams());
    } else if (asset.blockType == "wah" && asset.mode == "gcb95") {
      params = {{"mode", "gcb95"}, {"position", 0.0f}, {"level", 0.0f}};
    }
  }
  params = paramsWithKnownDefaults(type, params);
  UiBlock block{nextBlockId(allBlocks), type, label, asset.name, asset.path, true, params};
  block.modelParameterSpecs = asset.modelParameterSpecs;
  block.modelSlimmable = asset.modelSlimmable;
  return block;
}

UiBlock makeEmptyDualRig(const std::vector<UiBlock>& allBlocks)
{
  const auto rigId = nextBlockId(allBlocks);
  UiBlock rig{rigId, "dualRig", "Dual Rig", "Left 0 blocks  /  Right 0 blocks", "", true,
              paramsWithKnownDefaults("dualRig", {})};
  return rig;
}

bool isWdwRig(const UiBlock& block)
{
  return block.type == "dualRig"
    && block.params.value("routing", std::string{}) == "wdw";
}

const char* wdwLaneName(std::size_t lane)
{
  return lane == 0 ? "Dry" : "Wet";
}

bool wdwBlockAllowed(const UiBlock& block, std::size_t lane)
{
  if (lane == 0) {
    return block.type == "nam" || block.type == "namPedal" || block.type == "cab" || block.type == "dynamics"
      || block.type == "eq" || block.type == "distortion" || block.type == "wah";
  }
  return block.type == "nam" || block.type == "namPedal" || block.type == "cab" || block.type == "mod"
    || block.type == "delay" || block.type == "reverb" || block.type == "irreverb"
    || block.type == "stereo";
}

void updateLaneSummary(UiBlock& rig)
{
  if (isWdwRig(rig)) {
    rig.assetName = "Dry " + std::to_string(rig.lanes[0].size())
      + " blocks  /  Wet " + std::to_string(rig.lanes[1].size()) + " blocks";
  } else {
    rig.assetName = "Left " + std::to_string(rig.lanes[0].size())
      + " blocks  /  Right " + std::to_string(rig.lanes[1].size()) + " blocks";
  }
}

UiBlock makeEmptyWdwRig(const std::vector<UiBlock>& allBlocks)
{
  UiBlock rig{nextBlockId(allBlocks), "dualRig", "Wet / Dry / Wet",
              "Dry 0 blocks  /  Wet 0 blocks", "", true,
              paramsWithKnownDefaults("dualRig", {
                {"routing", "wdw"},
                {"dryEnabled", true}, {"dryLevelDb", 0.0f}, {"dryPan", 0.0f},
                {"wetEnabled", true}, {"wetLevelDb", 0.0f}, {"wetWidth", 1.0f},
              })};
  return rig;
}

bool assetAvailable(const UiState& state, const std::string& path)
{
  return !path.empty() && std::any_of(state.assets.begin(), state.assets.end(),
    [&](const UiAsset& asset) { return asset.path == path; });
}

bool wdwRouteReadyForPreview(const UiState& state, const UiBlock& rig)
{
  if (!isWdwRig(rig)) return false;
  for (std::size_t laneIndex = 0; laneIndex < rig.lanes.size(); ++laneIndex) {
    const auto& lane = rig.lanes[laneIndex];
    std::size_t namCount = 0;
    std::size_t cabCount = 0;
    std::size_t namIndex = std::numeric_limits<std::size_t>::max();
    std::size_t cabIndex = std::numeric_limits<std::size_t>::max();
    bool namSeen = false;
    bool timeSeen = false;
    for (std::size_t blockIndex = 0; blockIndex < lane.size(); ++blockIndex) {
      const auto& block = lane[blockIndex];
      if (!wdwBlockAllowed(block, laneIndex)) return false;
      if (block.type == "nam") {
        ++namCount;
        namIndex = blockIndex;
        if (!block.enabled || !assetAvailable(state, block.assetPath)) return false;
        namSeen = true;
      } else if (block.type == "cab") {
        if (block.enabled) {
          ++cabCount;
          cabIndex = blockIndex;
          if (!assetAvailable(state, block.assetPath)) return false;
          if (timeSeen) return false;
        }
      } else if (block.type == "mod" || block.type == "delay" || block.type == "reverb"
                 || block.type == "irreverb" || block.type == "stereo") {
        if (!namSeen) return false;
        if (!block.assetPath.empty() && !assetAvailable(state, block.assetPath)) return false;
        timeSeen = true;
      }
    }
    if (namCount != 1 || cabCount > 1) return false;
    if (cabIndex != std::numeric_limits<std::size_t>::max() && namIndex > cabIndex) return false;
  }
  return true;
}

const UiBlock* selectedWdwRig(const UiState& state)
{
  const auto& blocks = state.bank.presets[state.activePreset].blocks;
  if (state.selectedBlock >= blocks.size()) return nullptr;
  return isWdwRig(blocks[state.selectedBlock]) ? &blocks[state.selectedBlock] : nullptr;
}

bool queuePreviewOrDeferWdw(UiState& state, UiPreviewSnapshot rollback,
                           std::string operation, const UiBlock* rig,
                           bool notifyOnSuccess = true)
{
  if (rig && isWdwRig(*rig) && !wdwRouteReadyForPreview(state, *rig)) {
    setUiStatus(state, "WDW draft updated - finish both NAM lanes before preview");
    return false;
  }
  return queuePreview(state, std::move(rollback), std::move(operation), notifyOnSuccess);
}

std::string bankName(int bank)
{
  std::ostringstream out;
  out << "Bank " << std::setw(3) << std::setfill('0') << bank;
  return out.str();
}

UiPreset emptyPreset(std::size_t index)
{
  return {"Empty " + std::to_string(index + 1), {}};
}

void rememberBlockEdit(UiState& state)
{
  state.blockEditUndo = UiBlockEditSnapshot{
    state.bank.presets[state.activePreset].blocks,
    state.bank.presets[state.activePreset].version,
    state.bank.presets[state.activePreset].routing,
    state.bank.presets[state.activePreset].wdw,
    state.bank.presets[state.activePreset].expression,
    state.bank.presets[state.activePreset].midiBindings,
    state.bank.presets[state.activePreset].sceneMidiBindings,
    state.bank.presets[state.activePreset].sceneSet,
    state.selectedBlock,
    state.selectedBlockId,
    state.paramTarget,
    state.dirty,
    state.blockDrawerOpen,
    state.paramDrawerOpen,
    state.editingScene,
    state.sceneSettingsOpen,
  };
}

UiPreviewSnapshot previewSnapshot(const UiState& state)
{
  return {state.bank.presets[state.activePreset], state.selectedBlock, state.selectedBlockId,
          state.paramTarget,
          state.dirty, state.blockDrawerOpen, state.paramDrawerOpen, state.blockEditUndo};
}

bool mayBeParametricNam(std::string_view text)
{
  return text.find("embedded_parametric") != std::string_view::npos
    || text.find("Parametric") != std::string_view::npos
    || text.find("Concat") != std::string_view::npos
    || text.find("HyperWaveNet") != std::string_view::npos
    || text.find("SlimmableContainer") != std::string_view::npos
    || text.find("\"params\"") != std::string_view::npos
    || text.find("\"parametric\"") != std::string_view::npos
    || text.find("\\u") != std::string_view::npos;
}

bool readWholeFile(const std::filesystem::path& path, std::string& out)
{
  std::ifstream stream(path, std::ios::binary | std::ios::ate);
  if (!stream) return false;
  const auto size = stream.tellg();
  if (size < 0) return false;
  out.resize(static_cast<std::size_t>(size));
  stream.seekg(0);
  if (!out.empty() && !stream.read(out.data(), size)) return false;
  return true;
}

constexpr int kNamAssetCacheVersion = 1;

nlohmann::json loadNamAssetCache(const std::filesystem::path& cachePath)
{
  std::ifstream input(cachePath);
  if (!input) return nlohmann::json::object();
  try {
    const auto parsed = nlohmann::json::parse(input);
    if (parsed.is_object() && parsed.value("version", 0) == kNamAssetCacheVersion
        && parsed.contains("entries") && parsed["entries"].is_object()) {
      return parsed["entries"];
    }
  } catch (const std::exception&) {
  }
  return nlohmann::json::object();
}

void saveNamAssetCache(const std::filesystem::path& cachePath, const nlohmann::json& entries)
{
  std::error_code ec;
  auto temporary = cachePath;
  temporary += ".tmp";
  {
    std::ofstream output(temporary, std::ios::trunc);
    if (!output) return;
    output << nlohmann::json{
      {"version", kNamAssetCacheVersion},
      {"entries", entries},
    }.dump() << '\n';
    output.flush();
    if (!output) return;
  }
  std::filesystem::rename(temporary, cachePath, ec);
  if (ec) {
    std::filesystem::remove(cachePath, ec);
    ec.clear();
    std::filesystem::rename(temporary, cachePath, ec);
  }
  if (ec) {
    std::filesystem::remove(temporary, ec);
  }
}

void appendAssetsFrom(UiState& state, const std::filesystem::path& dir, const std::string& ext,
                      const std::string& type, const std::string& subtitle,
                      const std::string& blockType = {})
{
  namespace fs = std::filesystem;

  std::error_code ec;
  if (!fs::exists(dir, ec) || ec) {
    return;
  }

  const bool models = ext == ".nam";
  const fs::path cachePath = models ? (dir / ".ardor-nam-index.json") : fs::path{};
  nlohmann::json cachedEntries = models ? loadNamAssetCache(cachePath) : nlohmann::json::object();
  nlohmann::json nextCacheEntries = nlohmann::json::object();
  bool cacheDirty = false;

  for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
       !ec && it != end; it.increment(ec)) {
    const auto& entry = *it;
    const auto name = entry.path().filename().string();
    const bool hiddenModel = models && (name.starts_with(".") || name.find('\\') != std::string::npos);
    if (!models || hiddenModel) it.disable_recursion_pending();
    std::error_code entryEc;
    auto extension = entry.path().extension().string();
    if (models) {
      for (auto& ch : extension) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
      }
    }
    const bool regular = models ? fs::is_regular_file(entry.symlink_status(entryEc)) : entry.is_regular_file(entryEc);
    if (hiddenModel || !regular || entryEc || extension != ext) {
      continue;
    }
    const auto relativePath = fs::relative(entry.path(), dir.parent_path(), entryEc);
    if (entryEc) {
      continue;
    }
    const auto relative = relativePath.generic_string();
    UiAsset asset{entry.path().stem().string(), relative, type, blockType, "", subtitle};
    if (models) {
      std::error_code statEc;
      const auto fileSize = static_cast<std::uint64_t>(fs::file_size(entry.path(), statEc));
      const auto writeTime = statEc ? fs::file_time_type{} : fs::last_write_time(entry.path(), statEc);
      const auto mtimeCount = static_cast<std::int64_t>(writeTime.time_since_epoch().count());
      const bool haveStat = !statEc;

      bool hit = false;
      bool skipAsset = false;
      if (haveStat) {
        const auto found = cachedEntries.find(relative);
        if (found != cachedEntries.end() && found->is_object()
            && found->value("size", std::uint64_t{0}) == fileSize
            && found->value("mtime", std::int64_t{0}) == mtimeCount
            && found->contains("skip") && found->at("skip").is_boolean()) {
          hit = true;
          skipAsset = found->at("skip").get<bool>();
          if (!skipAsset) {
            asset.blockType = found->value("blockType", blockType);
            asset.subtitle = found->value("subtitle", subtitle);
            asset.modelSlimmable = found->value("modelSlimmable", false);
            if (found->contains("modelParameterSpecs") && found->at("modelParameterSpecs").is_array()) {
              asset.modelParameterSpecs = found->at("modelParameterSpecs");
            }
          }
          nextCacheEntries[relative] = *found;
        }
      }

      if (!hit) {
        bool parametricDocument = false;
        std::string rawContent;
        if (readWholeFile(entry.path(), rawContent) && mayBeParametricNam(rawContent)) {
          try {
            const auto uploaded = nlohmann::json::parse(rawContent);
            parametricDocument = uploaded.contains("embedded_parametric");
            const auto& document = playableNamDocument(uploaded);
            const auto architecture = document.value("architecture", std::string{});
            parametricDocument |= architecture == "ConcatLSTM" || architecture == "ConcatWaveNet"
              || architecture == "ParametricWaveNet" || architecture == "HyperWaveNet"
              || architecture == "ParametricSlimmableContainer"
              || document.value("config", nlohmann::json::object()).contains("params")
              || document.value("config", nlohmann::json::object()).contains("parametric");
            if (architecture == "SlimmableContainer") {
              for (const auto& tier : document.at("config").at("submodels"))
                parametricDocument |= tier.at("model").value("architecture", std::string{}) == "ParametricWaveNet";
            }
            const auto specs = namParameterSpecs(document);
            if (!specs.empty()) {
              asset.modelParameterSpecs = specs;
              asset.modelSlimmable = (architecture == "SlimmableContainer" || architecture == "ParametricSlimmableContainer")
                && document.at("config").at("submodels").size() > 1;
              const bool pedal = document.value("metadata", nlohmann::json::object()).value("gear_type", std::string{}) == "pedal";
              asset.blockType = pedal ? "namPedal" : "nam";
              asset.subtitle = pedal ? "Pedal · parametric neural model" : "Amp · parametric neural model";
            }
          } catch (const std::exception&) {
            if (parametricDocument) skipAsset = true;
          }
        }
        if (haveStat) {
          nextCacheEntries[relative] = {
            {"size", fileSize},
            {"mtime", mtimeCount},
            {"skip", skipAsset},
            {"blockType", asset.blockType},
            {"subtitle", asset.subtitle},
            {"modelSlimmable", asset.modelSlimmable},
            {"modelParameterSpecs", asset.modelParameterSpecs},
          };
          cacheDirty = true;
        }
      }
      if (skipAsset) continue;
      const auto folder = entry.path().parent_path().lexically_relative(dir).generic_string();
      if (!folder.empty() && folder != ".") asset.subtitle = folder;
    }
    state.assets.push_back(std::move(asset));
  }

  if (models && (cacheDirty || nextCacheEntries.size() != cachedEntries.size())) {
    if (!nextCacheEntries.empty() || fs::exists(cachePath, ec)) {
      saveNamAssetCache(cachePath, nextCacheEntries);
    }
  }
}

std::string daisyFamilyLabel(DaisyFxKind kind)
{
  switch (kind) {
  case DaisyFxKind::Mod: return "Modulation";
  case DaisyFxKind::Delay: return "Delay";
  case DaisyFxKind::Reverb: return "Reverb";
  }
  return "";
}

std::string daisySubtitle(const DaisyFxDescriptor& descriptor)
{
  return daisyFamilyLabel(descriptor.kind) + " · " + std::to_string(descriptor.params.size())
    + " controls";
}

void appendDriveAssets(UiState& state)
{
  state.assets.push_back({"RAT Distortion", "", "drive", "distortion", "rat",
                          "Drive · ProCo RAT circuit"});
  state.assets.push_back({"Big Cheese Fuzz", "", "drive", "distortion", "big_cheese",
                          "Drive · Lovetone Big Cheese circuit"});
  state.assets.push_back({"Tape Machine", "", "drive", "distortion", "tape",
                          "Drive · Studer A800 tape machine"});
}

void appendUtilityAssets(UiState& state)
{
  state.assets.push_back({"Compressor", "", "utility", "dynamics", "compressor", "Utility · dynamics"});
  state.assets.push_back({"Noise Gate", "", "utility", "dynamics", "noise_gate", "Utility · dynamics"});
  state.assets.push_back({"Transient Shaper", "", "utility", "dynamics", "transient_shaper",
                          "Utility · attack and sustain shaping"});
  state.assets.push_back({"1073 EQ", "", "utility", "eq", std::string(kConsoleEqMode), "Utility · three-band console EQ"});
  state.assets.push_back({"Five Band EQ", "", "utility", "eq", "parametric_eq_5", "Utility · HPF + 5 bands + LPF"});
  state.assets.push_back({"GCB-95 Wah", "", "utility", "wah", "gcb95", "Utility · expression-controlled wah"});
  state.assets.push_back({"Stereo Widener", "", "utility", "stereo", "", "Utility · mid/side width"});
}

void appendDaisyAssets(UiState& state)
{
  for (const auto& descriptor : daisyFxCatalog()) {
    state.assets.push_back({descriptor.name, "", categoryForDaisyKind(descriptor.kind),
                            descriptor.blockType, descriptor.mode, daisySubtitle(descriptor)});
  }
}

} // namespace

UiState makeDemoUiState()
{
  UiState state;
  state.bank.name = "Bank 000 - Core Sounds";
  state.bank.presets = {
    UiPreset{"Clean Lead", {{"block-1", "nam", "Neural Amp", "Clean Twin", "models/clean.nam", true},
                            {"block-2", "cab", "Cab", "Open Back 2x12", "irs/open-back.wav", true}}},
    UiPreset{"Crunch", {{"block-3", "nam", "Neural Amp", "British Crunch", "models/crunch.nam", true},
                        {"block-4", "cab", "Cab", "Vintage 4x12", "irs/vintage.wav", true}}},
    UiPreset{"Ambient", {{"block-5", "cab", "Cab", "Open Back 2x12", "irs/open-back.wav", true},
                         {"block-6", "mod", "Modulation", "Chorus", "", true,
                          paramsWithKnownDefaults("mod", {{"mode", "chorus"}})},
                         {"block-7", "delay", "Delay", "Tape Delay", "", true,
                          paramsWithKnownDefaults("delay", {{"mode", "tape"}})}}},
    UiPreset{"Solo", {{"block-8", "nam", "Neural Amp", "Focused Lead", "models/solo.nam", true},
                      {"block-9", "cab", "Cab", "Focused 1x12", "irs/focus.wav", true}}},
  };
  state.assets = {
    {"Clean Twin", "models/clean.nam", "amps", "", "", "Amp · neural capture"},
    {"British Crunch", "models/crunch.nam", "amps", "", "", "Amp · neural capture"},
    {"Focused Lead", "models/solo.nam", "amps", "", "", "Amp · neural capture"},
    {"Open Back 2x12", "irs/open-back.wav", "cabs", "", "", "Cab · impulse response"},
    {"Vintage 4x12", "irs/vintage.wav", "cabs", "", "", "Cab · impulse response"},
    {"Focused 1x12", "irs/focus.wav", "cabs", "", "", "Cab · impulse response"},
    {"Small Room", "reverb-irs/small-room.wav", "reverb", "irreverb", "", "Reverb · impulse response"},
  };
  const auto fileBackedAssets = state.assets;
  state.assets.clear();
  appendDriveAssets(state);
  appendUtilityAssets(state);
  appendDaisyAssets(state);
  state.assets.push_back({"Split Left / Right", "", "amps", "dualRig", "split",
                          "Runs two independent chains in parallel"});
  state.assets.push_back({"Wet / Dry / Wet", "", "amps", "dualRig", "wdw",
                          "Two NAM lanes; optional cab IRs and time effects stay on Wet"});
  state.assets.insert(state.assets.end(), fileBackedAssets.begin(), fileBackedAssets.end());
  return state;
}

void setActivePreset(UiState& state, std::size_t index, bool requestAudioSwap)
{
  if (index >= state.bank.presets.size()) {
    return;
  }
  state.activePreset = index;
  state.selectedBlock = 0;
  state.selectedBlockId.clear();
  state.editingScene = 0;
  state.sceneSettingsOpen = false;
  state.sceneOperation = {};
  state.sceneCapturePending = false;
  if (requestAudioSwap) {
    state.pendingSlotRequest = static_cast<int>(index);
  }
  enterPresetMode(state);
  state.dirty = false;
  state.effectsBypassed = false;
  state.blockEditUndo.reset();
  state.pendingPreview.reset();
  state.navigationPrompt.reset();
  markUiChanged(state, UiChange::All);
}

void selectPreset(UiState& state, std::size_t index)
{
  setActivePreset(state, index, true);
}

void synchronizePresetSelection(UiState& state, std::size_t index)
{
  setActivePreset(state, index, false);
}

void enterPresetMode(UiState& state)
{
  state.mode = UiMode::Preset;
  state.sceneSettingsOpen = false;
  state.sceneOperation = {};
  state.sceneCapturePending = false;
  state.blockDrawerOpen = false;
  state.paramDrawerOpen = false;
  markUiChanged(state, UiChange::Navigation | UiChange::Drawers | UiChange::Parameters);
}

void enterScenesMode(UiState& state)
{
  if (!state.bank.presets[state.activePreset].sceneSet) {
    enterPresetMode(state);
    return;
  }
  state.mode = UiMode::Scenes;
  state.sceneSettingsOpen = false;
  state.blockDrawerOpen = false;
  state.paramDrawerOpen = false;
  markUiChanged(state, UiChange::Navigation | UiChange::Drawers
                       | UiChange::Presets | UiChange::Telemetry);
}

void enterEditMode(UiState& state)
{
  state.mode = UiMode::Edit;
  markUiChanged(state, UiChange::Navigation | UiChange::Header | UiChange::Chain);
}

void enterTunerMode(UiState& state)
{
  state.mode = UiMode::Tuner;
  state.blockDrawerOpen = false;
  state.paramDrawerOpen = false;
  state.tuner = {};
  markUiChanged(state, UiChange::Navigation | UiChange::Drawers | UiChange::Telemetry);
}

void enterLooperMode(UiState& state, std::string lockedPresetName,
                     std::size_t memoryBudgetBytes)
{
  state.mode = UiMode::Looper;
  state.blockDrawerOpen = false;
  state.paramDrawerOpen = false;
  state.statusMessage.clear();
  state.statusIsError = false;
  if (!lockedPresetName.empty()) state.looper.lockedPresetName = std::move(lockedPresetName);
  if (memoryBudgetBytes > 0) state.looper.memoryBudgetBytes = memoryBudgetBytes;
  markUiChanged(state, UiChange::Navigation | UiChange::Drawers
                       | UiChange::Status | UiChange::Looper);
}

void updateLooperUi(UiState& state, const LooperTelemetry& telemetry,
                    std::size_t selectedTrack, float clearHoldProgress)
{
  selectedTrack = std::min(selectedTrack, kLooperTrackCount - 1);
  clearHoldProgress = std::clamp(clearHoldProgress, 0.0f, 1.0f);
  const bool wasOpen = state.looper.telemetry.sessionState != LooperSessionState::Inactive;
  const bool isOpen = telemetry.sessionState != LooperSessionState::Inactive;
  if (!wasOpen && isOpen) {
    state.looper.savedContentRevision = 0;
    state.looper.durableSnapshotExists = false;
  }
  const bool changed = state.looper.telemetry.revision != telemetry.revision
    || state.looper.selectedTrack != selectedTrack
    || std::fabs(state.looper.clearHoldProgress - clearHoldProgress) >= 0.01f;
  state.looper.telemetry = telemetry;
  state.looper.selectedTrack = selectedTrack;
  state.looper.clearHoldProgress = clearHoldProgress;
  state.looper.modified = isOpen
    && (telemetry.contentRevision != state.looper.savedContentRevision
        || (!state.looper.durableSnapshotExists && telemetry.masterFrames > 0));
  if (!isOpen) {
    state.looper.savedContentRevision = 0;
    state.looper.durableSnapshotExists = false;
  }
  if (changed) markUiChanged(state, UiChange::Looper | (wasOpen != isOpen ? UiChange::Presets : UiChange::None));
}

void markLooperSaved(UiState& state)
{
  state.looper.savedContentRevision = state.looper.telemetry.contentRevision;
  state.looper.durableSnapshotExists = true;
  state.looper.modified = false;
  markUiChanged(state, UiChange::Looper);
}

void markLooperUnsaved(UiState& state)
{
  state.looper.modified = true;
  state.looper.durableSnapshotExists = false;
  markUiChanged(state, UiChange::Looper);
}

void setLooperIoBusy(UiState& state, bool busy)
{
  if (state.looper.ioBusy == busy) return;
  state.looper.ioBusy = busy;
  markUiChanged(state, UiChange::Looper);
}

void openLooperLibrary(UiState& state, std::vector<UiLooperState::LibraryEntry> entries)
{
  state.looper.library = std::move(entries);
  state.looper.libraryPage = 0;
  state.looper.deleteCandidateId.reset();
  state.looper.libraryOpen = true;
  markUiChanged(state, UiChange::Looper);
}

void closeLooperLibrary(UiState& state)
{
  state.looper.libraryOpen = false;
  state.looper.deleteCandidateId.reset();
  markUiChanged(state, UiChange::Looper);
}

void updateTunerTelemetry(UiState& state, UiTunerTelemetry telemetry)
{
  const bool changed = state.tuner.signalDetected != telemetry.signalDetected
    || state.tuner.note != telemetry.note
    || state.tuner.octave != telemetry.octave
    || std::fabs(state.tuner.frequencyHz - telemetry.frequencyHz) >= 0.05f
    || std::fabs(state.tuner.cents - telemetry.cents) >= 0.1f;
  state.tuner = std::move(telemetry);
  if (changed) {
    markUiChanged(state, UiChange::Telemetry);
  }
}

void openBlockDrawer(UiState& state)
{
  state.blockInsertIndex = state.bank.presets[state.activePreset].blocks.size();
  state.blockInsertRig.reset();
  state.blockInsertLane.reset();
  state.blockDrawerOpen = true;
  state.paramDrawerOpen = false;
  markUiChanged(state, UiChange::Drawers | UiChange::Parameters);
}

void openBlockDrawerAt(UiState& state, std::size_t blockIndex)
{
  state.blockInsertIndex = std::min(blockIndex, state.bank.presets[state.activePreset].blocks.size());
  state.blockInsertRig.reset();
  state.blockInsertLane.reset();
  state.blockDrawerOpen = true;
  state.paramDrawerOpen = false;
  markUiChanged(state, UiChange::Drawers | UiChange::Parameters);
}

void openLaneBlockDrawer(UiState& state, std::size_t rigIndex, std::size_t laneIndex,
                         std::size_t blockIndex)
{
  const auto& blocks = state.bank.presets[state.activePreset].blocks;
  if (rigIndex >= blocks.size() || blocks[rigIndex].type != "dualRig"
      || laneIndex >= blocks[rigIndex].lanes.size()) {
    return;
  }
  state.blockInsertRig = rigIndex;
  state.blockInsertLane = laneIndex;
  state.blockInsertIndex = std::min(blockIndex, blocks[rigIndex].lanes[laneIndex].size());
  state.blockDrawerOpen = true;
  state.paramDrawerOpen = false;
  markUiChanged(state, UiChange::Drawers | UiChange::Parameters);
}

void closeBlockDrawer(UiState& state)
{
  state.blockDrawerOpen = false;
  markUiChanged(state, UiChange::Drawers);
}

UiBlock* selectedUiBlock(UiState& state)
{
  auto& blocks = state.bank.presets[state.activePreset].blocks;
  if (state.selectedBlock >= blocks.size()) return nullptr;
  auto& topLevel = blocks[state.selectedBlock];
  if (state.selectedBlockId.empty() || state.selectedBlockId == topLevel.id) return &topLevel;
  for (auto& lane : topLevel.lanes) {
    const auto found = std::find_if(lane.begin(), lane.end(), [&](const UiBlock& block) {
      return block.id == state.selectedBlockId;
    });
    if (found != lane.end()) return &*found;
  }
  return &topLevel;
}

const UiBlock* selectedUiBlock(const UiState& state)
{
  const auto& blocks = state.bank.presets[state.activePreset].blocks;
  if (state.selectedBlock >= blocks.size()) return nullptr;
  const auto& topLevel = blocks[state.selectedBlock];
  if (state.selectedBlockId.empty() || state.selectedBlockId == topLevel.id) return &topLevel;
  for (const auto& lane : topLevel.lanes) {
    const auto found = std::find_if(lane.begin(), lane.end(), [&](const UiBlock& block) {
      return block.id == state.selectedBlockId;
    });
    if (found != lane.end()) return &*found;
  }
  return &topLevel;
}

bool selectedBlockIsLaneChild(const UiState& state)
{
  const auto& blocks = state.bank.presets[state.activePreset].blocks;
  if (state.selectedBlock >= blocks.size()) return false;
  const auto* selected = selectedUiBlock(state);
  return selected != nullptr && selected != &blocks[state.selectedBlock];
}

void selectBlock(UiState& state, std::size_t blockIndex)
{
  const auto& blocks = state.bank.presets[state.activePreset].blocks;
  if (blockIndex >= blocks.size()) {
    return;
  }
  state.selectedBlock = blockIndex;
  state.selectedBlockId = blocks[blockIndex].id;
  state.paramTarget = UiParamTarget::Block;
  state.blockDrawerOpen = false;
  state.paramDrawerOpen = true;
  markUiChanged(state, UiChange::Chain | UiChange::Parameters | UiChange::Drawers);
}

void selectLaneBlock(UiState& state, std::size_t rigIndex, std::size_t laneIndex,
                     std::size_t blockIndex)
{
  const auto& blocks = state.bank.presets[state.activePreset].blocks;
  if (rigIndex >= blocks.size() || blocks[rigIndex].type != "dualRig"
      || laneIndex >= blocks[rigIndex].lanes.size()
      || blockIndex >= blocks[rigIndex].lanes[laneIndex].size()) {
    return;
  }
  state.selectedBlock = rigIndex;
  state.selectedBlockId = blocks[rigIndex].lanes[laneIndex][blockIndex].id;
  state.paramTarget = UiParamTarget::Block;
  state.blockDrawerOpen = false;
  state.paramDrawerOpen = true;
  markUiChanged(state, UiChange::Chain | UiChange::Parameters | UiChange::Drawers);
}

bool replaceSelectedNam(UiState& state, const std::string& path, const std::string& side)
{
  if (!previewIsSynchronized(state)) return false;
  auto* block = selectedUiBlock(state);
  if (!block) return false;
  const auto asset = std::find_if(state.assets.begin(), state.assets.end(),
    [&](const UiAsset& item) { return item.path == path && item.type == "amps"; });
  if (asset == state.assets.end() || path.empty()) return false;
  const std::string type = asset->blockType == "namPedal" ? "namPedal" : "nam";
  const bool dual = block->type == "dualAmp";
  if (dual ? (type != "nam" || (side != "left" && side != "right")) : block->type != type) {
    return false;
  }
  if ((dual ? block->params.value(side + "NamAsset", std::string{}) : block->assetPath) == path) return true;
  auto rollback = previewSnapshot(state);
  rememberBlockEdit(state);
  if (dual) {
    block->params[side + "NamAsset"] = path;
  } else {
    block->assetPath = path;
    block->assetName = asset->name;
    block->modelParameterSpecs = asset->modelParameterSpecs;
    block->modelSlimmable = asset->modelSlimmable;
    block->params.erase("modelParameters");
  }
  state.dirty = true;
  const auto& parent = state.bank.presets[state.activePreset].blocks[state.selectedBlock];
  queuePreviewOrDeferWdw(state, std::move(rollback), "choose " + asset->name,
                         isWdwRig(parent) ? &parent : nullptr);
  markUiChanged(state, UiChange::Header | UiChange::Chain | UiChange::Parameters);
  return true;
}

void appendAssetBlock(UiState& state, std::size_t assetIndex)
{
  insertAssetBlock(state, assetIndex, state.bank.presets[state.activePreset].blocks.size());
}

void insertAssetBlock(UiState& state, std::size_t assetIndex, std::size_t blockIndex)
{
  if (!previewIsSynchronized(state)) return;
  if (assetIndex >= state.assets.size()) {
    return;
  }

  auto& blocks = state.bank.presets[state.activePreset].blocks;
  if (blocks.size() >= kMaxEffectBlocks) {
    return;
  }

  const auto& asset = state.assets[assetIndex];
  const auto& preset = state.bank.presets[state.activePreset];
  if (preset.routing == "wdw" && asset.blockType != "dualRig") {
    setUiStatus(state, "Add modules with the Dry or Wet lane +", true);
    return;
  }
  const auto insertAt = std::min(blockIndex, blocks.size());
  if (asset.blockType == "dualRig") {
    const bool alreadySplit = std::any_of(blocks.begin(), blocks.end(), [](const UiBlock& block) {
      return block.enabled && (block.type == "dualRig" || block.type == "dualAmp");
    });
    if (alreadySplit) {
      setUiStatus(state, "Only one Split region is supported", true);
      return;
    }
    const bool standaloneAmp = std::any_of(blocks.begin(), blocks.end(), [](const UiBlock& block) {
      return block.enabled && (block.type == "nam" || block.type == "cab");
    });
    if ((asset.mode == "wdw" && !blocks.empty())
        || (asset.mode != "wdw" && standaloneAmp)) {
      setUiStatus(state, asset.mode == "wdw"
        ? "Remove serial modules before adding Wet / Dry / Wet"
        : "Remove standalone NAM and IR blocks before adding Split", true);
      return;
    }
  }

  const auto previewRollback = previewSnapshot(state);
  rememberBlockEdit(state);
  if (asset.blockType == "dualRig") {
    const auto rig = asset.mode == "wdw" ? makeEmptyWdwRig(blocks) : makeEmptyDualRig(blocks);
    blocks.insert(blocks.begin() + static_cast<std::ptrdiff_t>(insertAt),
                  rig);
    if (asset.mode == "wdw") {
      state.bank.presets[state.activePreset].version =
        state.bank.presets[state.activePreset].sceneSet ? 4 : 3;
      state.bank.presets[state.activePreset].routing = "wdw";
      state.bank.presets[state.activePreset].wdw = WdwRouting{};
    } else {
      state.bank.presets[state.activePreset].version =
        state.bank.presets[state.activePreset].sceneSet ? 4 : 2;
    }
  } else {
    blocks.insert(blocks.begin() + static_cast<std::ptrdiff_t>(insertAt),
                  blockFromAsset(state, asset, blocks));
  }
  state.selectedBlock = insertAt;
  state.selectedBlockId = blocks[insertAt].id;
  state.paramTarget = UiParamTarget::Block;
  state.blockDrawerOpen = false;
  state.paramDrawerOpen = true;
  state.dirty = true;
  const auto* insertedRig = asset.mode == "wdw" ? &blocks[insertAt] : nullptr;
  if (queuePreviewOrDeferWdw(state, previewRollback, "add " + asset.name, insertedRig)) {
    setUiStatus(state, asset.name + " added - Undo");
  } else if (insertedRig) {
    setUiStatus(state, asset.name + " added - finish both NAM lanes before preview");
  }
  markUiChanged(state, UiChange::Header | UiChange::Chain | UiChange::Parameters | UiChange::Drawers);
}

void insertLaneAssetBlock(UiState& state, std::size_t assetIndex, std::size_t rigIndex,
                          std::size_t laneIndex, std::size_t blockIndex)
{
  if (!previewIsSynchronized(state) || assetIndex >= state.assets.size()) return;
  auto& blocks = state.bank.presets[state.activePreset].blocks;
  if (rigIndex >= blocks.size() || blocks[rigIndex].type != "dualRig"
      || laneIndex >= blocks[rigIndex].lanes.size()) {
    return;
  }
  const auto& asset = state.assets[assetIndex];
  if (asset.blockType == "dualRig" || asset.blockType == "dualAmp") {
    setUiStatus(state, "A Split cannot be placed inside another Split", true);
    return;
  }
  const bool wdw = isWdwRig(blocks[rigIndex]);
  const auto candidate = blockFromAsset(state, asset, blocks);
  if (wdw && !wdwBlockAllowed(candidate, laneIndex)) {
    setUiStatus(state, asset.name + " is not admitted on the "
                + std::string{wdwLaneName(laneIndex)} + " lane", true);
    return;
  }
  auto& lane = blocks[rigIndex].lanes[laneIndex];
  if (lane.size() >= kMaxEffectBlocks) {
    setUiStatus(state, "This lane is full", true);
    return;
  }
  if (wdw && (candidate.type == "nam" || candidate.type == "cab")
      && std::any_of(lane.begin(), lane.end(), [&](const UiBlock& block) {
        return block.type == candidate.type;
      })) {
    setUiStatus(state, "Each WDW lane keeps one " + candidate.label, true);
    return;
  }

  const auto previewRollback = previewSnapshot(state);
  rememberBlockEdit(state);
  const auto insertAt = std::min(blockIndex, lane.size());
  lane.insert(lane.begin() + static_cast<std::ptrdiff_t>(insertAt), candidate);
  updateLaneSummary(blocks[rigIndex]);
  state.selectedBlock = rigIndex;
  state.selectedBlockId = blocks[rigIndex].id;
  state.paramTarget = UiParamTarget::Block;
  state.blockDrawerOpen = false;
  state.paramDrawerOpen = false;
  state.dirty = true;
  const auto* rig = &blocks[rigIndex];
  if (queuePreviewOrDeferWdw(state, previewRollback, "add " + asset.name + " to lane", rig)) {
    setUiStatus(state, asset.name + " added to "
                + std::string{wdw ? wdwLaneName(laneIndex)
                                   : (laneIndex == 0 ? "Left" : "Right")} + " - Undo");
  } else if (wdw) {
    setUiStatus(state, asset.name + " added to " + std::string{wdwLaneName(laneIndex)}
                + " - finish both NAM lanes before preview");
  }
  markUiChanged(state, UiChange::Header | UiChange::Chain | UiChange::Parameters | UiChange::Drawers);
}

bool moveLaneBlock(UiState& state, std::size_t rigIndex, std::size_t sourceLane,
                   std::size_t sourceIndex, std::size_t targetLane, std::size_t targetIndex)
{
  if (!previewIsSynchronized(state)) return false;
  auto& blocks = state.bank.presets[state.activePreset].blocks;
  if (rigIndex >= blocks.size() || blocks[rigIndex].type != "dualRig"
      || sourceLane >= blocks[rigIndex].lanes.size()
      || targetLane >= blocks[rigIndex].lanes.size()) {
    return false;
  }
  auto& source = blocks[rigIndex].lanes[sourceLane];
  auto& target = blocks[rigIndex].lanes[targetLane];
  if (sourceIndex >= source.size()
      || (sourceLane != targetLane && target.size() >= kMaxEffectBlocks)) {
    return false;
  }
  const bool wdw = isWdwRig(blocks[rigIndex]);
  if (wdw && sourceLane != targetLane
      && !wdwBlockAllowed(source[sourceIndex], targetLane)) {
    setUiStatus(state, source[sourceIndex].assetName + " stays on the "
                + std::string{wdwLaneName(sourceLane)} + " lane", true);
    return false;
  }
  if (wdw && sourceLane != targetLane
      && (source[sourceIndex].type == "nam" || source[sourceIndex].type == "cab")
      && std::any_of(target.begin(), target.end(), [&](const UiBlock& block) {
        return block.type == source[sourceIndex].type;
      })) {
    setUiStatus(state, "Each WDW lane keeps one " + source[sourceIndex].label, true);
    return false;
  }
  targetIndex = std::min(targetIndex, target.size());
  if (sourceLane == targetLane && (targetIndex == sourceIndex || targetIndex == sourceIndex + 1)) {
    return false;
  }
  const auto previewRollback = previewSnapshot(state);
  rememberBlockEdit(state);
  const auto movedName = source[sourceIndex].assetName;
  UiBlock moved = std::move(source[sourceIndex]);
  source.erase(source.begin() + static_cast<std::ptrdiff_t>(sourceIndex));
  if (sourceLane == targetLane && targetIndex > sourceIndex) --targetIndex;
  target.insert(target.begin() + static_cast<std::ptrdiff_t>(std::min(targetIndex, target.size())),
                std::move(moved));
  updateLaneSummary(blocks[rigIndex]);
  state.selectedBlock = rigIndex;
  state.selectedBlockId = blocks[rigIndex].id;
  state.paramTarget = UiParamTarget::Block;
  state.paramDrawerOpen = false;
  state.blockDrawerOpen = false;
  state.dirty = true;
  const auto* rig = &blocks[rigIndex];
  if (queuePreviewOrDeferWdw(state, previewRollback,
                             "move " + movedName + " between lanes", rig)) {
    setUiStatus(state, movedName + " moved to "
                + std::string{wdw ? wdwLaneName(targetLane)
                                   : (targetLane == 0 ? "Left" : "Right")} + " - Undo");
  } else if (wdw) {
    setUiStatus(state, movedName + " moved to " + std::string{wdwLaneName(targetLane)}
                + " - finish both NAM lanes before preview");
  }
  markUiChanged(state, UiChange::Header | UiChange::Chain | UiChange::Parameters | UiChange::Drawers);
  return true;
}

void moveBlock(UiState& state, std::size_t from, std::size_t to)
{
  if (!previewIsSynchronized(state)) return;
  auto& blocks = state.bank.presets[state.activePreset].blocks;
  if (from >= blocks.size() || to >= blocks.size() || from == to) {
    return;
  }

  const auto previewRollback = previewSnapshot(state);
  rememberBlockEdit(state);
  const std::string movedName = blocks[from].assetName;
  auto block = std::move(blocks[from]);
  blocks.erase(blocks.begin() + static_cast<std::ptrdiff_t>(from));
  blocks.insert(blocks.begin() + static_cast<std::ptrdiff_t>(to), std::move(block));
  state.selectedBlock = to;
  state.selectedBlockId = blocks[to].id;
  state.dirty = true;
  queuePreview(state, previewRollback, "move " + movedName);
  setUiStatus(state, movedName + " moved - Undo");
  markUiChanged(state, UiChange::Header | UiChange::Chain | UiChange::Parameters);
}

namespace {

bool blockTreeContains(const UiBlock& block, const std::string& id)
{
  if (block.id == id) return true;
  for (const auto& lane : block.lanes) {
    for (const auto& child : lane) {
      if (blockTreeContains(child, id)) return true;
    }
  }
  return false;
}

void removeBlockReferences(UiPreset& preset, const UiBlock& block)
{
  const auto referencesBlock = [&](const std::string& id) {
    return blockTreeContains(block, id);
  };
  if (preset.expression && referencesBlock(preset.expression->blockId)) {
    preset.expression.reset();
  }
  for (auto& binding : preset.midiBindings) {
    std::erase_if(binding.actions, [&](const PresetMidiAction& action) {
      return referencesBlock(action.blockId);
    });
  }
  std::erase_if(preset.midiBindings, [](const PresetMidiBinding& binding) {
    return binding.actions.empty();
  });
  if (preset.sceneSet) {
    const bool removingWdw = isWdwRig(block);
    for (auto& scene : preset.sceneSet->scenes) {
      std::erase_if(scene.targets, [&](const PresetSceneTarget& target) {
        if (target.target == PresetSceneTargetType::WdwLane) return removingWdw;
        return !target.blockId.empty() && referencesBlock(target.blockId);
      });
    }
  }
}

} // namespace

bool deleteSelectedBlock(UiState& state)
{
  if (!previewIsSynchronized(state)) {
    // Structural edits are serialized with the audio-engine swap.  A delete
    // tap during that short window used to be a silent no-op, which looked
    // like WDW lane blocks were not deletable at all on the touchscreen.
    setUiStatus(state, "Effect chain is still applying", true);
    return false;
  }
  auto& preset = state.bank.presets[state.activePreset];
  auto& blocks = preset.blocks;
  if (state.selectedBlock >= blocks.size()) {
    return false;
  }

  if (selectedBlockIsLaneChild(state)) {
    auto& rig = blocks[state.selectedBlock];
    for (std::size_t laneIndex = 0; laneIndex < rig.lanes.size(); ++laneIndex) {
      auto& lane = rig.lanes[laneIndex];
      const auto found = std::find_if(lane.begin(), lane.end(), [&](const UiBlock& block) {
        return block.id == state.selectedBlockId;
      });
      if (found == lane.end()) continue;
      const auto previewRollback = previewSnapshot(state);
      const std::string deletedName = found->assetName;
      rememberBlockEdit(state);
      removeBlockReferences(preset, *found);
      lane.erase(found);
      updateLaneSummary(rig);
      state.selectedBlockId = rig.id;
      state.dirty = true;
      state.paramDrawerOpen = false;
      const bool wdw = isWdwRig(rig);
      if (queuePreviewOrDeferWdw(state, previewRollback,
                                 "delete " + deletedName + " from lane", &rig)) {
        setUiStatus(state, deletedName + " deleted from "
                    + std::string(wdw ? wdwLaneName(laneIndex)
                                      : (laneIndex == 0 ? "Left" : "Right")) + " - Undo");
      } else if (wdw) {
        setUiStatus(state, deletedName + " deleted from "
                    + std::string{wdwLaneName(laneIndex)}
                    + " - finish both NAM lanes before preview");
      }
      markUiChanged(state, UiChange::Header | UiChange::Chain
                           | UiChange::Parameters | UiChange::Drawers);
      return true;
    }
    return false;
  }

  const auto previewRollback = previewSnapshot(state);
  rememberBlockEdit(state);
  const std::string deletedName = blocks[state.selectedBlock].assetName;
  const bool deletingWdwRig = isWdwRig(blocks[state.selectedBlock]);
  removeBlockReferences(preset, blocks[state.selectedBlock]);
  blocks.erase(blocks.begin() + static_cast<std::ptrdiff_t>(state.selectedBlock));
  if (deletingWdwRig) {
    preset.routing = "serial";
    preset.version = preset.sceneSet ? 4 : 2;
    preset.wdw.reset();
  }
  if (blocks.empty()) {
    state.selectedBlock = 0;
    state.selectedBlockId.clear();
    state.paramDrawerOpen = false;
  } else {
    state.selectedBlock = std::min(state.selectedBlock, blocks.size() - 1);
    state.selectedBlockId = blocks[state.selectedBlock].id;
    state.paramTarget = UiParamTarget::Block;
  }
  state.dirty = true;
  state.paramDrawerOpen = false;
  setUiStatus(state, deletedName + " deleted - Undo");
  queuePreview(state, previewRollback, "delete " + deletedName);
  markUiChanged(state, UiChange::Header | UiChange::Chain | UiChange::Parameters | UiChange::Drawers);
  return true;
}

bool undoLastBlockEdit(UiState& state)
{
  if (!previewIsSynchronized(state) || !state.blockEditUndo.has_value()) {
    return false;
  }
  const auto rollback = previewSnapshot(state);
  auto snapshot = std::move(*state.blockEditUndo);
  state.blockEditUndo.reset();
  state.bank.presets[state.activePreset].version = snapshot.version;
  state.bank.presets[state.activePreset].routing = std::move(snapshot.routing);
  state.bank.presets[state.activePreset].wdw = std::move(snapshot.wdw);
  state.bank.presets[state.activePreset].blocks = std::move(snapshot.blocks);
  state.bank.presets[state.activePreset].expression = std::move(snapshot.expression);
  state.bank.presets[state.activePreset].midiBindings = std::move(snapshot.midiBindings);
  state.bank.presets[state.activePreset].sceneMidiBindings = std::move(snapshot.sceneMidiBindings);
  state.bank.presets[state.activePreset].sceneSet = std::move(snapshot.sceneSet);
  state.selectedBlock = snapshot.selectedBlock;
  state.selectedBlockId = std::move(snapshot.selectedBlockId);
  state.paramTarget = snapshot.paramTarget;
  state.dirty = snapshot.dirty;
  state.blockDrawerOpen = snapshot.blockDrawerOpen;
  state.paramDrawerOpen = snapshot.paramDrawerOpen;
  state.editingScene = snapshot.editingScene;
  state.sceneSettingsOpen = snapshot.sceneSettingsOpen;
  state.sceneOperation = {};
  const auto* rig = selectedWdwRig(state);
  if (queuePreviewOrDeferWdw(state, rollback, "undo change", rig)) {
    setUiStatus(state, "Change undone");
  } else if (rig) {
    setUiStatus(state, "WDW change undone - finish both NAM lanes before preview");
  }
  markUiChanged(state, UiChange::Header | UiChange::Chain | UiChange::Parameters | UiChange::Drawers);
  return true;
}

bool enableScenes(UiState& state)
{
  auto& preset = state.bank.presets[state.activePreset];
  if (preset.sceneSet || !previewIsSynchronized(state)) return false;
  const auto rollback = previewSnapshot(state);
  rememberBlockEdit(state);
  Preset source = activePresetToPreset(state);
  const auto targets = captureSceneTargets(source);
  PresetSceneSet set;
  for (std::size_t index = 0; index < set.scenes.size(); ++index) {
    auto& scene = set.scenes[index];
    scene.id = "scene-" + std::to_string(index + 1);
    scene.name = "Scene " + std::to_string(index + 1);
    scene.targets = targets;
  }
  set.defaultSceneId = set.scenes[0].id;
  preset.sceneSet = std::move(set);
  preset.version = 4;
  state.editingScene = 0;
  state.sceneSettingsOpen = false;
  state.dirty = true;
  queuePreview(state, rollback, "enable scenes");
  setUiStatus(state, "Four scenes created - edit Scene 1");
  markUiChanged(state, UiChange::Header | UiChange::Presets | UiChange::Chain);
  return true;
}

bool selectEditingScene(UiState& state, std::size_t sceneIndex)
{
  const auto& preset = state.bank.presets[state.activePreset];
  if (!preset.sceneSet || sceneIndex >= preset.sceneSet->scenes.size()) return false;
  if (state.editingScene == sceneIndex) return true;
  state.editingScene = sceneIndex;
  markUiChanged(state, UiChange::Header | UiChange::Presets | UiChange::Chain
                       | UiChange::Parameters);
  return true;
}

void openSceneSettings(UiState& state)
{
  if (!state.bank.presets[state.activePreset].sceneSet) return;
  state.sceneSettingsOpen = true;
  markUiChanged(state, UiChange::Presets | UiChange::Chain | UiChange::Parameters | UiChange::Drawers);
}

void closeSceneSettings(UiState& state)
{
  if (!state.sceneSettingsOpen) return;
  state.sceneSettingsOpen = false;
  state.sceneOperation = {};
  markUiChanged(state, UiChange::Presets | UiChange::Chain | UiChange::Parameters | UiChange::Drawers);
}

namespace {

PresetScene* editingScene(UiState& state)
{
  auto& set = state.bank.presets[state.activePreset].sceneSet;
  if (!set || state.editingScene >= set->scenes.size()) return nullptr;
  return &set->scenes[state.editingScene];
}

void finishSceneEdit(UiState& state, const std::string& status)
{
  ++state.sceneDraftRevision;
  state.bank.presets[state.activePreset].version = 4;
  state.dirty = true;
  setUiStatus(state, status);
  markUiChanged(state, UiChange::Header | UiChange::Presets | UiChange::Chain
                       | UiChange::Parameters);
}

bool validSceneNameInput(const std::string& name)
{
  return !name.empty() && name.size() <= 24
    && name.front() != ' ' && name.back() != ' ';
}

} // namespace

bool renameEditingScene(UiState& state, std::string name)
{
  auto* scene = editingScene(state);
  if (!scene || !validSceneNameInput(name) || scene->name == name) return false;
  rememberBlockEdit(state);
  scene = editingScene(state);
  scene->name = std::move(name);
  finishSceneEdit(state, "Scene renamed - Undo");
  return true;
}

bool setEditingSceneEnterTime(UiState& state, std::uint32_t milliseconds)
{
  if (milliseconds != 0 && (milliseconds < 100 || milliseconds > 10000
                            || milliseconds % 100 != 0)) return false;
  auto* scene = editingScene(state);
  if (!scene || scene->enterTimeMs == milliseconds) return false;
  rememberBlockEdit(state);
  editingScene(state)->enterTimeMs = milliseconds;
  finishSceneEdit(state, milliseconds == 0 ? "Scene enters instantly - Undo"
                                           : "Scene enter time updated - Undo");
  return true;
}

bool setEditingSceneTrim(UiState& state, float db)
{
  if (!std::isfinite(db) || db < -12.0f || db > 6.0f) return false;
  auto* scene = editingScene(state);
  if (!scene || std::fabs(scene->outputTrimDb - db) < 0.0001f) return false;
  rememberBlockEdit(state);
  editingScene(state)->outputTrimDb = db;
  finishSceneEdit(state, "Scene trim updated - Undo");
  return true;
}

bool makeEditingSceneDefault(UiState& state)
{
  auto& set = state.bank.presets[state.activePreset].sceneSet;
  auto* scene = editingScene(state);
  if (!set || !scene || set->defaultSceneId == scene->id) return false;
  rememberBlockEdit(state);
  set->defaultSceneId = scene->id;
  finishSceneEdit(state, scene->name + " is now the default - Undo");
  return true;
}

bool copyScene(UiState& state, std::size_t source, std::size_t destination)
{
  auto& set = state.bank.presets[state.activePreset].sceneSet;
  if (!set || source >= set->scenes.size() || destination >= set->scenes.size()
      || source == destination) return false;
  rememberBlockEdit(state);
  const auto copied = set->scenes[source];
  auto& target = set->scenes[destination];
  target.enterTimeMs = copied.enterTimeMs;
  target.outputTrimDb = copied.outputTrimDb;
  target.targets = copied.targets;
  finishSceneEdit(state, "Scene copied to " + std::to_string(destination + 1) + " - Undo");
  return true;
}

bool swapScenes(UiState& state, std::size_t first, std::size_t second)
{
  auto& set = state.bank.presets[state.activePreset].sceneSet;
  if (!set || first >= set->scenes.size() || second >= set->scenes.size() || first == second)
    return false;
  rememberBlockEdit(state);
  std::swap(set->scenes[first], set->scenes[second]);
  if (state.editingScene == first) state.editingScene = second;
  else if (state.editingScene == second) state.editingScene = first;
  finishSceneEdit(state, "Scene slots swapped - Undo");
  return true;
}

bool setSceneOpenMode(UiState& state, PresetSceneOpenMode mode)
{
  auto& set = state.bank.presets[state.activePreset].sceneSet;
  if (!set || set->openIn == mode) return false;
  rememberBlockEdit(state);
  set->openIn = mode;
  finishSceneEdit(state, mode == PresetSceneOpenMode::Scenes
    ? "Preset will open in Scenes" : "Preset will open in Presets");
  return true;
}

bool disableScenes(UiState& state, std::size_t keepScene)
{
  auto& uiPreset = state.bank.presets[state.activePreset];
  if (!uiPreset.sceneSet || keepScene >= uiPreset.sceneSet->scenes.size()
      || !previewIsSynchronized(state)) return false;
  const std::string keptSceneName = uiPreset.sceneSet->scenes[keepScene].name;
  Preset ordinary;
  std::string flattenError;
  if (!flattenPresetScene(activePresetToPreset(state), keepScene, ordinary, flattenError)) {
    setUiStatus(state, flattenError, true);
    return false;
  }

  const auto rollback = previewSnapshot(state);
  rememberBlockEdit(state);
  auto undo = state.blockEditUndo;
  replaceActivePreset(state, ordinary);
  state.blockEditUndo = std::move(undo);
  state.editingScene = 0;
  state.sceneSettingsOpen = false;
  state.dirty = true;
  queuePreview(state, rollback, "disable scenes");
  setUiStatus(state, "Scenes disabled; kept " + keptSceneName + " - Undo");
  markUiChanged(state, UiChange::All);
  return true;
}

bool requestSceneOperation(UiState& state, UiSceneOperation operation,
                           std::size_t source, std::size_t destination)
{
  const auto& set = state.bank.presets[state.activePreset].sceneSet;
  if (!set || operation == UiSceneOperation::None
      || source >= set->scenes.size() || destination >= set->scenes.size()) return false;
  if ((operation == UiSceneOperation::Copy || operation == UiSceneOperation::Swap)
      && source == destination) return false;
  state.sceneOperation = {operation, source, destination};
  markUiChanged(state, UiChange::Presets);
  return true;
}

void cancelSceneOperation(UiState& state)
{
  if (state.sceneOperation.operation == UiSceneOperation::None) return;
  state.sceneOperation = {};
  markUiChanged(state, UiChange::Presets);
}

bool confirmSceneOperation(UiState& state)
{
  const auto prompt = state.sceneOperation;
  state.sceneOperation = {};
  switch (prompt.operation) {
  case UiSceneOperation::Copy:
    return copyScene(state, prompt.source, prompt.destination);
  case UiSceneOperation::Swap:
    return swapScenes(state, prompt.source, prompt.destination);
  case UiSceneOperation::Disable:
    return disableScenes(state, prompt.source);
  case UiSceneOperation::None:
    return false;
  }
  return false;
}

namespace {

bool sameSceneAddress(const PresetSceneTarget& left, const PresetSceneTarget& right)
{
  return left.target == right.target && left.blockId == right.blockId
    && left.parameter == right.parameter && left.lane == right.lane;
}

std::optional<PresetSceneTarget> selectedSceneTargetTemplate(const UiState& state,
                                                              const std::string& key)
{
  if (!state.bank.presets[state.activePreset].sceneSet) return std::nullopt;
  PresetSceneTarget address;
  if (state.paramTarget == UiParamTarget::Globals) {
    if (key != "inputGainDb") return std::nullopt;
    address.target = PresetSceneTargetType::InputGainDb;
  } else {
    const auto* block = selectedUiBlock(state);
    if (!block) return std::nullopt;
    const bool wdw = block->type == "dualRig"
      && block->params.value("routing", std::string{}) == "wdw";
    if (wdw && (key == "dryEnabled" || key == "dryLevelDb" || key == "dryPan"
                || key == "wetEnabled" || key == "wetLevelDb" || key == "wetWidth")) {
      address.target = PresetSceneTargetType::WdwLane;
      address.lane = key.starts_with("dry") ? "dry" : "wet";
      if (key.ends_with("Enabled")) address.parameter = "enabled";
      else if (key.ends_with("LevelDb")) address.parameter = "levelDb";
      else if (key == "dryPan") address.parameter = "pan";
      else address.parameter = "width";
    } else {
      address.target = key == "blockEnabled" ? PresetSceneTargetType::BlockEnabled
                                               : PresetSceneTargetType::Parameter;
      address.blockId = block->id;
      if (address.target == PresetSceneTargetType::Parameter) address.parameter = key;
    }
  }
  const auto candidates = captureSceneTargets(activePresetToPreset(state));
  const auto found = std::find_if(candidates.begin(), candidates.end(),
    [&](const PresetSceneTarget& candidate) { return sameSceneAddress(candidate, address); });
  return found == candidates.end() ? std::nullopt
                                   : std::optional<PresetSceneTarget>{*found};
}

void applySharedSceneTarget(UiState& state, const PresetSceneTarget& target)
{
  auto& preset = state.bank.presets[state.activePreset];
  if (target.target == PresetSceneTargetType::InputGainDb) {
    preset.global.inputGainDb = target.value.get<float>();
    return;
  }
  auto* block = selectedUiBlock(state);
  if (!block) return;
  if (target.target == PresetSceneTargetType::WdwLane) {
    const std::string prefix = target.lane == "dry" ? "dry" : "wet";
    const std::string key = target.parameter == "enabled" ? prefix + "Enabled"
      : target.parameter == "levelDb" ? prefix + "LevelDb"
      : target.parameter == "pan" ? "dryPan" : "wetWidth";
    block->params[key] = target.value;
  } else if (target.target == PresetSceneTargetType::BlockEnabled) {
    block->enabled = target.value.get<bool>();
  } else {
    block->params[target.parameter] = target.value;
  }
}

} // namespace

std::optional<std::size_t> selectedParameterSceneTargetIndex(const UiState& state,
                                                              const std::string& key)
{
  const auto& set = state.bank.presets[state.activePreset].sceneSet;
  const auto address = selectedSceneTargetTemplate(state, key);
  if (!set || !address || state.editingScene >= set->scenes.size()) return std::nullopt;
  const auto& targets = set->scenes[state.editingScene].targets;
  const auto found = std::find_if(targets.begin(), targets.end(),
    [&](const PresetSceneTarget& target) { return sameSceneAddress(target, *address); });
  if (found == targets.end()) return std::nullopt;
  return static_cast<std::size_t>(std::distance(targets.begin(), found));
}

std::optional<std::size_t> selectedParameterRuntimeTargetIndex(const UiState& state,
                                                               const std::string& key)
{
  const auto& set = state.bank.presets[state.activePreset].sceneSet;
  const auto address = selectedSceneTargetTemplate(state, key);
  if (!set || !address || !selectedParameterSceneTargetIndex(state, key)) return std::nullopt;
  const auto& targets = set->scenes[0].targets;
  const auto found = std::find_if(targets.begin(), targets.end(), [&](const auto& target) {
    return sameSceneAddress(target, *address);
  });
  if (found == targets.end()) return std::nullopt;
  return static_cast<std::size_t>(std::distance(targets.begin(), found));
}

std::optional<nlohmann::json> selectedParameterSceneValue(const UiState& state,
                                                           const std::string& key)
{
  const auto index = selectedParameterSceneTargetIndex(state, key);
  const auto& set = state.bank.presets[state.activePreset].sceneSet;
  if (!index || !set) return std::nullopt;
  return set->scenes[state.editingScene].targets[*index].value;
}

UiSceneScope selectedParameterSceneScope(const UiState& state, const std::string& key)
{
  if (!selectedSceneTargetTemplate(state, key)) return UiSceneScope::Unavailable;
  return selectedParameterSceneTargetIndex(state, key) ? UiSceneScope::ThisScene
                                                        : UiSceneScope::Shared;
}

bool setSelectedParameterSceneScope(UiState& state, const std::string& key,
                                    UiSceneScope scope)
{
  if (scope == UiSceneScope::Unavailable || !previewIsSynchronized(state)) return false;
  auto& set = state.bank.presets[state.activePreset].sceneSet;
  auto candidate = selectedSceneTargetTemplate(state, key);
  if (!set || !candidate) return false;
  const auto current = selectedParameterSceneScope(state, key);
  if (current == scope) return true;
  const auto rollback = previewSnapshot(state);
  rememberBlockEdit(state);
  if (scope == UiSceneScope::ThisScene) {
    for (auto& scene : set->scenes) scene.targets.push_back(*candidate);
  } else {
    const auto index = selectedParameterSceneTargetIndex(state, key);
    if (!index) return false;
    candidate->value = set->scenes[state.editingScene].targets[*index].value;
    applySharedSceneTarget(state, *candidate);
    for (auto& scene : set->scenes) {
      std::erase_if(scene.targets, [&](const auto& target) { return sameSceneAddress(target, *candidate); });
    }
  }
  state.dirty = true;
  queuePreview(state, rollback, scope == UiSceneScope::ThisScene
    ? "make parameter per scene" : "make parameter shared");
  setUiStatus(state, scope == UiSceneScope::ThisScene
    ? "Parameter now belongs to each scene - Undo"
    : "Using this scene's value across all scenes - Undo");
  markUiChanged(state, UiChange::Header | UiChange::Presets | UiChange::Parameters
                       | UiChange::Chain);
  return true;
}

bool requestCurrentSoundCapture(UiState& state)
{
  const auto& set = state.bank.presets[state.activePreset].sceneSet;
  if (!set || state.sceneCapturePending) return false;
  if (state.scenes.transitioning || state.scenes.pending) {
    setUiStatus(state, "Wait for the scene transition to finish", true);
    return false;
  }
  state.sceneCapturePending = true;
  setUiStatus(state, "Capturing current scene-owned sound...");
  markUiChanged(state, UiChange::Presets | UiChange::Status);
  return true;
}

bool completeCurrentSoundCapture(UiState& state, const std::vector<float>& values)
{
  auto& set = state.bank.presets[state.activePreset].sceneSet;
  if (!state.sceneCapturePending || !set || state.editingScene >= set->scenes.size()) return false;
  state.sceneCapturePending = false;
  auto& targets = set->scenes[state.editingScene].targets;
  auto captured = targets;
  const auto& runtimeTargets = set->scenes[0].targets;
  if (values.size() != runtimeTargets.size() || targets.size() != runtimeTargets.size()
      || std::any_of(values.begin(), values.end(), [](float value) { return !std::isfinite(value); })) {
    setUiStatus(state, "Current sound capture did not match this scene bank", true);
    markUiChanged(state, UiChange::Presets | UiChange::Status);
    return false;
  }
  for (auto& target : captured) {
    const auto found = std::find_if(runtimeTargets.begin(), runtimeTargets.end(), [&](const auto& reference) {
      return sameSceneAddress(target, reference);
    });
    if (found == runtimeTargets.end()) {
      setUiStatus(state, "Current sound capture did not match this scene bank", true);
      return false;
    }
    const auto value = values[static_cast<std::size_t>(std::distance(runtimeTargets.begin(), found))];
    target.value = target.value.is_boolean() ? nlohmann::json(value >= 0.5f) : nlohmann::json(value);
  }
  rememberBlockEdit(state);
  targets = std::move(captured);
  ++state.sceneDraftRevision;
  state.dirty = true;
  setUiStatus(state, "Captured " + std::to_string(targets.size())
                     + " scene-owned values - Undo");
  markUiChanged(state, UiChange::Header | UiChange::Presets | UiChange::Parameters
                       | UiChange::Status);
  return true;
}

void failCurrentSoundCapture(UiState& state, std::string error)
{
  if (!state.sceneCapturePending) return;
  state.sceneCapturePending = false;
  setUiStatus(state, std::move(error), true);
  markUiChanged(state, UiChange::Presets | UiChange::Status);
}

namespace {

bool updateSelectedSceneTargetValue(UiState& state, const std::string& key,
                                    nlohmann::json value)
{
  const auto index = selectedParameterSceneTargetIndex(state, key);
  auto& set = state.bank.presets[state.activePreset].sceneSet;
  if (!index || !set) return false;
  auto& target = set->scenes[state.editingScene].targets[*index];
  if (target.value == value) return true;
  rememberBlockEdit(state);
  set->scenes[state.editingScene].targets[*index].value = std::move(value);
  ++state.sceneDraftRevision;
  state.dirty = true;
  markUiChanged(state, UiChange::Header | UiChange::Presets | UiChange::Parameters);
  return true;
}

} // namespace

void closeParamDrawer(UiState& state)
{
  state.paramDrawerOpen = false;
  markUiChanged(state, UiChange::Parameters | UiChange::Drawers);
}

void setCategoryFilter(UiState& state, std::string filter)
{
  // Keep this in step with the drawer's filter buttons. A category missing here
  // falls back to "all", which reads as a dead button.
  static constexpr std::array valid = {
    "all", "amps", "cabs", "drive", "utility", "modulation", "delay", "reverb",
  };
  const auto found = std::find(valid.begin(), valid.end(), filter);
  state.categoryFilter = found == valid.end() ? "all" : std::move(filter);
  markUiChanged(state, UiChange::Drawers);
}

Preset activePresetToPreset(const UiState& state)
{
  Preset preset;
  const auto& uiPreset = state.bank.presets[state.activePreset];
  preset.version = uiPreset.version;
  preset.name = uiPreset.name;
  preset.routing = uiPreset.routing;
  preset.global = uiPreset.global;
  preset.expression = uiPreset.expression;
  preset.midiBindings = uiPreset.midiBindings;
  preset.sceneMidiBindings = uiPreset.sceneMidiBindings;
  preset.sceneSet = uiPreset.sceneSet;
  const auto convertBlock = [&](const auto& self, const UiBlock& block) -> PresetBlock {
    PresetBlock converted{block.id, block.type, block.enabled, block.assetPath,
                          block.params.is_null() ? nlohmann::json::object() : block.params};
    converted.sceneBypass = block.sceneBypass;
    for (std::size_t lane = 0; lane < converted.lanes.size(); ++lane) {
      for (const auto& child : block.lanes[lane]) converted.lanes[lane].push_back(self(self, child));
    }
    return converted;
  };
  if (uiPreset.routing == "wdw") {
    preset.version = uiPreset.sceneSet ? 4 : 3;
    preset.blocks.clear();
    WdwRouting routing = uiPreset.wdw.value_or(WdwRouting{});
    const auto wdwRig = std::find_if(uiPreset.blocks.begin(), uiPreset.blocks.end(), [](const UiBlock& block) {
      return block.type == "dualRig" && block.params.value("routing", std::string{}) == "wdw";
    });
    if (wdwRig != uiPreset.blocks.end()) {
      routing.dry.blocks.clear();
      routing.wet.blocks.clear();
      for (const auto& block : wdwRig->lanes[0]) {
        routing.dry.blocks.push_back(convertBlock(convertBlock, block));
      }
      for (const auto& block : wdwRig->lanes[1]) {
        routing.wet.blocks.push_back(convertBlock(convertBlock, block));
      }
      routing.dry.levelDb = wdwRig->params.value("dryLevelDb", routing.dry.levelDb);
      routing.dry.pan = wdwRig->params.value("dryPan", routing.dry.pan);
      routing.dry.enabled = wdwRig->enabled
        && wdwRig->params.value("dryEnabled", routing.dry.enabled);
      routing.wet.levelDb = wdwRig->params.value("wetLevelDb", routing.wet.levelDb);
      routing.wet.width = wdwRig->params.value("wetWidth", routing.wet.width);
      routing.wet.enabled = wdwRig->enabled
        && wdwRig->params.value("wetEnabled", routing.wet.enabled);
    }
    preset.wdw = std::move(routing);
    return preset;
  }
  for (const auto& block : uiPreset.blocks) preset.blocks.push_back(convertBlock(convertBlock, block));
  return preset;
}

bool presetHasUnavailableAssets(const UiState& state, std::size_t presetIndex)
{
  if (presetIndex >= state.bank.presets.size()) return false;
  const auto unavailable = [&](const auto& self, const UiBlock& block) -> bool {
    if (!block.enabled) return false;
    if (block.type == "dualRig") {
      for (const auto& lane : block.lanes) {
        for (const auto& child : lane) {
          if (self(self, child)) return true;
        }
      }
      return false;
    }
    if (block.enabled && block.type == "dualAmp") {
      for (const char* key : {"leftNamAsset", "leftIrAsset", "rightNamAsset", "rightIrAsset"}) {
        const auto path = block.params.value(key, std::string{});
        if (path.empty()) return true;
        const bool installed = std::any_of(state.assets.begin(), state.assets.end(),
          [&](const UiAsset& asset) { return asset.path == path; });
        if (!installed) return true;
      }
      return false;
    }
    if (block.type != "nam" && block.type != "cab") return false;
    if (block.assetPath.empty()) return true;
    const bool installed = std::any_of(state.assets.begin(), state.assets.end(), [&](const UiAsset& asset) {
      return asset.path == block.assetPath;
    });
    return !installed;
  };
  for (const auto& block : state.bank.presets[presetIndex].blocks) {
    if (unavailable(unavailable, block)) return true;
  }
  return false;
}

void replaceActivePreset(UiState& state, const Preset& preset)
{
  auto& uiPreset = state.bank.presets[state.activePreset];
  uiPreset.version = preset.version;
  uiPreset.name = preset.name;
  uiPreset.routing = preset.routing;
  uiPreset.wdw = preset.wdw;
  uiPreset.global = preset.global;
  uiPreset.expression = preset.expression;
  uiPreset.midiBindings = preset.midiBindings;
  uiPreset.sceneMidiBindings = preset.sceneMidiBindings;
  uiPreset.sceneSet = preset.sceneSet;
  if (uiPreset.sceneSet) {
    const auto& canonical = uiPreset.sceneSet->scenes.front().targets;
    for (std::size_t i = 1; i < uiPreset.sceneSet->scenes.size(); ++i) {
      auto& targets = uiPreset.sceneSet->scenes[i].targets;
      if (targets.size() != canonical.size()) continue;
      std::vector<PresetSceneTarget> ordered;
      for (const auto& address : canonical) {
        const auto found = std::find_if(targets.begin(), targets.end(), [&](const auto& target) {
          return sameSceneAddress(address, target);
        });
        if (found == targets.end()) break;
        ordered.push_back(*found);
      }
      if (ordered.size() == targets.size()) targets = std::move(ordered);
    }
  }
  uiPreset.blocks.clear();
  const auto convertBlock = [&](const auto& self, const PresetBlock& source) -> UiBlock {
    UiBlock converted{source.id,
                      source.type,
                      labelForBlockType(source.type),
                      assetNameForBlock(state, source),
                      source.asset,
                      source.enabled,
                      paramsWithKnownDefaults(source.type, source.params)};
    converted.sceneBypass = source.sceneBypass;
    for (const auto& asset : state.assets) {
      if (asset.path == source.asset) {
        converted.modelParameterSpecs = asset.modelParameterSpecs;
        converted.modelSlimmable = asset.modelSlimmable;
      }
    }
    for (std::size_t lane = 0; lane < converted.lanes.size(); ++lane) {
      for (const auto& child : source.lanes[lane]) converted.lanes[lane].push_back(self(self, child));
    }
    return converted;
  };

  if (preset.routing == "wdw" && preset.wdw) {
    UiBlock rig;
    rig.id = "wdw-routing";
    rig.type = "dualRig";
    rig.label = "Wet / Dry / Wet";
    rig.assetName = "Dry " + std::to_string(preset.wdw->dry.blocks.size())
      + " blocks  /  Wet " + std::to_string(preset.wdw->wet.blocks.size()) + " blocks";
    rig.enabled = preset.wdw->dry.enabled || preset.wdw->wet.enabled;
    rig.params = paramsWithKnownDefaults("dualRig", {
      {"routing", "wdw"},
      {"dryEnabled", preset.wdw->dry.enabled},
      {"dryLevelDb", preset.wdw->dry.levelDb},
      {"dryPan", preset.wdw->dry.pan},
      {"wetEnabled", preset.wdw->wet.enabled},
      {"wetLevelDb", preset.wdw->wet.levelDb},
      {"wetWidth", preset.wdw->wet.width},
    });
    for (const auto& block : preset.wdw->dry.blocks) {
      rig.lanes[0].push_back(convertBlock(convertBlock, block));
    }
    for (const auto& block : preset.wdw->wet.blocks) {
      rig.lanes[1].push_back(convertBlock(convertBlock, block));
    }
    uiPreset.blocks.push_back(std::move(rig));
  }

  for (const auto& block : preset.blocks) {
    if (uiPreset.blocks.size() == kMaxEffectBlocks) {
      break;
    }
    uiPreset.blocks.push_back(convertBlock(convertBlock, block));
  }
  state.selectedBlock = 0;
  state.selectedBlockId.clear();
  state.dirty = false;
  state.pendingPreview.reset();
  state.paramDrawerOpen = false;
  state.blockDrawerOpen = false;
  state.blockEditUndo.reset();
  state.navigationPrompt.reset();
  markUiChanged(state, UiChange::All);
}

void selectGlobalParams(UiState& state)
{
  state.paramTarget = UiParamTarget::Globals;
  state.blockDrawerOpen = false;
  state.paramDrawerOpen = true;
  markUiChanged(state, UiChange::Chain | UiChange::Parameters | UiChange::Drawers);
}

void setSelectedBlockEnabled(UiState& state, bool enabled)
{
  if (!previewIsSynchronized(state)) return;
  auto* block = selectedUiBlock(state);
  if (!block) return;
  if (selectedParameterSceneScope(state, "blockEnabled") == UiSceneScope::ThisScene) {
    updateSelectedSceneTargetValue(state, "blockEnabled", enabled);
    return;
  }
  if (block->enabled == enabled) return;
  const auto* rig = selectedWdwRig(state);
  if (rig && !enabled && selectedBlockIsLaneChild(state)
      && block->type == "nam") {
    setUiStatus(state, "Each WDW lane needs its required " + block->label, true);
    return;
  }
  const auto previewRollback = previewSnapshot(state);
  rememberBlockEdit(state);
  block->enabled = enabled;
  state.dirty = true;
  const auto operation = std::string(enabled ? "enable " : "bypass ") + block->assetName;
  queuePreviewOrDeferWdw(state, previewRollback, operation, rig);
  markUiChanged(state, UiChange::Header | UiChange::Chain | UiChange::Parameters);
}

bool setSelectedBlockEnabledLive(UiState& state, bool enabled)
{
  if (!previewIsSynchronized(state)) return false;
  auto* block = selectedUiBlock(state);
  if (!block) return false;
  if (selectedParameterSceneScope(state, "blockEnabled") == UiSceneScope::ThisScene)
    return updateSelectedSceneTargetValue(state, "blockEnabled", enabled);
  if (block->enabled == enabled) return false;
  const auto* rig = selectedWdwRig(state);
  if (rig && !enabled && selectedBlockIsLaneChild(state)
      && block->type == "nam") {
    setUiStatus(state, "Each WDW lane needs its required " + block->label, true);
    return false;
  }
  rememberBlockEdit(state);
  block->enabled = enabled;
  state.dirty = true;
  markUiChanged(state, UiChange::Header | UiChange::Chain | UiChange::Parameters);
  return true;
}

void setActiveInputGainDb(UiState& state, float db)
{
  db = clampFloat(db, -60.0f, 12.0f);
  if (selectedParameterSceneScope(state, "inputGainDb") == UiSceneScope::ThisScene) {
    updateSelectedSceneTargetValue(state, "inputGainDb", db);
    return;
  }
  state.bank.presets[state.activePreset].global.inputGainDb = db;
  state.dirty = true;
  markUiChanged(state, UiChange::Header | UiChange::Parameters);
}

void setActiveOutputGainDb(UiState& state, float db)
{
  state.bank.presets[state.activePreset].global.outputGainDb = clampFloat(db, -60.0f, 12.0f);
  state.dirty = true;
  markUiChanged(state, UiChange::Header | UiChange::Parameters);
}

void setMasterVolume(UiState& state, int volume)
{
  volume = std::clamp(volume, 0, 100);
  if (state.masterVolume == volume) {
    return;
  }
  state.masterVolume = volume;
  markUiChanged(state, UiChange::Header);
}

bool setSelectedBlockParam(UiState& state, const std::string& key, float value)
{
  auto* selected = selectedUiBlock(state);
  if (!selected) return false;
  auto& block = *selected;
  if ((block.type == "nam" || block.type == "namPedal") && key.starts_with("model:")) {
    if (!previewIsSynchronized(state) || !std::isfinite(value)) return false;
    const auto name = key.substr(6);
    const auto asset = std::find_if(state.assets.begin(), state.assets.end(), [&](const auto& a) { return a.path == block.assetPath; });
    if (asset == state.assets.end()) return false;
    for (const auto& spec : asset->modelParameterSpecs) {
      if (spec.value("name", std::string{}) != name) continue;
      value = std::clamp(value, spec.at("min").get<float>(), spec.at("max").get<float>());
      if (spec.value("type", std::string{"continuous"}) == "switch") value = std::round(value);
      rememberBlockEdit(state);
      if (!block.params.contains("modelParameters") || !block.params["modelParameters"].is_object())
        block.params["modelParameters"] = nlohmann::json::object();
      block.params["modelParameters"][name] = value;
      state.dirty = true;
      // Learned controls use the live parameter callback, like other numeric
      // effects. Rebuilding the chain here loses history and blocks slider drags.
      markUiChanged(state, UiChange::Header | UiChange::Parameters);
      return true;
    }
    return false;
  }
  if (block.type == "nam" || block.type == "namPedal") {
    if (!std::isfinite(value)) return false;
    if (key == "inputGainDb") {
      value = clampFloat(value, -24.0f, 24.0f);
    } else if (key == "outputGainDb") {
      value = clampFloat(value, -60.0f, 12.0f);
    } else {
      return false;
    }
  } else if (block.type == "cab") {
    if (key == "levelDb") {
      value = clampFloat(value, -60.0f, 12.0f);
    } else if (key == "mix") {
      value = clampFloat(value, 0.0f, 1.0f);
    }
  } else if (block.type == "irreverb" && key == "reverbTimeRatio") {
    value = std::isfinite(value) ? clampFloat(value, 0.25f, 1.0f) : 1.0f;
  } else if (block.type == "dualAmp" || block.type == "dualRig") {
    if (!previewIsSynchronized(state)) return false;
    const bool wdw = block.type == "dualRig"
      && block.params.value("routing", std::string{}) == "wdw";
    if (key == "leftCabLevelDb" || key == "rightCabLevelDb"
        || key == "leftLevelDb" || key == "rightLevelDb"
        || (wdw && (key == "dryLevelDb" || key == "wetLevelDb"))) {
      value = clampFloat(value, -60.0f, 12.0f);
    } else if (key == "leftCabMix" || key == "rightCabMix") {
      value = clampFloat(value, 0.0f, 1.0f);
    } else if (wdw && key == "dryPan") {
      value = clampFloat(value, -1.0f, 1.0f);
    } else if (wdw && key == "wetWidth") {
      value = clampFloat(value, 0.0f, 1.0f);
    } else {
      return false;
    }
  } else if (const auto* descriptor = findDaisyFxDescriptor(block.type, block.params.value("mode", ""))) {
    for (const auto& param : descriptor->params) {
      if (param.key == key) {
        value = clampFloat(value, 0.0f, 1.0f);
        break;
      }
    }
  } else if (block.type == "dynamics" && block.params.value("mode", "") == "compressor") {
    if (key == "threshold_db") value = clampFloat(value, -60.0f, 0.0f);
    else if (key == "ratio") value = clampFloat(value, 1.0f, 20.0f);
    else if (key == "attack_ms") value = clampFloat(value, 0.1f, 200.0f);
    else if (key == "release_ms") value = clampFloat(value, 10.0f, 2000.0f);
    else if (key == "knee_db" || key == "makeup_db") value = clampFloat(value, 0.0f, 24.0f);
    else if (key == "input_gain_db") value = clampFloat(value, -24.0f, 24.0f);
    else if (key == "mix") value = clampFloat(value, 0.0f, 1.0f);
    else if (key == "sidechain_hpf_hz") value = clampFloat(value, 20.0f, 500.0f);
  } else if (block.type == "dynamics" && block.params.value("mode", "") == "noise_gate") {
    if (key == "threshold_db") value = clampFloat(value, -80.0f, 0.0f);
    else if (key == "reduction_db") value = clampFloat(value, 0.0f, 96.0f);
    else if (key == "attack_ms") value = clampFloat(value, 0.1f, 50.0f);
    else if (key == "hold_ms") value = clampFloat(value, 0.0f, 500.0f);
    else if (key == "release_ms") value = clampFloat(value, 10.0f, 2000.0f);
    else if (key == "hysteresis_db") value = clampFloat(value, 0.0f, 18.0f);
    else if (key == "sidechain_hpf_hz") value = clampFloat(value, 20.0f, 500.0f);
  } else if (block.type == "eq" && isConsoleEqMode(block.params)) {
    const auto found = std::find_if(kConsoleEqControls.begin(), kConsoleEqControls.end(),
      [&](const auto& control) { return control.key == key; });
    if (found == kConsoleEqControls.end() || !std::isfinite(value)) return false;
    value = clampFloat(value, found->minimum, found->maximum);
    if (!found->choices.empty()) value = std::round(value);
  } else if (block.type == "wah") {
    if (key == "position") value = clampFloat(value, 0.0f, 1.0f);
    else if (key == "level") value = clampFloat(value, -24.0f, 24.0f);
  }
  if (selectedParameterSceneScope(state, key) == UiSceneScope::ThisScene) {
    return updateSelectedSceneTargetValue(state, key, value);
  }
  const auto existing = block.params.find(key);
  if ((block.type == "dualAmp" || block.type == "dualRig")
      && existing != block.params.end() && existing->is_number()
      && existing->get<float>() == value) return false;
  const auto previewRollback = (block.type == "dualAmp" || block.type == "dualRig")
    ? std::optional<UiPreviewSnapshot>{previewSnapshot(state)} : std::nullopt;
  if (block.type == "dualAmp" || block.type == "dualRig") rememberBlockEdit(state);
  block.params[key] = value;
  state.dirty = true;
  if (previewRollback) {
    const auto* rig = block.type == "dualRig" ? &block : selectedWdwRig(state);
    queuePreviewOrDeferWdw(state, *previewRollback, "update " + block.assetName, rig, false);
  }
  markUiChanged(state, UiChange::Header | UiChange::Parameters);
  return true;
}

void setSelectedBlockParamValue(UiState& state, const std::string& key, nlohmann::json value)
{
  if (!previewIsSynchronized(state)) return;
  auto* selected = selectedUiBlock(state);
  if (!selected) return;
  auto& block = *selected;
  const bool compressorValue = block.type == "dynamics"
    && block.params.value("mode", "") == "compressor"
    && (key == "detector" || key == "auto_makeup");
  // Tape speed is a load-time property: it moves filter and solver
  // coefficients, so it reaches the engine by rebuilding the chain the way the
  // compressor's detector does. This allow-list is the only route a choice edit
  // has to requeue a preview.
  const bool tapeSpeedValue = block.type == "distortion"
    && block.params.value("mode", "") == "tape"
    && key == "speed" && value.is_string()
    && (value == "15" || value == "30");
  const bool namNanoValue = (block.type == "nam" || block.type == "namPedal")
    && key == "useNano" && value.is_boolean();
  const bool namInputValue = (block.type == "nam" || block.type == "namPedal") && key == "inputMode" && value.is_string()
    && (value == "sum" || value == "left" || value == "right");
  const bool namOutputModeValue = (block.type == "nam" || block.type == "namPedal") && key == "outputMode" && value.is_string()
    && (value == "normalized" || value == "raw" || value == "calibrated");
  const bool dualAmpInputValue = block.type == "dualAmp" && key == "inputMode" && value.is_string()
    && (value == "sum" || value == "left" || value == "right");
  const bool dualAmpToggleValue = block.type == "dualAmp" && value.is_boolean()
    && (key == "leftUseNano" || key == "rightUseNano"
        || key == "leftPolarityInvert" || key == "rightPolarityInvert");
  const bool dualRigInputValue = block.type == "dualRig" && key == "inputMode" && value.is_string()
    && (value == "sum" || value == "left" || value == "right");
  const bool dualRigJoinValue = block.type == "dualRig"
    && block.params.value("routing", std::string{}) != "wdw"
    && key == "join" && (value == "stereo" || value == "monoSum");
  const bool dualRigToggleValue = block.type == "dualRig" && value.is_boolean()
    && (key == "leftPolarityInvert" || key == "rightPolarityInvert");
  const bool wdwToggleValue = block.type == "dualRig"
    && block.params.value("routing", std::string{}) == "wdw"
    && value.is_boolean() && (key == "dryEnabled" || key == "wetEnabled");
  if (!compressorValue && !tapeSpeedValue && !namNanoValue && !namInputValue && !namOutputModeValue
      && !dualAmpInputValue && !dualAmpToggleValue
      && !dualRigInputValue && !dualRigJoinValue && !dualRigToggleValue && !wdwToggleValue) {
    return;
  }
  if (selectedParameterSceneScope(state, key) == UiSceneScope::ThisScene) {
    updateSelectedSceneTargetValue(state, key, std::move(value));
    return;
  }
  if (block.params.value(key, nlohmann::json{}) == value) return;
  const auto previewRollback = previewSnapshot(state);
  rememberBlockEdit(state);
  block.params[key] = std::move(value);
  state.dirty = true;
  const auto* rig = block.type == "dualRig" ? &block : selectedWdwRig(state);
  queuePreviewOrDeferWdw(state, previewRollback, "update " + block.assetName, rig, false);
  markUiChanged(state, UiChange::Header | UiChange::Parameters);
}

ParametricEqParams selectedParametricEqParams(const UiState& state)
{
  const auto* selected = selectedUiBlock(state);
  if (!selected) return defaultParametricEqParams();
  const auto& block = *selected;
  if (block.type != "eq" || !isParametricEqMode(block.params)) {
    return defaultParametricEqParams();
  }
  return parametricEqParamsFromJson(block.params);
}

bool setSelectedEqBand(UiState& state, std::size_t bandIndex, EqBandParams params)
{
  auto* selected = selectedUiBlock(state);
  if (!selected || bandIndex >= kParametricEqBandCount) return false;
  auto& block = *selected;
  if (block.type != "eq" || !isParametricEqMode(block.params)) {
    return false;
  }

  auto eqParams = parametricEqParamsFromJson(block.params);
  auto normalization = defaultParametricEqParams();
  normalization.bands[0] = params;
  params = parametricEqParamsFromJson(parametricEqParamsToJson(normalization)).bands[0];
  if (eqParams.bands[bandIndex] == params) {
    return true;
  }
  eqParams.bands[bandIndex] = params;
  block.params = parametricEqParamsToJson(eqParams);
  state.dirty = true;
  markUiChanged(state, UiChange::Header | UiChange::Parameters);
  return true;
}

bool resetSelectedEqBand(UiState& state, std::size_t bandIndex)
{
  if (bandIndex >= kParametricEqBandCount) {
    return false;
  }
  return setSelectedEqBand(state, bandIndex, defaultParametricEqBand(bandIndex));
}

bool setSelectedEqPassFilter(UiState& state, EqPassFilterKind kind, EqPassFilterParams params)
{
  auto* selected = selectedUiBlock(state);
  if (!selected) return false;
  auto& block = *selected;
  if (block.type != "eq" || !isParametricEqMode(block.params)) {
    return false;
  }

  auto eqParams = parametricEqParamsFromJson(block.params);
  auto normalization = defaultParametricEqParams();
  if (kind == EqPassFilterKind::HighPass) {
    normalization.highPass = params;
    params = parametricEqParamsFromJson(parametricEqParamsToJson(normalization)).highPass;
    if (eqParams.highPass == params) return true;
    eqParams.highPass = params;
  } else {
    normalization.lowPass = params;
    params = parametricEqParamsFromJson(parametricEqParamsToJson(normalization)).lowPass;
    if (eqParams.lowPass == params) return true;
    eqParams.lowPass = params;
  }
  block.params = parametricEqParamsToJson(eqParams);
  state.dirty = true;
  markUiChanged(state, UiChange::Header | UiChange::Parameters);
  return true;
}

bool resetSelectedEqPassFilter(UiState& state, EqPassFilterKind kind)
{
  return setSelectedEqPassFilter(state, kind, defaultEqPassFilter(kind));
}

bool previewIsSynchronized(const UiState& state)
{
  return !state.pendingPreview.has_value();
}

UiPreviewSnapshot captureUiPreviewSnapshot(const UiState& state)
{
  return previewSnapshot(state);
}

bool queuePreview(UiState& state, UiPreviewSnapshot rollback, std::string operation,
                  bool notifyOnSuccess)
{
  if (!previewIsSynchronized(state)) return false;
  state.pendingPreview = UiPreviewTransaction{std::move(rollback), std::move(operation), notifyOnSuccess};
  markUiChanged(state, UiChange::Header | UiChange::Chain | UiChange::Parameters | UiChange::Drawers);
  return true;
}

const UiPreviewTransaction* pendingStructuralPreview(const UiState& state)
{
  return state.pendingPreview ? &*state.pendingPreview : nullptr;
}

void completeStructuralPreview(UiState& state)
{
  const bool notifyOnSuccess = state.pendingPreview && state.pendingPreview->notifyOnSuccess;
  state.pendingPreview.reset();
  if (notifyOnSuccess) setUiStatus(state, "Chain updated");
  markUiChanged(state, UiChange::Header | UiChange::Chain | UiChange::Parameters | UiChange::Drawers);
}

void failStructuralPreview(UiState& state, std::string error)
{
  if (state.pendingPreview.has_value()) {
    const auto& rollback = state.pendingPreview->rollback;
    state.bank.presets[state.activePreset] = rollback.preset;
    state.selectedBlock = rollback.selectedBlock;
    state.selectedBlockId = rollback.selectedBlockId;
    state.paramTarget = rollback.paramTarget;
    state.dirty = rollback.dirty;
    state.blockDrawerOpen = rollback.blockDrawerOpen;
    state.paramDrawerOpen = rollback.paramDrawerOpen;
    state.blockEditUndo = rollback.blockEditUndo;
  }
  state.pendingPreview.reset();
  setUiStatus(state, "Could not apply chain: " + std::move(error), true);
  markUiChanged(state, UiChange::Header | UiChange::Chain | UiChange::Parameters | UiChange::Drawers);
}

bool requestPresetNavigation(UiState& state, UiNavigationTarget target)
{
  if (!previewIsSynchronized(state) || target.bank < 0 || target.bank > 99
      || target.preset >= state.bank.presets.size()) {
    return false;
  }
  if (target.bank == state.activeBank && target.preset == state.activePreset) return false;
  if (state.dirty) {
    state.navigationPrompt = target;
    markUiChanged(state, UiChange::Drawers | UiChange::Status);
    return false;
  }
  return true;
}

std::optional<UiNavigationTarget> confirmNavigation(UiState& state, UiNavigationDecision decision)
{
  if (!state.navigationPrompt.has_value()) return std::nullopt;
  if (decision == UiNavigationDecision::Cancel) {
    state.navigationPrompt.reset();
    markUiChanged(state, UiChange::Drawers | UiChange::Status);
    return std::nullopt;
  }
  auto target = std::move(state.navigationPrompt);
  state.navigationPrompt.reset();
  markUiChanged(state, UiChange::Drawers | UiChange::Status);
  return target;
}

void updateRealtimeTelemetry(UiState& state, const RuntimeTelemetry& telemetry)
{
  const bool visibleChanged = state.telemetry.overBudget != telemetry.overBudget
    || state.telemetry.maxMs != telemetry.maxMs
    || state.telemetry.bufferFreePercent != telemetry.bufferFreePercent
    || state.effectsBypassed != telemetry.bypassed;
  state.telemetry = telemetry;
  state.effectsBypassed = telemetry.bypassed;
  if (visibleChanged) markUiChanged(state, UiChange::Telemetry);
}

void updateClipDebugTelemetry(UiState& state, UiClipDebugTelemetry telemetry)
{
  const bool visibleChanged = state.clipDebug.enabled != telemetry.enabled
    || state.clipDebug.overloaded != telemetry.overloaded
    || state.clipDebug.firstStage != telemetry.firstStage
    || state.clipDebug.peakDb != telemetry.peakDb
    || state.clipDebug.overloadFrames != telemetry.overloadFrames
    || state.clipDebug.limiterFrames != telemetry.limiterFrames;
  state.clipDebug = std::move(telemetry);
  if (visibleChanged) markUiChanged(state, UiChange::Telemetry);
}

void updateCompressorGainReduction(UiState& state, float reductionDb)
{
  state.compressorGainReductionDb = reductionDb;
}

void updateControlInputTelemetry(UiState& state, UiControlInputTelemetry telemetry)
{
  telemetry.expressionPosition = std::clamp(telemetry.expressionPosition, 0.0f, 1.0f);
  const bool visibleChanged = state.controlInputs.midiConfigured != telemetry.midiConfigured
    || state.controlInputs.midiConnected != telemetry.midiConnected
    || state.controlInputs.expressionConnected != telemetry.expressionConnected
    || state.controlInputs.expressionPositionKnown != telemetry.expressionPositionKnown
    || std::fabs(state.controlInputs.expressionPosition - telemetry.expressionPosition) >= 0.005f
    || state.controlInputs.expressionRawKnown != telemetry.expressionRawKnown
    || state.controlInputs.expressionRaw != telemetry.expressionRaw;
  state.controlInputs = telemetry;
  if (visibleChanged) markUiChanged(state, UiChange::Telemetry);
}

void updateSceneTelemetry(UiState& state, UiSceneTelemetry telemetry)
{
  telemetry.currentScene = std::min<std::size_t>(telemetry.currentScene, 3);
  telemetry.destinationScene = std::min<std::size_t>(telemetry.destinationScene, 3);
  telemetry.progress = std::clamp(telemetry.progress, 0.0f, 1.0f);
  const bool changed = state.scenes.currentScene != telemetry.currentScene
    || state.scenes.destinationScene != telemetry.destinationScene
    || std::fabs(state.scenes.progress - telemetry.progress) >= 0.001f
    || state.scenes.pending != telemetry.pending
    || state.scenes.transitioning != telemetry.transitioning
    || state.scenes.altered != telemetry.altered
    || state.scenes.pedalOverride != telemetry.pedalOverride
    || state.scenes.rejection != telemetry.rejection;
  state.scenes = std::move(telemetry);
  if (changed) markUiChanged(state, UiChange::Telemetry);
}

bool parameterSupportsExpression(const UiState& state, const ParameterControl& control)
{
  if (state.paramTarget != UiParamTarget::Block
      || control.kind != ParameterControlKind::Continuous
      || !(control.maximum > control.minimum)) return false;
  const auto* block = selectedUiBlock(state);
  if (!block) return false;
  if (block->type == "mod" || block->type == "delay" || block->type == "reverb"
      || block->type == "dynamics" || block->type == "wah") return true;
  if (block->type == "nam" || block->type == "namPedal") {
    return control.key == "inputGainDb" || control.key == "outputGainDb";
  }
  return block->type == "cab" && (control.key == "mix" || control.key == "levelDb");
}

bool parameterHasMidiBinding(const UiState& state, const ParameterControl& control)
{
  if (state.paramTarget != UiParamTarget::Block) return false;
  const auto* block = selectedUiBlock(state);
  if (!block) return false;
  const auto& bindings = state.bank.presets[state.activePreset].midiBindings;
  return std::any_of(bindings.begin(), bindings.end(), [&](const PresetMidiBinding& binding) {
    return std::any_of(binding.actions.begin(), binding.actions.end(),
      [&](const PresetMidiAction& action) {
        return action.target == PresetMidiTargetType::Parameter
          && action.blockId == block->id && action.parameter == control.key;
      });
  });
}

bool toggleExpressionAssignment(UiState& state, const ParameterControl& control)
{
  if (!parameterSupportsExpression(state, control)) return false;
  const auto* block = selectedUiBlock(state);
  if (!block) return false;
  auto& assignment = state.bank.presets[state.activePreset].expression;
  if (assignment && assignment->blockId == block->id
      && assignment->parameter == control.key) {
    assignment.reset();
    setUiStatus(state, "Expression assignment cleared");
  } else {
    assignment = PresetExpression{block->id, control.key,
                                  control.minimum, control.maximum, false};
    setUiStatus(state, "Expression assigned to " + block->label + " / " + control.label);
  }
  state.dirty = true;
  markUiChanged(state, UiChange::Header | UiChange::Parameters | UiChange::Telemetry);
  return true;
}

bool beginMidiLearn(UiState& state, const ParameterControl& control)
{
  if (!parameterSupportsExpression(state, control) || selectedBlockIsLaneChild(state)) return false;
  const auto* block = selectedUiBlock(state);
  if (!block) return false;
  state.midiLearn = {};
  state.midiLearn.stage = UiMidiLearnStage::Waiting;
  state.midiLearn.action = {
    PresetMidiTargetType::Parameter, block->id, control.key,
    control.minimum, control.maximum,
  };
  state.midiLearn.targetMinimum = control.minimum;
  state.midiLearn.targetMaximum = control.maximum;
  state.midiLearn.targetCurrent = control.value;
  setUiStatus(state, "MIDI Learn: move a pedal or press a footswitch");
  markUiChanged(state, UiChange::Parameters | UiChange::Status);
  return true;
}

bool beginMidiLearnForBlockEnabled(UiState& state)
{
  if (state.paramTarget != UiParamTarget::Block || selectedBlockIsLaneChild(state)) return false;
  const auto* block = selectedUiBlock(state);
  if (!block) return false;
  if (isWdwRig(*block)) {
    setUiStatus(state, "MIDI Learn is unavailable for the WDW routing container", true);
    return false;
  }
  state.midiLearn = {};
  state.midiLearn.stage = UiMidiLearnStage::Waiting;
  state.midiLearn.mode = PresetMidiBindingMode::Toggle;
  state.midiLearn.modeExplicit = true;
  state.midiLearn.action = {
    PresetMidiTargetType::BlockEnabled, block->id, "",
    block->enabled ? 1.0f : 0.0f, block->enabled ? 0.0f : 1.0f,
  };
  state.midiLearn.targetMinimum = 0.0f;
  state.midiLearn.targetMaximum = 1.0f;
  state.midiLearn.targetCurrent = block->enabled ? 1.0f : 0.0f;
  setUiStatus(state, "MIDI Learn: press a footswitch for bypass");
  markUiChanged(state, UiChange::Parameters | UiChange::Status);
  return true;
}

bool observeMidiLearnControlChange(
  UiState& state, int channel, int controlChange, int value)
{
  if (state.midiLearn.stage == UiMidiLearnStage::None) return false;
  channel = std::clamp(channel, 0, 15);
  controlChange = std::clamp(controlChange, 0, 127);
  value = std::clamp(value, 0, 127);
  auto& learn = state.midiLearn;
  if (learn.stage == UiMidiLearnStage::Waiting) {
    learn.channel = channel;
    learn.controlChange = controlChange;
    learn.stage = UiMidiLearnStage::Captured;
  }
  if (controlChange == learn.controlChange && channel == learn.channel
      && learn.stage != UiMidiLearnStage::Advanced) {
    learn.observedMinimum = std::min(learn.observedMinimum, value);
    learn.observedMaximum = std::max(learn.observedMaximum, value);
    ++learn.observedCount;
    markUiChanged(state, UiChange::Status | UiChange::Parameters);
  }
  // While the learn sheet is open, MIDI belongs to it and must not also
  // change a bank, tuner state, or an older mapping.
  return true;
}

void showAdvancedMidiLearn(UiState& state)
{
  if (state.midiLearn.stage != UiMidiLearnStage::Captured) return;
  state.midiLearn.stage = UiMidiLearnStage::Advanced;
  markUiChanged(state, UiChange::Parameters | UiChange::Status);
}

void setMidiLearnMode(UiState& state, PresetMidiBindingMode mode)
{
  auto& learn = state.midiLearn;
  if (learn.stage == UiMidiLearnStage::None || learn.controlChange < 0) return;
  learn.mode = mode;
  learn.modeExplicit = true;
  if (mode == PresetMidiBindingMode::Continuous) {
    learn.action.value1 = learn.targetMinimum;
    learn.action.value2 = learn.targetMaximum;
  } else {
    learn.action.value1 = learn.targetCurrent;
    const float distanceToMinimum = std::fabs(learn.targetCurrent - learn.targetMinimum);
    const float distanceToMaximum = std::fabs(learn.targetMaximum - learn.targetCurrent);
    learn.action.value2 = distanceToMaximum >= distanceToMinimum
      ? learn.targetMaximum : learn.targetMinimum;
  }
  markUiChanged(state, UiChange::Parameters);
}

void setMidiLearnEndpoint(UiState& state, std::size_t endpoint, float value)
{
  auto& learn = state.midiLearn;
  if (learn.stage != UiMidiLearnStage::Advanced || !std::isfinite(value)) return;
  value = std::clamp(value, learn.targetMinimum, learn.targetMaximum);
  if (endpoint == 0) learn.action.value1 = value;
  else if (endpoint == 1) learn.action.value2 = value;
  else return;
  markUiChanged(state, UiChange::Parameters);
}

bool commitMidiLearn(UiState& state)
{
  auto& learn = state.midiLearn;
  if ((learn.stage != UiMidiLearnStage::Captured
       && learn.stage != UiMidiLearnStage::Advanced)
      || learn.controlChange < 0) return false;
  const auto previewRollback = previewSnapshot(state);
  const auto* targetBlock = selectedUiBlock(state);
  const bool mustPrepareBypassedBlock = previewIsSynchronized(state)
    && learn.action.target == PresetMidiTargetType::BlockEnabled
    && targetBlock && targetBlock->id == learn.action.blockId && !targetBlock->enabled;
  if (!learn.modeExplicit) {
    const bool swept = learn.observedCount >= 3
      && learn.observedMaximum - learn.observedMinimum >= 8;
    learn.mode = swept ? PresetMidiBindingMode::Continuous : PresetMidiBindingMode::Toggle;
    if (!swept) setMidiLearnMode(state, PresetMidiBindingMode::Toggle);
  }

  auto& bindings = state.bank.presets[state.activePreset].midiBindings;
  const auto sameTarget = [&](const PresetMidiAction& action) {
    return action.target == learn.action.target
      && action.blockId == learn.action.blockId
      && action.parameter == learn.action.parameter;
  };
  for (auto& binding : bindings) {
    std::erase_if(binding.actions, sameTarget);
  }
  std::erase_if(bindings, [](const PresetMidiBinding& binding) {
    return binding.actions.empty();
  });

  auto binding = std::find_if(bindings.begin(), bindings.end(), [&](const PresetMidiBinding& item) {
    return item.channel == learn.channel
      && item.controlChange == learn.controlChange;
  });
  if (binding == bindings.end()) {
    bindings.push_back({learn.channel, static_cast<std::uint8_t>(learn.controlChange),
                        learn.mode, {learn.action}});
  } else {
    binding->mode = learn.mode;
    binding->actions.push_back(learn.action);
  }
  const auto controller = learn.controlChange;
  state.midiLearn = {};
  state.dirty = true;
  if (mustPrepareBypassedBlock) {
    queuePreview(state, previewRollback, "prepare MIDI scene");
  }
  setUiStatus(state, "MIDI CC " + std::to_string(controller) + " learned");
  markUiChanged(state, UiChange::Header | UiChange::Parameters | UiChange::Status);
  return true;
}

void cancelMidiLearn(UiState& state)
{
  if (state.midiLearn.stage == UiMidiLearnStage::None) return;
  state.midiLearn = {};
  setUiStatus(state, "MIDI Learn cancelled");
  markUiChanged(state, UiChange::Parameters | UiChange::Status);
}

void setUiStatus(UiState& state, std::string message, bool isError)
{
  state.statusMessage = std::move(message);
  state.statusIsError = isError;
  markUiChanged(state, UiChange::Status);
}

int consumePendingSlotRequest(UiState& state)
{
  const int slot = state.pendingSlotRequest;
  state.pendingSlotRequest = -1;
  return slot;
}

void loadAssetsFromDataRoot(UiState& state, const std::filesystem::path& dataRoot)
{
  state.assets.clear();
  appendDriveAssets(state);
  appendUtilityAssets(state);
  appendDaisyAssets(state);
  state.assets.push_back({"Split Left / Right", "", "amps", "dualRig", "split",
                          "Runs two independent chains in parallel"});
  state.assets.push_back({"Wet / Dry / Wet", "", "amps", "dualRig", "wdw",
                          "Two NAM + cab lanes; time effects stay on Wet"});
  appendAssetsFrom(state, dataRoot / "models", ".nam", "amps", "Amp · neural capture");
  try {
    std::ifstream input(dataRoot / "models" / ".ardor-library.json");
    if (input) {
      const auto library = nlohmann::json::parse(input);
      if (library.value("version", 0) == 1) {
        const auto names = library.value("names", nlohmann::json::object());
        const auto favorites = library.value("favorites", nlohmann::json::array());
        for (auto& asset : state.assets) {
          if (!asset.path.starts_with("models/")) continue;
          const auto id = asset.path.substr(7);
          const auto name = names.find(id);
          if (name != names.end() && name->is_string()) asset.name = name->get<std::string>();
          const auto favorite = std::find(favorites.begin(), favorites.end(), id);
          if (favorite != favorites.end()) asset.favoriteRank = static_cast<int>(favorite - favorites.begin()) + 1;
          if (asset.favoriteRank) asset.subtitle = "Favorite · " + asset.subtitle;
        }
      }
    }
  } catch (const nlohmann::json::exception&) {
    // Keep the installed models available when optional metadata cannot be read.
  }
  std::stable_sort(state.assets.begin(), state.assets.end(), [](const UiAsset& a, const UiAsset& b) {
    if (!a.favoriteRank) return false;
    return !b.favoriteRank || a.favoriteRank < b.favoriteRank;
  });
  appendAssetsFrom(state, dataRoot / "irs", ".wav", "cabs", "Cab · impulse response");
  appendAssetsFrom(state, dataRoot / "reverb-irs", ".wav", "reverb",
                   "Reverb · impulse response", "irreverb");
  markUiChanged(state, UiChange::Assets | UiChange::Drawers);
}

bool loadPresetSlotFromStore(UiState& state, const PresetStore& store, PresetSlot slot, std::string& error)
{
  try {
    state.activePreset = static_cast<std::size_t>(slot.preset);
    std::string revision;
    replaceActivePreset(state, store.load(slot, &revision));
    state.bank.presets[state.activePreset].storedRevision = std::move(revision);
    return true;
  } catch (const std::exception& e) {
    error = e.what();
    return false;
  }
}

void loadBankFromStore(UiState& state, const PresetStore& store, int bank)
{
  bank = std::clamp(bank, 0, 99);
  state.activeBank = bank;
  state.bank.name = bankName(bank);
  const auto previous = state.activePreset;
  for (std::size_t i = 0; i < state.bank.presets.size(); ++i) {
    std::string error;
    if (!loadPresetSlotFromStore(state, store, {bank, static_cast<int>(i)}, error)) {
      state.bank.presets[i] = emptyPreset(i);
      try {
        state.bank.presets[i].storedRevision = store.revision({bank, static_cast<int>(i)});
      } catch (const std::exception&) {
        state.bank.presets[i].storedRevision = "unavailable";
      }
    }
  }
  state.activePreset = std::min(previous, state.bank.presets.size() - 1);
  state.selectedBlock = 0;
  state.selectedBlockId.clear();
  state.dirty = false;
  state.paramDrawerOpen = false;
  state.blockDrawerOpen = false;
  state.blockEditUndo.reset();
  state.pendingPreview.reset();
  state.navigationPrompt.reset();
  markUiChanged(state, UiChange::All);
}

bool saveActivePresetToStore(UiState& state, const PresetStore& store, int bank, std::string& error)
{
  try {
    auto& slot = state.bank.presets[state.activePreset];
    slot.storedRevision = store.save({bank, static_cast<int>(state.activePreset)},
                                     activePresetToPreset(state), slot.storedRevision);
    state.dirty = false;
    state.blockEditUndo.reset();
    markUiChanged(state, UiChange::Header | UiChange::Status);
    return true;
  } catch (const std::exception& e) {
    error = e.what();
    return false;
  }
}

} // namespace ardor

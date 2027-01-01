#pragma once

#include "ui/EqEditorModel.h"
#include "ui/ParameterControls.h"
#include "ui/PresetChainStrip.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <functional>
#include <future>
#include <list>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <lvgl.h>

namespace ardor {

class LvglUi;

enum class UiContextRegion {
  None, Preset, Scenes, Edit, Tuner, Looper, Parameters, Drawer, Status, Settings, PresetName,
};

struct UiEventContext {
  LvglUi* ui = nullptr;
  UiState* state = nullptr;
  std::size_t index = 0;
  std::size_t parentIndex = 0;
  std::size_t laneIndex = 0;
  std::string filter = "all";
  lv_obj_t* ghost = nullptr;
  lv_obj_t* indicator = nullptr;
  lv_obj_t* controlledObject = nullptr;
  lv_point_t pressPoint{};
  bool dragging = false;
  bool suppressClick = false;
  std::string dragText;
  UiContextRegion region = UiContextRegion::None;
};

struct DeviceUpdateStatus {
  std::string state = "idle";
  bool enabled = false;
  bool betaEnabled = false;
  bool availablePrerelease = false;
  std::string installedVersion;
  std::string baseVersion;
  std::string availableVersion;
  std::string incompatibility;
  std::uint64_t bundleSize = 0;
  bool reflashRequired = false;
  std::string errorMessage;

  bool operator==(const DeviceUpdateStatus&) const = default;
};

struct WifiScannedNetwork {
  std::string ssid;
  int signalDbm = 0;
  int frequencyMhz = 0;
  std::string security;

  bool operator==(const WifiScannedNetwork&) const = default;
};

struct DeviceWifiStatus {
  bool configured = false;
  std::string ssid;
  std::string country = "00";
  std::string status = "disconnected";
  std::string ipAddress;
  int signalDbm = 0;
  int frequencyMhz = 0;
  std::string security;
  bool known = false;

  bool operator==(const DeviceWifiStatus&) const = default;
};

struct UiActions {
  std::function<void(std::size_t)> selectPreset;
  std::function<void()> savePreset;
  std::function<bool(const std::string&, std::size_t, const EqBandParams&)> updateEqBand;
  std::function<bool(const std::string&, const std::string&, float)> updateDaisyParameter;
  std::function<bool(const std::string&, const std::string&, float)> updateCompressorParameter;
  std::function<bool(const std::string&, const std::string&, float)> updateNoiseGateParameter;
  std::function<bool(const std::string&, const std::string&, float)> updateWahParameter;
  // Every block family above has its own callback. This one covers the rest, so
  // a new block only has to be taught to the host dispatcher and not to the UI.
  std::function<bool(const std::string&, const std::string&, float)> updateBlockParameter;
  std::function<void(float, float)> updateGlobalGains;
  std::function<void(float, float)> updateCabParameters;
  std::function<void(int)> changeBank;
  std::function<void(UiNavigationDecision)> resolveNavigation;
  // Requests the host-level tuner transition so audio muting and analyzer
  // routing change together with the visible screen.
  std::function<void(bool)> setTunerMode;
  std::function<bool(PaletteId, std::string&)> savePalette;
  std::function<bool(std::uint32_t, std::string&)> saveAudioBlockSize;
  std::function<bool(const std::string&, const std::string&, const std::string&, std::string&)>
    saveWifiSettings;
  std::function<void(const std::optional<PresetExpression>&)> updateExpressionAssignment;
  std::function<void(const std::vector<PresetMidiBinding>&)> updateMidiBindings;
  std::function<bool(const DeviceSettings&, std::string&)> saveControlInputSettings;
  std::function<bool(const std::string&, bool)> updateBlockEnabled;
  std::function<bool(const std::string&, EqPassFilterKind, const EqPassFilterParams&)>
    updateEqPassFilter;
  std::function<void()> openLooper;
  std::function<void()> exitLooper;
  std::function<void(std::size_t)> selectLooperTrack;
  std::function<void(LooperCommandType, std::size_t, float)> looperCommand;
  std::function<void()> closeLooper;
  std::function<void()> newLooper;
  std::function<void()> saveLooper;
  std::function<void()> loadLooper;
  std::function<void(const std::string&)> loadLooperSet;
  std::function<void(const std::string&)> deleteLooperSet;
  // Update callbacks run on a worker; only the returned status reaches the UI thread.
  std::function<bool(DeviceUpdateStatus&, std::string&)> readUpdateStatus;
  std::function<bool(DeviceUpdateStatus&, std::string&)> checkForUpdate;
  std::function<bool(const std::string&, DeviceUpdateStatus&, std::string&)> installUpdate;
  std::function<bool(bool, DeviceUpdateStatus&, std::string&)> setBetaEnabled;
  std::function<bool(DeviceUpdateStatus&, std::string&)> rebootDevice;
  std::function<void(std::size_t)> selectScene;
  std::function<void(bool)> setSceneLayer;
  std::function<bool(std::size_t, float)> updateSceneTarget;
  std::function<void()> requestSceneCapture;
  // A desktop host supplies its own audio setup instead of pedal-only
  // Wi-Fi, GPIO, and firmware settings. Other hosts keep the existing panel.
  std::function<void()> openHostSettings;
  // Embedded hosts can omit device features they do not provide.
  bool showTuner = true;
  bool showLooper = true;
  bool showDeviceStatus = true;
  bool allowBankNavigation = true;
  // Optional live Wi-Fi telemetry/control hooks (run on a worker thread).
  std::function<bool(DeviceWifiStatus&, std::string&)> readWifiStatus;
  std::function<bool(std::vector<WifiScannedNetwork>&, std::string&)> scanWifiNetworks;
  std::function<bool(DeviceWifiStatus&, std::string&)> reconnectWifi;
  std::function<bool(DeviceWifiStatus&, std::string&)> forgetWifi;
};

struct UiLaneDropTarget {
  std::size_t rigIndex = 0;
  std::size_t laneIndex = 0;
  std::size_t blockIndex = 0;
};

class LvglUi {
public:
  explicit LvglUi(UiActions actions = {});
  ~LvglUi();

  void build(lv_obj_t* root, UiState& state);
  void refresh(lv_obj_t* root, UiState& state);
  void invalidate(UiChange changes);
  void beginInteraction() { ++activeInteractions_; }
  bool interacting() const { return activeInteractions_ != 0; }
  void endInteraction(bool requestUiRebuild = true);
  void beginParameterInteraction() { beginInteraction(); }
  void endParameterInteraction() { endInteraction(); }
  bool hitsPresetNavigation(const lv_point_t& point) const;
  void selectPreset(UiState& state, std::size_t presetIndex);
  void selectBlock(UiState& state, std::size_t blockIndex);
  void selectLaneBlock(UiState& state, std::size_t rigIndex, std::size_t laneIndex,
                       std::size_t blockIndex);
  void selectGlobalParams(UiState& state);
  void highlightBlock(std::string blockId);
  bool isBlockHighlighted(const std::string& blockId) const;
  void focusParameter(std::string key)
  {
    focusedEqField_.reset();
    focusedKey_ = std::move(key);
    if (!focusedControl_) {
      invalidate(UiChange::Parameters);
    }
  }
  void focusEqBandField(EqBandField field)
  {
    focusedKey_.clear();
    focusedEqField_ = field;
    if (!focusedControl_ && !focusedEqGraph_) {
      invalidate(UiChange::Parameters);
    }
  }
  void selectEqStage(std::size_t stageIndex)
  {
    selectedEqStage_ = std::min(stageIndex, kEqStageCount - 1);
    focusedEqField_ = selectedEqStage_ == kEqHighPassStage || selectedEqStage_ == kEqLowPassStage
      ? EqBandField::Frequency : EqBandField::Q;
    if (!focusedEqGraph_) {
      invalidate(UiChange::Parameters);
    }
  }
  std::size_t selectedEqStage() const { return selectedEqStage_; }
  bool isEqBandFieldFocused(EqBandField field) const { return focusedEqField_ == field; }
  bool updateSelectedEqBand(UiState& state, EqBandParams params, bool requestUiRefresh = true);
  bool updateSelectedEqPassFilter(UiState& state, EqPassFilterParams params,
                                  bool requestUiRefresh = true);
  // Graph-side drags (node/grip) mutate the model and repaint the curve
  // directly, bypassing the interaction-gated refresh() path below -- so
  // they must resync the active stage's three sliders themselves or those
  // widgets go stale until the drag ends.
  void syncEqSliders(const UiState& state);
  UiEventContext* remember(UiState& state, std::size_t index = 0, std::string filter = "all");
  bool isParameterFocused(const std::string& key) const { return focusedKey_ == key; }
  void resetParameterPage()
  {
    focusedKey_.clear();
    focusedEqField_.reset();
    focusedControl_ = nullptr;
    focusedEqGraph_ = nullptr;
    parameterPage_ = 0;
  }
  void setParameterPage(std::size_t page) { parameterPage_ = page; }
  std::size_t parameterPage() const { return parameterPage_; }
  static std::size_t chainSlotForPoint(std::size_t blockCount, lv_point_t canvasPoint);
  static std::size_t chainInsertionSlotForPoint(std::size_t blockCount, lv_point_t canvasPoint);
  static lv_point_t chainIndicatorPosition(std::size_t blockCount, std::size_t slot);
  static lv_point_t chainReorderIndicatorPosition(std::size_t blockCount, std::size_t source,
                                                   std::size_t target);
  std::size_t chainSlotAtPoint(lv_point_t canvasPoint) const;
  std::size_t chainInsertionSlotAtPoint(lv_point_t canvasPoint) const;
  lv_point_t chainIndicatorForSlot(std::size_t slot) const;
  void scrollChainToStart(UiState& state);
  void scrollChainToEnd(UiState& state);
  void scrollChainBlockIntoView(std::size_t blockIndex);
  void setChainDragActive(bool active);
  void autoScrollChainForDrag(UiState& state, lv_point_t canvasPoint);
  std::optional<UiLaneDropTarget> laneDropTargetAtPoint(lv_point_t canvasPoint) const;
  lv_point_t laneIndicatorForTarget(const UiLaneDropTarget& target) const;
  bool applyFocusedParameterDelta(UiState& state, int delta, bool continuousTouch = false);
  void setFocusedWidgets(lv_obj_t* control, lv_obj_t* eqGraph = nullptr)
  {
    focusedControl_ = control;
    focusedEqGraph_ = eqGraph;
  }

  const UiActions& actions() const { return actions_; }
  void setSceneActions(std::function<void(std::size_t)> selectScene,
                       std::function<void(bool)> setSceneLayer)
  {
    actions_.selectScene = std::move(selectScene);
    actions_.setSceneLayer = std::move(setSceneLayer);
  }
  void setSceneTargetAction(std::function<bool(std::size_t, float)> updateSceneTarget)
  {
    actions_.updateSceneTarget = std::move(updateSceneTarget);
  }
  void setSceneCaptureAction(std::function<void()> requestSceneCapture)
  {
    actions_.requestSceneCapture = std::move(requestSceneCapture);
  }
  void setWifiActions(
    std::function<bool(DeviceWifiStatus&, std::string&)> readWifiStatus,
    std::function<bool(std::vector<WifiScannedNetwork>&, std::string&)> scanWifiNetworks,
    std::function<bool(DeviceWifiStatus&, std::string&)> reconnectWifi,
    std::function<bool(DeviceWifiStatus&, std::string&)> forgetWifi)
  {
    actions_.readWifiStatus = std::move(readWifiStatus);
    actions_.scanWifiNetworks = std::move(scanWifiNetworks);
    actions_.reconnectWifi = std::move(reconnectWifi);
    actions_.forgetWifi = std::move(forgetWifi);
  }

  // The UI is built on a scaled canvas (see build()). Drag handlers read the
  // pointer in display space; these translate to the canvas' design space so
  // hit-testing and overlay placement stay correct at any resolution.
  lv_obj_t* canvas() const { return canvas_; }
  lv_point_t toCanvas(lv_point_t displayPoint) const;
  void openSettings(UiState& state);
  void closeSettings(UiState& state);
  void showSettingsSection(UiState& state, std::size_t section);
  void selectPalette(UiState& state, std::size_t paletteIndex);
  void selectAudioBlockSize(UiState& state, std::size_t optionIndex);
  void applyAudioBlockSize(UiState& state);
  void saveWifiSettings(UiState& state);
  void toggleWifiPassword();
  void openWifiScan(UiState& state);
  void openWifiEditor(UiState& state, bool manual);
  void openWifiCountryPicker(UiState& state);
  void closeWifiOverlay(UiState& state);
  void selectWifiScannedNetwork(UiState& state, std::size_t index);
  void selectWifiCountry(UiState& state, std::size_t index);
  void selectWifiCountryGroup(UiState& state, std::size_t group);
  void triggerWifiScan(UiState& state);
  void reconnectWifi(UiState& state);
  void forgetWifi(UiState& state);
  void advanceWifiField();
  void setWifiStatusForTesting(const DeviceWifiStatus& status);
  void setWifiScannedNetworksForTesting(std::vector<WifiScannedNetwork> networks);
  void toggleExpressionAssignment(UiState& state, const ParameterControl& control);
  void adjustMidiChannel(UiState& state, int delta);
  void adjustMidiTunerCc(UiState& state, int delta);
  void toggleSceneLayerChord(UiState& state);
  void captureExpressionEndpoint(UiState& state, bool heel);
  void checkForUpdate(UiState& state);
  void installUpdate(UiState& state);
  void toggleBetaBuilds();
  void rebootDevice();
  void openPresetNameEditor(UiState& state);
  void openSceneNameEditor(UiState& state);
  void savePresetName(UiState& state);
  void cancelPresetNameEditor();

private:
  void renderPresetMode(lv_obj_t* root, UiState& state);
  void renderScenesMode(lv_obj_t* root, UiState& state);
  void renderEditMode(lv_obj_t* root, UiState& state);
  void renderTunerMode(lv_obj_t* root, UiState& state);
  void renderLooperMode(lv_obj_t* root, UiState& state);
  void renderBlockDrawer(lv_obj_t* root, UiState& state);
  void renderSettingsView(lv_obj_t* root, UiState& state);
  void renderPresetNameEditor(lv_obj_t* root, UiState& state);
  void rebuildPresetView(UiState& state);
  void rebuildScenesView(UiState& state);
  void rebuildEditView(UiState& state);
  void rebuildParameterView(UiState& state);
  void rebuildDrawerView(UiState& state);
  void rebuildSettingsView(UiState& state);
  void syncChainCards(UiState& state);
  void syncDrawerAssets(UiState& state);
  void syncDrawerView(UiState& state);
  void orderDrawerList(const UiState& state, const std::vector<lv_obj_t*>& buttons);
  void syncParameterView(UiState& state);
  // Reads state.compressorGainReductionDb into the meter widget directly.
  // Called from refresh() BEFORE the activeInteractions_ gate (same carve-out
  // as syncBlockingOverlays) so the meter keeps moving while a slider drag
  // owns the input device -- that gate exists to protect widgets a drag is
  // actively touching, and this widget never is one of them.
  void syncCompressorGainMeter(UiState& state);
  void syncModeVisibility(const UiState& state);
  void syncHeaderView(const UiState& state);
  void syncPresetCards(const UiState& state);
  void stylePresetCard(const UiState& state, std::size_t index);
  static void renderChainSummary(lv_obj_t* container, const UiState& state, const UiBlock& block);
  void styleChainCard(const UiState& state, std::size_t index);
  void syncChainLiftPlate(const UiState& state);
  void syncParameterChipStrip(UiState& state);
  void syncScenesView(const UiState& state);
  void syncStatusView(const UiState& state);
  void syncPersistentViews(UiState& state);
  void syncBlockingOverlays(const UiState& state);
  void syncTunerView(UiState& state);
  void syncLooperView(const UiState& state);

  UiActions actions_;
  std::list<UiEventContext> contexts_;
  UiContextRegion contextRegion_ = UiContextRegion::None;
  UiChange pendingChanges_ = UiChange::None;
  unsigned activeInteractions_ = 0;
  std::string focusedKey_;
  std::optional<EqBandField> focusedEqField_;
  std::size_t selectedEqStage_ = kEqFirstBandStage;
  std::size_t parameterPage_ = 0;
  lv_obj_t* focusedControl_ = nullptr;
  lv_obj_t* focusedEqGraph_ = nullptr;
  lv_obj_t* canvas_ = nullptr;
  lv_obj_t* presetLayer_ = nullptr;
  lv_obj_t* scenesLayer_ = nullptr;
  lv_obj_t* editLayer_ = nullptr;
  lv_obj_t* tunerLayer_ = nullptr;
  lv_obj_t* looperLayer_ = nullptr;
  lv_obj_t* parameterLayer_ = nullptr;
  lv_obj_t* drawerLayer_ = nullptr;
  lv_obj_t* statusLayer_ = nullptr;
  lv_obj_t* settingsLayer_ = nullptr;
  lv_obj_t* navigationOverlay_ = nullptr;
  lv_obj_t* midiLearnOverlay_ = nullptr;
  lv_obj_t* midiLearnGuidanceLabel_ = nullptr;
  lv_obj_t* midiLearnCaptureLabel_ = nullptr;
  lv_obj_t* midiLearnAdvancedGroup_ = nullptr;
  lv_obj_t* midiLearnAdvancedButton_ = nullptr;
  lv_obj_t* midiLearnSaveButton_ = nullptr;
  lv_obj_t* midiLearnCancelButton_ = nullptr;
  lv_obj_t* midiLearnModeButton_ = nullptr;
  std::array<lv_obj_t*, 2> midiLearnSliders_{};
  std::array<lv_obj_t*, 2> midiLearnValueLabels_{};
  lv_obj_t* wifiSSIDField_ = nullptr;
  lv_obj_t* wifiPasswordField_ = nullptr;
  lv_obj_t* wifiKeyboard_ = nullptr;
  lv_obj_t* wifiPasswordToggleButton_ = nullptr;
  lv_obj_t* presetNameOverlay_ = nullptr;
  lv_obj_t* presetNameField_ = nullptr;
  lv_obj_t* presetNameKeyboard_ = nullptr;
  lv_obj_t* presetNameMessageLabel_ = nullptr;
  bool settingsOpen_ = false;
  bool settingsDirty_ = false;
  bool presetNameEditorOpen_ = false;
  bool editingSceneName_ = false;
  std::size_t sceneNameTarget_ = 0;
  std::size_t settingsSection_ = 0;
  std::uint32_t audioBlockSizeDraft_ = 64;
  bool wifiPasswordVisible_ = false;
  enum class WifiOverlay { None, Scan, Editor, Country };
  WifiOverlay wifiOverlay_ = WifiOverlay::None;
  bool wifiEditorPickedNetwork_ = false;
  bool wifiForgetArmed_ = false;
  bool wifiScanInFlight_ = false;
  std::size_t wifiCountryGroup_ = 0;
  std::string wifiDraftSsid_;
  std::string wifiDraftPassword_;
  DeviceWifiStatus wifiStatus_;
  std::vector<WifiScannedNetwork> wifiScannedNetworks_;
  struct WifiStatusResult { DeviceWifiStatus status; std::string error; bool success = false; };
  struct WifiScanResult { std::vector<WifiScannedNetwork> networks; std::string error; bool success = false; };
  std::future<WifiStatusResult> wifiStatusPoll_;
  std::future<WifiStatusResult> wifiActionRequest_;
  std::string wifiActionKind_;
  std::future<WifiScanResult> wifiScanRequest_;
  std::chrono::steady_clock::time_point nextWifiPoll_{};
  std::string settingsMessage_;
  bool settingsMessageIsError_ = false;
  struct UpdateResult { DeviceUpdateStatus status; std::string error; bool success = false; };
  struct UpdateWorker;
  using UpdateAction = std::function<bool(DeviceUpdateStatus&, std::string&)>;
  std::future<UpdateResult> requestUpdate(UpdateAction action);
  std::unique_ptr<UpdateWorker> updateWorker_;
  std::future<UpdateResult> updateRequest_;
  std::future<UpdateResult> updateStatusPoll_;
  bool updateStatusPollSuperseded_ = false;
  std::string updateRequestKind_;
  std::chrono::steady_clock::time_point nextUpdatePoll_{};
  void startUpdateRequest(std::string kind, UpdateAction action);
  void pollUpdateRequest();
  void pollWifiRequests(UiState& state);
  void buildUpdateOverlay(lv_obj_t* canvas);
  void syncUpdateOverlay();
  lv_obj_t* updateOverlay_ = nullptr;
  lv_obj_t* updatePhaseLabel_ = nullptr;
  DeviceUpdateStatus updateStatus_;
  bool updateInstallArmed_ = false;
  bool rebootArmed_ = false;
  lv_obj_t* masterVolumeLabel_ = nullptr;
  lv_obj_t* masterVolumeScaleFill_ = nullptr;
  lv_obj_t* bankDownButton_ = nullptr;
  lv_obj_t* bankUpButton_ = nullptr;
  // Preset screen's own top legend rail + bottom control rail (per
  // docs/lvgl-ui-redesign-spec.md §4f). Distinct from the shared status-bar
  // members above, which remain in use by the screens not yet migrated.
  lv_obj_t* presetBankLabel_ = nullptr;
  lv_obj_t* presetBankTitleLabel_ = nullptr;
  // Rail controls in order, re-laid out when the Looper legend changes width.
  std::vector<lv_obj_t*> presetRailItems_;
  lv_obj_t* presetTelemetryLabel_ = nullptr;
  lv_obj_t* presetMasterValueLabel_ = nullptr;
  lv_obj_t* presetMasterMeter_ = nullptr;
  lv_obj_t* presetLooperLabel_ = nullptr;
  std::array<lv_obj_t*, 4> sceneCardButtons_{};
  std::array<lv_obj_t*, 4> sceneHeaderStrips_{};
  std::array<lv_obj_t*, 4> sceneHeaderLabels_{};
  std::array<lv_obj_t*, 4> sceneNameLabels_{};
  std::array<lv_obj_t*, 4> sceneDetailLabels_{};
  std::array<lv_obj_t*, 4> sceneProgressFills_{};
  lv_obj_t* scenesPresetLabel_ = nullptr;
  lv_obj_t* scenesUnsavedLabel_ = nullptr;
  lv_obj_t* scenesFaultLabel_ = nullptr;
  lv_obj_t* editPresetLabel_ = nullptr;
  // Edit screen's own rails, mirroring the preset-screen members above.
  lv_obj_t* editModifiedLabel_ = nullptr;
  lv_obj_t* editModuleCountLabel_ = nullptr;
  lv_obj_t* editTelemetryLabel_ = nullptr;
  int editHeaderDetailRight_ = 0;
  lv_obj_t* saveButtonLabel_ = nullptr;
  lv_obj_t* editUndoButton_ = nullptr;
  lv_obj_t* telemetryLabel_ = nullptr;
  lv_obj_t* expressionStatusLabel_ = nullptr;
  lv_obj_t* midiStatusLabel_ = nullptr;
  lv_obj_t* settingsButton_ = nullptr;
  lv_obj_t* statusMessageLabel_ = nullptr;
  lv_obj_t* undoButton_ = nullptr;
  std::uint64_t statusToastRevision_ = 0;
  const UiState* statusToastState_ = nullptr;
  lv_obj_t* tunerPlate_ = nullptr;
  lv_obj_t* tunerNoteLabel_ = nullptr;
  lv_obj_t* tunerFrequencyLabel_ = nullptr;
  lv_obj_t* tunerCentsLabel_ = nullptr;
  lv_obj_t* tunerGuidanceLabel_ = nullptr;
  lv_obj_t* tunerNeedle_ = nullptr;
  std::array<lv_obj_t*, 3> tunerVerdictLamps_{};
  std::array<lv_obj_t*, kLooperTrackCount> looperTrackPlates_{};
  std::array<lv_obj_t*, kLooperTrackCount> looperTrackHeaders_{};
  std::array<lv_obj_t*, kLooperTrackCount> looperTrackStateLabels_{};
  std::array<lv_obj_t*, kLooperTrackCount> looperTrackDetailLabels_{};
  std::array<lv_obj_t*, kLooperTrackCount> looperProgressFills_{};
  lv_obj_t* looperPresetLabel_ = nullptr;
  lv_obj_t* looperPositionLabel_ = nullptr;
  lv_obj_t* looperMemoryLabel_ = nullptr;
  lv_obj_t* looperNoticeLabel_ = nullptr;
  lv_obj_t* looperStopButton_ = nullptr;
  lv_obj_t* looperStopLabel_ = nullptr;
  lv_obj_t* looperNewButton_ = nullptr;
  lv_obj_t* looperSaveButton_ = nullptr;
  lv_obj_t* looperLoadButton_ = nullptr;
  lv_obj_t* looperExitButton_ = nullptr;
  lv_obj_t* looperCloseButton_ = nullptr;
  lv_obj_t* looperCloseOverlay_ = nullptr;
  lv_obj_t* looperNewOverlay_ = nullptr;
  static constexpr std::size_t kLooperLibraryRows = 4;
  lv_obj_t* looperLibraryOverlay_ = nullptr;
  lv_obj_t* looperLibraryEmptyLabel_ = nullptr;
  lv_obj_t* looperLibraryPageLabel_ = nullptr;
  lv_obj_t* looperLibraryPreviousButton_ = nullptr;
  lv_obj_t* looperLibraryNextButton_ = nullptr;
  std::array<lv_obj_t*, kLooperLibraryRows> looperLibraryRows_{};
  std::array<lv_obj_t*, kLooperLibraryRows> looperLibraryNameLabels_{};
  std::array<lv_obj_t*, kLooperLibraryRows> looperLibraryMetaLabels_{};
  std::array<lv_obj_t*, kLooperLibraryRows> looperLibraryLoadButtons_{};
  std::array<lv_obj_t*, kLooperLibraryRows> looperLibraryDeleteButtons_{};
  lv_obj_t* looperDeleteOverlay_ = nullptr;
  lv_obj_t* looperDeleteNameLabel_ = nullptr;
  lv_obj_t* looperMixerOverlay_ = nullptr;
  lv_obj_t* looperMixerTitleLabel_ = nullptr;
  lv_obj_t* looperMixerLevelLabel_ = nullptr;
  lv_obj_t* looperMixerBalanceLabel_ = nullptr;
  lv_obj_t* looperMixerMuteLabel_ = nullptr;
  lv_obj_t* looperClearTrackOverlay_ = nullptr;
  std::array<lv_obj_t*, 4> presetCardLabels_{};
  std::array<lv_obj_t*, 4> presetCardButtons_{};
  // LIVE tag plate per tile; shown only on the active preset.
  std::array<lv_obj_t*, 4> presetHeaderStrips_{};
  std::array<lv_obj_t*, 4> presetHeaderLabels_{};
  // Chain strip per preset tile. The cache keeps retained syncs from
  // rebuilding segments when neither the chain nor the LIVE state changed.
  std::array<lv_obj_t*, 4> presetChainStrips_{};
  std::array<std::vector<ChainStripSegment>, 4> presetChainStripCache_{};
  std::array<bool, 4> presetChainStripLive_{};
  std::array<lv_obj_t*, 4> presetWarningLabels_{};
  std::array<lv_obj_t*, kMaxEffectBlocks> chainCards_{};
  std::array<lv_obj_t*, kMaxEffectBlocks> chainCategoryLabels_{};
  std::array<lv_obj_t*, kMaxEffectBlocks> chainAssetLabels_{};
  std::array<lv_obj_t*, kMaxEffectBlocks> chainBypassLabels_{};
  // Up to two value rows per card, and one hard offset plate that lifts the
  // selected card.
  std::array<lv_obj_t*, kMaxEffectBlocks> chainSummaries_{};
  lv_obj_t* chainLiftPlate_ = nullptr;
  std::array<UiEventContext*, kMaxEffectBlocks> chainClickContexts_{};
  std::array<UiEventContext*, kMaxEffectBlocks> chainDragContexts_{};
  std::vector<std::string> renderedBlockIds_;
  lv_obj_t* chainViewport_ = nullptr;
  lv_obj_t* chainWorld_ = nullptr;
  bool chainDragActive_ = false;
  std::vector<int32_t> chainItemStarts_;
  std::vector<int32_t> chainItemEnds_;
  std::vector<int32_t> chainInsertionXs_;
  std::optional<std::size_t> renderedRigIndex_;
  std::array<std::vector<int32_t>, 2> laneInsertionXs_;
  // Must match kDrawerFilters in LvglUiDrawer.cpp, which asserts it.
  static constexpr std::size_t kDrawerCategoryCount = 8;
  std::array<lv_obj_t*, kDrawerCategoryCount> drawerCategoryButtons_{};
  std::vector<lv_obj_t*> drawerAssetButtons_;
  // One header row per module family in the drawer list, keyed by filter.
  std::vector<std::pair<std::string, lv_obj_t*>> drawerGroupHeaders_;
  std::vector<UiEventContext*> drawerAssetContexts_;
  std::vector<lv_obj_t*> drawerAssetSubtitleLabels_;
  std::vector<std::string> renderedAssetKeys_;
  lv_obj_t* drawerAssetList_ = nullptr;
  lv_obj_t* drawerInstructionLabel_ = nullptr;
  lv_obj_t* drawerCountLabel_ = nullptr;
  lv_obj_t* drawerFooterCountLabel_ = nullptr;
  std::vector<lv_obj_t*> parameterControls_;
  lv_obj_t* parameterTitleLabel_ = nullptr;
  // Chip strip above the parameter drawer: one chip per top-level block.
  // It lives until the next full build(), with one shared click context;
  // each chip stores its block index as user data.
  lv_obj_t* parameterChipStrip_ = nullptr;
  UiEventContext* parameterChipContext_ = nullptr;
  std::vector<std::string> renderedChipKeys_;
  lv_obj_t* parameterBypassControl_ = nullptr;
  lv_obj_t* parameterMappingToolbar_ = nullptr;
  lv_obj_t* eqGraph_ = nullptr;
  std::array<lv_obj_t*, kEqStageCount> eqBandButtons_{};
  std::array<lv_obj_t*, 3> eqSliders_{};
  lv_obj_t* eqEnabledButton_ = nullptr;
  UiEventContext* eqEnabledContext_ = nullptr;
  UiEventContext* eqResetContext_ = nullptr;
  std::array<UiEventContext*, 3> eqSliderContexts_{};
  lv_obj_t* compressorGainMeterFill_ = nullptr;
  lv_obj_t* compressorGainMeterLabel_ = nullptr;
  struct ParameterViewRefs {
    lv_obj_t* layer = nullptr;
    std::vector<lv_obj_t*> controls;
    lv_obj_t* titleLabel = nullptr;
    lv_obj_t* bypassControl = nullptr;
    lv_obj_t* mappingToolbar = nullptr;
    lv_obj_t* eqGraph = nullptr;
    std::array<lv_obj_t*, kEqStageCount> eqBandButtons{};
    std::array<lv_obj_t*, 3> eqSliders{};
    lv_obj_t* eqEnabledButton = nullptr;
    UiEventContext* eqEnabledContext = nullptr;
    UiEventContext* eqResetContext = nullptr;
    std::array<UiEventContext*, 3> eqSliderContexts{};
    lv_obj_t* gainMeterFill = nullptr;
    lv_obj_t* gainMeterLabel = nullptr;
  };
  std::unordered_map<std::string, ParameterViewRefs> parameterViews_;
  lv_obj_t* activeParameterLayer_ = nullptr;
  UiRevisions renderedRevisions_{};
  bool viewsInitialized_ = false;
  int renderedBank_ = -1;
  std::size_t renderedPreset_ = static_cast<std::size_t>(-1);
  std::string renderedParameterSignature_;
  int32_t canvasScale_ = 256;  // 8.8 fixed point; 256 == 1.0
  lv_point_t canvasOffset_{};
  std::string highlightedBlockId_;
  std::chrono::steady_clock::time_point highlightUntil_{};
};

} // namespace ardor

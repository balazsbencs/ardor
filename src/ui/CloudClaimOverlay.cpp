#include "ui/CloudClaimOverlay.h"
#include "ui/LvglUiStyle.h"

#include <fstream>
#include <system_error>
#if defined(__linux__)
#include <array>
#include <cerrno>
#include <sys/inotify.h>
#include <unistd.h>
#endif

#include <nlohmann/json.hpp>

namespace ardor {
namespace {

using namespace lvgl_ui;

nlohmann::json readObject(const std::filesystem::path& path)
{
  std::ifstream input(path);
  if (!input) return nlohmann::json::object();
  try {
    auto value = nlohmann::json::parse(input);
    return value.is_object() ? std::move(value) : nlohmann::json::object();
  } catch (...) {
    return nlohmann::json::object();
  }
}

lv_obj_t* labeledButton(lv_obj_t* parent, const char* text, int32_t x)
{
  auto* action = lvgl_ui::button(parent, text);
  lv_obj_set_size(action, 180, 58);
  lv_obj_align(action, LV_ALIGN_BOTTOM_MID, x, -28);
  return action;
}

void styleDialog(lv_obj_t* modal)
{
  styleSurface(modal, panelAlt);
  lv_obj_set_style_pad_all(modal, 0, 0);
  lv_obj_remove_flag(modal, LV_OBJ_FLAG_SCROLLABLE);
}

void styleDialogText(lv_obj_t* title, lv_obj_t* detail)
{
  setText(title, text, &ardor_font_saira_cond_semibold_22);
  setText(detail, muted, &ardor_font_saira_cond_medium_18);
}

void styleBanner(lv_obj_t* banner)
{
  styleSurface(banner, panelAlt);
  lv_obj_set_style_pad_all(banner, 0, 0);
  lv_obj_set_style_border_side(banner, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_remove_flag(banner, LV_OBJ_FLAG_SCROLLABLE);
}

} // namespace

CloudClaimOverlay::CloudClaimOverlay(std::filesystem::path dataRoot)
  : directory_(std::move(dataRoot) / "runtime" / "cloud-claim"),
    codePath_(directory_ / "code.json"),
    pendingPath_(directory_ / "pending.json"),
    decisionPath_(directory_ / "decision.json"),
    localDirectory_(directory_.parent_path() / "local-access"),
    localSetupPath_(localDirectory_ / "setup.json"),
    factoryPendingPath_(localDirectory_ / "factory-reset.json"),
    factoryDecisionPath_(localDirectory_ / "factory-reset-decision.json")
{
#if defined(__linux__)
  inotifyFd_ = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
  refreshWatches();
#endif
}

CloudClaimOverlay::~CloudClaimOverlay()
{
  hide();
#if defined(__linux__)
  if (inotifyFd_ >= 0) {
    ::close(inotifyFd_);
    inotifyFd_ = -1;
  }
#endif
}

#if defined(__linux__)
bool CloudClaimOverlay::refreshWatches()
{
  if (inotifyFd_ < 0) return false;
  constexpr uint32_t kDirMask =
    IN_CREATE | IN_MOVED_TO | IN_CLOSE_WRITE | IN_DELETE | IN_MOVED_FROM
    | IN_DELETE_SELF | IN_MOVE_SELF;
  bool newlyAttached = false;
  bool attachmentFailed = false;
  const auto attach = [&](int& wd, const std::filesystem::path& path) {
    if (wd >= 0) return;
    std::error_code ec;
    const auto status = std::filesystem::status(path, ec);
    if (status.type() == std::filesystem::file_type::not_found) {
      return;
    }
    if (ec) {
      attachmentFailed = true;
      return;
    }
    if (status.type() != std::filesystem::file_type::directory) {
      return;
    }
    wd = ::inotify_add_watch(inotifyFd_, path.c_str(), kDirMask);
    if (wd >= 0) {
      newlyAttached = true;
      watchScanNeeded_ = true;
    } else {
      attachmentFailed = true;
    }
  };
  const auto runtimeDir = directory_.parent_path();
  attach(rootWatch_, runtimeDir.parent_path());
  attach(runtimeWatch_, runtimeDir);
  attach(cloudWatch_, directory_);
  attach(localWatch_, localDirectory_);
  watchAttachmentFailed_ = attachmentFailed;
  return newlyAttached;
}

bool CloudClaimOverlay::fullyWatched() const noexcept
{
  return inotifyFd_ >= 0
    && !watchAttachmentFailed_
    && (rootWatch_ >= 0 || (cloudWatch_ >= 0 && localWatch_ >= 0));
}

bool CloudClaimOverlay::consumeWatchEvents()
{
  if (inotifyFd_ < 0) return true;
  bool changed = watchScanNeeded_;
  watchScanNeeded_ = false;
  alignas(struct inotify_event) std::array<char, 2048> buffer{};
  for (;;) {
    const ssize_t bytes = ::read(inotifyFd_, buffer.data(), buffer.size());
    if (bytes <= 0) {
      if (bytes < 0 && errno == EINTR) continue;
      break;
    }
    changed = true;
    ssize_t offset = 0;
    while (offset < bytes) {
      const auto* event = reinterpret_cast<const struct inotify_event*>(buffer.data() + offset);
      if (event->mask & (IN_IGNORED | IN_DELETE_SELF | IN_MOVE_SELF)) {
        if (event->wd == rootWatch_) rootWatch_ = -1;
        if (event->wd == runtimeWatch_) runtimeWatch_ = -1;
        if (event->wd == cloudWatch_) cloudWatch_ = -1;
        if (event->wd == localWatch_) localWatch_ = -1;
      }
      offset += static_cast<ssize_t>(sizeof(struct inotify_event) + event->len);
    }
  }
  if (changed || !fullyWatched()) {
    if (refreshWatches()) {
      watchScanNeeded_ = false;
      changed = true;
    }
  }
  return changed;
}
#endif

void CloudClaimOverlay::poll()
{
  const auto now = std::chrono::steady_clock::now();
  if (now < nextPoll_) return;
  nextPoll_ = now + std::chrono::milliseconds(250);

#if defined(__linux__)
  const bool watchTriggered = consumeWatchEvents();
  if (fullyWatched() && !watchTriggered) {
    return;
  }
#endif

  std::error_code ec;
  const bool hasCloudDir = std::filesystem::is_directory(directory_, ec);
  const bool hasLocalDir = std::filesystem::is_directory(localDirectory_, ec);
  if (!hasCloudDir && !hasLocalDir) {
    hide();
    return;
  }

  const auto factory = hasLocalDir ? readObject(factoryPendingPath_) : nlohmann::json::object();
  if (factory.value("version", 0) == 1) {
    const auto resetId = factory.value("resetId", std::string{});
    if (!resetId.empty()) {
      const auto decision = readObject(factoryDecisionPath_);
      if (decision.value("version", 0) == 1
          && decision.value("resetId", std::string{}) == resetId) {
        if (mode_ != Mode::FactoryDecided || flowId_ != resetId) {
          flowId_ = resetId;
          showFactoryDecided(decision.value("approved", false));
        }
      } else if (mode_ != Mode::FactoryPending || flowId_ != resetId) {
        showFactoryPending(resetId);
      }
      return;
    }
  }

  const auto pending = hasCloudDir ? readObject(pendingPath_) : nlohmann::json::object();
  if (pending.value("version", 0) == 1) {
    const auto flowId = pending.value("claimFlowId", std::string{});
    const auto accountName = pending.value("accountDisplayName", std::string{});
    if (!flowId.empty() && !accountName.empty()) {
      const auto decision = readObject(decisionPath_);
      if (decision.value("version", 0) == 1
          && decision.value("claimFlowId", std::string{}) == flowId) {
        if (mode_ != Mode::Decided || flowId_ != flowId) {
          flowId_ = flowId;
          showDecided(decision.value("approved", false));
        }
      } else if (mode_ != Mode::Pending || flowId_ != flowId) {
        showPending(flowId, accountName);
      }
      return;
    }
  }

  const auto code = hasCloudDir ? readObject(codePath_) : nlohmann::json::object();
  if (code.value("version", 0) == 1) {
    const auto flowId = code.value("claimFlowId", std::string{});
    const auto manualCode = code.value("manualCode", std::string{});
    if (!flowId.empty() && !manualCode.empty()) {
      if (flowId != dismissedCodeFlowId_) {
        if (mode_ != Mode::Code || flowId_ != flowId) showCode(flowId, manualCode);
        return;
      }
    }
  }

  const auto setup = hasLocalDir ? readObject(localSetupPath_) : nlohmann::json::object();
  if (setup.value("version", 0) == 1) {
    const auto setupId = setup.value("setupId", std::string{});
    const auto manualCode = setup.value("manualCode", std::string{});
    if (!setupId.empty() && !manualCode.empty()) {
      if (setupId != dismissedLocalSetupId_) {
        if (mode_ != Mode::LocalSetup || flowId_ != setupId) showLocalSetup(setupId, manualCode);
        return;
      }
    }
  }

  hide();
}

bool CloudClaimOverlay::handleFootswitch(int index)
{
  if (!active()) return false;
  if (mode_ == Mode::Code || mode_ == Mode::LocalSetup) return false;
  if (mode_ == Mode::Pending || mode_ == Mode::FactoryPending) {
    if (index == 0) decide(true);
    else if (index == 3) decide(false);
  }
  return true;
}

bool CloudClaimOverlay::recordPhysicalDecision(bool approved, std::string& error)
{
  auto pending = readObject(factoryPendingPath_);
  auto flowId = pending.value("resetId", std::string{});
  auto targetDirectory = localDirectory_;
  auto targetPath = factoryDecisionPath_;
  auto idField = "resetId";
  if (pending.value("version", 0) != 1 || flowId.empty()) {
    pending = readObject(pendingPath_);
    flowId = pending.value("claimFlowId", std::string{});
    targetDirectory = directory_;
    targetPath = decisionPath_;
    idField = "claimFlowId";
  }
  if (pending.value("version", 0) != 1 || flowId.empty()) {
    error = "no valid physical confirmation is pending";
    return false;
  }
  std::error_code ec;
  std::filesystem::create_directories(targetDirectory, ec);
  if (ec) {
    error = "could not create cloud claim state directory";
    return false;
  }
  auto temporary = targetPath;
  temporary += ".tmp";
  {
    std::ofstream output(temporary, std::ios::trunc);
    if (!output) {
      error = "could not create cloud claim decision";
      return false;
    }
    output << nlohmann::json{
      {"version", 1}, {idField, flowId}, {"approved", approved},
      {"decidedAt", std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count()},
    }.dump(2) << '\n';
    output.flush();
    if (!output) {
      error = "could not write cloud claim decision";
      return false;
    }
  }
  std::filesystem::permissions(
    temporary, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
    std::filesystem::perm_options::replace, ec);
  if (ec) {
    std::filesystem::remove(temporary, ec);
    error = "could not secure cloud claim decision";
    return false;
  }
  std::filesystem::rename(temporary, targetPath, ec);
  if (ec) {
    std::filesystem::remove(targetPath, ec);
    ec.clear();
    std::filesystem::rename(temporary, targetPath, ec);
  }
  if (ec) {
    std::filesystem::remove(temporary, ec);
    error = "could not publish cloud claim decision";
    return false;
  }
  return true;
}

void CloudClaimOverlay::showCode(const std::string& flowId, const std::string& code)
{
  hide();
  flowId_ = flowId;
  mode_ = Mode::Code;
  modal_ = lv_obj_create(lv_layer_top());
  lv_obj_set_size(modal_, LV_PCT(100), 76);
  lv_obj_align(modal_, LV_ALIGN_TOP_MID, 0, 0);
  styleBanner(modal_);
  title_ = lv_label_create(modal_);
  lv_label_set_text(title_, "Claim this Ardor pedal");
  lv_obj_align(title_, LV_ALIGN_LEFT_MID, 28, -13);
  detail_ = lv_label_create(modal_);
  const auto text = std::string("Hosted manager code: ") + code;
  lv_label_set_text(detail_, text.c_str());
  lv_obj_align(detail_, LV_ALIGN_LEFT_MID, 28, 15);
  styleDialogText(title_, detail_);
  reject_ = button(modal_, "Dismiss");
  lv_obj_set_size(reject_, 142, 48);
  lv_obj_align(reject_, LV_ALIGN_RIGHT_MID, -18, 0);
  lv_obj_add_event_cb(reject_, dismissClicked, LV_EVENT_CLICKED, this);
}

void CloudClaimOverlay::showPending(const std::string& flowId, const std::string& accountName)
{
  hide();
  flowId_ = flowId;
  mode_ = Mode::Pending;
  modal_ = lv_obj_create(lv_layer_top());
  lv_obj_set_size(modal_, 700, 360);
  lv_obj_center(modal_);
  styleDialog(modal_);
  title_ = lv_label_create(modal_);
  lv_label_set_text(title_, "Confirm device claim");
  lv_obj_align(title_, LV_ALIGN_TOP_MID, 0, 28);
  detail_ = lv_label_create(modal_);
  const auto text = accountName + " wants to claim this pedal.\nOnly approve if you started this request.\n\nFootswitch 1: Approve    Footswitch 4: Reject";
  lv_label_set_text(detail_, text.c_str());
  lv_obj_set_style_text_align(detail_, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(detail_, LV_ALIGN_CENTER, 0, -20);
  styleDialogText(title_, detail_);
  approve_ = labeledButton(modal_, "Approve", -110);
  reject_ = labeledButton(modal_, "Reject", 110);
  lv_obj_add_event_cb(approve_, approveClicked, LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(reject_, rejectClicked, LV_EVENT_CLICKED, this);
}

void CloudClaimOverlay::showLocalSetup(const std::string& setupId, const std::string& code)
{
  hide();
  flowId_ = setupId;
  mode_ = Mode::LocalSetup;
  modal_ = lv_obj_create(lv_layer_top());
  lv_obj_set_size(modal_, LV_PCT(100), 76);
  lv_obj_align(modal_, LV_ALIGN_TOP_MID, 0, 0);
  styleBanner(modal_);
  title_ = lv_label_create(modal_);
  lv_label_set_text(title_, "Set up local manager access");
  lv_obj_align(title_, LV_ALIGN_LEFT_MID, 28, -13);
  detail_ = lv_label_create(modal_);
  const auto text = std::string("One-time setup code: ") + code;
  lv_label_set_text(detail_, text.c_str());
  lv_obj_align(detail_, LV_ALIGN_LEFT_MID, 28, 15);
  styleDialogText(title_, detail_);
  reject_ = button(modal_, "Dismiss");
  lv_obj_set_size(reject_, 142, 48);
  lv_obj_align(reject_, LV_ALIGN_RIGHT_MID, -18, 0);
  lv_obj_add_event_cb(reject_, dismissClicked, LV_EVENT_CLICKED, this);
}

void CloudClaimOverlay::showFactoryPending(const std::string& resetId)
{
  hide();
  flowId_ = resetId;
  mode_ = Mode::FactoryPending;
  modal_ = lv_obj_create(lv_layer_top());
  lv_obj_set_size(modal_, 720, 390);
  lv_obj_center(modal_);
  styleDialog(modal_);
  title_ = lv_label_create(modal_);
  lv_label_set_text(title_, "Confirm factory reset");
  lv_obj_align(title_, LV_ALIGN_TOP_MID, 0, 28);
  detail_ = lv_label_create(modal_);
  lv_label_set_text(detail_, "This removes local access, presets, models, cabinet IRs, reverb IRs, Wi-Fi, and settings.\nThe stable device identity is preserved.\n\nFootswitch 1: Erase everything    Footswitch 4: Cancel");
  lv_obj_set_style_text_align(detail_, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(detail_, LV_ALIGN_CENTER, 0, -25);
  styleDialogText(title_, detail_);
  approve_ = labeledButton(modal_, "Erase everything", -110);
  reject_ = labeledButton(modal_, "Cancel", 110);
  lv_obj_add_event_cb(approve_, approveClicked, LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(reject_, rejectClicked, LV_EVENT_CLICKED, this);
}

void CloudClaimOverlay::showFactoryDecided(bool approved)
{
  showDecided(approved);
  mode_ = Mode::FactoryDecided;
  lv_label_set_text(title_, approved ? "Factory reset approved" : "Factory reset canceled");
  lv_label_set_text(detail_, approved ? "Erasing user data. Keep the pedal powered on..." : "Waiting for the reset request to close...");
}

void CloudClaimOverlay::showDecided(bool approved)
{
  if (!modal_) {
    modal_ = lv_obj_create(lv_layer_top());
    lv_obj_set_size(modal_, 620, 260);
    lv_obj_center(modal_);
    styleDialog(modal_);
    title_ = lv_label_create(modal_);
    lv_obj_align(title_, LV_ALIGN_TOP_MID, 0, 28);
    detail_ = lv_label_create(modal_);
    lv_obj_align(detail_, LV_ALIGN_CENTER, 0, 16);
    styleDialogText(title_, detail_);
  }
  mode_ = Mode::Decided;
  lv_label_set_text(title_, approved ? "Claim approved" : "Claim rejected");
  lv_label_set_text(detail_, "Waiting for the hosted service to acknowledge the decision...");
  if (approve_) lv_obj_add_flag(approve_, LV_OBJ_FLAG_HIDDEN);
  if (reject_) lv_obj_add_flag(reject_, LV_OBJ_FLAG_HIDDEN);
}

void CloudClaimOverlay::hide()
{
  if (modal_) lv_obj_delete(modal_);
  modal_ = nullptr;
  title_ = nullptr;
  detail_ = nullptr;
  approve_ = nullptr;
  reject_ = nullptr;
  mode_ = Mode::Hidden;
  flowId_.clear();
}

void CloudClaimOverlay::dismissInformationalBanner()
{
  if (mode_ == Mode::Code) dismissedCodeFlowId_ = flowId_;
  else if (mode_ == Mode::LocalSetup) dismissedLocalSetupId_ = flowId_;
  else return;
  hide();
}

void CloudClaimOverlay::decide(bool approved)
{
  const auto factory = mode_ == Mode::FactoryPending;
  std::string error;
  if (recordPhysicalDecision(approved, error)) {
    if (factory) showFactoryDecided(approved);
    else showDecided(approved);
  }
  else if (detail_) lv_label_set_text(detail_, error.c_str());
}

void CloudClaimOverlay::approveClicked(lv_event_t* event)
{
  static_cast<CloudClaimOverlay*>(lv_event_get_user_data(event))->decide(true);
}

void CloudClaimOverlay::dismissClicked(lv_event_t* event)
{
  static_cast<CloudClaimOverlay*>(lv_event_get_user_data(event))->dismissInformationalBanner();
}

void CloudClaimOverlay::rejectClicked(lv_event_t* event)
{
  static_cast<CloudClaimOverlay*>(lv_event_get_user_data(event))->decide(false);
}

} // namespace ardor

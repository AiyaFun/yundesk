#include "runtime/gui_runtime.h"

#ifdef __APPLE__
#include "platform/macos/gui/runtime/phone_screen_host.h"
#endif

namespace crossdesk {

#ifdef __APPLE__

bool GuiRuntime::PhoneScreenSupported() const {
  return PhoneScreen() && MacPhoneDisplay::Supported();
}

bool GuiRuntime::IsPhoneScreenActive() const {
  const auto host = PhoneScreen();
  return host && host->Active();
}

bool GuiRuntime::PhoneScreenWanted() const {
  const auto host = PhoneScreen();
  return host && host->Wanted();
}

void GuiRuntime::StartPhoneScreen() {
  if (stopping_ || PhoneScreen() || !UserSessionFeaturesAvailable()) return;
  MacPhoneScreenHost::Callbacks callbacks;
  callbacks.send = [this](const std::string& id, const nlohmann::json& message) {
    if (!IsAuthorizedController(id)) return;
    const auto text = message.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    SendControllerData(id, text.data(), text.size(), control_data_label_.c_str());
  };
  callbacks.show_display = [this](CGDirectDisplayID id) { return devices_.OverrideDisplay(id); };
  callbacks.display_changed = [this] {
    selected_display_ = 0;
    devices_.SyncDisplayInfo();
    last_display_resolutions_.clear();
    next_display_resolution_poll_ = 0;
    for (const auto& id : ConnectedControllers())
      if (IsAuthorizedController(id)) AnnounceHostCapabilities(id);
    devices_.RequestImmediateFrame();
  };
  callbacks.wake = [this] { WakeRuntime(); };
  auto host = std::make_shared<MacPhoneScreenHost>(
      std::filesystem::path(cache_path_) / "phone_windows.json", std::move(callbacks));
  std::lock_guard lock(phone_screen_mutex_);
  phone_screen_ = std::move(host);
}

void GuiRuntime::StopPhoneScreen() {
  std::shared_ptr<MacPhoneScreenHost> host;
  {
    std::lock_guard lock(phone_screen_mutex_);
    host.swap(phone_screen_);
  }
}

void GuiRuntime::UpdatePhoneScreen() {
  const auto host = PhoneScreen();
  if (!host) return;
  MacPhoneScreenHost::Environment environment;
  environment.connected = [this](const std::string& id) {
    std::shared_lock lock(connection_status_mutex_);
    const auto status = connection_status_.find(id);
    return status != connection_status_.end() &&
           status->second == MiniRtcConnectionStatus::MiniRtcConnectionConnected;
  };
  {
    std::shared_lock lock(connection_status_mutex_);
    for (const auto& [id, status] : connection_status_) {
      if (status != MiniRtcConnectionStatus::MiniRtcConnectionConnected) continue;
      const auto platform = controller_platforms_.find(id);
      if (PrivacySessionPolicy::IsWebController(id) ||
          (platform != controller_platforms_.end() &&
           (platform->second == HostPlatform::Windows || platform->second == HostPlatform::MacOS ||
            platform->second == HostPlatform::Linux)))
        environment.desktop_controller = true;
    }
  }
  environment.privacy = privacy_.Requested() || privacy_.Engaged();
  environment.displays_mirrored =
      IsMacMobileSingleDisplayActive() ||
      display_mirror_transition_in_flight_.load(std::memory_order_acquire);
  host->Update(environment);
}

void GuiRuntime::HandlePhoneScreenMessage(const std::string& id, const nlohmann::json& message) {
  const auto host = PhoneScreen();
  if (!host || !UserSessionFeaturesAvailable()) return;
  if (message.value("type", std::string{}) == "yundesk_phone_screen")
    host->Request(id, message);
  else
    host->HandleApps(id, message);
}

#else

bool GuiRuntime::PhoneScreenSupported() const { return false; }
bool GuiRuntime::IsPhoneScreenActive() const { return false; }
bool GuiRuntime::PhoneScreenWanted() const { return false; }
void GuiRuntime::StartPhoneScreen() {}
void GuiRuntime::StopPhoneScreen() {}
void GuiRuntime::UpdatePhoneScreen() {}
void GuiRuntime::HandlePhoneScreenMessage(const std::string&, const nlohmann::json&) {}

#endif

}  // namespace crossdesk

#include "runtime/gui_runtime.h"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_timer.h>

#include "rd_log.h"

#ifdef _WIN32
#include "interactive_desktop.h"
#include "platform/windows/screen_capturer/display_resolution_win.h"
#elif defined(__APPLE__)
#include "platform/macos/screen_capturer/display_resolution_mac.h"
namespace crossdesk {
std::string SwitchMacHostInputMethod();
bool ExitFullScreenOrShowMacDesktop();
bool IsMacTextInputFocused();
}
#elif defined(__linux__) && !defined(__OHOS__)
#include "platform/linux/screen_capturer/display_resolution_linux.h"
#include "platform/linux/screen_capturer/screen_capturer_x11.h"
#endif

namespace crossdesk {
namespace {
// Serialize native queries on transport threads with mode changes on the
// application thread (EnumDisplaySettings also caches its enumeration).
std::mutex native_display_resolution_mutex;
#ifdef __APPLE__
std::map<CGDirectDisplayID, int> original_mac_display_orientations;
MacMobileDisplayMirror mac_mobile_display_mirror;
#elif defined(_WIN32)
std::map<std::wstring, int> original_windows_display_orientations;
WindowsMobileDisplayMirror win_mobile_display_mirror;
#endif

#if defined(__APPLE__) || defined(_WIN32)
bool IsMobileControllerPlatform(HostPlatform platform) {
  return platform == HostPlatform::IOS ||
         platform == HostPlatform::Android ||
         platform == HostPlatform::HarmonyOS;
}
#endif

// Picks the rotation for a portrait/landscape/toggle request, keeping the
// display's own native rotation (e.g. a monitor that starts at 180°).
[[maybe_unused]] int TargetDisplayOrientation(int current, int original, const std::string &mode,
                             bool &valid) {
  valid = true;
  const int portrait_deg = (original == 90 || original == 270) ? original : 90;
  const int landscape_deg = (original == 0 || original == 180) ? original : 0;
  if (mode == "landscape") return landscape_deg;
  if (mode == "portrait") return portrait_deg;
  if (mode == "toggle")
    return (current == 90 || current == 270) ? landscape_deg : portrait_deg;
  valid = false;
  return current;
}
} // namespace

std::vector<DisplayResolutionInfo> GuiRuntime::QueryHostDisplayResolutions() {
  // The phone display follows the device; its sizes are not a user setting.
  if (IsPhoneScreenActive()) return {};
#ifdef _WIN32
  std::unique_lock lock(native_display_resolution_mutex, std::defer_lock);
  if (display_mirror_transition_in_flight_.load(std::memory_order_acquire)) {
    if (!lock.try_lock()) return last_display_resolutions_;
  } else {
    lock.lock();
  }
  auto resolutions = QueryWindowsDisplayResolutions(devices_.display_info_list());
  if (IsWindowsMobileSingleDisplayActive() && resolutions.size() > 1) {
    resolutions.resize(1);
  }
  return resolutions;
#elif defined(__APPLE__)
  std::unique_lock lock(native_display_resolution_mutex, std::defer_lock);
  if (display_mirror_transition_in_flight_.load(std::memory_order_acquire)) {
    if (!lock.try_lock()) return last_display_resolutions_;
  } else {
    lock.lock();
  }
  auto resolutions = QueryMacDisplayResolutions(devices_.display_info_list());
  if (IsMacMobileSingleDisplayActive() && resolutions.size() > 1) {
    resolutions.resize(1);
  }
  return resolutions;
#elif defined(__linux__) && !defined(__OHOS__)
  std::lock_guard lock(native_display_resolution_mutex);
  return QueryLinuxDisplayResolutions(devices_.display_info_list());
#else
  return {};
#endif
}

void GuiRuntime::QueueDisplayResolutionChange(
    const std::string &id, PeerEventHandler *source,
    const DisplayResolutionChange &change) {
  const auto epoch = display_resolution_epoch_.load();
  const auto events = ControllerEvents(id);
  if (events.get() != source || !IsAuthorizedController(id))
    return;
  std::lock_guard lock(display_resolution_commands_mutex_);
  if (display_resolution_commands_.size() >= 32)
    return;
  display_resolution_commands_.push_back({id, events, change, epoch});
}

void GuiRuntime::QueueDisplayOrientationChange(
    const std::string &id, PeerEventHandler *source,
    int display_id, const std::string &mode) {
  const auto epoch = display_resolution_epoch_.load();
  const auto events = ControllerEvents(id);
  if (events.get() != source || !IsAuthorizedController(id))
    return;
  std::lock_guard lock(display_resolution_commands_mutex_);
  if (display_orientation_commands_.size() >= 16)
    return;
  display_orientation_commands_.push_back({id, events, display_id, mode, epoch});
}

void GuiRuntime::QueueHostImeSwitch(const std::string &id,
                                    PeerEventHandler *source) {
  const auto epoch = display_resolution_epoch_.load();
  const auto events = ControllerEvents(id);
  if (events.get() != source || !IsAuthorizedController(id))
    return;
  std::lock_guard lock(display_resolution_commands_mutex_);
  if (ime_switch_commands_.size() >= 16)
    return;
  ime_switch_commands_.push_back({id, events, epoch});
}

void GuiRuntime::QueueHostShowDesktop(const std::string &id,
                                      PeerEventHandler *source) {
  const auto epoch = display_resolution_epoch_.load();
  const auto events = ControllerEvents(id);
  if (events.get() != source || !IsAuthorizedController(id))
    return;
  std::lock_guard lock(display_resolution_commands_mutex_);
  if (show_desktop_commands_.size() >= 16)
    return;
  show_desktop_commands_.push_back({id, events, epoch});
}

void GuiRuntime::QueueHostDisplayMerge(const std::string &id,
                                       PeerEventHandler *source, bool merged) {
  const auto events = ControllerEvents(id);
  if (events.get() != source || !IsAuthorizedController(id))
    return;
  std::unique_lock lock(connection_status_mutex_);
  const auto status = connection_status_.find(id);
  if (status == connection_status_.end() ||
      status->second != MiniRtcConnectionStatus::MiniRtcConnectionConnected)
    return;
  display_merge_choice_.Choose(id, merged);
}

void GuiRuntime::ProbeHostTextFocusAfterClick(const std::string &id) {
#if defined(__APPLE__) || defined(_WIN32)
  const uint64_t seq = text_focus_probe_seq_.fetch_add(1) + 1;
  static std::atomic<bool> probe_worker_active{false};
  static std::mutex probe_target_mutex;
  static std::string latest_probe_id;
  {
    std::lock_guard lock(probe_target_mutex);
    latest_probe_id = id;
  }
  if (probe_worker_active.exchange(true, std::memory_order_acq_rel)) {
    return;
  }
  auto alive = runtime_alive_;
  std::thread([this, alive, initial_seq = seq]() {
    struct Guard {
      ~Guard() { probe_worker_active.store(false, std::memory_order_release); }
    } guard;
    uint64_t observed_seq = initial_seq;
    for (;;) {
      for (int delay_ms : {35, 95}) {
        std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
        if (!alive->load(std::memory_order_acquire) || stopping_) {
          return;
        }
        const uint64_t cur_seq =
            text_focus_probe_seq_.load(std::memory_order_acquire);
        if (cur_seq != observed_seq) {
          observed_seq = cur_seq;
          break;
        }
        std::string target_id;
        {
          std::lock_guard lock(probe_target_mutex);
          target_id = latest_probe_id;
        }
        if (target_id.empty() || !IsAuthorizedController(target_id)) {
          return;
        }
        bool focused = false;
#ifdef __APPLE__
        focused = IsMacTextInputFocused();
#elif defined(_WIN32)
        GUITHREADINFO gti{};
        gti.cbSize = sizeof(gti);
        if (GetGUIThreadInfo(0, &gti)) {
          if ((gti.flags & GUI_CARETBLINKING) != 0 || gti.hwndCaret != nullptr) {
            focused = true;
          }
        }
        if (!focused) {
          CURSORINFO ci{};
          ci.cbSize = sizeof(ci);
          if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING) != 0 &&
              ci.hCursor == LoadCursor(nullptr, IDC_IBEAM)) {
            focused = true;
          }
        }
#endif
        if (focused) {
          const auto msg =
              nlohmann::json{{"type", "yundesk_text_focus"}, {"focused", true}}
                  .dump();
          SendControllerData(target_id, msg.data(), msg.size(),
                             control_data_label_.c_str());
          return;
        }
      }
      if (text_focus_probe_seq_.load(std::memory_order_acquire) ==
          observed_seq) {
        return;
      }
      observed_seq = text_focus_probe_seq_.load(std::memory_order_acquire);
    }
  }).detach();
#else
  (void)id;
#endif
}

bool GuiRuntime::ApplyHostDisplayOrientation(int display_id,
                                             const std::string &mode,
                                             int &resulting_orientation) {
  resulting_orientation = 0;
  if (IsPhoneScreenActive()) return false;
#ifdef __APPLE__
  const auto displays = devices_.display_info_list();
  if (displays.empty()) return false;
  const int index = (display_id >= 0 && display_id < int(displays.size())) ? display_id : 0;
  CGDirectDisplayID id = 0;
  std::string key;
  if (!ResolveMacResolutionDisplay(displays[index], id, key)) return false;
  std::lock_guard lock(native_display_resolution_mutex);
  const auto current = QueryMacDisplayOrientation(id);
  if (!current.valid) return false;
  if (original_mac_display_orientations.find(id) == original_mac_display_orientations.end()) {
    original_mac_display_orientations[id] = current.orientation;
  }
  const int saved_original = original_mac_display_orientations[id];
  const int portrait_deg = (saved_original == 90 || saved_original == 270) ? saved_original : 90;
  const int landscape_deg = (saved_original == 0 || saved_original == 180) ? saved_original : 0;
  int target = current.orientation;
  if (mode == "landscape") {
    target = landscape_deg;
  } else if (mode == "portrait") {
    target = portrait_deg;
  } else if (mode == "toggle") {
    const bool is_portrait = (current.orientation == 90 || current.orientation == 270);
    target = is_portrait ? landscape_deg : portrait_deg;
  } else {
    return false;
  }
  if (!SetMacDisplayOrientation(id, target)) {
    LOG_WARN("Failed to switch macOS display {} orientation to {} deg", id, target);
    return false;
  }
  resulting_orientation = target;
  LOG_INFO("Switched macOS display {} orientation: {} -> {} deg (mode={})",
           id, current.orientation, target, mode);
  return true;
#elif defined(_WIN32)
  if (!IsCurrentSessionUserDesktopActive()) return false;
  const auto displays = devices_.display_info_list();
  if (displays.empty()) return false;
  const int index = (display_id >= 0 && display_id < int(displays.size())) ? display_id : 0;
  std::wstring device;
  std::string key;
  if (!ResolveWindowsResolutionDisplay(displays[index], device, key)) return false;
  std::lock_guard lock(native_display_resolution_mutex);
  int current = 0;
  if (!QueryWindowsDisplayOrientation(device.c_str(), current)) return false;
  const int original = original_windows_display_orientations.emplace(device, current)
                           .first->second;
  bool valid = false;
  const int target = TargetDisplayOrientation(current, original, mode, valid);
  if (!valid) return false;
  if (!SetWindowsDisplayOrientation(device.c_str(), target)) {
    LOG_WARN("Failed to switch Windows display {} orientation to {} deg", key, target);
    return false;
  }
  resulting_orientation = target;
  LOG_INFO("Switched Windows display {} orientation: {} -> {} deg (mode={})",
           key, current, target, mode);
  return true;
#else
  (void)display_id;
  (void)mode;
  return false;
#endif
}

void GuiRuntime::BeginDisplayResolutionStartup(const std::string &id,
                                               PeerEventHandler *source) {
  const auto events = ControllerEvents(id);
  if (events.get() != source) return;
  std::lock_guard lock(display_resolution_commands_mutex_);
  auto &initial = initial_display_resolutions_[id];
  if (initial.source.lock() != events) initial = {};
  initial.source = events;
  if (!initial.state.connected)
    initial.generation = ++next_display_resolution_startup_;
  initial.state.Begin(SDL_GetTicks());
}

void GuiRuntime::ReceiveDisplayResolutionStartup(
    const std::string &id, PeerEventHandler *source,
    std::vector<DisplayResolutionPreference> preferences) {
  const auto events = ControllerEvents(id);
  if (events.get() != source) return;
  bool needs_wake = false;
  {
    std::lock_guard lock(display_resolution_commands_mutex_);
    auto &initial = initial_display_resolutions_[id];
    if (initial.source.lock() != events) initial = {};
    initial.source = events;
    initial.state.Receive(std::move(preferences));
    needs_wake = initial.state.NeedsApply();
  }
  if (needs_wake) {
    WakeRuntime();
  }
}

bool GuiRuntime::DisplayResolutionsReadyForCapture(const std::string &id) {
  std::lock_guard lock(display_resolution_commands_mutex_);
  const auto now = SDL_GetTicks();
  if (!id.empty()) {
    const auto found = initial_display_resolutions_.find(id);
    return found == initial_display_resolutions_.end() || found->second.state.Ready(now);
  }
  return std::all_of(initial_display_resolutions_.begin(),
      initial_display_resolutions_.end(), [&](const auto &entry) {
        return entry.second.state.Ready(now);
      });
}

bool GuiRuntime::ApplyHostDisplayResolution(const DisplayResolutionChange &change,
                                            std::optional<DisplayResolution> pixel_size) {
  const auto available = QueryHostDisplayResolutions();
  const auto selected = std::find_if(available.begin(), available.end(),
      [&](const auto &info) { return SupportsDisplayResolution(info, change); });
  // Unsupported or stale requests must never create a restoration record.
  if (selected == available.end()) return false;
  if (pixel_size && !selected->pixel_size) return false;
  if (selected->current == change.resolution &&
      (!pixel_size || selected->pixel_size == pixel_size)) return true;
  const auto displays = devices_.display_info_list();
  std::lock_guard lock(native_display_resolution_mutex);
#ifdef _WIN32
  if (!IsCurrentSessionUserDesktopActive()) return false;
  return display_resolution_restoration_.Apply(change.display_key,
      [&] { return CaptureWindowsDisplayResolution(displays, change); },
      [&] { return ApplyWindowsDisplayResolution(displays, change); });
#elif defined(__APPLE__)
  return display_resolution_restoration_.Apply(change.display_key,
      [&] { return CaptureMacDisplayResolution(displays, change); },
      [&] { return ApplyMacDisplayResolution(displays, change, pixel_size); });
#elif defined(__linux__) && !defined(__OHOS__)
  return display_resolution_restoration_.Apply(change.display_key,
      [&] { return CaptureLinuxDisplayResolution(displays, change); },
      [&] { return ApplyLinuxDisplayResolution(displays, change); });
#else
  return false;
#endif
}

void GuiRuntime::RestoreHostDisplayResolutions(bool force) {
  const auto epoch = display_resolution_epoch_.load();
  const bool disconnected = epoch != handled_display_resolution_epoch_;
  handled_display_resolution_epoch_ = epoch;
  // Preserve the user's chosen portrait/landscape orientation across disconnect
  // so logging out or ending a session never forcibly flips the display back.
  bool need_mobile_mirror_restore = false;
#ifdef __APPLE__
  need_mobile_mirror_restore =
      IsMacMobileSingleDisplayActive() &&
      (disconnected || force || ConnectedControllers().empty());
#elif defined(_WIN32)
  need_mobile_mirror_restore =
      IsWindowsMobileSingleDisplayActive() &&
      (disconnected || force || ConnectedControllers().empty());
#endif
  if (display_resolution_restoration_.Empty() && !need_mobile_mirror_restore)
    return;
  if (!force &&
      display_mirror_transition_in_flight_.load(std::memory_order_acquire)) {
    return;
  }
  // When only mobile/controller mirror needs restoring during normal runtime
  // (not final shutdown), let HandleDisplayResolutionChanges() offload the OS
  // display reconfiguration onto the background worker so the UI loop never
  // stalls on disconnect either.
  if (!force && display_resolution_restoration_.Empty() &&
      need_mobile_mirror_restore && !stopping_) {
    return;
  }
  const auto now = SDL_GetTicks();
  // A disconnect boundary must survive a rapid reconnect. Otherwise retry
  // failed restoration only while idle, without disrupting an active session.
  if (!disconnected && !force && !need_mobile_mirror_restore &&
      (now < next_display_resolution_restore_ ||
       !ConnectedControllers().empty()))
    return;
  next_display_resolution_restore_ = now + 2000;
  std::lock_guard lock(native_display_resolution_mutex);
#ifdef _WIN32
  if (!IsCurrentSessionUserDesktopActive())
    return;
#endif
  if (!display_resolution_restoration_.Empty()) {
    if (display_resolution_restoration_.RestoreAll())
      LOG_INFO("Restored original display modes after remote control");
    else if (disconnected || force)
      LOG_WARN("Could not restore every display mode; will retry while idle");
  }
#ifdef __APPLE__
  if (need_mobile_mirror_restore && mac_mobile_display_mirror.Engaged()) {
    mac_mobile_display_mirror.Restore();
    mac_mobile_single_display_active_.store(false, std::memory_order_release);
    LOG_INFO("Restored multi-display macOS layout after mobile session");
  }
#elif defined(_WIN32)
  if (need_mobile_mirror_restore && win_mobile_display_mirror.Engaged()) {
    win_mobile_display_mirror.Restore();
    win_mobile_single_display_active_.store(false, std::memory_order_release);
    LOG_INFO("Restored multi-display Windows layout after mobile session");
  }
#endif
  next_display_resolution_poll_ = 0;
}

void GuiRuntime::HandleDisplayResolutionChanges() {
  RestoreHostDisplayResolutions();
  StartPhoneScreen();
  UpdatePhoneScreen();
#if defined(__APPLE__) || defined(_WIN32)
  {
    if (display_mirror_post_sync_pending_.exchange(false,
                                                   std::memory_order_acq_rel)) {
      if (display_mirror_last_engaged_.load(std::memory_order_acquire) &&
          selected_display_.load() != 0) {
        devices_.SwitchDisplay(0);
        selected_display_ = 0;
      }
      devices_.NotifyDisplayTopologyChanged();
      devices_.SyncDisplayInfo();
      last_display_resolutions_.clear();
      next_display_resolution_poll_ = 0;
      display_mirror_fast_polls_remaining_.store(6, std::memory_order_relaxed);
      devices_.RequestImmediateFrame();
    }

    if (!display_mirror_transition_in_flight_.load(std::memory_order_acquire)) {
      bool has_mobile_controller = false;
      bool has_non_mobile_controller = false;
      bool want_mobile_mirror = false;
      {
        std::shared_lock lock(connection_status_mutex_);
        for (const auto &[id, status] : connection_status_) {
          if (status != MiniRtcConnectionStatus::MiniRtcConnectionConnected)
            continue;
          if (PrivacySessionPolicy::IsWebController(id)) {
            has_non_mobile_controller = true;
            continue;
          }
          const auto pit = controller_platforms_.find(id);
          if (pit == controller_platforms_.end() ||
              pit->second == HostPlatform::Unknown)
            continue;
          if (IsMobileControllerPlatform(pit->second)) {
            has_mobile_controller = true;
          } else {
            has_non_mobile_controller = true;
          }
        }
        want_mobile_mirror =
            !stopping_ && !PhoneScreenWanted() && display_merge_choice_.Wanted(
                              has_mobile_controller, has_non_mobile_controller);
      }
#ifdef __APPLE__
      const bool mirror_active = IsMacMobileSingleDisplayActive();
      const bool can_engage = true;
#else
      const bool user_desktop_active = IsCurrentSessionUserDesktopActive();
      const bool mirror_active =
          IsWindowsMobileSingleDisplayActive() && user_desktop_active;
      const bool can_engage =
          user_desktop_active && !IsWindowsMobileSingleDisplayActive();
#endif
      if (want_mobile_mirror && !mirror_active && !privacy_.Engaged() &&
          can_engage) {
        display_mirror_transition_in_flight_.store(true,
                                                   std::memory_order_release);
        auto alive = runtime_alive_;
        std::thread([this, alive]() {
          bool engaged = false;
          {
            std::lock_guard lock(native_display_resolution_mutex);
#ifdef __APPLE__
            engaged = mac_mobile_display_mirror.Engage();
            if (engaged) {
              mac_mobile_single_display_active_.store(
                  true, std::memory_order_release);
            }
#else
            engaged = win_mobile_display_mirror.Engage();
            if (engaged) {
              win_mobile_single_display_active_.store(
                  true, std::memory_order_release);
            }
#endif
          }
          if (!alive->load(std::memory_order_acquire)) return;
          if (engaged) {
            LOG_INFO(
                "Consolidated multi-display host onto primary display for a "
                "controller");
            display_mirror_last_engaged_.store(true, std::memory_order_release);
            display_mirror_post_sync_pending_.store(true,
                                                    std::memory_order_release);
          }
          display_mirror_transition_in_flight_.store(false,
                                                     std::memory_order_release);
          WakeRuntime();
        }).detach();
      } else if (!want_mobile_mirror &&
#ifdef __APPLE__
                 IsMacMobileSingleDisplayActive()
#else
                 IsWindowsMobileSingleDisplayActive()
#endif
      ) {
        display_mirror_transition_in_flight_.store(true,
                                                   std::memory_order_release);
        auto alive = runtime_alive_;
        std::thread([this, alive]() {
          {
            std::lock_guard lock(native_display_resolution_mutex);
#ifdef __APPLE__
            mac_mobile_display_mirror.Restore();
            mac_mobile_single_display_active_.store(false,
                                                    std::memory_order_release);
#else
            win_mobile_display_mirror.Restore();
            win_mobile_single_display_active_.store(false,
                                                    std::memory_order_release);
#endif
          }
          if (!alive->load(std::memory_order_acquire)) return;
          LOG_INFO("Restored multi-display host layout");
          display_mirror_last_engaged_.store(false, std::memory_order_release);
          display_mirror_post_sync_pending_.store(true,
                                                  std::memory_order_release);
          display_mirror_transition_in_flight_.store(false,
                                                     std::memory_order_release);
          WakeRuntime();
        }).detach();
      } else {
        std::optional<DisplayMergeChoice::Request> request;
        const bool merged = IsMacMobileSingleDisplayActive() ||
                            IsWindowsMobileSingleDisplayActive();
        {
          std::unique_lock lock(connection_status_mutex_);
          request = display_merge_choice_.TakeUnanswered(merged);
        }
        if (request) {
          const auto reply = nlohmann::json{
              {"type", "yundesk_display_merge_status"},
              {"merged", merged},
              {"accepted", merged == request->merged}}.dump();
          SendControllerData(request->controller, reply.data(), reply.size(),
                             control_data_label_.c_str());
        }
      }
    }
  }
#endif
  std::vector<std::pair<std::string, InitialDisplayResolutions>> initial;
  {
    std::lock_guard lock(display_resolution_commands_mutex_);
    for (auto &[id, startup] : initial_display_resolutions_) {
      if (!startup.state.NeedsApply()) continue;
      initial.emplace_back(id, startup);
    }
  }
  for (const auto &entry : initial) {
    const auto &id = entry.first;
    const auto &startup = entry.second;
    const auto source = startup.source.lock();
    const auto active = [&] {
      if (stopping_ || !source || !source->IsActive() ||
          source != ControllerEvents(id) || !IsAuthorizedController(id))
        return false;
      std::lock_guard lock(display_resolution_commands_mutex_);
      const auto found = initial_display_resolutions_.find(id);
      return found != initial_display_resolutions_.end() &&
             found->second.generation == startup.generation &&
             found->second.source.lock() == source;
    };
    // Connected and metadata callbacks can interleave with this tick. Keep
    // early preferences pending until admission has actually been committed.
    if (!active()) continue;
    for (const auto &preference : startup.state.preferences) {
      RestoreHostDisplayResolutions();
      if (!active()) break;
      const auto available = QueryHostDisplayResolutions();
      const auto display = std::find_if(available.begin(), available.end(),
          [&](const auto &info) { return info.display_key == preference.display_key; });
      if (display == available.end()) continue;
      // Resolve a fresh slot from the native identity: hotplug can reorder the
      // list, and another display must never inherit the remembered mode.
      const DisplayResolutionChange change{display->display_id,
          display->display_key, preference.resolution};
      if (!ApplyHostDisplayResolution(change, preference.pixel_size))
        LOG_INFO("Remembered display resolution is unavailable; keeping current mode");
    }
    RestoreHostDisplayResolutions();
    {
      std::lock_guard lock(display_resolution_commands_mutex_);
      const auto found = initial_display_resolutions_.find(id);
      if (found != initial_display_resolutions_.end() &&
          found->second.source.lock() == source &&
          found->second.generation == startup.generation) {
        found->second.state.applied = true;
        found->second.state.preferences.clear();
      }
    }
    if (active() && !startup.state.preferences.empty())
      AnnounceHostCapabilities(id);
    devices_.RequestImmediateFrame();
  }
#ifdef _WIN32
  // Startup preferences must finish so capture can start. Queue live mode
  // changes and withhold geometry polls until the isolated frame is confirmed.
  if (DeferDisplayPublication()) return;
#endif
  std::deque<PendingDisplayResolution> commands;
  std::deque<PendingDisplayOrientation> orientation_commands;
  std::deque<PendingImeSwitch> ime_commands;
  std::deque<PendingImeSwitch> show_desktop_commands;
  {
    std::lock_guard lock(display_resolution_commands_mutex_);
    commands.swap(display_resolution_commands_);
    orientation_commands.swap(display_orientation_commands_);
    ime_commands.swap(ime_switch_commands_);
    show_desktop_commands.swap(show_desktop_commands_);
  }
  for (const auto &command : show_desktop_commands) {
    const auto source = command.source.lock();
    if (stopping_ || command.epoch != display_resolution_epoch_.load() ||
        !source || !source->IsActive() ||
        source != ControllerEvents(command.remote_id) ||
        !IsAuthorizedController(command.remote_id))
      continue;
#ifdef __APPLE__
    ExitFullScreenOrShowMacDesktop();
#elif defined(_WIN32)
    bool exited_fs = false;
    if (HWND fg = GetForegroundWindow()) {
      RECT wr{};
      MONITORINFO mi{};
      mi.cbSize = sizeof(mi);
      HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTOPRIMARY);
      if (GetWindowRect(fg, &wr) && GetMonitorInfoW(mon, &mi)) {
        if ((wr.right - wr.left) >= (mi.rcMonitor.right - mi.rcMonitor.left - 2) &&
            (wr.bottom - wr.top) >= (mi.rcMonitor.bottom - mi.rcMonitor.top - 2)) {
          auto send_vk = [&](int vk, bool down, uint32_t sc, bool ext) {
            RemoteAction action{};
            action.type = ControlType::keyboard;
            action.k.flag = down ? KeyFlag::key_down : KeyFlag::key_up;
            action.k.key_value = vk;
            action.k.scan_code = sc;
            action.k.extended = ext;
            keyboard_.ApplyRemoteEvent(command.remote_id, action);
          };
          send_vk(VK_ESCAPE, true, 0x01, false);
          send_vk(VK_ESCAPE, false, 0x01, false);
          exited_fs = true;
        }
      }
    }
    if (!exited_fs) {
      auto send_vk = [&](int vk, bool down, uint32_t sc, bool ext) {
        RemoteAction action{};
        action.type = ControlType::keyboard;
        action.k.flag = down ? KeyFlag::key_down : KeyFlag::key_up;
        action.k.key_value = vk;
        action.k.scan_code = sc;
        action.k.extended = ext;
        keyboard_.ApplyRemoteEvent(command.remote_id, action);
      };
      send_vk(VK_LWIN, true, 0x5B, true);
      send_vk('D', true, 0x20, false);
      send_vk('D', false, 0x20, false);
      send_vk(VK_LWIN, false, 0x5B, true);
    }
#else
    auto send_vk = [&](int vk, bool down, uint32_t sc, bool ext) {
      RemoteAction action{};
      action.type = ControlType::keyboard;
      action.k.flag = down ? KeyFlag::key_down : KeyFlag::key_up;
      action.k.key_value = vk;
      action.k.scan_code = sc;
      action.k.extended = ext;
      keyboard_.ApplyRemoteEvent(command.remote_id, action);
    };
    send_vk(0x1B, true, 0x01, false);
    send_vk(0x1B, false, 0x01, false);
    send_vk(0x5B, true, 0x5B, true);
    send_vk('D', true, 0x20, false);
    send_vk('D', false, 0x20, false);
    send_vk(0x5B, false, 0x5B, true);
#endif
  }
  for (const auto &command : ime_commands) {
    const auto source = command.source.lock();
    if (stopping_ || command.epoch != display_resolution_epoch_.load() ||
        !source || !source->IsActive() ||
        source != ControllerEvents(command.remote_id) ||
        !IsAuthorizedController(command.remote_id))
      continue;
    std::string switched_name;
#ifdef __APPLE__
    switched_name = SwitchMacHostInputMethod();
#elif defined(_WIN32)
    const int layouts = GetKeyboardLayoutList(0, nullptr);
    if (layouts > 1) {
      if (HWND fg = GetForegroundWindow()) {
        PostMessageW(fg, WM_INPUTLANGCHANGEREQUEST, INPUTLANGCHANGE_FORWARD, 0);
      }
      switched_name = "已切换系统输入法";
    } else {
      // Single keyboard layout (e.g. Chinese Windows Microsoft Pinyin / Sogou):
      // tap Left Shift cleanly so the active IME toggles Chinese/English mode.
      auto send_vk = [&](int vk, bool down, uint32_t sc, bool ext) {
        RemoteAction action{};
        action.type = ControlType::keyboard;
        action.k.flag = down ? KeyFlag::key_down : KeyFlag::key_up;
        action.k.key_value = vk;
        action.k.scan_code = sc;
        action.k.extended = ext;
        keyboard_.ApplyRemoteEvent(command.remote_id, action);
      };
      send_vk(VK_LSHIFT, true, 0x2A, false);
      send_vk(VK_LSHIFT, false, 0x2A, false);
      switched_name = "已切换中/英输入状态";
    }
#else
    auto send_vk = [&](int vk, bool down, uint32_t sc, bool ext) {
      RemoteAction action{};
      action.type = ControlType::keyboard;
      action.k.flag = down ? KeyFlag::key_down : KeyFlag::key_up;
      action.k.key_value = vk;
      action.k.scan_code = sc;
      action.k.extended = ext;
      keyboard_.ApplyRemoteEvent(command.remote_id, action);
    };
    send_vk(0x11, true, 0x1D, false);
    send_vk(0x20, true, 0x39, false);
    send_vk(0x20, false, 0x39, false);
    send_vk(0x11, false, 0x1D, false);
    switched_name = "已切换远端输入法";
#endif
    if (!switched_name.empty()) {
      const auto reply = nlohmann::json{
          {"type", "yundesk_ime_status"},
          {"name", switched_name}}.dump();
      SendControllerData(command.remote_id, reply.data(), reply.size(),
                         control_data_label_.c_str());
    }
  }
  for (const auto &command : orientation_commands) {
    RestoreHostDisplayResolutions();
    const auto source = command.source.lock();
    if (stopping_ || command.epoch != display_resolution_epoch_.load() ||
        !source || !source->IsActive() ||
        source != ControllerEvents(command.remote_id) ||
        !IsAuthorizedController(command.remote_id))
      continue;
    int orientation = 0;
    const bool accepted = ApplyHostDisplayOrientation(
        command.display_id, command.mode, orientation);
    const auto reply = nlohmann::json{
        {"type", "yundesk_display_orientation_status"},
        {"display_id", command.display_id},
        {"orientation", orientation},
        {"accepted", accepted}}.dump();
    SendControllerData(command.remote_id, reply.data(), reply.size(),
                       control_data_label_.c_str());
    next_display_resolution_poll_ = 0;
  }
  for (const auto &command : commands) {
    RestoreHostDisplayResolutions();
    const auto source = command.source.lock();
    if (stopping_ || command.epoch != display_resolution_epoch_.load() ||
        !source || !source->IsActive() ||
        source != ControllerEvents(command.remote_id) ||
        !IsAuthorizedController(command.remote_id))
      continue;
    RemoteAction reply;
    reply.type = ControlType::display_resolution_status;
    reply.resolution_change = command.change;
    reply.resolution_change.accepted = ApplyHostDisplayResolution(command.change);
    reply.display_resolutions = QueryHostDisplayResolutions();
    const auto message = reply.to_json();
    SendControllerData(command.remote_id, message.data(), message.size(),
                       control_data_label_.c_str());
    next_display_resolution_poll_ = 0;
  }
  // The transport can disconnect while a synchronous native mode switch is
  // in progress. Restore that change on this tick as well.
  RestoreHostDisplayResolutions();
  const auto now = SDL_GetTicks();
#if defined(__linux__) && !defined(__OHOS__)
  const auto generation = ScreenCapturerX11::DisplayGeneration();
  if (now < next_display_resolution_poll_ && generation == last_randr_generation_)
    return;
  last_randr_generation_ = generation;
  next_display_resolution_poll_ = now + 30000;
#else
  if (now < next_display_resolution_poll_)
    return;
  const uint32_t fast_polls =
      display_mirror_fast_polls_remaining_.load(std::memory_order_relaxed);
  if (fast_polls > 0) {
    display_mirror_fast_polls_remaining_.store(fast_polls - 1,
                                               std::memory_order_relaxed);
    devices_.SyncDisplayInfo();
    next_display_resolution_poll_ = now + 150;
  } else {
    next_display_resolution_poll_ = now + 2000;
  }
#endif
  const auto controllers = ConnectedControllers();
  if (controllers.empty())
    return;
#ifdef _WIN32
  if (DeferDisplayPublication()) return;
#endif
  if (display_mirror_transition_in_flight_.load(std::memory_order_acquire))
    return;
  auto current = QueryHostDisplayResolutions();
  const bool current_merged =
      IsMacMobileSingleDisplayActive() || IsWindowsMobileSingleDisplayActive();
  const size_t current_display_count = current_merged || IsPhoneScreenActive()
                                           ? std::min<size_t>(1, devices_.host_display_list().size())
                                           : devices_.host_display_list().size();
  if (current == last_display_resolutions_ &&
      current_merged == last_advertised_displays_merged_ &&
      current_display_count == last_advertised_host_display_count_)
    return;
  last_display_resolutions_ = std::move(current);
  last_advertised_displays_merged_ = current_merged;
  last_advertised_host_display_count_ = current_display_count;
  // Re-advertise after local changes/hotplug as well as remote requests. The
  // optional host-info extension is harmless to pre-feature controllers.
  const auto message = BuildHostInformation();
  for (const auto &id : controllers) {
    if (IsAuthorizedController(id))
      SendControllerData(id, message.data(), message.size(),
                         control_data_label_.c_str());
  }
}

} // namespace crossdesk

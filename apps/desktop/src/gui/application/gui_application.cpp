#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

#include "application/gui_application.h"
#include "application/login_launch_policy.h"
#include "common/server_endpoint_shield.h"
#include "features/lan/qr_code.h"
#include "network/lan/lan_transport.h"
#include "public_account_client.h"
#ifdef __APPLE__
#include "runtime/mac_voice_input_panel.h"
namespace crossdesk {
void SetMacVoiceShortcutIndex(int index);
void SetMacVoiceShortcutSpec(const std::string& spec);
void StartMacPowerSleepObserver(std::function<void(bool sleeping)> on_power_change);
bool IsMacSleepingOrClamshellClosed();
}
#endif

#include <SDL3/SDL.h>
#include <display_stream_id.h>
#include <libyuv.h>
#include <openssl/rand.h>
#include <remote_action.h>
#include <wake_on_lan.h>
#include <slint.h>
#include <tinyfiledialogs.h>

#ifndef _WIN32
#include <netdb.h>
#endif

#include "nv12_scaler.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <random>
#include <set>
#include <shared_mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "crossdesk_ui.h"
#include "fa_solid_900.h"
#include "features/about/about_catalog.h"
#include "credential_store.h"
#include "clipsync/tls_transport.h"
#include "stb_image.h"
#include "features/capture/capture_toolkit.h"
#include "features/capture/recording_ready.h"
#include "features/clipboard/clip_card.h"
#include "features/feedback/diagnostic_export.h"
#include "features/file_transfer/transfer_notification_layout.h"
#include "features/file_transfer/transfer_notification_state.h"
#include "features/file_transfer/file_browser_window.h"
#include "features/gallery/gallery_fullscreen_transition.h"
#include "features/gallery/gallery_window_state.h"
#include "features/gallery/gallery_workspace.h"
#include "features/gallery/preview_bandwidth.h"
#include "features/gallery/preview_resolution.h"
#include "features/input/pointer_motion.h"
#include "relative_mouse_motion.h"
#include "features/input/stream_keyboard_focus.h"
#include "filesystem_utf8.h"
#include "localization.h"
#include "platform.h"
#ifndef __OHOS__
#include "platform/instance_activation.h"
#endif
#include "platform/native_cursor.h"
#include "platform/video_renderer.h"
#include "rendering/slint_video_presenter.h"
#include "rendering/video_geometry.h"
#include "rendering/video_frame_diagnostics.h"
#include "runtime/privacy_control_state.h"
#if _WIN32
#include <windows.h>

#include "platform/windows/gui/folder_dialog.h"
#include "platform/windows/gui/slint_backend.h"
#include "platform/windows/gui/session_end_observer.h"
#include "platform/windows/gui/stream_fullscreen.h"
#include "platform/windows/gui/stream_titlebar.h"
#include "platform/windows/gui/tray/win_tray.h"
#include "platform/windows/gui/window_fullscreen_shortcut.h"
#include "platform/windows/gui/window_icons.h"
#include "platform/windows/gui/window_taskbar.h"
#include "platform/windows/host_power.h"
#include "platform/windows/runtime_daemon.h"
#include "platform/windows/service/autostart_control.h"
#include "platform/windows/service/interactive_desktop.h"
#include "platform/windows/service/unattended_config.h"
#elif defined(__APPLE__)
#include "platform/macos/gui/runtime/mac_host_power.h"
#include "platform/macos/gui/tray/mac_tray.h"
#include "platform/macos/gui/video_frame_scheduler.h"
#include "platform/macos/gui/metal_video_renderer.h"
#include "platform/macos/runtime_daemon.h"
#include "platform/window_drag.h"
#elif defined(__OHOS__)
#include "platform/harmony/harmony_autostart.h"
#include "platform/harmony/gui/tray/harmony_tray.h"
#include "platform/harmony/gui/window_state.h"
#include "tools/file_transfer.h"
#elif (defined(__linux__) && !defined(__OHOS__))
#include <GL/gl.h>
#include <X11/Xatom.h>
#include <X11/Xcursor/Xcursor.h>
#include <X11/Xlib.h>
#include <X11/extensions/Xrandr.h>
#include <unistd.h>

#include "platform/linux/gui/cuda_graphics.h"
#include "platform/linux/gui/tray/linux_tray.h"
#include "platform/linux/gui/wayland_activation.h"
#include "platform/linux/headless/headless_console.h"
// Xlib defines Status as a macro, which collides with UpdateChecker::Status.
#undef Status
#endif
#include "rd_log.h"
#include "server_window_state.h"
#include "signal_server_settings.h"
#include <minirtc.h>
#include "ui/announcement_text.h"
#include "ui/model_update.h"
#include "ui/release_notes_text.h"
#include "ui/ui_localization.h"
#include "update_checker.h"
#if CROSSDESK_HAS_UPDATER
#include "updater/update_controller.h"
#endif
#include "window_geometry.h"
#include "window_presentation.h"

namespace crossdesk {
namespace {

using namespace std::chrono_literals;

bool IsPreciseScrollEvent([[maybe_unused]] const slint::Window& window) {
#ifdef __APPLE__
  return window.is_precise_scroll_event();
#else
  return false;
#endif
}

bool SupportsControlHandCursor([[maybe_unused]] const slint::Window& window) {
#if defined(_WIN32)
  return LoadCursorW(nullptr, IDC_HAND) != nullptr;
#elif defined(__linux__) && !defined(__OHOS__)
  // Match winit's pointer aliases, without using any move/grab fallback.
  constexpr const char* names[] = {"pointer", "hand2", "hand1", "hand",
                                  "pointing_hand"};
  if (window.wayland_surface()) {
    const char* theme = std::getenv("XCURSOR_THEME");
    for (const char* name : names) {
      if (auto* images = XcursorLibraryLoadImages(name, theme, 24)) {
        const bool available = images->nimage > 0;
        XcursorImagesDestroy(images);
        if (available) return true;
      }
    }
    return false;
  }
  std::unique_ptr<Display, decltype(&XCloseDisplay)> display{
      XOpenDisplay(nullptr), XCloseDisplay};
  if (!display) return false;
  for (const char* name : names) {
    const Cursor cursor = XcursorLibraryLoadCursor(display.get(), name);
    if (cursor != None) {
      XFreeCursor(display.get(), cursor);
      return true;
    }
  }
  return false;
#else
  // AppKit supplies pointingHandCursor; other adapters resolve pointer.
  return true;
#endif
}

std::optional<std::string> GenerateRandomPassword(std::string_view current) {
  constexpr std::string_view alphabet =
      "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
  constexpr auto unbiased_limit = 256 - 256 % alphabet.size();
  std::string password;
  do {
    password.clear();
    while (password.size() < 6) {
      unsigned char value;
      if (RAND_bytes(&value, sizeof(value)) != 1) {
        return std::nullopt;
      }
      // Reject the incomplete bucket so every character is equally likely.
      if (value < unbiased_limit) {
        password.push_back(alphabet[value % alphabet.size()]);
      }
    }
  } while (password == current ||
           password.find_first_not_of("0123456789") == std::string::npos);
  return password;
}

std::string CreatePasswordChangeRequestId(uint64_t sequence) {
  const auto timestamp = std::chrono::system_clock::now()
                             .time_since_epoch()
                             .count();
  std::random_device random;
  return std::to_string(timestamp) + "-" + std::to_string(random()) + "-" +
         std::to_string(sequence);
}

#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
bool HasNonEmptyEnvironmentVariable(const char* name) {
  const char* value = std::getenv(name);
  return value != nullptr && value[0] != '\0';
}

class ScopedUnsetEnvironmentVariable {
 public:
  explicit ScopedUnsetEnvironmentVariable(const char* name) : name_(name) {
    if (const char* value = std::getenv(name_)) {
      original_value_ = value;
    }
    unsetenv(name_);
  }

  ~ScopedUnsetEnvironmentVariable() {
    if (original_value_) {
      setenv(name_, original_value_->c_str(), 1);
    } else {
      unsetenv(name_);
    }
  }

  ScopedUnsetEnvironmentVariable(const ScopedUnsetEnvironmentVariable&) =
      delete;
  ScopedUnsetEnvironmentVariable& operator=(
      const ScopedUnsetEnvironmentVariable&) = delete;

 private:
  const char* name_;
  std::optional<std::string> original_value_;
};

::Window X11GetActiveWindow(Display* display) {
  if (!display) {
    return 0;
  }

  const ::Window root = DefaultRootWindow(display);
  const Atom active_window_atom =
      XInternAtom(display, "_NET_ACTIVE_WINDOW", True);
  if (active_window_atom != None) {
    Atom actual_type = None;
    int actual_format = 0;
    unsigned long item_count = 0;
    unsigned long bytes_after = 0;
    unsigned char* data = nullptr;
    if (XGetWindowProperty(display, root, active_window_atom, 0, 1, False,
                           XA_WINDOW, &actual_type, &actual_format, &item_count,
                           &bytes_after, &data) == Success &&
        actual_type == XA_WINDOW && actual_format == 32 && item_count == 1 &&
        data) {
      const ::Window active_window = *reinterpret_cast<const ::Window*>(data);
      XFree(data);
      return active_window;
    }
    if (data) {
      XFree(data);
    }
  }

  ::Window focused_window = 0;
  int revert_to = RevertToNone;
  XGetInputFocus(display, &focused_window, &revert_to);
  return focused_window == None || focused_window == PointerRoot
             ? 0
             : focused_window;
}

std::optional<unsigned long> X11GetWindowProcessId(Display* display,
                                                   ::Window x11_window) {
  if (!display || !x11_window) {
    return std::nullopt;
  }

  const Atom process_id_atom = XInternAtom(display, "_NET_WM_PID", True);
  if (process_id_atom == None) {
    return std::nullopt;
  }

  Atom actual_type = None;
  int actual_format = 0;
  unsigned long item_count = 0;
  unsigned long bytes_after = 0;
  unsigned char* data = nullptr;
  const int status = XGetWindowProperty(
      display, x11_window, process_id_atom, 0, 1, False, XA_CARDINAL,
      &actual_type, &actual_format, &item_count, &bytes_after, &data);
  if (status != Success || actual_type != XA_CARDINAL || actual_format != 32 ||
      item_count != 1 || !data) {
    if (data) {
      XFree(data);
    }
    return std::nullopt;
  }

  const auto process_id = *reinterpret_cast<const unsigned long*>(data);
  XFree(data);
  return process_id;
}

bool X11WindowMatches(Display* display, ::Window x11_window,
                      const slint::Window& slint_window) {
  if (!display || !x11_window) {
    return false;
  }

  XWindowAttributes attributes;
  if (!XGetWindowAttributes(display, x11_window, &attributes)) {
    return false;
  }

  int root_x = 0;
  int root_y = 0;
  ::Window child = 0;
  if (!XTranslateCoordinates(display, x11_window, DefaultRootWindow(display), 0,
                             0, &root_x, &root_y, &child)) {
    return false;
  }

  const auto position = slint_window.position();
  const auto size = slint_window.size();
  constexpr int kGeometryTolerance = 4;
  return std::abs(root_x - position.x) <= kGeometryTolerance &&
         std::abs(root_y - position.y) <= kGeometryTolerance &&
         std::abs(attributes.width - static_cast<int>(size.width)) <=
             kGeometryTolerance &&
         std::abs(attributes.height - static_cast<int>(size.height)) <=
             kGeometryTolerance;
}

::Window ActiveX11StreamWindow(Display* display, const slint::Window& window) {
  const auto active = X11GetActiveWindow(display);
  if (!X11WindowMatches(display, active, window) ||
      X11GetWindowProcessId(display, active) != static_cast<unsigned long>(getpid()))
    return 0;
  return active;
}

bool X11PointOnDisplay(Display* display, ::Window root, int x, int y) {
  XWindowAttributes bounds{};
  if (!XGetWindowAttributes(display, root, &bounds) ||
      x < 0 || y < 0 || x >= bounds.width || y >= bounds.height) return false;

  // The X screen can include gaps between outputs that have no physical display.
  std::unique_ptr<XRRScreenResources, decltype(&XRRFreeScreenResources)> resources(
      XRRGetScreenResourcesCurrent(display, root), XRRFreeScreenResources);
  if (!resources) return true;
  bool has_active_output = false;
  for (int i = 0; i < resources->ncrtc; ++i) {
    std::unique_ptr<XRRCrtcInfo, decltype(&XRRFreeCrtcInfo)> info(
        XRRGetCrtcInfo(display, resources.get(), resources->crtcs[i]), XRRFreeCrtcInfo);
    if (!info || !info->mode || !info->width || !info->height) continue;
    has_active_output = true;
    if (x >= info->x && y >= info->y &&
        x - info->x < static_cast<int>(info->width) &&
        y - info->y < static_cast<int>(info->height)) return true;
  }
  return !has_active_output;
}

std::string X11WindowTitle(Display* display, ::Window window) {
  if (!display || !window) return {};
  unsigned char* name = nullptr;
  unsigned long length = 0, remaining = 0;
  Atom type = None;
  int format = 0;
  XGetWindowProperty(display, window, XInternAtom(display, "_NET_WM_NAME", False),
                     0, 1024, False, XInternAtom(display, "UTF8_STRING", False),
                     &type, &format, &length, &remaining, &name);
  const std::string title = name && format == 8
      ? std::string(reinterpret_cast<char*>(name), length) : std::string{};
  if (name) XFree(name);
  return title;
}

bool X11ActivateWindow(Display* display, std::string_view title) {
  if (!display) return false;
  Atom type = None;
  int format = 0;
  unsigned long count = 0, remaining = 0;
  unsigned char* data = nullptr;
  const auto root = DefaultRootWindow(display);
  if (XGetWindowProperty(display, root, XInternAtom(display, "_NET_CLIENT_LIST", False),
                         0, 4096, False, XA_WINDOW, &type, &format, &count,
                         &remaining, &data) != Success || !data) {
    if (data) XFree(data);
    return false;
  }
  bool activated = false;
  if (type == XA_WINDOW && format == 32) {
    const auto* windows = reinterpret_cast<const ::Window*>(data);
    for (unsigned long i = 0; i < count; ++i) {
      if (X11GetWindowProcessId(display, windows[i]) !=
          static_cast<unsigned long>(getpid())) continue;
      if (X11WindowTitle(display, windows[i]) != title) continue;
      XEvent event{};
      event.xclient.type = ClientMessage;
      event.xclient.window = windows[i];
      event.xclient.message_type = XInternAtom(display, "_NET_ACTIVE_WINDOW", False);
      event.xclient.format = 32;
      event.xclient.data.l[0] = 1;
      event.xclient.data.l[1] = CurrentTime;
      activated = XSendEvent(display, root, False,
                             SubstructureRedirectMask | SubstructureNotifyMask,
                             &event) != 0;
      XFlush(display);
      break;
    }
  }
  XFree(data);
  return activated;
}

#endif

#if _WIN32
HICON LoadSlintTrayIcon() {
  HMODULE module = GetModuleHandleW(nullptr);
  HICON icon = reinterpret_cast<HICON>(
      LoadImageW(module, L"IDI_ICON1", IMAGE_ICON, 0, 0, LR_DEFAULTSIZE));
  return icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
}
#endif

slint::SharedString UiText(std::string_view value) {
  return slint::SharedString(value);
}

slint::SharedString LocalDateTime(int64_t seconds) {
  const auto timestamp = static_cast<std::time_t>(seconds);
  std::tm local{};
#ifdef _WIN32
  if (localtime_s(&local, &timestamp) != 0) return {};
#else
  if (!localtime_r(&timestamp, &local)) return {};
#endif
  char date[32]{};
  std::strftime(date, sizeof(date), "%Y-%m-%d %H:%M", &local);
  return UiText(date);
}

std::vector<std::string> ReservedGroupNames(int language) {
  return {localization::Literal("全部设备", language),
          localization::Literal("未分组", language)};
}

const char* GroupNameErrorMessage(gallery::Workspace::GroupNameError error) {
  using Error = gallery::Workspace::GroupNameError;
  switch (error) {
    case Error::kOk: return nullptr;
    case Error::kEmpty: return "请输入分组名称";
    case Error::kTooLong: return "分组名称过长";
    case Error::kReserved: return "不能使用系统保留分组名称";
    case Error::kDuplicate: return "分组名称已存在";
    case Error::kNotFound: return "此分组已更名或删除，请重新选择。";
  }
  return "保存失败，请重试";
}

slint::SharedString TrustFingerprint(std::string fingerprint) {
  for (size_t i = 8; i < fingerprint.size(); i += 9) fingerprint.insert(i, " ");
  return UiText(fingerprint);
}

ui::TrustedDeviceEntry TrustRow(const TrustedDevices::Device& device,
                               const std::string& remote = {}) {
  auto id = device.device_id;
  if (id.rfind("C-", 0) == 0) id.erase(0, 2);
  return {UiText(remote), UiText(device.public_key),
      UiText(device.name.empty() ? id : device.name), UiText(id), {}};
}

void RegisterFontAwesome(slint::Window& window) {
  if (const auto error = window.window_handle().register_font_from_data(
          fa_solid_900_ttf, fa_solid_900_ttf_len)) {
    LOG_ERROR("Failed to register Font Awesome for Slint window: {}",
              error->data());
  }
}

std::string FormatPeerId(const char* id) {
  if (!id) {
    return {};
  }
  std::string compact(id);
  if (compact.size() != 9) {
    return compact;
  }
  compact.insert(3, " ");
  compact.insert(7, " ");
  return compact;
}

std::string FormatRemotePeerIdInput(std::string_view input) {
  // A pasted share message ("YunDesk 一次性跨服码：YD-XXXX-XXXX ...") keeps only the code.
  if (input.size() > 12) {
    auto is_code_char = [](unsigned char c) { return std::isalnum(c) != 0; };
    for (size_t i = 0; i + 12 <= input.size(); ++i) {
      if ((input[i] != 'Y' && input[i] != 'y') || (input[i + 1] != 'D' && input[i + 1] != 'd') ||
          input[i + 2] != '-' || input[i + 7] != '-') {
        continue;
      }
      bool ok = true;
      for (size_t k : {3, 4, 5, 6, 8, 9, 10, 11}) ok = ok && is_code_char(input[i + k]);
      if (ok) {
        std::string code(input.substr(i, 12));
        for (auto& c : code) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        return code;
      }
    }
  }
  // Preserve cross-server pass codes ("YD-XXXX-XXXX") or share codes ("727741598@host:9099" / "yundesk://...")
  if (input.find('@') != std::string_view::npos ||
      input.find(':') != std::string_view::npos ||
      input.find('/') != std::string_view::npos ||
      input.find('?') != std::string_view::npos ||
      input.find('-') != std::string_view::npos ||
      std::any_of(input.begin(), input.end(),
                  [](unsigned char c) { return std::isalpha(c) != 0; })) {
    return std::string(input);
  }
  std::string digits = gallery::Workspace::NormalizeId(std::string(input));
  digits.erase(std::remove_if(digits.begin(), digits.end(),
                              [](unsigned char c) {
                                return c < '0' || c > '9';
                              }),
               digits.end());
  if (digits.size() > 9) {
    digits.resize(9);
  }
  if (digits.size() > 3) {
    digits.insert(3, " ");
  }
  if (digits.size() > 7) {
    digits.insert(7, " ");
  }
  return digits;
}

void SaveLastSelfHostedEndpoint(const std::filesystem::path& cache_dir,
                                const std::string& host, int port);

std::pair<std::string, int> LoadLastSelfHostedEndpoint(const std::filesystem::path& cache_dir) {
  try {
    std::ifstream in(cache_dir / "last_self_hosted.json");
    if (!in) return {"", 9099};
    nlohmann::json j;
    in >> j;
    const std::string shield = j.value("shield", "");
    if (!shield.empty()) {
      if (const auto dec = endpoint_shield::DecryptEndpoint(shield)) {
        return *dec;
      }
    }
    std::string h = j.value("host", "");
    int p = j.value("port", 9099);
    if (p <= 0 || p > 65535) p = 9099;
    if (!h.empty() && h != kOfficialPublicSignalHost) {
      in.close();
      SaveLastSelfHostedEndpoint(cache_dir, h, p);
    }
    return {h, p};
  } catch (...) {
    return {"", 9099};
  }
}

void SaveLastSelfHostedEndpoint(const std::filesystem::path& cache_dir,
                                const std::string& host, int port) {
  if (host.empty() || host == kOfficialPublicSignalHost) return;
  if (port <= 0 || port > 65535) port = 9099;
  try {
    const std::string token = endpoint_shield::EncryptEndpoint(host, port, false);
    if (token.empty()) return;
    std::ofstream out(cache_dir / "last_self_hosted.json", std::ios::trunc);
    if (out) {
      out << nlohmann::json{{"shield", token}}.dump();
    }
  } catch (...) {
  }
}

// Clipboard payload for a one-time pass: the code, how to use it, and where to
// download YunDesk, so the recipient can act on a single pasted message.
std::string ShareCodeClipboardText(const std::string& code, int language) {
  return localization::Format("YunDesk 一次性跨服码：{0}", language, {code}) + "\n" +
         localization::Literal("用法：打开 YunDesk，在「远程控制」输入框粘贴此码并点击「连接」（10 分钟内有效，仅可使用一次）", language) + "\n" +
         localization::Format("还没有安装 YunDesk？下载地址：{0}", language,
                              {"https://github.com/AiyaFun/yundesk/releases/latest"});
}

std::string CompactPeerId(std::string id) {
  return gallery::Workspace::NormalizeId(id);
}

std::string Trim(std::string value) {
  const auto first =
      std::find_if_not(value.begin(), value.end(),
                       [](unsigned char ch) { return std::isspace(ch) != 0; });
  const auto last =
      std::find_if_not(value.rbegin(), value.rend(), [](unsigned char ch) {
        return std::isspace(ch) != 0;
      }).base();
  if (first >= last) {
    return {};
  }
  return std::string(first, last);
}

std::optional<int> ParsePort(const slint::SharedString& text) {
  const std::string value(text);
  int port = 0;
  const auto [end, error] =
      std::from_chars(value.data(), value.data() + value.size(), port);
  if (error != std::errc{} || end != value.data() + value.size() || port <= 0 ||
      port > 65535) {
    return std::nullopt;
  }
  return port;
}

std::string ConnectionStatusText(MiniRtcConnectionStatus status, int language) {
  switch (status) {
    case MiniRtcConnectionStatus::MiniRtcConnectionConnected:
      return localization::p2p_connected[language];
    case MiniRtcConnectionStatus::MiniRtcConnectionConnecting:
      return localization::p2p_connecting[language];
    case MiniRtcConnectionStatus::MiniRtcConnectionGathering:
      return localization::p2p_gathering[language];
    case MiniRtcConnectionStatus::MiniRtcConnectionDisconnected:
      return localization::p2p_disconnected[language];
    case MiniRtcConnectionStatus::MiniRtcConnectionNoSuchTransmissionId:
      return localization::no_such_id[language];
    case MiniRtcConnectionStatus::MiniRtcConnectionIncorrectPassword:
      return localization::reinput_password[language];
    case MiniRtcConnectionStatus::MiniRtcConnectionClosed:
      return localization::p2p_closed[language];
    case MiniRtcConnectionStatus::MiniRtcConnectionRemoteUnavailable:
      return localization::device_offline[language];
    case MiniRtcConnectionStatus::MiniRtcConnectionFailed:
    default:
      return localization::p2p_failed[language];
  }
}

std::string FormatResolution(int width, int height) {
  return std::to_string(width) + " × " + std::to_string(height);
}

std::string FormatBitrate(uint32_t bits_per_second) {
  char text[48];
  if (bits_per_second < 1000) {
    std::snprintf(text, sizeof(text), "%u bps", bits_per_second);
  } else if (bits_per_second < 1000000) {
    std::snprintf(text, sizeof(text), "%u kbps", bits_per_second / 1000);
  } else {
    std::snprintf(text, sizeof(text), "%.1f Mbps", bits_per_second / 1000000.0);
  }
  return text;
}

std::string FormatTransferRate(uint32_t bits_per_second) {
  return bits_per_second == 0 ? std::string{} : FormatBitrate(bits_per_second);
}

std::string FormatLossRate(float loss_rate) {
  if (loss_rate < 0.01f) {
    return "0%";
  }
  char text[24];
  std::snprintf(text, sizeof(text), "%.0f%%", loss_rate * 100.0f);
  return text;
}

std::string FormatFileSize(uint64_t bytes) {
  char text[48];
  if (bytes < 1024) {
    std::snprintf(text, sizeof(text), "%llu B",
                  static_cast<unsigned long long>(bytes));
  } else if (bytes < 1024 * 1024) {
    std::snprintf(text, sizeof(text), "%.2f KB", bytes / 1024.0);
  } else if (bytes < 1024ULL * 1024ULL * 1024ULL) {
    std::snprintf(text, sizeof(text), "%.2f MB", bytes / (1024.0 * 1024.0));
  } else {
    std::snprintf(text, sizeof(text), "%.2f GB",
                  bytes / (1024.0 * 1024.0 * 1024.0));
  }
  return text;
}

uint32_t DecodeFirstUtf8CodePoint(const std::string& text) {
  if (text.empty()) {
    return 0;
  }
  const auto* bytes = reinterpret_cast<const unsigned char*>(text.data());
  if (bytes[0] < 0x80) {
    return bytes[0];
  }
  if ((bytes[0] & 0xE0) == 0xC0 && text.size() >= 2) {
    return ((bytes[0] & 0x1F) << 6) | (bytes[1] & 0x3F);
  }
  if ((bytes[0] & 0xF0) == 0xE0 && text.size() >= 3) {
    return ((bytes[0] & 0x0F) << 12) | ((bytes[1] & 0x3F) << 6) |
           (bytes[2] & 0x3F);
  }
  if ((bytes[0] & 0xF8) == 0xF0 && text.size() >= 4) {
    return ((bytes[0] & 0x07) << 18) | ((bytes[1] & 0x3F) << 12) |
           ((bytes[2] & 0x3F) << 6) | (bytes[3] & 0x3F);
  }
  return 0;
}

int SlintKeyToWindowsVk(const std::string& text) {
  const uint32_t key = DecodeFirstUtf8CodePoint(text);
  if (key >= 'a' && key <= 'z') {
    return static_cast<int>(key - 'a' + 'A');
  }
  if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) {
    return static_cast<int>(key);
  }
  if (key >= 0xF704 && key <= 0xF71B) {
    return 0x70 + static_cast<int>(key - 0xF704);
  }

  switch (key) {
    case 0x08:
      return 0x08;
    case 0x09:
    case 0x19:
      return 0x09;
    case 0x0A:
      return 0x0D;
    case 0x1B:
      return 0x1B;
    case 0x7F:
      return 0x2E;
    case 0x10:
      return 0xA0;
    case 0x15:
      return 0xA1;
#ifdef __APPLE__
    // Slint reports Command as Control and Control as Meta on macOS.
    // Match native capture before the per-session Ctrl/Command swap.
    case 0x11:
      return 0x5B;
    case 0x16:
      return 0x5C;
    case 0x17:
      return 0xA2;
    case 0x18:
      return 0xA3;
#else
    case 0x11:
      return 0xA2;
    case 0x16:
      return 0xA3;
    case 0x17:
      return 0x5B;
    case 0x18:
      return 0x5C;
#endif
    case 0x12:
      return 0xA4;
#if defined(__linux__) && !defined(__OHOS__)
    case 0xF749:  // Right Alt in the Linux Slint runtime.
#endif
    case 0x13:
      return 0xA5;
    case 0x14:
      return 0x14;
    case 0x20:
      return 0x20;
    case 0xF700:
      return 0x26;
    case 0xF701:
      return 0x28;
    case 0xF702:
      return 0x25;
    case 0xF703:
      return 0x27;
    case 0xF727:
      return 0x2D;
    case 0xF729:
      return 0x24;
    case 0xF72B:
      return 0x23;
    case 0xF72C:
      return 0x21;
    case 0xF72D:
      return 0x22;
    case 0xF72F:
      return 0x91;
    case 0xF730:
      return 0x13;
    case 0xF731:
      return 0x2C;
    case 0xF734:
      return 0xB2;
    case 0xF735:
      return 0x5D;
    case 0xF748:
      return 0xA6;
    case ';':
    case ':':
      return 0xBA;
    case '\'':
    case '"':
      return 0xDE;
    case '`':
    case '~':
      return 0xC0;
    case ',':
    case '<':
      return 0xBC;
    case '.':
    case '>':
      return 0xBE;
    case '/':
    case '?':
      return 0xBF;
    case '\\':
    case '|':
      return 0xDC;
    case '[':
    case '{':
      return 0xDB;
    case ']':
    case '}':
      return 0xDD;
    case '-':
    case '_':
      return 0xBD;
    case '=':
    case '+':
      return 0xBB;
    case '!':
      return '1';
    case '@':
      return '2';
    case '#':
      return '3';
    case '$':
      return '4';
    case '%':
      return '5';
    case '^':
      return '6';
    case '&':
      return '7';
    case '*':
      return '8';
    case '(':
      return '9';
    case ')':
      return '0';
    default:
      return -1;
  }
}

struct WindowDragState {
  bool active = false;
  bool use_global_pointer = false;
  float pointer_start_x = 0;
  float pointer_start_y = 0;
  float last_local_x = 0;
  float last_local_y = 0;
  float global_to_physical_scale = 1;
  slint::PhysicalPosition window_start;
  slint::PhysicalPosition last_target;
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
  std::unique_ptr<Display, decltype(&XCloseDisplay)> x11_display{nullptr,
                                                              XCloseDisplay};
  slint::Timer pointer_timer;
#endif

  bool ReadGlobalPointer(float* x, float* y) {
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
    const char* driver = SDL_GetCurrentVideoDriver();
    if (driver && std::strcmp(driver, "x11") == 0) {
      // Slint can dispatch motion before SDL pumps its XInput2 events, and
      // pointer warps do not emit raw motion at all. Query X11 directly so
      // dragging never depends on SDL's cached global pointer position.
      if (!x11_display) {
        x11_display.reset(XOpenDisplay(nullptr));
      }
      if (!x11_display) {
        return false;
      }
      ::Window root, child;
      int root_x, root_y, local_x, local_y;
      unsigned int buttons;
      if (!XQueryPointer(x11_display.get(), DefaultRootWindow(x11_display.get()),
                         &root, &child, &root_x, &root_y, &local_x, &local_y,
                         &buttons)) {
        return false;
      }
      *x = static_cast<float>(root_x);
      *y = static_cast<float>(root_y);
      return true;
    }
#endif
    SDL_GetGlobalMouseState(x, y);
    return true;
  }
};

bool CanUseGlobalPointerPosition() {
  const char* driver = SDL_GetCurrentVideoDriver();
  if (driver == nullptr) {
    return false;
  }
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
  // Wayland deliberately does not expose global pointer coordinates or allow
  // clients to position top-level windows.
  return std::strcmp(driver, "wayland") != 0;
#else
  return true;
#endif
}

#ifndef __OHOS__
std::optional<VideoPoint> FileDropPosition(const slint::Window& window) {
  float x = 0, y = 0;
#if defined(_WIN32)
  POINT point{};
  if (!GetCursorPos(&point) || !ScreenToClient(window.win32_hwnd(), &point)) return {};
  x = point.x / window.scale_factor();
  y = point.y / window.scale_factor();
#elif defined(__APPLE__)
  if (!MacFileDropPosition(window.appkit_view(), x, y)) return {};
#elif defined(__linux__)
  if (window.wayland_surface()) return {};
  std::unique_ptr<Display, decltype(&XCloseDisplay)> display(XOpenDisplay(nullptr), XCloseDisplay);
  if (!display) return {};
  ::Window current = DefaultRootWindow(display.get()), root, child;
  int rx, ry, cx, cy;
  unsigned int buttons;
  for (;;) {
    if (!XQueryPointer(display.get(), current, &root, &child, &rx, &ry, &cx, &cy, &buttons))
      return {};
    if (X11GetWindowProcessId(display.get(), current) == static_cast<unsigned long>(getpid())) break;
    if (!child) return {};
    current = child;
  }
  x = cx / window.scale_factor();
  y = cy / window.scale_factor();
#else
  return {};
#endif
  return VideoPoint{x, y};
}
#endif

#if defined(_WIN32) || defined(__APPLE__)
auto StreamKeyboardTarget(const slint::Window& window) {
#if defined(_WIN32)
  return [hwnd = window.win32_hwnd()] {
    POINT point{};
    return hwnd && GetForegroundWindow() == hwnd && GetCursorPos(&point) &&
           GetAncestor(WindowFromPoint(point), GA_ROOT) == hwnd;
  };
#else
  return [view = window.appkit_view()] { return IsMacStreamKeyboardTarget(view); };
#endif
}
#endif

std::optional<VideoPoint> StreamPointerPosition(const slint::Window& window) {
#if defined(_WIN32)
  const HWND hwnd = window.win32_hwnd();
  POINT point{};
  if (!hwnd || GetForegroundWindow() != hwnd || !GetCursorPos(&point) ||
      !ScreenToClient(hwnd, &point)) return {};
  const float scale = window.scale_factor();
  return VideoPoint{point.x / scale, point.y / scale};
#elif defined(__APPLE__)
  VideoPoint point{};
  if (GetMacStreamPointerPosition(window.appkit_view(), point.x, point.y)) return point;
  return {};
#elif defined(__linux__) && !defined(__OHOS__)
  if (window.wayland_surface()) return {};
  std::unique_ptr<Display, decltype(&XCloseDisplay)> display(XOpenDisplay(nullptr), XCloseDisplay);
  const auto active = ActiveX11StreamWindow(display.get(), window);
  ::Window root, child;
  int root_x, root_y, client_x, client_y;
  unsigned int buttons;
  if (!active || !XQueryPointer(display.get(), active, &root, &child, &root_x, &root_y,
                               &client_x, &client_y, &buttons)) return {};
  const float scale = window.scale_factor();
  return VideoPoint{client_x / scale, client_y / scale};
#else
  return {};
#endif
}

// Place the native cursor in the stream's client area so Slint hit-tests its
// controls at the same position as the scaled video cursor. A video edge exit
// can also land outside the window if the destination is on a display.
bool PlaceStreamControlPointer(const slint::Window& window, float x, float y,
                               bool edge_exit = false) {
#if defined(_WIN32)
  const HWND hwnd = window.win32_hwnd();
  if (!hwnd || GetForegroundWindow() != hwnd) return false;
  RECT client{};
  POINT current{};
  if (!GetClientRect(hwnd, &client) || IsRectEmpty(&client) || !GetCursorPos(&current) ||
      GetAncestor(WindowFromPoint(current), GA_ROOT) != hwnd ||
      !ScreenToClient(hwnd, &current) || !PtInRect(&client, current)) return false;
  const float scale = window.scale_factor();
  POINT target{std::lround(x * scale), std::lround(y * scale)};
  if (!edge_exit) {
    target.x = std::clamp(target.x, client.left, client.right - 1);
    target.y = std::clamp(target.y, client.top, client.bottom - 1);
  }
  if (!ClientToScreen(hwnd, &target)) return false;
  const bool valid_target = edge_exit ? MonitorFromPoint(target, MONITOR_DEFAULTTONULL) != nullptr
                                     : GetAncestor(WindowFromPoint(target), GA_ROOT) == hwnd;
  return valid_target && SetCursorPos(target.x, target.y) && GetCursorPos(&current) &&
         current.x == target.x && current.y == target.y;
#elif defined(__APPLE__)
  return edge_exit ? PlaceMacStreamEdgePointer(window.appkit_view(), x, y)
                   : PlaceMacStreamControlPointer(window.appkit_view(), x, y);
#elif defined(__linux__) && !defined(__OHOS__)
  if (window.wayland_surface()) return false;
  std::unique_ptr<Display, decltype(&XCloseDisplay)> display(XOpenDisplay(nullptr), XCloseDisplay);
  const auto active = ActiveX11StreamWindow(display.get(), window);
  if (!active) return false;
  const auto size = window.size();
  if (!size.width || !size.height) return false;
  const float scale = window.scale_factor();
  int px = std::lround(x * scale);
  int py = std::lround(y * scale);
  if (edge_exit) {
    const auto screen_root = DefaultRootWindow(display.get());
    int screen_x, screen_y;
    ::Window child;
    if (!XTranslateCoordinates(display.get(), active, screen_root, px, py,
                               &screen_x, &screen_y, &child) ||
        !X11PointOnDisplay(display.get(), screen_root, screen_x, screen_y)) return false;
    XWarpPointer(display.get(), active, screen_root, 0, 0, 0, 0, screen_x, screen_y);
  } else {
    px = std::clamp(px, 0, static_cast<int>(size.width) - 1);
    py = std::clamp(py, 0, static_cast<int>(size.height) - 1);
    XWarpPointer(display.get(), active, active, 0, 0, 0, 0, px, py);
  }
  ::Window root, child;
  int root_x, root_y, client_x, client_y;
  unsigned int buttons;
  return XQueryPointer(display.get(), active, &root, &child, &root_x, &root_y,
                       &client_x, &client_y, &buttons) && client_x == px && client_y == py;
#else
  return false;
#endif
}

constexpr int kWaylandTitlebarLogicalHeight = 32;

SDL_DisplayID DisplayForSlintWindow(const slint::Window& window) {
  const auto position = window.position();
  const auto size = window.size();
#if defined(__APPLE__)
  const float scale = std::max(window.scale_factor(), 0.01f);
  const SDL_Point center{
      static_cast<int>(
          std::lround(position.x / scale + size.width / (2.0f * scale))),
      static_cast<int>(
          std::lround(position.y / scale + size.height / (2.0f * scale)))};
#else
  const SDL_Point center{
      position.x + static_cast<int>(size.width / 2),
      position.y + static_cast<int>(size.height / 2)};
#endif
  const SDL_DisplayID display = SDL_GetDisplayForPoint(&center);
  return display != 0 ? display : SDL_GetPrimaryDisplay();
}

#if !defined(__APPLE__)
window_geometry::PhysicalSize PhysicalWindowSize(const slint::Window& window,
                                                 float logical_width,
                                                 float logical_height) {
  const auto size = window.size();
  if (size.width > 0 && size.height > 0) {
    return {static_cast<int>(size.width), static_cast<int>(size.height)};
  }

  const float scale = std::max(window.scale_factor(), 0.01f);
  return {std::max(1, static_cast<int>(std::lround(logical_width * scale))),
          std::max(1, static_cast<int>(std::lround(logical_height * scale)))};
}

window_geometry::PhysicalRect PhysicalDisplayBounds(const SDL_Rect& bounds) {
  return {bounds.x, bounds.y, bounds.w, bounds.h};
}
#endif

bool PositionWindowAtCenter(slint::Window& window, const slint::Window& anchor,
                            float logical_width, float logical_height) {
  if (!CanUseGlobalPointerPosition()) {
    return false;
  }

  const SDL_DisplayID display = DisplayForSlintWindow(anchor);
  SDL_Rect usable_bounds{};
  if (display == 0 || !SDL_GetDisplayUsableBounds(display, &usable_bounds)) {
    LOG_WARN("Unable to obtain usable display bounds for stream window: {}",
             SDL_GetError());
    return false;
  }

#if defined(__APPLE__)
  const float target_x =
      static_cast<float>(usable_bounds.x) +
      std::max(0.0f, (usable_bounds.w - logical_width) / 2.0f);
  const float target_y =
      static_cast<float>(usable_bounds.y) +
      std::max(0.0f, (usable_bounds.h - logical_height) / 2.0f);
  window.set_position(
      slint::LogicalPosition(slint::Point<float>{target_x, target_y}));
#else
  const auto target = window_geometry::CenteredPosition(
      PhysicalDisplayBounds(usable_bounds),
      PhysicalWindowSize(window, logical_width, logical_height));
  window.set_position(slint::PhysicalPosition(
      slint::Point<int32_t>{target.x, target.y}));
#endif
  return true;
}

template <typename WindowHandle>
void DragWindow(WindowHandle& component, int phase, float mouse_x,
                float mouse_y, WindowDragState& state) {
  if (phase == 1) {
#if defined(__APPLE__)
    // Let AppKit run the native move loop. This preserves macOS window
    // snapping, Spaces, multi-display, and high-DPI behavior without manually
    // updating the window position for every pointer event.
    if (!StartNativeWindowDrag()) {
      LOG_WARN("Unable to start native macOS window drag");
    }
    state.active = false;
    return;
#endif
    auto& window = component->window();
    state.active = true;
    state.last_local_x = mouse_x;
    state.last_local_y = mouse_y;
    state.window_start = window.position();
    state.last_target = state.window_start;
    state.use_global_pointer =
        CanUseGlobalPointerPosition() &&
        state.ReadGlobalPointer(&state.pointer_start_x, &state.pointer_start_y);
    if (state.use_global_pointer) {
#if defined(__APPLE__)
      // Cocoa reports global pointer positions in logical screen points,
      // while Slint/winit accepts physical window positions.
      state.global_to_physical_scale = window.scale_factor();
#else
      state.global_to_physical_scale = 1.0f;
#endif
    }
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
    if (state.use_global_pointer && state.x11_display) {
      // Moving the window can leave consecutive pointer events at identical
      // local coordinates, so Slint need not emit another TouchArea::moved.
      // Follow the global pointer throughout the drag, including those moves.
      state.pointer_timer.start(
          slint::TimerMode::Repeated, std::chrono::milliseconds(16),
          [weak = slint::ComponentWeakHandle(component), &state] {
            if (auto window = weak.lock()) {
              DragWindow(*window, 2, 0, 0, state);
            } else {
              state.active = false;
              state.pointer_timer.stop();
            }
          });
    }
#endif
    return;
  }
  if (phase == 0) {
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
    state.pointer_timer.stop();
    if (state.use_global_pointer && state.x11_display) {
      DragWindow(component, 2, mouse_x, mouse_y, state);
    }
#endif
    state.active = false;
    return;
  }
  if (!state.active || phase != 2) {
    return;
  }

  auto& window = component->window();
  if (state.use_global_pointer) {
    float pointer_x = 0;
    float pointer_y = 0;
    if (!state.ReadGlobalPointer(&pointer_x, &pointer_y)) {
      return;
    }
    const int delta_x = static_cast<int>(std::lround(
        (pointer_x - state.pointer_start_x) * state.global_to_physical_scale));
    const int delta_y = static_cast<int>(std::lround(
        (pointer_y - state.pointer_start_y) * state.global_to_physical_scale));
    const slint::PhysicalPosition target(slint::Point<int32_t>{
        state.window_start.x + delta_x, state.window_start.y + delta_y});
    if (target.x != state.last_target.x || target.y != state.last_target.y) {
      window.set_position(target);
      state.last_target = target;
    }
    return;
  }

  // Retain the previous behavior for backends without global pointer access.
  const float scale = window.scale_factor();
  const auto position = window.position();
  const int delta_x =
      static_cast<int>(std::lround((mouse_x - state.last_local_x) * scale));
  const int delta_y =
      static_cast<int>(std::lround((mouse_y - state.last_local_y) * scale));
  if (delta_x != 0 || delta_y != 0) {
    window.set_position(slint::PhysicalPosition(
        slint::Point<int32_t>{position.x + delta_x, position.y + delta_y}));
  }
  state.last_local_x = mouse_x;
  state.last_local_y = mouse_y;
}

}  // namespace

struct GuiApplication::StreamView {
  explicit StreamView(std::shared_ptr<RemoteSession> props)
      : session(std::move(props)), renderer(CreateVideoRenderer()),
        presenter(renderer, session->remote_id_) {}

  std::shared_ptr<RemoteSession> session;
  std::shared_ptr<VideoRenderer> renderer;
  SlintVideoPresenter presenter;
  std::shared_ptr<slint::VectorModel<slint::SharedString>> display_model =
      std::make_shared<slint::VectorModel<slint::SharedString>>();
  std::shared_ptr<slint::VectorModel<slint::SharedString>> display_tab_model =
      std::make_shared<slint::VectorModel<slint::SharedString>>();
  std::shared_ptr<slint::VectorModel<ui::QuickSwitchDevice>> quick_switch_model =
      std::make_shared<slint::VectorModel<ui::QuickSwitchDevice>>();
  std::shared_ptr<slint::VectorModel<slint::SharedString>> resolution_model =
      std::make_shared<slint::VectorModel<slint::SharedString>>();
  DisplayResolutionInfo resolution_choices;
  // Side-by-side pane: a second remote display shown in the right half of
  // the same stream window (no separate window). -1 when not split.
  int split_display = -1;
  std::shared_ptr<gui_detail::DisplayWindowFrame> split_frame;
  bool split_has_frame = false;
  std::chrono::steady_clock::time_point split_move_sent{};
  std::vector<int> subscribed_displays;
  std::chrono::steady_clock::time_point retry_display_subscription{};

  struct CursorTexture {
    std::weak_ptr<const CapturedCursorImage> pixels;
    slint::Image image;
  };
  CursorImageCache<CursorTexture> cursor_textures;
  std::weak_ptr<const CapturedCursorImage> stream_cursor_pixels;
  std::shared_ptr<const CapturedCursorImage> native_cursor_bitmap;
  uint64_t native_cursor_image_id = 0;
  void* native_cursor_window = nullptr;
  std::optional<int> confirmed_frame_rate;
  std::shared_ptr<slint::VectorModel<ui::NetworkStatsRow>> stats_model =
      std::make_shared<slint::VectorModel<ui::NetworkStatsRow>>();
  WindowDragState drag;
  RelativeMouseMotion game_motion;
  enum class SensitivityCapture { Ready, Active, Unavailable, Handoff, HandoffInside, WarpedEdge };
  SensitivityCapture sensitivity_capture = SensitivityCapture::Ready;
  std::optional<VideoEdge> sensitivity_exit_edge;
  PointerMotion sensitivity_motion;
  std::string endpoint;
  unsigned endpoint_window_number = 1;
  ConfigCenter::StreamWindowSize normal_size{1280, 720};
  int position_attempts = 2;
  bool auto_reconnect_triggered = false;
#if defined(_WIN32)
  WindowsStreamFullscreen windows_fullscreen;
#endif
#if defined(__APPLE__)
  int chrome_attempts = 30;
  int mac_activation_attempts = 0;
  std::vector<slint::SharedString> titlebar_labels;
  std::vector<slint::SharedString> titlebar_full_names;
  slint::SharedString titlebar_open_label;
  slint::SharedString titlebar_open_help;
  bool titlebar_can_open = false;
  int titlebar_selection = -1;
#endif
  std::future<std::shared_ptr<unlock::SavedPassword>> unlock_lookup;
  std::string lookup_nonce;
  std::future<bool> unlock_saved;
  std::chrono::steady_clock::time_point relay_since{};
  std::chrono::steady_clock::time_point next_lan_probe_at{};
  std::future<bool> lan_probe_future;
  std::string lan_probe_address;
  uint16_t lan_probe_port = 0;
  std::string lan_probe_fingerprint;
  std::string lan_probe_record_id;
  bool was_visible = false;
  int video_rotation_degrees = 0;
  slint::ComponentHandle<ui::StreamWindow> window = ui::StreamWindow::create();

  bool Visible() const {
    return window->window().is_visible() && !window->window().is_minimized();
  }

  bool Fullscreen() const {
#if defined(__APPLE__)
    return IsStreamWindowFullscreen(window->window().appkit_view());
#else
    return window->window().is_fullscreen();
#endif
  }

  static std::pair<bool, bool> ApplyMacWindowState(const ui::StreamWindow& stream) {
    const auto& native = stream.window();
#if defined(__APPLE__)
    const bool fullscreen = IsStreamWindowFullscreen(native.appkit_view());
    const bool maximized = !fullscreen && native.is_maximized();
    stream.set_immersive_fullscreen(fullscreen && IsMacStreamImmersiveFullscreen(native.appkit_view()));
#else
    const bool fullscreen = native.is_fullscreen();
    const bool maximized = native.is_maximized();
#endif
    stream.set_fullscreen_enabled(fullscreen);
    stream.set_window_maximized(maximized);
    return {fullscreen, maximized};
  }

  void ObserveWindowState() {
    const auto& native = window->window();
#if defined(__APPLE__)
    if (IsStreamWindowFullscreenTransitioning(native.appkit_view())) return;
    const auto [fullscreen, maximized] = ApplyMacWindowState(*window);
#else
    const bool fullscreen = Fullscreen();
    const bool maximized = native.is_maximized();
#endif
#if defined(_WIN32)
    if (window->get_windows_titlebar() && native.win32_hwnd() &&
        !ConfigureWindowsStreamTitlebar(window))
      window->set_windows_titlebar(false);
    window->set_fullscreen_top_padding(
        windows_fullscreen.Update(native.win32_hwnd(), fullscreen));
#endif
#if !defined(__APPLE__)
    window->set_fullscreen_enabled(fullscreen);
    window->set_window_maximized(maximized);
#endif
    if (position_attempts > 0 || !Visible() || fullscreen || maximized) return;
    const auto size = native.size();
    const float scale = native.scale_factor();
    if (!(scale > 0)) return;
    // Save logical client dimensions so moving between displays with different
    // backing scales does not change the apparent size on the next connection.
    const int width = std::lround(size.width / scale);
    const int height = std::lround(size.height / scale);
    if (width >= 640 && height >= 360) normal_size = {width, height};
  }

  void SaveSize(ConfigCenter& config) {
    if (position_attempts > 0) return;  // The window closed before its first show.
    ObserveWindowState();
    if (config.SetStreamWindowSize(session->device_preference_key_, normal_size) != 0)
      LOG_WARN("Could not save control window size");
  }

  void UpdateNativeCursorWindow() {
    if constexpr (!kHasNativeStreamCursor) return;
    void* handle = nullptr;
    if (Visible()) {
#if defined(__APPLE__)
      handle = window->window().appkit_view();
#elif defined(_WIN32)
      handle = window->window().win32_hwnd();
#endif
    }
    if (native_cursor_window != handle) {
      DetachNativeCursor();
      native_cursor_window = handle;
    }
  }

  void SyncNativeCursor() {
    if (!native_cursor_window) return;
    NativeCursorSpec spec;
    if (window->get_native_cursor_wants_transparent()) {
      spec.mode = NativeCursorMode::Transparent;
    } else if (window->get_native_cursor_wants_bitmap() && native_cursor_bitmap) {
      spec.mode = NativeCursorMode::Bitmap;
      spec.image_id = native_cursor_image_id;
      spec.bitmap = native_cursor_bitmap.get();
      spec.scale = window->get_remote_cursor_bitmap_scale();
    }
    if (spec.mode != NativeCursorMode::System) {
      const auto bounds = window->get_remote_cursor_frame();
      spec.bounds = {bounds.x, bounds.y, bounds.width, bounds.height};
    }
    const auto mode = ApplyNativeStreamCursor(native_cursor_window, spec);
    window->set_native_cursor_active(mode == NativeCursorMode::Bitmap);
    window->set_native_cursor_transparent(mode == NativeCursorMode::Transparent);
  }

  std::optional<VideoBounds> VideoFrame() const {
    if (!window->get_has_frame()) return std::nullopt;
    const auto frame = window->get_video_frame();
    if (!(frame.width > 0 && frame.height > 0)) return std::nullopt;
    return VideoBounds{frame.x, frame.y, frame.x + frame.width, frame.y + frame.height};
  }

  bool WaitingForSensitivityReentry() const {
    return sensitivity_capture == SensitivityCapture::Handoff ||
           sensitivity_capture == SensitivityCapture::HandoffInside ||
           sensitivity_capture == SensitivityCapture::WarpedEdge;
  }

  void DetachNativeCursor() {
    if (auto* handle = std::exchange(native_cursor_window, nullptr))
      ClearNativeStreamCursor(handle);
    window->set_native_cursor_active(false);
    window->set_native_cursor_transparent(false);
  }

  ~StreamView() {
#ifndef __OHOS__
    if (sensitivity_capture == SensitivityCapture::Active)
      window->window().set_relative_mouse_capture(false);
#endif
    split_display = -1;
    split_frame.reset();
    session->display_windows_.Reset();
    DetachNativeCursor();
    session->SetVideoRenderer(nullptr);
#if defined(__APPLE__)
    ReleaseMacStreamFullscreenPresentation(window->window().appkit_view());
#endif
    presenter.Detach();
    window->hide();
  }
};

struct GuiApplication::SlintUi {
#if _WIN32
  SessionEndObserver session_end;
  WinHostPowerGuard host_power_guard;
  std::optional<std::chrono::steady_clock::time_point> wake_reconnect_at;
#elif defined(__APPLE__)
  MacHostPowerGuard host_power_guard;
  std::optional<std::chrono::steady_clock::time_point> wake_reconnect_at;
#endif
  gallery::Workspace gallery;
  std::filesystem::path gallery_path;
  std::vector<std::string> gallery_ids;
  std::set<std::string> gallery_hidden_active_ids;
  struct GroupEditor {
    std::string id;
    std::shared_ptr<slint::VectorModel<ui::DeviceGroupOption>> options =
        std::make_shared<slint::VectorModel<ui::DeviceGroupOption>>();
  };
  GroupEditor group_editors[2];
  // Snapshot while the import picker is open; never includes credentials.
  std::shared_ptr<slint::VectorModel<ui::GalleryRecentDevice>> gallery_recent_model =
      std::make_shared<slint::VectorModel<ui::GalleryRecentDevice>>();
  std::string gallery_focus, gallery_auth_id, gallery_requested_auth,
      gallery_control_id;
  bool gallery_auto_control_pending = false;
  std::chrono::steady_clock::time_point gallery_synced{};
  std::chrono::steady_clock::time_point gallery_network_synced{};
  std::shared_ptr<slint::VectorModel<ui::GalleryNetworkDevice>> gallery_network_model =
      std::make_shared<slint::VectorModel<ui::GalleryNetworkDevice>>();
  std::shared_ptr<slint::VectorModel<ui::CloudDeviceItem>> cloud_devices_model =
      std::make_shared<slint::VectorModel<ui::CloudDeviceItem>>();
  std::optional<slint::ComponentHandle<ui::SessionChatWindow>> chat_window;
  std::shared_ptr<slint::VectorModel<ui::SessionChatEntry>> chat_model =
      std::make_shared<slint::VectorModel<ui::SessionChatEntry>>();
  struct AutoReconnectBudget {
    int attempts = 0;
    std::chrono::steady_clock::time_point connected_since{};
    std::chrono::steady_clock::time_point connecting_since{};
    std::chrono::steady_clock::time_point next_attempt_at{};
    std::chrono::steady_clock::time_point signal_recovered_at{};
    bool exhausted = false;
  };
  bool last_signal_connected = false;
  std::unordered_map<std::string, AutoReconnectBudget> auto_reconnect_budgets;
  std::set<std::string> in_place_reconnect_ids;
  std::string chat_remote_id;
  bool chat_visible = false;
  uint64_t chat_synced_revision = 0;
  int chat_last_recording_sec = -1;
  std::optional<slint::ComponentHandle<ui::RemoteTerminalWindow>> terminal_window;
  std::shared_ptr<slint::VectorModel<ui::TerminalLogLine>> terminal_model =
      std::make_shared<slint::VectorModel<ui::TerminalLogLine>>();
  std::string terminal_remote_id;
  bool terminal_visible = false;
  bool terminal_headless_owned = false;
  bool terminal_open_sent = false;
  uint64_t terminal_synced_revision = 0;
  gallery::WindowState connection_window, gallery_window;
  gallery::FullscreenTransition gallery_transition;
  int restore_ticks[2] = {};
  float loaded_window_scale[2] = {};
  bool gallery_shown = false;
  std::optional<slint::PhysicalSize> observed_gallery_size;
  struct Preview {
    std::weak_ptr<RemoteSession> session;
    uint64_t sequence = 0;
    slint::Image image;
  };
  std::unordered_map<std::string, Preview> gallery_previews;
  struct PendingPreview {
    std::shared_ptr<RemoteSession> props;
    PreviewSubscription demand;
    bool needs_sync = false;
  };
  std::vector<PendingPreview> gallery_pending_previews;
  std::vector<gallery::PreviewBandwidthDemand> gallery_bandwidth_demands;
  gallery::PreviewBandwidthAllocator gallery_bandwidth_allocator;
  struct BatchOperation {
    std::string id, action, file;
    // Only explicit add-device requests carry credentials; never persisted.
    std::optional<std::string> password;
    bool remember_password = false;
    enum class State { Queued, Running, AwaitingPassword, Finished };
    State state = State::Queued;
    uint32_t file_id = 0;
    std::weak_ptr<RemoteSession> session;
    std::chrono::steady_clock::time_point started{};
  };
  // Transient concurrency control only; completed operations are discarded.
  std::vector<BatchOperation> batch_operations;
  std::string saved_window_signature;
  std::chrono::steady_clock::time_point window_saved{};
  std::shared_ptr<slint::VectorModel<ui::GalleryTile>> gallery_model =
      std::make_shared<slint::VectorModel<ui::GalleryTile>>();
  std::shared_ptr<slint::VectorModel<ui::GalleryActionDevice>> gallery_selected_model =
      std::make_shared<slint::VectorModel<ui::GalleryActionDevice>>();
  float pointer_x = 0, pointer_y = 0;
  std::set<int> pressed_mouse_buttons;
  PointerMotion pointer_motion;
  uint64_t announcement_version = UINT64_MAX;
  std::string announcement_selected_id, announcement_selected_revision;
  // Share the window shell and dialogs, but keep each component's UI state and
  // native window independent. Only the wall instance ever uses gallery mode.
  slint::ComponentHandle<ui::MainWindow> main = ui::MainWindow::create();
  slint::ComponentHandle<ui::MainWindow> wall = ui::MainWindow::create();
  auto& Window(bool gallery) { return gallery ? wall : main; }
  std::shared_ptr<slint::VectorModel<ui::ReleaseNoteBlock>>
      release_note_blocks_model =
          std::make_shared<slint::VectorModel<ui::ReleaseNoteBlock>>();
  std::map<std::string, StreamView> streams;
  bool releasing_input = false;
  bool gallery_previous_mouse_control = false;
  std::shared_ptr<slint::VectorModel<ui::RecentConnection>> recent_model =
      std::make_shared<slint::VectorModel<ui::RecentConnection>>();
  struct TransferNotification {
    std::chrono::steady_clock::time_point completed_at{};
    RemoteSession::FileTransferInfo info;
    transfer_notification::Presentation presentation;
  };
  std::map<uint32_t, TransferNotification> transfer_notifications;
  std::optional<slint::ComponentHandle<ui::FileTransferNotification>> transfer_window;
  std::vector<uint32_t> visible_transfer_ids;
  std::string transfer_details_peer;
  std::chrono::steady_clock::time_point next_transfer_sync{};
  std::optional<slint::ComponentHandle<ui::ClipboardFileNotification>> clipboard_notification;
  uint64_t clipboard_notification_id = 0;
  std::unique_ptr<ClipCard> clip_card;
  std::string clip_card_closed;  // Item whose card the user has closed.
  ClipSyncController::Notice clip_notice{};
  std::chrono::steady_clock::time_point clip_notice_until{}, clip_unlisted_since{};
  uint64_t clip_revision = UINT64_MAX;
  std::map<std::string, slint::Image> clip_pictures;
  SDL_DisplayID clipboard_notification_display = 0;
  std::map<std::string, std::unique_ptr<FileBrowserWindow>> file_browsers;
  SDL_DisplayID transfer_display = 0;
  std::shared_ptr<slint::VectorModel<ui::ControllerEntry>> controller_model =
      std::make_shared<slint::VectorModel<ui::ControllerEntry>>();
  std::vector<std::string> controller_ids;
  std::vector<std::string> pending_drops;
  std::vector<std::string> staged_mobile_drops;
  std::string staged_drop_flush_target;
  std::chrono::steady_clock::time_point staged_drop_flush_at{};
  int staged_drop_flush_retries = 0;
  std::function<void(std::string)> main_drop_handler;
  bool confirm_next_drop = false;
  std::chrono::steady_clock::time_point last_stream_input_at{};
  std::map<std::string, std::pair<int, std::chrono::steady_clock::time_point>> relay_direct_retries;
  std::string trusted_device_signature;
  std::shared_ptr<slint::VectorModel<ui::TrustedDeviceEntry>> trusted_device_model =
      std::make_shared<slint::VectorModel<ui::TrustedDeviceEntry>>();
  std::shared_ptr<slint::VectorModel<ui::TrustedDeviceEntry>> trust_candidate_model =
      std::make_shared<slint::VectorModel<ui::TrustedDeviceEntry>>();
  std::string connection_dialog_remote_id;
  bool connection_password_initialized = false;
  bool connection_dialog_gallery = false;
  bool portable_service_dialog_initialized = false;
  std::string recent_model_signature;
  gallery::PreviewResolutionDebouncer recent_preview_resolution;
  gallery::PreviewResolution recent_preview_size;
  std::unordered_map<std::string, slint::Image> recent_preview_images;
  std::optional<std::string> recent_group_filter;
  std::vector<std::string> recent_filter_groups;
  slint::Timer timer;
  std::shared_ptr<void> file_dialog_lifetime = std::make_shared<int>(0);
  bool file_dialog_open = false;
#if _WIN32
  struct ReceiveFolderDialog {
    bool gallery;
    bool for_clip_sync = false;
    std::stop_source stop;
    std::future<std::string> result;
  };
  std::optional<ReceiveFolderDialog> receive_folder_dialog;
#endif
  std::future<feedback::ExportResult> diagnostic_export;
  std::string diagnostic_saved_path;
  WindowDragState main_drag, gallery_drag;
  int main_native_titlebar_attempts = 30;
  int gallery_native_titlebar_attempts = 0;
  int localized_language = -1;
  LoginLaunchTrayPolicy login_launch_tray;
  slint::Timer video_timer;
#if defined(__APPLE__)
  int mac_main_activation_attempts = 0;
  bool keychain_preparation_started = false;
  std::future<bool> keychain_preparation;
  MacVideoFrameScheduler video_scheduler;
#endif
#ifndef __OHOS__
  std::unique_ptr<platform::InstanceActivationReceiver> activation_receiver;
#endif
  std::unique_ptr<CaptureToolkit> capture_toolkit;
#if _WIN32
  std::unique_ptr<WinTray> tray;
  WindowFullscreenShortcut window_shortcut;
#elif defined(__APPLE__)
  std::unique_ptr<MacTray> tray;
#elif defined(__OHOS__)
  std::unique_ptr<HarmonyTray> tray;
#elif (defined(__linux__) && !defined(__OHOS__))
  std::unique_ptr<LinuxTray> tray;
  Display* x11_focus_display = nullptr;
  int main_activation_attempts = 0;
  std::string main_activation_token;
  std::chrono::steady_clock::time_point last_x11_activation_poll{};
#endif

  ~SlintUi() {
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
    if (x11_focus_display) {
      XCloseDisplay(x11_focus_display);
    }
#endif
  }
};

GuiApplication::GuiApplication(std::unique_ptr<ConfigCenter> config) {
  config_center_ = std::move(config);
}
GuiApplication::~GuiApplication() {
  if (public_account_ && public_account_->IsSignedIn()) {
    const std::string key = public_account_->LocalDeviceKey();
    if (!key.empty()) {
      public_account_->ReportDeviceOfflineSync(key);
    }
  }
#if defined(__linux__) && !defined(__OHOS__)
  crossdesk_set_wayland_keyboard_observer(nullptr, nullptr);
#endif
}

int GuiApplication::Run(bool login_launch) {
#ifndef __OHOS__
  // Publish the GUI endpoint before configuration/media initialization, so a
  // second launch can queue activation even while this window is starting.
  auto activation_receiver =
      std::make_unique<platform::InstanceActivationReceiver>();
  std::string activation_error;
  activation_receiver->Start(activation_error);
#endif
  path_manager_ = std::make_unique<PathManager>("CrossDesk");
  if (!path_manager_) {
    return -1;
  }
  exec_log_path_ = path_manager_->GetLogPath().string();
  dll_log_path_ = exec_log_path_;
  InitializeLogger();
#ifndef __OHOS__
  if (!activation_error.empty()) LOG_WARN("{}", activation_error);
#endif
  cache_path_ = path_manager_->GetCachePath().string();
  {
    // Clean up legacy announcement_reads cache after removing desktop Messages UI.
    std::error_code ec;
    std::filesystem::remove_all(path_manager_->GetCachePath() / "announcement_reads", ec);
  }
  if (!config_center_)
    config_center_ = std::make_unique<ConfigCenter>(cache_path_ + "/config.ini");
#if defined(__linux__) && !defined(__OHOS__)
  if (config_center_->IsIpDirectOnly() &&
      (HeadlessConsole::Instance().active() || std::getenv("CROSSDESK_HEADLESS_ACTIVE"))) {
    auto& console = HeadlessConsole::Instance();
    console.SetLanguage(static_cast<int>(config_center_->GetLanguage()));
    const auto message = console.Text("console_ip_only_unsupported");
    console.Notify(message);
    LOG_ERROR("{}", message);
    return -1;
  }
#endif
#ifdef _WIN32
  if (SupportsServiceAutostart() && SharedHostIdentity::Configured()) {
    // User-session features attach after unlock; the persistent host keeps
    // its transport, capture and input across this transition.
    if (IsUnattendedEnabled() && !IsCurrentSessionUserDesktopActive()) {
      LOG_INFO("Waiting for the unlocked user desktop before attaching GUI features");
      do {
        Sleep(250);
      } while (IsUnattendedEnabled() && !IsCurrentSessionUserDesktopActive());
    }
    std::string identity_error;
    if (!AttachExistingGuiIdentity(identity_error)) {
      // Startup has already retried transient I/O. A new process would reset
      // the retry budget and hide a persistent failure.
      platform::WindowsRuntimeDaemon::Instance().Shutdown(false);
      if (!login_launch) {
        std::wstring text =
            L"CrossDesk could not attach to the shared machine identity.\n\n";
        if (!identity_error.empty()) {
          const int needed = MultiByteToWideChar(
              CP_UTF8, 0, identity_error.data(),
              static_cast<int>(identity_error.size()), nullptr, 0);
          if (needed > 0) {
            std::wstring wide_error(static_cast<size_t>(needed), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, identity_error.data(),
                                static_cast<int>(identity_error.size()),
                                wide_error.data(), needed);
            text += L"Reason: " + wide_error + L"\n\n";
          }
        }
        text += L"Correct the reported problem, then open CrossDesk again.";
        MessageBoxW(nullptr, text.c_str(), L"YunDesk",
                    MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
      }
      return -1;
    }
  }
#endif
  InitializeTrustedDevices(path_manager_->GetConfigPath() / "trusted-devices");
#ifdef __APPLE__
  StartMacPermissionMigration(false);
#endif

  LOG_INFO("CrossDesk version: {} (Slint UI)", CROSSDESK_VERSION);

  strncpy(signal_server_ip_self_, config_center_->GetSignalServerHost().c_str(),
          sizeof(signal_server_ip_self_) - 1);
  const int signal_port = config_center_->GetSignalServerPort();
  if (signal_port > 0 && signal_port <= 65535) {
    std::snprintf(signal_server_port_self_, sizeof(signal_server_port_self_),
                  "%d", signal_port);
  }

#if defined(__linux__) && !defined(__OHOS__)
  try {
    if (!InitializeSettings()) return -1;
  } catch (const std::system_error&) {
    // Credential I/O errors are logged by SettingsManager. Exit cleanly rather
    // than initializing a new identity or crashing with an uncaught exception.
    return -1;
  }
#else
  if (!InitializeSettings()) return -1;
#endif
#ifdef _WIN32
  // Older credential caches and trust stores are available after settings initialization.
  std::string autostart_migration_error;
  MigrateServiceAutostart(true, autostart_migration_error);
  // Upgrade an already-enabled standalone host before the GUI opens its peer.
  // Until an identity is attached the GUI can still run on its own identity,
  // e.g. before its first connection has obtained a device ID.
  if (SupportsServiceAutostart() && IsUnattendedEnabled() && !shared_identity_) {
    std::string error;
    if (!SetGuiAutostart(true, error)) {
      LOG_WARN("Could not upgrade the unattended host: {}", error);
      // A pre-existing, armed machine identity still owns the network peer.
      if (IsUnattendedEnabled() && SharedHostIdentity::Configured()) return -1;
    }
  }
#endif
#if defined(__linux__) && !defined(__OHOS__)
  HeadlessConsole::Instance().BindSettings(
      config_center_.get(), [this] {
        std::lock_guard<std::mutex> lock(password_change_mutex_);
        return HasActiveSession() || password_change_pending_ || credential_recovery_in_progress_;
      }, [this](SettingEffect effect) {
        ApplySettingsFromConfig(effect == SettingEffect::reconnect);
      });
#endif
#ifdef __APPLE__
  if (login_launch) SDL_SetHint(SDL_HINT_MAC_BACKGROUND_APP, "1");
#endif
  if (!InitializeSDL()) {
    return -1;
  }
#if _WIN32
  const auto backend = ConfigureWindowsSlintBackend(config_center_->GetSlintBackend());
  if (!backend.success) {
    LOG_ERROR("{}", backend.diagnostic);
    SDL_Quit();
    return -1;
  }
  LOG_INFO("Slint backend: {}; {}", backend.backend, backend.diagnostic);
#endif
  InitializeModules();
  update_checker_ = std::make_unique<UpdateChecker>(CROSSDESK_VERSION);
  public_account_ = std::make_unique<PublicAccountClient>(
      std::filesystem::path(path_manager_->GetCachePath()) / "public_account.json");
#ifdef __APPLE__
  StartMacPowerSleepObserver([this](bool sleeping) {
    if (!public_account_ || !public_account_->IsSignedIn()) return;
    if (sleeping) {
      last_reported_device_sig_.clear();
      const std::string key = public_account_->LocalDeviceKey();
      if (!key.empty()) {
        // Synchronous 2s call inside kIOMessageSystemWillSleep BEFORE IOAllowPowerChange
        // guarantees MacBook Air marks itself offline before Wi-Fi suspends.
        public_account_->ReportDeviceOfflineSync(key);
      }
    } else {
      next_device_report_at_ = std::chrono::steady_clock::time_point{};
      if (const uint32_t ev = clipboard_.event_type()) {
        SDL_Event wake{};
        wake.type = ev;
        SDL_PushEvent(&wake);
      }
    }
  });
#endif
  SyncPublicAccountGate();
  if (IsUsingOfficialPublicService() && public_account_->IsSignedIn()) {
    if (config_center_->GetDefaultServerHost().empty() && !config_center_->IsSelfHosted()) {
      config_center_->SetServerEndpoint(kOfficialPublicSignalHost, kOfficialPublicSignalPort);
      config_center_->SetSelfHosted(true);
    }
    public_account_->HeartbeatAsync();
    next_public_account_heartbeat_ = std::chrono::steady_clock::now() + std::chrono::minutes(4);
  } else if (!public_account_->IsSignedIn()) {
    public_account_->ProbeLocalSsoAsync();
  }
#if CROSSDESK_HAS_UPDATER
  updater_ = std::make_unique<updater::Controller>(path_manager_->GetCachePath());
#endif
  InitializeUi();
  if (!login_launch && IsUsingOfficialPublicService() && !public_account_->IsSignedIn() &&
      !config_center_->IsIpDirectOnly()) {
    ui_->main->set_account_dialog_tab(0);
    ui_->main->set_account_dialog_open(true);
  }
#ifdef _WIN32
  if (!autostart_migration_error.empty()) {
    const auto& reason = localization::Literal(autostart_migration_error, localization_language_index_);
    const auto& retry = localization::Literal("Startup settings will be retried on the next launch",
                                              localization_language_index_);
    ui_->main->set_autostart_warning(UiText(
        (reason.empty() ? autostart_migration_error : reason) + " " + retry));
  }
#endif
  InitializeLan();
#ifndef __OHOS__
  ui_->activation_receiver = std::move(activation_receiver);
#endif
  // Configure the initial geometry before the native window becomes visible.
  // Subsequent ticks only acknowledge that placement and its resolved DPI.
  RestoreWindowGeometry(true);

  // The native tray icon is managed outside Slint, so Slint cannot count it
  // when deciding whether the last hidden window should stop the event loop.
  // Keep the loop alive until the tray's explicit Exit action requests quit.
#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__)
  const bool tray_supported = ui_->tray != nullptr;
#else
  const bool tray_supported = false;
#endif
  const bool minimized_to_tray =
      login_launch && tray_supported && MinimizeMainWindowToTray();
  if (ui_->login_launch_tray.Begin(login_launch, tray_supported,
                                   minimized_to_tray,
                                   std::chrono::steady_clock::now()) ==
      LoginLaunchTrayPolicy::Action::kShowMainWindow) {
    PresentInitialMainWindow();
  }
  UpdateTickInterval();
#if defined(_WIN32)
  auto& runtime_daemon = platform::WindowsRuntimeDaemon::Instance();
  runtime_daemon.PulseGuiHeartbeat();
#elif defined(__APPLE__)
  auto& runtime_daemon = platform::MacRuntimeDaemon::Instance();
  runtime_daemon.StartGuiHeartbeat();
#endif
  slint::run_event_loop(slint::EventLoopMode::RunUntilQuit);
  Cleanup();
  return 0;
}

void GuiApplication::InitializeLogger() { InitLogger(exec_log_path_); }

bool GuiApplication::InitializeSettings() {
  settings_.Load();
  if (!settings_.UpgradeHistory()) return false;
  settings_.SelectHistoryServer();
  settings_.ApplyPreviewPreference();
  ReloadRecentConnections();
  if (!remote_resolutions_.Load(
          std::filesystem::path(cache_path_) / "remote_display_resolutions.json"))
    LOG_WARN("Could not load remembered remote display resolutions");
  localization_language_index_ =
      localization::detail::ClampLanguageIndex(language_button_value_);
  localization::CurrentLanguage() = localization_language_index_;
  localization_language_ =
      static_cast<ConfigCenter::LANGUAGE>(language_button_value_);
  SyncPrivacyScreenSettings();
  return true;
}

bool GuiApplication::InitializeSDL() {
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
  ConfigureLinuxCudaGraphics();
  // Standard Wayland top-level windows cannot choose an absolute screen
  // position. Use the session's XWayland compatibility server for the GUI so
  // auxiliary windows such as the controlled-side status window can be
  // placed deterministically. Capture and input still detect the surrounding
  // Wayland session through XDG_SESSION_TYPE and continue to use the portal.
  const char* requested_video_driver = std::getenv("SDL_VIDEODRIVER");
  const bool video_driver_allows_x11 =
      requested_video_driver == nullptr || requested_video_driver[0] == '\0' ||
      std::strcmp(requested_video_driver, "x11") == 0;
  use_xwayland_gui_ = IsWaylandSession() &&
                      HasNonEmptyEnvironmentVariable("DISPLAY") &&
                      video_driver_allows_x11;
  if (use_xwayland_gui_) {
    setenv("SDL_VIDEODRIVER", "x11", 1);
    LOG_INFO(
        "Wayland session detected; using XWayland for positioned GUI "
        "windows while retaining Wayland portal capture and input");
  }
#endif
  // SDL disables the screensaver by default. A background remote desktop app
  // should leave automatic display sleep under the user's system settings.
#ifndef __OHOS__
  SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
#endif
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
    LOG_ERROR("SDL initialization failed: {}", SDL_GetError());
    return false;
  }
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
  const char* active_video_driver = SDL_GetCurrentVideoDriver();
  // X11 permits the manual move/position operations used by the frameless
  // main window. Keep native Wayland decorations as a compatibility fallback.
  use_x11_custom_titlebar_ =
      active_video_driver != nullptr &&
      std::strcmp(active_video_driver, "x11") == 0;
#endif

  if (const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(0)) {
    screen_width_ = mode->w;
    screen_height_ = mode->h;
  }
  clipboard_.Initialize(config_center_->IsClipboardSyncEnabled());
  return true;
}

void GuiApplication::InitializeModules() {
  if (modules_inited_) {
    return;
  }
  devices_.Initialize();
  clip_sync_.Initialize();
  CreateConnectionPeer();
  modules_inited_ = true;
}

void GuiApplication::InitializeUi() {
#if defined(__linux__) && !defined(__OHOS__)
  crossdesk_set_wayland_keyboard_observer(
      [](void* context, uint64_t surface, uint32_t seat, WaylandKeyEvent kind,
         uint32_t value, uint64_t order) {
        static_cast<KeyboardController*>(context)->ObserveWaylandKey(
            surface, seat, kind, value, order);
      },
      &keyboard_);
#endif
#if defined(__APPLE__) || (defined(__linux__) && !defined(__OHOS__))
  // The first component fixes the backend for the lifetime of this process.
  const char* requested_slint_backend = std::getenv("SLINT_BACKEND");
  if (requested_slint_backend && *requested_slint_backend) {
    LOG_INFO("Using requested Slint backend: {}", requested_slint_backend);
  } else {
    auto preference = config_center_->GetSlintBackend();
#ifdef __APPLE__
    // Prefer the bundled Skia (Metal) renderer on macOS.
    if (preference == SlintBackendPreference::automatic) preference = SlintBackendPreference::gpu;
#endif
    if (preference != SlintBackendPreference::automatic) {
      const char* backend = SlintBackendName(preference);
      if (setenv("SLINT_BACKEND", backend, 1) == 0) {
        LOG_INFO("Using Slint backend: {}", backend);
      } else {
        LOG_WARN("Unable to select Slint backend: {}", backend);
      }
    }
  }
#endif
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
  // Detect the desktop session before temporarily hiding Wayland variables
  // for the XWayland GUI backend below.
  const bool is_wayland_session = IsWaylandSession();
  // Winit prefers Wayland whenever WAYLAND_DISPLAY/WAYLAND_SOCKET is present.
  // Hide them only while Slint selects its process-wide window backend, then
  // restore the environment before the rest of the application starts.
  std::optional<ScopedUnsetEnvironmentVariable> wayland_display_guard;
  std::optional<ScopedUnsetEnvironmentVariable> wayland_socket_guard;
  if (use_xwayland_gui_) {
    wayland_display_guard.emplace("WAYLAND_DISPLAY");
    wayland_socket_guard.emplace("WAYLAND_SOCKET");
  }
  // Match crossdesk.desktop even when the Debian launcher runs crossdesk-bin.
  // Set this before creating any windows so X11 and Wayland share the same id.
  slint::set_xdg_app_id("crossdesk");
#endif
  ui_ = std::make_unique<SlintUi>();
#if defined(__linux__) && !defined(__OHOS__)
  // Headless sessions already report the corrections in the log.
  if (!HeadlessConsole::Instance().active() && !std::getenv("CROSSDESK_HEADLESS_ACTIVE"))
#endif
  {
    std::string details;
    for (const auto& correction : config_center_->TakeInvalidStartingBitrates()) {
      if (!details.empty()) details += "\n";
      details += correction.key + " = ";
      if (!correction.entered.empty()) details += correction.entered + " → ";
      details += std::to_string(correction.fallback_bps) + " bps";
    }
    ui_->main->set_config_warning(UiText(details));
  }
  for (const auto& window : {ui_->main, ui_->wall}) {
    window->set_ip_direct_enabled(config_center_->IsIpDirectEnabled());
    window->set_update_server_host(kUpdateServerHost);
  }
  ui_->main->set_lan_mode(config_center_->GetConnectionMode() ==
                          ConfigCenter::CONNECTION_MODE::DIRECT_IP);
#if _WIN32
  ui_->session_end.Start();
  ui_->host_power_guard.SetPowerChangeCallback([this](bool sleeping) {
    if (!public_account_ || !public_account_->IsSignedIn()) return;
    if (sleeping) {
      last_reported_device_sig_.clear();
      const std::string key = public_account_->LocalDeviceKey();
      if (!key.empty()) {
        public_account_->ReportDeviceOfflineSync(key);
      }
    } else {
      next_device_report_at_ = std::chrono::steady_clock::time_point{};
      WakeRuntime();
    }
  });
  ui_->window_shortcut.SetDeskHubCapsLockHandler(
      [this](HWND target, bool down, bool repeat) {
        if (!ui_ || exit_ || ui_->gallery_control_id.empty() ||
            ui_->gallery_transition.Active() || privacy_.Snapshot().input_blocked ||
            target != GetForegroundWindow() ||
            target != ui_->wall->window().win32_hwnd())
          return false;
        if (!repeat) keyboard_.SendKeyCommand(VK_CAPITAL, down);
        return true;
      });
  if (!ui_->window_shortcut.Start([this](HWND target) {
        if (!ui_ || exit_ || !target || target != GetForegroundWindow()) return false;
        for (auto& [_, view] : ui_->streams) {
          if (view.Visible() && target == view.window->window().win32_hwnd())
            return RequestWindowFullscreen(view);
        }
        return false;
      }, [this](const MSG& release) { devices_.ObserveWindowKeyRelease(release); })) {
    LOG_WARN("Could not install the window keyboard message hook");
  }
#elif defined(__APPLE__)
  SetMacWindowCapsLockHandler([this]() {
    if (!ui_ || exit_ || privacy_.Snapshot().input_blocked) return false;
    const bool deskhub_control =
        !ui_->gallery_control_id.empty() && !ui_->gallery_transition.Active() &&
        IsGalleryWindowActive();
    bool stream_window_fallback = false;
    if (!deskhub_control && ui_->gallery_control_id.empty() &&
        focus_on_stream_window_ && keyboard_capturer_is_started_ &&
        keyboard_capturer_uses_window_events_) {
      if (auto* view = FindStreamView(controlled_remote_id_);
          view && !view->window->get_local_input_active() &&
          view->window->invoke_keyboard_pointer_inside()) {
        stream_window_fallback = true;
      }
    }
    if (!deskhub_control && !stream_window_fallback) return false;
    auto props = FindRemoteSession(controlled_remote_id_);
    if (!props || !props->peer_ || !props->control_mouse_ ||
        props->connection_status_.load() !=
            MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
      return false;
    }
    keyboard_.SendKeyCommand(0x14, true);
    keyboard_.SendKeyCommand(0x14, false);
    return true;
  });
#endif
  const auto last_presented = config_center_->GetLastPresentedRelease();
  auto sync_voice_shortcut_ui = [this]() {
    const std::string spec = config_center_->GetVoiceShortcutSpec();
    std::string label = localization::Literal("Option（单按）", localization_language_index_);
    if (!spec.empty()) {
      const auto p = spec.rfind(':');
      if (p != std::string::npos && p + 1 < spec.size()) {
        label = spec.substr(p + 1);
      }
    }
    ui_->main->set_voice_shortcut_label(UiText(label));
#ifdef __APPLE__
    SetMacVoiceShortcutIndex(config_center_->GetVoiceShortcutIndex());
    SetMacVoiceShortcutSpec(spec);
#endif
  };
  ui_->main->set_voice_shortcut_index(config_center_->GetVoiceShortcutIndex());
  sync_voice_shortcut_ui();
  ui_->main->on_start_record_voice_shortcut([this, sync_voice_shortcut_ui]() {
#ifdef __APPLE__
    StartMacVoiceShortcutCapture(
        [this, sync_voice_shortcut_ui](int kc, int mod_bits, const std::string& label) {
          const std::string spec = "kc:" + std::to_string(kc) + ":" + std::to_string(mod_bits) + ":" + label;
          slint::invoke_from_event_loop([this, spec, sync_voice_shortcut_ui]() {
            config_center_->SetVoiceShortcutSpec(spec);
            ui_->main->set_voice_shortcut_recording(false);
            sync_voice_shortcut_ui();
          });
        },
        [this]() {
          slint::invoke_from_event_loop([this]() {
            ui_->main->set_voice_shortcut_recording(false);
          });
        });
#endif
  });
  ui_->main->on_save_voice_shortcut([this, sync_voice_shortcut_ui](int index) {
    config_center_->SetVoiceShortcutIndex(index);
    config_center_->SetVoiceShortcutSpec("");
    sync_voice_shortcut_ui();
    for (auto& [_, other] : ui_->streams) {
      other.window->set_voice_shortcut_index(index);
    }
  });
  ui_->main->on_record_voice_shortcut([this, sync_voice_shortcut_ui](int mods, slint::SharedString text) {
    const std::string raw(text);
    std::string key;
    if (raw == " ") key = "Space";
    else if (raw == "\t") key = "Tab";
    else if (raw.size() == 3 && static_cast<unsigned char>(raw[0]) == 0xEF &&
             static_cast<unsigned char>(raw[1]) == 0x9C) {
      const int fn = static_cast<unsigned char>(raw[2]) - 0x84 + 1;
      if (fn >= 1 && fn <= 12) key = "F" + std::to_string(fn);
    } else if (raw.size() == 1 && static_cast<unsigned char>(raw[0]) >= 33 &&
               static_cast<unsigned char>(raw[0]) <= 126) {
      key = std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(raw[0]))));
    }
    if (key.empty()) return;
    std::string label;
    if (mods & 2) label += "⌃ + ";
    if (mods & 4) label += "⌥ + ";
    if (mods & 8) label += "⇧ + ";
    if (mods & 1) label += "⌘ + ";
    label += key;
    const std::string spec = std::to_string(mods) + ":" + key + ":" + label;
    config_center_->SetVoiceShortcutSpec(spec);
    sync_voice_shortcut_ui();
  });
  ui_->main->on_reset_voice_shortcut([this, sync_voice_shortcut_ui]() {
    config_center_->SetVoiceShortcutSpec("");
    config_center_->SetVoiceShortcutIndex(0);
    sync_voice_shortcut_ui();
  });
  ConnectCaptureSettings();
  ConnectClipSync();
  ui_->main->set_release_welcome_pending(
      last_presented.empty() || IsNewerVersion(last_presented, CROSSDESK_VERSION));
#if defined(__APPLE__)
  SetMacStreamImmersiveFullscreen(config_center_->IsMacosImmersiveFullscreenEnabled());
  ui_->video_scheduler.Start([this](double queued_ms) {
    for (auto& [_, view] : ui_->streams)
      if (view.Visible() && view.session->frame_dirty_)
        view.session->video_latency_->RecordFrameWake(queued_ms);
    PresentPendingVideoFrame();
  });
  std::atomic_store_explicit(&video_frame_wakeup_,
      std::make_shared<const std::function<void()>>(
          ui_->video_scheduler.Notifier()), std::memory_order_release);
#else
  // Wake the event loop as decoded frames arrive, including on high-rate
  // streams. The timer also handles redraws when no new frames arrive.
  std::atomic_store_explicit(&video_frame_wakeup_,
      std::make_shared<const std::function<void()>>(
          [this] { RequestVideoPresent(); }), std::memory_order_release);
#endif
  std::atomic_store_explicit(&runtime_wakeup_,
      std::make_shared<const std::function<void()>>([this] {
        static std::atomic<bool> queued{false};
        if (queued.exchange(true, std::memory_order_acq_rel)) return;
        slint::invoke_from_event_loop([this] {
          queued.store(false, std::memory_order_release);
          if (!exit_) {
            UpdateTickInterval();
            Tick();
          }
        });
      }),
      std::memory_order_release);
  // Keep the native Windows frame. On some OpenGL drivers winit's undecorated
  // window draws at the caption inset while mouse events use the client origin.
#if defined(__linux__) && !defined(__OHOS__)
  ui_->main->set_custom_titlebar(use_x11_custom_titlebar_);
  ui_->main->set_wayland_titlebar(use_xwayland_gui_);
  // Set this only at startup so dismissing the notice lasts until exit.
  ui_->main->set_wayland_notice_open(is_wayland_session);
#endif
  ui_->main->set_release_note_blocks(ui_->release_note_blocks_model);
  RegisterFontAwesome(ui_->main->window());
  ui_->main->set_recent_connections(ui_->recent_model);
  LoadHistoryWorkspace();
  ui_->wall->set_gallery_tiles(ui_->gallery_model);
  ui_->wall->set_gallery_selected_devices(ui_->gallery_selected_model);
  ui_->wall->set_gallery_network_devices(ui_->gallery_network_model);
  ui_->wall->set_gallery_mode(true);
  ui_->wall->set_custom_titlebar(ui_->main->get_custom_titlebar());
  ui_->wall->set_wayland_titlebar(ui_->main->get_wayland_titlebar());
  ui_->wall->set_release_note_blocks(ui_->release_note_blocks_model);
  ui_->wall->set_update_open(false);
  RegisterFontAwesome(ui_->wall->window());
  // The first DeskHub window is 960 x 720 logical pixels including its titlebar.
  // Slint sizes the client area, which excludes native window decorations.
  auto default_gallery_size =
      slint::LogicalSize(slint::Size<float>{960.0f, 720.0f});
#if defined(_WIN32)
  default_gallery_size =
      WindowsGalleryClientSize(ui_->wall->window(), default_gallery_size);
#elif defined(__APPLE__)
  default_gallery_size.height -= MainWindowInitialPositionYOffset();
#endif
  ui_->gallery_window.wall_size = default_gallery_size;
  try {
    std::ifstream file(std::filesystem::path(cache_path_) / "deskhub.json.window");
    if (file) {
      const auto saved = nlohmann::json::parse(file);
      const float scale = std::max(ui_->main->window().scale_factor(), 1.0f);
      ui_->loaded_window_scale[0] = ui_->loaded_window_scale[1] = scale;
      const int width = std::clamp(
          saved.value("width", int(default_gallery_size.width)), 640, 7680);
      const int height = std::clamp(
          saved.value("height", int(default_gallery_size.height)), 486, 4320);
      ui_->gallery_window.wall_size =
          slint::LogicalSize(slint::Size<float>{float(width), float(height)});
      ui_->gallery_window.wall_fullscreen = saved.value("fullscreen", false);
      ui_->gallery_window.wall_maximized = saved.value("maximized", false);
#if defined(__APPLE__)
      // Older state used Slint's cached zoom flag, which could misclassify the
      // fixed-size connection window as maximized. Keep its geometry/fullscreen
      // state, but only trust the maximized flag written by the native check.
      if (saved.value("version", 1) < 2)
        ui_->gallery_window.wall_maximized = false;
#endif
      if (saved.contains("wall_x"))
        ui_->gallery_window.wall_position =
            slint::PhysicalPosition(slint::Point<int32_t>{
                int(saved.at("wall_x").get<float>() * scale),
                int(saved.at("wall_y").get<float>() * scale)});
      if (saved.contains("connection_x"))
        ui_->connection_window.connection_position =
            slint::PhysicalPosition(slint::Point<int32_t>{
                int(saved.at("connection_x").get<float>() * scale),
                int(saved.at("connection_y").get<float>() * scale)});
      const float tile_width = saved.value("tile_width", 216.0f);
      if (std::isfinite(tile_width))
        // The rendered grid constrains the restored width to available space.
        ui_->wall->set_gallery_tile_width(std::max(tile_width, 184.0f));
      const float focus_rail_height = saved.value("focus_rail_height", 70.875f);
      if (std::isfinite(focus_rail_height))
        ui_->wall->set_gallery_focus_rail_height(std::max(focus_rail_height, 54.0f));
      ui_->connection_window.BeginRestore();
    }
  } catch (...) {
    LOG_WARN("Could not restore DeskHub window state");
  }
  ResetSettingsUi();
  ResetSettingsUi(true);
  for (auto* win : {&ui_->main, &ui_->wall}) {
    (*win)->set_controllers(ui_->controller_model);
    (*win)->on_controller_selected([this](int index) {
      if (index >= 0 && index < static_cast<int>(ui_->controller_ids.size()))
        selected_server_remote_id_ = ui_->controller_ids[index];
    });
    (*win)->on_send_controller_file([this](slint::SharedString id) {
      OpenFileManager(std::string(id));
    });
    (*win)->on_open_controller_chat([this](slint::SharedString id) {
      OpenSessionChat(std::string(id));
    });
  }
#ifndef __OHOS__
  // Keep the recipient tied to a live ID, never to a row or an old connection.
  auto send_drop = [this](const std::string& remote, const std::string& path) {
    if (std::find(ui_->controller_ids.begin(), ui_->controller_ids.end(), remote) ==
        ui_->controller_ids.end()) return false;
    if (chat_.SendFile(remote, path, "drop_paste", true)) return true;
    return transfers_.OpenBrowser(remote) && transfers_.BrowserConnected(remote) &&
           transfers_.ProcessSelectedFile(path, nullptr, file_label_, remote);
  };
  auto resolve_drop = [this, send_drop](slint::SharedString id, bool remember) {
    auto paths = std::exchange(ui_->pending_drops, {});
    ui_->main->set_pending_drop_count(0);
    ui_->wall->set_pending_drop_count(0);
    const std::string remote(id);
    if (remote.empty() || paths.empty()) return;
    bool queued = false;
    for (const auto& path : paths) {
      if (send_drop(remote, path)) queued = true;
      else LOG_WARN("Could not queue a dropped file for the selected controller");
    }
    if (!queued) return;
    ui_->confirm_next_drop = false;
    const auto remembered = remember ? id : slint::SharedString{};
    ui_->main->set_drop_default(remembered);
    ui_->wall->set_drop_default(remembered);
    selected_server_remote_id_ = remote;
    const int sel = server_window_state::ReconcileSelectedController(
        ui_->controller_ids, &selected_server_remote_id_);
    ui_->main->set_selected_controller(sel);
    ui_->wall->set_selected_controller(sel);
  };
  ui_->main->on_resolve_drop(resolve_drop);
  ui_->wall->on_resolve_drop(resolve_drop);
  auto clear_staged = [this] {
    ui_->staged_mobile_drops.clear();
    ui_->staged_drop_flush_target.clear();
    ui_->staged_drop_flush_at = {};
    ui_->staged_drop_flush_retries = 0;
    ui_->main->set_staged_drop_count(0);
    ui_->main->set_staged_drop_preview({});
    ui_->wall->set_staged_drop_count(0);
    ui_->wall->set_staged_drop_preview({});
  };
  ui_->main->on_clear_staged_drops(clear_staged);
  ui_->wall->on_clear_staged_drops(clear_staged);
  ui_->main_drop_handler = [this, send_drop](const std::string& dropped) {
    if (!ui_ || ui_->main->get_confirming_disconnect() ||
        ui_->wall->get_confirming_disconnect() || dropped.empty()) return;
    LOG_INFO("Main window received dropped file: {} (controllers={})",
             dropped, ui_->controller_ids.size());
    if (ui_->controller_ids.empty()) {
      if (std::find(ui_->staged_mobile_drops.begin(), ui_->staged_mobile_drops.end(), dropped) ==
          ui_->staged_mobile_drops.end()) {
        ui_->staged_mobile_drops.push_back(dropped);
      }
      const int count = static_cast<int>(ui_->staged_mobile_drops.size());
      std::string preview;
      try {
        preview = std::filesystem::path(ui_->staged_mobile_drops.front()).filename().string();
      } catch (...) {
        preview = ui_->staged_mobile_drops.front();
      }
      if (ui_->staged_mobile_drops.size() > 1) {
        preview = localization::Format("{0} 等 {1} 个文件", localization_language_index_,
            {preview, std::to_string(ui_->staged_mobile_drops.size())});
      }
      const auto ui_preview = UiText(preview);
      ui_->main->set_staged_drop_count(count);
      ui_->main->set_staged_drop_preview(ui_preview);
      ui_->wall->set_staged_drop_count(count);
      ui_->wall->set_staged_drop_preview(ui_preview);
      LOG_INFO("Staged dropped file for next mobile/controller connection: {} (total={})",
               dropped, ui_->staged_mobile_drops.size());
      return;
    }
    std::string remote(ui_->main->invoke_controller_file_drop_target());
    if (remote.empty() && ui_->pending_drops.empty()) {
      // Deduplicate ghost reconnect sessions: if only one controller is authorized,
      // or all connected controllers share the same non-empty host name (e.g. phone
      // reconnected before the old ICE session timed out), pick the newest session.
      std::vector<std::string> authorized;
      for (const auto& cid : ui_->controller_ids) {
        if (IsAuthorizedController(cid)) authorized.push_back(cid);
      }
      if (authorized.size() == 1) {
        remote = authorized.front();
      } else if (authorized.size() > 1) {
        std::shared_lock lock(connection_status_mutex_);
        std::string common_host;
        bool same_host = true;
        std::string newest_id = authorized.front();
        uint64_t newest_epoch = 0;
        for (const auto& cid : authorized) {
          const auto hit = connection_host_names_.find(cid);
          const std::string hname = (hit != connection_host_names_.end()) ? hit->second : "";
          if (hname.empty()) {
            same_host = false;
          } else if (common_host.empty()) {
            common_host = hname;
          } else if (common_host != hname) {
            same_host = false;
          }
          const auto eit = controller_connection_epochs_.find(cid);
          const uint64_t ep = (eit != controller_connection_epochs_.end()) ? eit->second : 0;
          if (ep >= newest_epoch) {
            newest_epoch = ep;
            newest_id = cid;
          }
        }
        if (same_host && !common_host.empty()) {
          remote = newest_id;
          LOG_INFO("Auto-selected newest session {} for reconnected device '{}'",
                   remote, common_host);
        }
      }
    }
    if (remote.empty() || (ui_->confirm_next_drop && ui_->main->get_drop_default().empty())) {
      ui_->pending_drops.emplace_back(dropped);
      const int pending_cnt = static_cast<int>(ui_->pending_drops.size());
      ui_->main->set_pending_drop_count(pending_cnt);
      ui_->wall->set_pending_drop_count(pending_cnt);
      return;
    }
    if (!send_drop(remote, dropped)) {
      LOG_WARN("Could not queue a dropped file for the selected controller");
    }
  };
  ui_->main->window().on_file_dropped([this](const slint::SharedString& path) {
    if (ui_ && ui_->main_drop_handler) ui_->main_drop_handler(std::string(path));
  });
  ui_->wall->window().on_file_dropped([this](const slint::SharedString& path) {
    if (ui_ && ui_->main_drop_handler) ui_->main_drop_handler(std::string(path));
  });
#endif
  for (auto* win : {&ui_->main, &ui_->wall}) {
    (*win)->on_disconnect_controller([this](slint::SharedString id) {
      CloseServerController(std::string(id));
    });
    (*win)->on_disconnect_all_controllers([this] {
      const auto ids = ui_->controller_ids;
      for (const auto& id : ids) CloseServerController(id);
    });
  }
  BindMainCallbacks();
  BindMainCallbacks(true);
  InitializeSystemTray();
  UpdateLocalization();
  SyncMainWindow();
}

void GuiApplication::PresentInitialMainWindow() {
  if (!ui_) {
    return;
  }
  if (IdConnectionsAllowed() && peer_) {
    PeerResumeSignal(peer_);
  }
  ui_->login_launch_tray.Cancel();
  ui_->main->show();
#if _WIN32
  ConfigureWindowsWindowIcons(ui_->main->window().win32_hwnd());
#elif defined(__APPLE__)
  ConfigureMainWindowChrome(ui_->main->window().appkit_view());
  PrepareNativeFileDialog();
#endif
}

void GuiApplication::ShowMainWindow(const std::string& activation_token) {
#if !defined(__linux__) || defined(__OHOS__)
  (void)activation_token;
#endif
  if (!ui_) {
    return;
  }
  if (IdConnectionsAllowed() && peer_) {
    PeerResumeSignal(peer_);
  }
  ui_->login_launch_tray.Cancel();
  ui_->main->show();
  ui_->main->window().set_minimized(false);
#if _WIN32
  const HWND window = ui_->main->window().win32_hwnd();
  ConfigureWindowsWindowIcons(window);
  ShowWindow(window, IsIconic(window) ? SW_RESTORE : SW_SHOW);
  SetForegroundWindow(window);
#endif
#if defined(__APPLE__)
  ConfigureMainWindowChrome(ui_->main->window().appkit_view());
  ui_->mac_main_activation_attempts =
      MacActivateWindow(ui_->main->window().appkit_view()) ? 0 : 30;
  // A window restored from the tray may only obtain its NSWindow after the
  // callback returns, so let the regular UI tick configure it.
  ui_->main_native_titlebar_attempts = 30;
#elif defined(__linux__) && !defined(__OHOS__)
  // Mapping/unminimizing through Slint is asynchronous. Retry native lookup
  // after the window manager has updated its client list and geometry.
  ui_->main_activation_attempts = 30;
  ui_->main_activation_token = activation_token;
#endif
}

void GuiApplication::InitializeSystemTray() {
#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__)
  if (!ui_) {
    return;
  }
  auto show_window = [this] { ShowMainWindow(); };
  auto hide_window = [this] {
    if (ui_) {
      ui_->main->hide();
    }
  };
  auto open_settings = [this, show_window] {
    if (!ui_) {
      return;
    }
    show_window();
    ui_->main->set_settings_open(false);
    ui_->main->set_sidebar_tab(4);
    ResetSettingsUi();
  };
  auto exit_app = [this] {
    exit_ = true;
  };
#if _WIN32
  ui_->tray = std::make_unique<WinTray>(
      std::move(show_window), std::move(hide_window),
      std::move(open_settings), std::move(exit_app), LoadSlintTrayIcon(),
      L"YunDesk", localization_language_index_);
#elif defined(__APPLE__)
  ui_->tray = std::make_unique<MacTray>(
      std::move(show_window), std::move(hide_window), std::move(open_settings),
      std::move(exit_app), "YunDesk", localization_language_index_);
#elif defined(__OHOS__)
  ui_->tray = std::make_unique<HarmonyTray>(
      std::move(show_window), std::move(hide_window), std::move(open_settings),
      std::move(exit_app), "YunDesk", localization_language_index_);
#elif (defined(__linux__) && !defined(__OHOS__))
  ui_->tray = std::make_unique<LinuxTray>(
      std::move(show_window), std::move(hide_window),
      std::move(open_settings), std::move(exit_app), "YunDesk",
      localization_language_index_);
#endif
#if defined(_WIN32) || defined(__APPLE__)
  ui_->capture_toolkit = std::make_unique<CaptureToolkit>();
  ui_->capture_toolkit->SetClipboardBorrowing(
      {[this]() { return clipboard_.BeginBorrow(); },
       [this](uint64_t handled_change) { clipboard_.EndBorrow(handled_change); }});
  ui_->capture_toolkit->Initialize(
      {}, path_manager_ ? PathUtf8(path_manager_->GetConfigPath()) : std::string());
  ApplyTranslationService();
  ui_->capture_toolkit->SetEnabled(config_center_->IsCaptureToolsEnabled());
  const auto capture_enabled = [this] {
    return ui_ && ui_->capture_toolkit && ui_->capture_toolkit->IsEnabled();
  };
  const auto trigger = [this](int mode) {
    if (!ui_ || !ui_->capture_toolkit) return;
    if (mode == static_cast<int>(CaptureMode::ScreenRecord)) {
      ui_->capture_toolkit->ToggleRecording();
    } else {
      ui_->capture_toolkit->Trigger(static_cast<CaptureMode>(mode));
    }
  };
  const auto is_recording = [this] {
    return ui_ && ui_->capture_toolkit && ui_->capture_toolkit->IsRecording();
  };
  const auto shortcut_label = [this](int mode) -> std::string {
    if (!ui_ || !ui_->capture_toolkit) return {};
    return ui_->capture_toolkit->HotkeyDisplayLabel(static_cast<CaptureMode>(mode));
  };
  const auto open_capture_settings = [this] {
    if (ui_ && ui_->capture_toolkit) ui_->capture_toolkit->ShowShortcutSettings();
  };
  const auto auto_translate = [this] {
    return ui_ && ui_->capture_toolkit && ui_->capture_toolkit->AutoTranslateSelection();
  };
  const auto set_auto_translate = [this](bool enabled) {
    if (ui_ && ui_->capture_toolkit) ui_->capture_toolkit->SetAutoTranslateSelection(enabled);
  };
#if defined(_WIN32)
  ui_->tray->SetCaptureActions({capture_enabled, trigger, is_recording, shortcut_label,
                                open_capture_settings, auto_translate, set_auto_translate});
#else
  ui_->tray->SetCaptureActions(trigger, is_recording, shortcut_label, open_capture_settings,
                               auto_translate, set_auto_translate, capture_enabled);
#endif
#endif
#endif
}

namespace {
constexpr char kTranslationKeyName[] = "CrossDesk/TranslationModel";
}  // namespace

void GuiApplication::ConnectCaptureSettings() {
#if defined(_WIN32) || defined(__APPLE__)
  using Purpose = credential_store::Purpose;
  for (auto* win : {&ui_->main, &ui_->wall}) {
    const auto& settings = (*win)->global<ui::CaptureSettings>();
    settings.set_available(true);
#if defined(_WIN32)
    settings.set_windows(true);
#endif
    settings.set_system_translation(CaptureToolkit::HasSystemTranslation());
    settings.on_action([this](int mode) {
      if (!ui_ || !ui_->capture_toolkit) return;
      if (mode == static_cast<int>(CaptureMode::ScreenRecord)) {
        ui_->capture_toolkit->ToggleRecording();
      } else {
        ui_->capture_toolkit->Trigger(static_cast<CaptureMode>(mode));
      }
    });
    settings.on_open_shortcuts([this] {
      if (ui_ && ui_->capture_toolkit) ui_->capture_toolkit->ShowShortcutSettings();
    });
    settings.on_enabled_changed([this](bool enabled) {
      if (!ui_ || !ui_->capture_toolkit) return;
      if (config_center_->SetCaptureToolsEnabled(enabled) == 0) {
        ApplyTranslationService();
        ui_->capture_toolkit->SetEnabled(enabled);
      } else {
        LOG_WARN("The switch of the capture tools could not be saved");
      }
      SyncCaptureSettings();
    });

    // The window asks and is told; `win` lives as long as the interface.
    const auto typed = [this, win] {
      const auto& fields = (*win)->global<ui::CaptureSettings>();
      capture::TranslationSettings chosen;
      chosen.source = static_cast<capture::TranslationSource>(std::clamp(fields.get_source(), 0, 2));
      chosen.model = {std::string(fields.get_url()), std::string(fields.get_key()), std::string(fields.get_model())};
      if (chosen.model.key.empty()) {
        credential_store::Secret saved;
        // Only for the address it was saved for.
        if (chosen.model.url == config_center_->GetTranslationService().model_url &&
            credential_store::Load(Purpose::TranslationModel, kTranslationKeyName, saved)) {
          chosen.model.key = saved.text;
        }
      }
      return chosen;
    };
    const auto tell = [this, win](bool good, const std::string& message) {
      if (!ui_) return;
      const auto& fields = (*win)->global<ui::CaptureSettings>();
      fields.set_busy(false);
      fields.set_message_good(good);
      fields.set_message(UiText(message));
    };
    settings.on_open_dialog([this, win] {
      const auto& fields = (*win)->global<ui::CaptureSettings>();
      const auto& saved = config_center_->GetTranslationService();
      fields.set_source(static_cast<int>(capture::ParseTranslationSource(saved.source)));
      fields.set_url(UiText(saved.model_url));
      fields.set_model(UiText(saved.model_name));
      fields.set_key("");
      bool missing = false;
      credential_store::Secret key;
      fields.set_key_saved(credential_store::Load(Purpose::TranslationModel, kTranslationKeyName, key, &missing));
      fields.set_models(std::make_shared<slint::VectorModel<slint::SharedString>>());
      fields.set_message("");
      fields.set_busy(false);
    });
    settings.on_test([this, win, typed, tell] {
      if (!ui_ || !ui_->capture_toolkit) return;
      tell(true, localization::Tr("正在测试…"));
      (*win)->global<ui::CaptureSettings>().set_busy(true);
      ui_->capture_toolkit->TestTranslation(typed(), [tell](bool good, const std::string& message) {
        tell(good, good ? localization::Tr("连接正常：{0}", {message}) : message);
      });
    });
    settings.on_list_models([this, win, typed, tell] {
      if (!ui_ || !ui_->capture_toolkit) return;
      tell(true, localization::Tr("正在测试…"));
      (*win)->global<ui::CaptureSettings>().set_busy(true);
      ui_->capture_toolkit->ListTranslationModels(
          typed().model, [this, win, tell](const std::vector<std::string>& models, const std::string& error) {
            if (!ui_) return;
            std::vector<slint::SharedString> names;
            for (const auto& model : models) names.push_back(UiText(model));
            (*win)->global<ui::CaptureSettings>().set_models(
                std::make_shared<slint::VectorModel<slint::SharedString>>(std::move(names)));
            tell(error.empty(), error.empty()
                ? localization::Tr("已找到 {0} 个模型，请在下面选择", {std::to_string(models.size())}) : error);
          });
    });
    settings.on_download_system_translation([this] {
      if (ui_ && ui_->capture_toolkit) ui_->capture_toolkit->DownloadSystemTranslation();
    });
    settings.on_save([this, win, tell]() -> bool {
      const auto& fields = (*win)->global<ui::CaptureSettings>();
      const auto source = static_cast<capture::TranslationSource>(std::clamp(fields.get_source(), 0, 2));
      ConfigCenter::TranslationService service = config_center_->GetTranslationService();
      const std::string old_url = service.model_url;
      service.source = capture::TranslationSourceName(source);
      if (source == capture::TranslationSource::Model) {
        service.model_url = std::string(fields.get_url());
        service.model_name = std::string(fields.get_model());
        std::string problem;
        if (capture::ModelAddress(service.model_url, "models", &problem).empty()) {
          tell(false, problem);
          return false;
        }
        if (service.model_name.empty()) {
          tell(false, localization::Tr("请填写大模型的模型名称"));
          return false;
        }
        credential_store::Secret key;
        key.text = std::string(fields.get_key());
        // A key belongs to its service and must not go to another one.
        const bool stored = !key.text.empty()
            ? credential_store::Save(Purpose::TranslationModel, kTranslationKeyName, key)
            : service.model_url == old_url ||
                  credential_store::Remove(Purpose::TranslationModel, kTranslationKeyName);
        if (!stored) {
          tell(false, localization::Tr("无法保存 API Key，请重试"));
          return false;
        }
      }
      if (config_center_->SetTranslationService(service) != 0) {
        tell(false, localization::Tr("保存失败"));
        return false;
      }
      ApplyTranslationService();
      SyncCaptureSettings();
      return true;
    });
  }
  SyncCaptureSettings();
#endif
}

namespace {
slint::Image DecodeClipPicture(const std::string& jpeg) {
  int width = 0, height = 0, channels = 0;
  const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
      jpeg.empty() ? nullptr
                   : stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(jpeg.data()),
                                           static_cast<int>(jpeg.size()), &width, &height,
                                           &channels, 4),
      stbi_image_free);
  if (!pixels || width <= 0 || height <= 0 || width > 1024 || height > 1024) return {};
  slint::SharedPixelBuffer<slint::Rgba8Pixel> buffer(width, height);
  std::memcpy(buffer.begin(), pixels.get(), static_cast<size_t>(width) * height * 4);
  return slint::Image(buffer);
}
bool ClipReady(const ClipSyncController::Card& card) {
  return !card.waiting &&
         (!card.transfer || card.transfer->state == clipsync::Transfer::State::Completed);
}
bool ClipReceiving(const ClipSyncController::Card& card) {
  using State = clipsync::Transfer::State;
  return card.transfer &&
         (card.transfer->state == State::Receiving || card.transfer->state == State::Waiting ||
          card.transfer->state == State::Paused);
}
}  // namespace

void GuiApplication::ConnectClipSync() {
  for (auto* win : {&ui_->main, &ui_->wall}) {
    const auto& sync = (*win)->global<ui::ClipSync>();
    sync.set_available(true);
#if defined(_WIN32) || defined(__APPLE__)
    sync.set_has_recordings(true);
#endif
    const auto change = [this](const std::function<void(ClipSyncOptions&)>& edit) {
      auto options = clip_sync_.options();
      edit(options);
      options.asked = true;
      if (!clip_sync_.SetOptions(options)) LOG_WARN("The clipboard sync settings were not saved");
      ui_->clip_revision = UINT64_MAX;
    };
    sync.on_enabled_changed([change](bool enabled) {
      change([enabled](ClipSyncOptions& options) { options.enabled = enabled; });
    });
    sync.on_answer_offer([change](bool enabled) {
      change([enabled](ClipSyncOptions& options) { options.enabled = enabled; });
    });
    sync.on_pause([this](bool pause) {
      if (pause) clip_sync_.Pause(60);
      else clip_sync_.Resume();
    });
    sync.on_options_changed([this, win, change] {
      const auto& fields = (*win)->global<ui::ClipSync>();
      change([&](ClipSyncOptions& options) {
        options.text = fields.get_text();
        options.images = fields.get_images();
        options.files = fields.get_files();
        options.previews = fields.get_previews();
        options.copy_recordings = fields.get_recordings();
        if (clip_sync_.OtherNetworksAvailable())
          options.other_networks = fields.get_other_networks();
        options.fetch_files = fields.get_fetch() == 0   ? UINT64_MAX
                              : fields.get_fetch() == 1 ? 256ull << 20
                                                        : 0;
      });
    });
    const auto service = [this] { return clip_sync_.service(); };
    sync.on_device_enabled([service](slint::SharedString key, bool enabled) {
      if (service()) service()->SetDeviceEnabled(std::string(key), enabled);
    });
    sync.on_confirm_device([service](slint::SharedString key) {
      if (service()) service()->ConfirmDevice(std::string(key));
    });
    sync.on_unpair([service](slint::SharedString key) {
      if (service()) service()->Unpair(std::string(key));
    });
    sync.on_set_pairing([service](bool open) {
      if (!service()) return;
      if (!open) service()->ConfirmPairing(false);
      service()->SetPairingOpen(open);
      if (open) service()->Retry();
    });
    sync.on_pair_with([service](slint::SharedString instance) {
      if (service()) service()->PairWith(std::string(instance));
    });
    sync.on_answer_digits([service](bool same) {
      if (service()) service()->ConfirmPairing(same);
    });
    sync.on_add_address([this, change](slint::SharedString text) {
      std::string address;
      unsigned port = 0;
      if (!clipsync::ParseEndpoint(std::string(text), address, port)) return false;
      // Without a port, look at all that the other device may have chosen.
      const bool any = !std::string_view(text).ends_with(":" + std::to_string(port)) &&
                       port == clipsync::TlsNetwork::kDefaultPort;
      change([&](ClipSyncOptions& options) {
        for (unsigned i = any ? clipsync::TlsNetwork::kPorts : 1; i-- > 0;) {
          const auto endpoint = clipsync::FormatEndpoint(address, port + i);
          std::erase(options.addresses, endpoint);
          options.addresses.push_back(endpoint);
        }
        while (options.addresses.size() > 64) options.addresses.erase(options.addresses.begin());
      });
      return true;
    });
    sync.on_download([service](slint::SharedString item) {
      if (service()) service()->Fetch(std::string(item));
    });
    sync.on_cancel([service](slint::SharedString item) {
      if (service()) service()->Cancel(std::string(item));
    });
    sync.on_open([this](slint::SharedString item) { OpenClipItem(std::string(item)); });
    sync.on_reset_save_dir([change] {
      change([](ClipSyncOptions& options) { options.save_dir.clear(); });
    });
    sync.on_browse_save_dir([this, win, change] {
      const std::string title =
          localization_language_index_ == 0 ? "选择跨设备复制文件默认保存目录"
                                            : "Choose default save folder for clipboard files";
      const std::string initial = clip_sync_.options().save_dir;
#if _WIN32
      if (exit_ || ui_->file_dialog_open) return;
      const HWND owner = (*win)->window().win32_hwnd();
      if (!owner) return;
      try {
        std::stop_source stop;
        std::packaged_task<std::string()> select(
            [owner, title, initial, token = stop.get_token()] {
              return ChooseWindowsFolder(owner, title, initial, token);
            });
        auto result = select.get_future();
        std::thread(std::move(select)).detach();
        ui_->receive_folder_dialog.emplace((*win)->get_gallery_mode(), true,
                                           std::move(stop), std::move(result));
        ui_->file_dialog_open = true;
      } catch (const std::system_error& error) {
        LOG_WARN("Failed to start the Windows clipboard save folder picker: {}", error.what());
      }
#elif defined(__APPLE__)
      if (exit_ || ui_->file_dialog_open) return;
      std::weak_ptr<void> lifetime = ui_->file_dialog_lifetime;
      ui_->file_dialog_open = true;
      OpenNativeFolderDialog(
          title, initial, [this, lifetime, change](std::string folder) {
            if (lifetime.expired()) return;
            ui_->file_dialog_open = false;
            if (!exit_ && !folder.empty()) {
              change([folder = std::move(folder)](ClipSyncOptions& options) {
                options.save_dir = folder;
              });
            }
          });
#else
      const char* folder = tinyfd_selectFolderDialog(
          title.c_str(), initial.empty() ? nullptr : initial.c_str());
      if (folder && *folder) {
        std::string chosen(folder);
        change([chosen = std::move(chosen)](ClipSyncOptions& options) {
          options.save_dir = chosen;
        });
      }
#endif
    });
  }
  ui_->clip_card = CreateClipCard(
      [this](const std::string& item) {
        for (const auto& card : clip_sync_.cards()) {
          if (card.item.id != item || !clip_sync_.service()) continue;
          if (ClipReceiving(card)) clip_sync_.service()->Cancel(item);
          else if (card.waiting) clip_sync_.service()->Fetch(item);
          else OpenClipItem(item);
          return;
        }
      },
      [this](const std::string& item) {
        ui_->clip_card_closed = item;
        ui_->clip_notice_until = {};
        ui_->clip_card->Hide();
      });
  capture::RecordingReady::Set([this](const std::string& path, bool edited) {
    slint::invoke_from_event_loop([this, path, edited] {
      if (ui_ && clip_sync_.options().enabled && clip_sync_.options().copy_recordings)
        clip_sync_.CopyRecording(path, edited);
    });
  });
}

void GuiApplication::OpenClipItem(const std::string& item) {
  for (const auto& card : clip_sync_.cards()) {
    if (card.item.id != item || card.files.empty()) continue;
    const auto path = PathUtf8(card.files.front());
#if defined(_WIN32)
    const std::string url = "file:///" + path;
#else
    const std::string url = "file://" + path;
#endif
    std::string encoded;
    for (const unsigned char c : url) {
      static constexpr char kHex[] = "0123456789ABCDEF";
      if (std::isalnum(c) || std::strchr("-_.~/:", c)) encoded += static_cast<char>(c == '\\' ? '/' : c);
      else if (c == '\\') encoded += '/';
      else (encoded += '%', encoded += kHex[c >> 4], encoded += kHex[c & 15]);
    }
    if (!SDL_OpenURL(encoded.c_str())) LOG_WARN("Cannot open a received file: {}", SDL_GetError());
    return;
  }
}

void GuiApplication::SyncClipSyncUi() {
  using State = clipsync::DeviceStatus::State;
  using clipsync::Transfer;
  if (!ui_) return;
  const auto now = std::chrono::steady_clock::now();
  const int language = localization_language_index_;
  const auto tr = [language](const char* text) { return localization::Literal(text, language); };
  const auto tr1 = [language](const char* text, const std::string& value) {
    return localization::Format(text, language, {value});
  };
  const auto& options = clip_sync_.options();

  const auto title = [&](const clipsync::Item& item) -> std::string {
    if (item.kind == clipsync::Kind::Text) return item.preview.text;
    if (item.kind == clipsync::Kind::Image) {
      std::string text = tr("图片");
      if (item.preview.width)
        text += " " + std::to_string(item.preview.width) + "×" + std::to_string(item.preview.height);
      return text;
    }
    if (item.preview.names.size() == 1) return item.preview.names[0];
    return tr1("{0} 个文件", std::to_string(std::max<size_t>(item.count, item.preview.names.size())));
  };
  const auto detail = [&](const ClipSyncController::Card& card) -> std::string {
    const auto& item = card.item;
    if (card.transfer && card.transfer->state == Transfer::State::Failed)
      return tr(card.transfer->error == Transfer::Error::NoSpace
                    ? "磁盘空间不足"
                    : "接收失败，对方可能已离线或文件已改动");
    if (ClipReceiving(card)) {
      const auto percent = card.transfer->total
                               ? card.transfer->done * 100 / card.transfer->total : 0;
      return tr1("正在接收 {0}", std::to_string(percent) + "%") + " · " +
             SessionChatController::FormatSize(item.size);
    }
    std::string text = tr1("来自 {0}", card.device);
    if (item.preview.duration_ms) {
      const auto seconds = item.preview.duration_ms / 1000;
      char length[32];
      std::snprintf(length, sizeof(length), "%d:%02d", static_cast<int>(seconds / 60),
                    static_cast<int>(seconds % 60));
      text += std::string(" · ") + length;
    }
    if (item.kind != clipsync::Kind::Text)
      text += " · " + SessionChatController::FormatSize(item.size);
    return text;
  };

  // The card. It follows every transfer, so it is not tied to the revision.
  for (auto& notice : clip_sync_.TakeNotices()) {
    ui_->clip_notice = std::move(notice);
    ui_->clip_notice_until = now + 6s;
  }
  if (ui_->clip_card) {
    ClipCardView view;
    if (now < ui_->clip_notice_until) {
      using Kind = ClipSyncController::Notice::Kind;
      const auto& notice = ui_->clip_notice;
      view.id = "notice";
      view.title = tr("跨设备复制粘贴");
      view.detail = notice.kind == Kind::Joined ? tr1("{0} 已加入跨设备复制粘贴", notice.device)
          : notice.kind == Kind::KeyChanged ? tr1("{0} 的密钥变了，已停止与它同步", notice.device)
          : tr1("有 {0} 个项目没有复制：快捷方式或没有读取权限", std::to_string(notice.count));
    } else if (options.previews && !clip_sync_.cards().empty()) {
      const auto& card = clip_sync_.cards().front();
      const bool active = ClipReceiving(card);
      const auto age = now - card.changed;
      // Small transfers are over before anybody could read about them.
      const bool show = card.item.kind != clipsync::Kind::Text &&
                        card.item.id != ui_->clip_card_closed &&
                        (active ? age > 300ms : age < (card.waiting ? 10s : 4s));
      if (show || (ui_->clip_card->Hovered() && card.item.id != ui_->clip_card_closed)) {
        view.id = card.item.id;
        view.title = title(card.item);
        view.detail = detail(card);
        if (ClipReady(card)) view.detail += std::string(" · ") + tr("可以直接粘贴了");
        view.thumbnail = card.item.preview.thumbnail;
        if (active && card.transfer->total)
          view.progress = static_cast<double>(card.transfer->done) / card.transfer->total;
        view.button = tr(active ? "取消" : card.waiting ? "下载" : card.files.empty() ? "" : "打开");
      }
    }
    if (view.id.empty()) ui_->clip_card->Hide();
    else ui_->clip_card->Show(view);
  }

  // Asked once, as soon as there is another device to share with.
  if (!options.enabled && !options.asked && public_account_ && public_account_->IsSignedIn() &&
      ui_->main->window().is_visible() && !ui_->main->global<ui::ClipSync>().get_offer_open()) {
    size_t others = 0;
    const auto own = public_account_->LocalDeviceKey();
    for (const auto& device : public_account_->CloudDevices())
      if (device.device_key.rfind("saved-", 0) != 0 && device.device_key != own) ++others;
    if (others) {
      const auto& sync = ui_->main->global<ui::ClipSync>();
      sync.set_offer_count(UiText(std::to_string(others)));
      sync.set_offer_open(true);
    }
  }

  const bool other_networks = clip_sync_.OtherNetworksAvailable();  // Depends on the server.
  const auto revision =
      (clip_sync_.revision() * 64 + static_cast<uint64_t>(language)) * 2 + other_networks;
  if (revision == ui_->clip_revision) return;
  ui_->clip_revision = revision;

  std::vector<ui::ClipSyncDevice> devices;
  size_t linked = 0;
  for (const auto& status : clip_sync_.devices()) {
    ui::ClipSyncDevice row;
    row.key = UiText(status.device.key);
    row.name = UiText(status.device.name.empty() ? "YunDesk" : status.device.name);
    row.enabled = status.device.enabled;
    row.paired = status.device.relation == clipsync::Relation::Paired;
    row.confirm = status.state == State::KeyChanged;
    row.tone = status.state == State::Linked ? 1
               : status.state == State::KeyChanged || status.state == State::AccountUnreachable ? 2 : 0;
    linked += status.state == State::Linked;
    row.status = UiText(tr(status.state == State::Linked
                               ? status.across_networks ? "已连接（不同网络）" : "已连接"
                           : status.state == State::Off        ? "已关闭同步"
                           : status.state == State::KeyChanged ? "密钥已变化，请确认是不是你的设备"
                           : status.state == State::Background ? "手机在后台，打开 YunDesk 后同步"
                           : status.state == State::Connecting ? "正在连接…"
                           : status.state == State::AccountUnreachable ? "连不上账号服务"
                           : status.state == State::NoDirectPath
                               ? "不在同一网络，这两个网络之间无法直连"
                                                               : "未找到，可能不在同一网络"));
    devices.push_back(std::move(row));
  }
  std::vector<ui::ClipSyncNearby> nearby;
  const auto& pairing = clip_sync_.pairing();
  for (const auto& candidate : pairing.nearby)
    nearby.push_back({UiText(candidate.instance), UiText(candidate.name)});
  std::vector<ui::ClipSyncItem> items;
  std::map<std::string, slint::Image> pictures;
  for (const auto& card : clip_sync_.cards()) {
    ui::ClipSyncItem row;
    const auto& id = card.item.id;
    const auto known = ui_->clip_pictures.find(id);
    pictures[id] = known != ui_->clip_pictures.end() ? known->second
                                                     : DecodeClipPicture(card.item.preview.thumbnail);
    row.id = UiText(id);
    row.title = UiText(title(card.item));
    row.detail = UiText(detail(card));
    row.picture = pictures[id];
    row.download = card.waiting;
    row.receiving = ClipReceiving(card);
    row.can_open = ClipReady(card) && !card.files.empty();
    items.push_back(std::move(row));
  }
  ui_->clip_pictures = std::move(pictures);

  const bool unlisted = ui_->clip_unlisted_since != std::chrono::steady_clock::time_point{} &&
                        now - ui_->clip_unlisted_since > 2min;
  const std::string status = clip_sync_.Paused() ? tr("已暂停")
      : linked ? tr1("已连接 {0} 台设备", std::to_string(linked))
      : clip_sync_.NetworkRefused()
          ? tr("系统没有允许 YunDesk 使用本地网络，请在系统设置的“隐私与安全性”里打开")
      : unlisted ? tr("账号服务暂不支持自动识别，请先配对") : tr("没有已连接的设备");
  using SignIn = clipsync::Carrier::SignIn;
  const std::string network_note =
      !other_networks ? std::string{}
      : clip_sync_.SignInState() == SignIn::Unreachable
          ? tr("暂时连不上服务器，稍后会自动重试")
      : clip_sync_.SignInState() == SignIn::Refused
          ? tr("服务器没有接受剪贴板同步的登录，稍后会自动重试")
      : clip_sync_.OfficialAllowed() && IsUsingOfficialPublicService()
          ? tr("设备不在同一个网络时也能同步：能直连就直连，连不上时经官方服务器中转，内容端到端加密。两台设备要先在同一个网络里连上一次。")
          : std::string{};
  for (auto* win : {&ui_->main, &ui_->wall}) {
    const auto& sync = (*win)->global<ui::ClipSync>();
    sync.set_other_networks_note(UiText(network_note));
    sync.set_enabled(options.enabled);
    sync.set_paused(clip_sync_.Paused());
    sync.set_status(UiText(status));
    sync.set_text(options.text);
    sync.set_images(options.images);
    sync.set_files(options.files);
    sync.set_previews(options.previews);
    sync.set_recordings(options.copy_recordings);
    sync.set_other_networks(options.other_networks && other_networks);
    sync.set_other_networks_available(other_networks);
    sync.set_fetch(options.fetch_files == 0 ? 2 : options.fetch_files == UINT64_MAX ? 0 : 1);
    const bool zh = localization_language_index_ == 0;
    sync.set_save_dir(UiText(options.save_dir));
    sync.set_save_dir_label(UiText(zh ? "默认保存目录" : "Default save folder"));
    sync.set_save_dir_placeholder(UiText(zh ? "默认（应用缓存目录）" : "Default (app cache)"));
    sync.set_save_dir_browse(UiText(zh ? "选择…" : "Browse…"));
    sync.set_save_dir_reset(UiText(zh ? "恢复默认" : "Reset"));
    sync.set_devices(std::make_shared<slint::VectorModel<ui::ClipSyncDevice>>(devices));
    sync.set_nearby(std::make_shared<slint::VectorModel<ui::ClipSyncNearby>>(nearby));
    sync.set_items(std::make_shared<slint::VectorModel<ui::ClipSyncItem>>(items));
    sync.set_pairing(pairing.open);
    sync.set_digits(UiText(pairing.digits));
    sync.set_peer(UiText(pairing.peer_name));
    sync.set_confirmed(pairing.confirmed);
  }
}

void GuiApplication::SyncCaptureSettings() {
#if defined(_WIN32) || defined(__APPLE__)
  for (auto* win : {&ui_->main, &ui_->wall}) {
    const auto& settings = (*win)->global<ui::CaptureSettings>();
    settings.set_enabled(config_center_->IsCaptureToolsEnabled());
    settings.set_saved_source(
        static_cast<int>(capture::ParseTranslationSource(config_center_->GetTranslationService().source)));
  }
#endif
}

void GuiApplication::ApplyTranslationService() {
#if defined(_WIN32) || defined(__APPLE__)
  if (!ui_ || !ui_->capture_toolkit) return;
  const auto& saved = config_center_->GetTranslationService();
  capture::TranslationSettings settings;
  settings.source = capture::ParseTranslationSource(saved.source);
  settings.model.url = saved.model_url;
  settings.model.model = saved.model_name;
  // The password store is left alone while nobody translates.
  if (settings.source == capture::TranslationSource::Model && config_center_->IsCaptureToolsEnabled()) {
    credential_store::Secret key;
    if (credential_store::Load(credential_store::Purpose::TranslationModel, kTranslationKeyName, key)) {
      settings.model.key = key.text;
    }
  }
  ui_->capture_toolkit->SetTranslation(settings);
#endif
}

bool GuiApplication::MinimizeMainWindowToTray() {
  if (!ui_) {
    return false;
  }
#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__)
  return ui_->tray && ui_->tray->MinimizeToTray();
#else
  return false;
#endif
}

void GuiApplication::ResetSettingsUi(bool gallery_window) {
  if (!ui_) {
    return;
  }
#if _WIN32
  if (ui_->receive_folder_dialog &&
      ui_->receive_folder_dialog->gallery == gallery_window) {
    CancelReceiveFolderDialog();
  }
#endif
  auto& main = ui_->Window(gallery_window);
  main->set_language_index(language_button_value_);
  main->set_slint_backend_index(static_cast<int>(config_center_->GetSlintBackend()));
  main->set_codec_index(video_encode_format_button_value_);
  main->set_ip_direct_enabled_draft(config_center_->IsIpDirectEnabled());
  main->set_ip_only_draft(config_center_->IsIpDirectOnly());
  main->set_can_change_ip_only(CanChangeIpOnlyPolicy());
  main->set_settings_save_error("");
  try {
    bool listen_all = true;
    if (lan_) {
      listen_all = lan_->identity().listen_all();
    } else {
      const auto directory = path_manager_->GetConfigPath() / "lan";
      if (std::filesystem::exists(directory / "identity.json")) {
        lan::Identity identity(directory);
        identity.Load();
        listen_all = identity.listen_all();
      }
    }
    main->set_lan_listen_all(listen_all);
    main->set_lan_listen_all_draft(listen_all);
  } catch (const std::exception& error) {
    main->set_settings_save_error(
        main->global<ui::LanStrings>().invoke_error_message(UiText(error.what())));
  }
  main->set_force_relay_enabled(config_center_->IsForceRelay());
  main->set_disable_relay_enabled(config_center_->GetTurnMode() == ConfigCenter::TURN_MODE::DISABLED);
  main->set_ip_protocol_index(static_cast<int>(config_center_->GetIpProtocolMode()));
  {
    const auto ip_mode = config_center_->GetIpProtocolMode();
    const char* mode_str = ip_mode == ConfigCenter::IP_PROTOCOL_MODE::IPV4_ONLY ? "ipv4"
                         : ip_mode == ConfigCenter::IP_PROTOCOL_MODE::IPV6_ONLY ? "ipv6" : "auto";
#ifdef _WIN32
    _putenv_s("YUNDESK_IP_MODE", mode_str);
#else
    setenv("YUNDESK_IP_MODE", mode_str, 1);
#endif
  }
  main->set_self_hosted_enabled(enable_self_hosted_);
#ifdef _WIN32
  // The machine setting can also be changed by the CLI or another admin.
  enable_autostart_ = config_center_->IsEnableAutostart();
  main->set_vb_cable_setup_visible(true);
#endif
  main->set_autostart_enabled(enable_autostart_);
#if defined(__OHOS__)
  main->set_autostart_system_managed(true);
#endif
  main->set_daemon_enabled(enable_daemon_);
  main->set_save_remote_previews(config_center_->IsSaveRemotePreviews());
  main->set_desktop_realtime_rate_control(config_center_->IsDesktopRealtimeRateControlEnabled());
  main->set_clipboard_sync_enabled(config_center_->IsClipboardSyncEnabled());
  main->set_use_remote_cursor(config_center_->UseRemoteCursor());
  main->set_pause_video_when_minimized(config_center_->IsPauseVideoWhenMinimized());
  main->set_mute_local_audio_available(SpeakerCapturer::SupportsMutedOutput());
  main->set_mute_local_audio(config_center_->IsMuteLocalAudio());
  main->set_privacy_on_connect_enabled(
      config_center_->IsEnablePrivacyScreen());
  main->set_privacy_local_unlock_allowed(config_center_->IsPrivacyLocalUnlockAllowed());
#ifdef __APPLE__
  main->set_auto_virtual_display_available(true);
  main->set_auto_virtual_display(config_center_->IsAutoVirtualDisplay());
  main->set_immersive_fullscreen_available(true);
  main->set_immersive_fullscreen(config_center_->IsMacosImmersiveFullscreenEnabled());
#endif
  main->set_swap_macos_ctrl_cmd_available(MacosModifierSwap::kSupported);
  main->set_swap_macos_ctrl_cmd(config_center_->IsSwapMacosCtrlCmd());
  main->invoke_sync_swap_macos_ctrl_cmd(main->get_swap_macos_ctrl_cmd());
  main->set_lock_on_disconnect_enabled(config_center_->IsLockOnDisconnect());
  main->set_trusted_devices_only(config_center_->IsTrustedDevicesOnly());
#if defined(_WIN32) || defined(__APPLE__) || (defined(__linux__) && !defined(__OHOS__))
  main->set_privacy_setting_available(true);
  const auto mode = config_center_->GetPrivacyScreenMode();
  const auto& modes = kPrivacyScreenModes;
  const auto selected = std::find(std::begin(modes), std::end(modes), mode);
  main->set_privacy_mode_index(selected == std::end(modes) ? 0 : static_cast<int>(selected - modes));
  main->set_lock_on_disconnect_available(true);
#else
  main->set_privacy_setting_available(false);
  main->set_lock_on_disconnect_available(false);
#endif
#if defined(__OHOS__)
  // The sandbox default is not the system desktop. Show the actual receive
  // location until a public directory has been selected and authorized.
  main->set_file_save_path(UiText(file_transfer_save_path_buf_[0]
      ? std::string(file_transfer_save_path_buf_)
      : FileReceiver().OutputDir().string()));
#else
  main->set_file_save_path(file_transfer_save_path_buf_);
#endif
  main->set_signaling_proxy(UiText(config_center_->GetSignalingProxy()));
  main->set_server_host(signal_server_ip_self_);
  main->set_server_port(signal_server_port_self_);
  main->set_self_host_settings_error("");
  main->set_gallery_resolution_index(ui_->gallery.stream_settings.resolution);
  main->set_gallery_frame_rate_index(ui_->gallery.stream_settings.FrameRateIndex());
  main->set_gallery_resolution_draft(ui_->gallery.stream_settings.resolution);
  main->set_gallery_frame_rate_draft(ui_->gallery.stream_settings.FrameRateIndex());
  main->set_gallery_bandwidth_index(ui_->gallery.stream_settings.BandwidthIndex());
  main->set_gallery_bandwidth_draft(ui_->gallery.stream_settings.BandwidthIndex());
  main->set_gallery_settings_error("");
}

void GuiApplication::BindMainCallbacks(bool gallery_window) {
  auto* main = ui_->Window(gallery_window).operator->();
  main->on_gallery_pointer([this, main](slint::PointerEventButton button,
                                 slint::PointerEventKind kind, float x,
                                 float y) {
    if (!ui_->gallery_control_id.empty() && !ui_->gallery_transition.Active())
      SendPointerInput(static_cast<int>(button), static_cast<int>(kind), x, y,
                       main->get_gallery_pointer_shift());
  });
  main->on_gallery_scroll([this, main](float dx, float dy, float x, float y) {
    if (!ui_->gallery_control_id.empty() && !ui_->gallery_transition.Active())
      SendScrollInput(dx, dy, x, y, main->get_gallery_pointer_shift(),
                      IsPreciseScrollEvent(main->window()));
  });
  main->on_gallery_key([this](slint::SharedString text, bool pressed,
                             bool ctrl, bool alt, bool shift, bool meta) {
    if (!ui_->gallery_control_id.empty() && !ui_->gallery_transition.Active())
      SendKeyInput(std::string(text), pressed, ctrl, alt, shift, meta);
  });
  main->on_open_gallery([this] { ShowGalleryWindow(); });
  main->on_connection_mode_changed([this, main](bool lan_mode) {
    if (!IdConnectionsAllowed()) return;
    const auto mode = lan_mode ? ConfigCenter::CONNECTION_MODE::DIRECT_IP
                               : ConfigCenter::CONNECTION_MODE::DEVICE_ID;
    if (config_center_->SetConnectionMode(mode) != 0) {
      LOG_WARN("Could not save connection mode preference");
      main->set_offline_warning(UiText(
          localization::Literal("无法保存连接模式，下次启动可能不会恢复当前模式。", localization_language_index_)));
    }
  });
  main->on_toggle_gallery_fullscreen(
      [this] { ToggleGalleryFullscreen(); });
  main->on_gallery_action(
      [this, main](slint::SharedString action, slint::SharedString value) {
        GalleryAction(std::string(action), std::string(value),
                      main->get_gallery_mode());
      });
  main->on_gallery_swap([this, main](slint::SharedString source,
                                     slint::SharedString target) {
    if (!main->get_gallery_mode()) return true;
    auto updated = ui_->gallery;
    if (!updated.SwapPositions(std::string(source), std::string(target),
                               ui_->gallery_ids))
      return true;
    if (!updated.Save(ui_->gallery_path)) return false;
    ui_->gallery = std::move(updated);
    ui_->gallery_synced = {};
    SyncGallery();
    return true;
  });
  main->on_gallery_add_device(
      [this](slint::SharedString id, slint::SharedString password,
             slint::SharedString group, bool remember) {
        return AddGalleryDevice(std::string(id), std::string(password),
                                std::string(group), remember);
      });
  main->on_gallery_add_ip(
      [this](slint::SharedString endpoint, slint::SharedString password,
             slint::SharedString group, bool remember) {
        return AddGalleryDevice(std::string(endpoint), std::string(password),
                                std::string(group), remember, true);
      });
  main->on_gallery_import_recent([this](slint::SharedString group) {
    return ImportGalleryRecent(std::string(group));
  });
  main->on_device_group_action(
      [this, main](slint::SharedString action, slint::SharedString value) {
        DeviceGroupAction(std::string(action), std::string(value),
                          main->get_gallery_mode());
      });
  main->on_device_group_save([this, main](slint::SharedString group) {
    return SaveDeviceGroups(std::string(group), main->get_gallery_mode());
  });
  main->on_recent_group_selected([this](int index) {
    if (index == 1) ui_->recent_group_filter = "";
    else if (index >= 2 && index - 2 < int(ui_->recent_filter_groups.size()))
      ui_->recent_group_filter = ui_->recent_filter_groups[index - 2];
    else ui_->recent_group_filter.reset();
    SyncMainWindow();
  });
  main->on_recent_direction_selected([this] { SyncMainWindow(); });
  main->on_rename_group(
      [this, main](slint::SharedString old_name, slint::SharedString new_name) {
        return RenameGroup(std::string(old_name), std::string(new_name),
                           main->get_gallery_mode());
      });
  main->on_delete_group([this](slint::SharedString name) {
    return DeleteGroup(std::string(name));
  });
  main->on_delete_announcement([this](slint::SharedString id,
                                          slint::SharedString revision) {
    const auto parse = [](const slint::SharedString& value)
        -> std::optional<int64_t> {
      const std::string_view text(value.data());
      int64_t number = 0;
      const auto result =
          std::from_chars(text.data(), text.data() + text.size(), number);
      if (result.ec != std::errc{} ||
          result.ptr != text.data() + text.size() || number <= 0)
        return std::nullopt;
      return number;
    };
    const auto announcement_id = parse(id);
    const auto announcement_revision = parse(revision);
    if (!announcement_id || !announcement_revision) return;
    announcements_.Dismiss(*announcement_id, *announcement_revision);
    SyncAnnouncements();
  });
  main->on_refresh_announcements([this] { announcements_.Refresh(); });
  main->on_read_all_announcements([this] {
    announcements_.ReadAll();
    SyncAnnouncements();
  });
  main->on_open_announcement_link([this](slint::SharedString link) {
    const std::string url(link);
    if (announcement_text::IsWebUrl(url)) OpenUrl(url);
  });
  main->on_load_more_announcements([this] {
    announcements_.LoadMore();
    SyncAnnouncements();
  });
  main->on_open_announcement([this](slint::SharedString id,
                                         slint::SharedString revision) {
    const auto snapshot = announcements_.Get();
    for (const auto& item : snapshot.items) {
      if (std::to_string(item["id"].get<int64_t>()) != id.data() ||
          std::to_string(item["revision"].get<int64_t>()) != revision.data())
        continue;
      ui_->announcement_selected_id = id.data();
      ui_->announcement_selected_revision = revision.data();
      ui_->announcement_version = UINT64_MAX;
      announcements_.Read(item["id"], item["revision"]);
      SyncAnnouncements();
      break;
    }
  });
  main->window().on_close_requested([this, main] {
    // Closing DeskHub disconnects its remote sessions. The connection window
    // still minimizes to the tray without terminating the application.
    if (main->get_gallery_mode()) CloseGalleryWindow();
    else MinimizeMainWindowToTray();
    return slint::CloseRequestResponse::HideWindow;
  });
  main->on_main_title_drag([this, main](int phase, float x, float y) {
    if (ui_) {
      DragWindow(ui_->Window(main->get_gallery_mode()), phase, x, y,
                 main->get_gallery_mode() ? ui_->gallery_drag : ui_->main_drag);
    }
  });
  main->on_minimize_main_window([this, main] {
    if (ui_) {
      main->window().set_minimized(true);
    }
  });
  main->on_close_main_window([this, main] {
    if (!ui_) {
      return;
    }
    if (main->get_gallery_mode()) CloseGalleryWindow();
    else MinimizeMainWindowToTray();
    main->hide();
  });
  main->on_copy_local_id([this] {
    if (client_id_[0] == '\0') return false;
    if (!SDL_SetClipboardText(client_id_)) {
      const char* sdl_err = SDL_GetError();
#ifndef __OHOS__
      if (Clipboard::SetText(client_id_)) {
        LOG_WARN("Copy local id via SDL failed ({}), succeeded via native clipboard",
                 sdl_err ? sdl_err : "unknown");
        return true;
      }
#endif
      LOG_WARN("Copy local id failed: {}", sdl_err ? sdl_err : "unknown");
      return false;
    }
    return true;
  });
  main->on_copy_share_code([this, main] {
    const std::string local_id = CompactPeerId(client_id_);
    if (!gallery::Workspace::ValidId(local_id) || !config_center_ || !public_account_) {
      main->invoke_show_share_code_notice(Localized("当前设备未就绪，请稍后重试"), true);
      return false;
    }
    const auto [self_hosted, configured_host, configured_port] =
        GetSignalServerSettings(*config_center_);
    (void)self_hosted;
    std::string host = configured_host;
    int port = configured_port;
    if (host.empty()) {
      host = kOfficialPublicSignalHost;
      port = kOfficialPublicSignalPort;
    }
    if (port <= 0 || port > 65535) {
      port = (host == kOfficialPublicSignalHost) ? 443 : 9099;
    }
    main->set_share_code_pending(true);
    public_account_->CreateCrossServerPassAsync(local_id, host, port, 600);
    return true;
  });
  main->on_copy_latest_share_code([this](slint::SharedString code) {
    const std::string raw(code);
    if (raw.empty()) return false;
    const std::string text = ShareCodeClipboardText(raw, localization_language_index_);
    if (SDL_SetClipboardText(text.c_str())) return true;
#ifndef __OHOS__
    if (Clipboard::SetText(text)) return true;
#endif
    LOG_WARN("Copy share code failed: {}", SDL_GetError());
    return false;
  });
  main->on_copy_password([this](slint::SharedString password) {
    return !password.empty() && clipboard_.SetLocalTextWithoutSync(std::string(password));
  });
  main->on_signal_reconnect_requested([this](bool register_device) {
#ifdef _WIN32
    if (DetachedHostFrontend() && service_host_in_other_session_) {
      offline_warning_text_ = localization::host_other_session[localization_language_index_];
      show_offline_warning_window_ = true;
      return;
    }
#endif
    LOG_INFO("Signal reconnect requested from the status bar");
    if (ForceSignalReconnect(register_device) != 0) {
      LOG_WARN("Signal reconnect could not be started");
      offline_warning_text_ = localization::host_reconnect_failed[localization_language_index_];
      show_offline_warning_window_ = true;
    }
  });
  main->on_toggle_password_visibility([this, main] {
    show_password_ = !show_password_;
    main->set_password_visible(show_password_);
  });
  main->on_reset_password([this, main](slint::SharedString value) {
    const std::string password(value);
    if (!main->get_lan_mode()) return RequestPasswordChange(password);
    if (!lan::ValidPassword(password)) return false;
    if (!LanAvailable()) return true;  // The initialization error is shown on the main view.
    try {
      lan_error_.clear();
      lan_->SetPassword(password);
      main->set_lan_password_pending(lan_->password_pending());
    } catch (const std::exception& error) {
      lan_error_ = error.what();
    }
    return true;
  });
  main->on_refresh_password([this] {
    const auto password = GenerateRandomPassword(password_saved_);
    if (!password) {
      LOG_ERROR("Could not generate a random password");
      offline_warning_text_ = localization::failed[localization_language_index_];
      show_offline_warning_window_ = true;
      return;
    }
    RequestPasswordChange(*password);
  });
  main->on_lan_select_address([this, main](slint::SharedString address) {
    if (!LanAvailable()) {
      main->set_lan_endpoint_error(UiText(lan_error_.empty() ? "Busy" : lan_error_));
      return false;
    }
    try {
      lan_->identity().SelectAddress(std::string(address));
      const auto port =
          UiText(std::to_string(lan_->PortFor(std::string(address))));
      main->set_lan_listener_ip(address);
      main->set_lan_listener_ipv6(std::string(address).find(':') !=
                                  std::string::npos);
      main->set_lan_listener_port(port);
      main->set_lan_local_port(port);
      main->set_lan_port_dirty(false);
      main->set_lan_endpoint_error("");
      return true;
    } catch (const std::exception& error) {
      main->set_lan_endpoint_error(UiText(error.what()));
      return false;
    }
  });
  main->on_lan_configure([this, main](slint::SharedString address,
                                      slint::SharedString port) {
    if (!LanAvailable()) {
      main->set_lan_endpoint_error(UiText(lan_error_.empty() ? "Busy" : lan_error_));
      return false;
    }
    try {
      const auto port_number = lan::ParsePort(std::string(port));
      lan_->Configure(std::string(address), port_number);
      const auto normalized_port = UiText(std::to_string(port_number));
      main->set_lan_listener_ip(address);
      main->set_lan_listener_ipv6(std::string(address).find(':') !=
                                  std::string::npos);
      main->set_lan_listener_port(normalized_port);
      main->set_lan_local_port(normalized_port);
      main->set_lan_port_dirty(false);
      lan_error_.clear();
      main->set_lan_endpoint_error("");
      return true;
    } catch (const std::exception& error) {
      main->set_lan_endpoint_error(UiText(error.what()));
      return false;
    }
  });
  main->on_lan_reset_password([this] {
    if (LanAvailable()) {
      lan_error_.clear();
      lan_->ResetPassword();
    }
  });
  main->on_lan_copy_text([this](slint::SharedString value) {
    const std::string text(value);
    if (text.empty()) return false;
    if (!SDL_SetClipboardText(text.c_str())) {
#ifndef __OHOS__
      if (Clipboard::SetText(text)) return true;
#endif
      lan_error_ = "Cannot copy text";
      return false;
    }
    return true;
  });
  main->on_lan_prepare_connect([this, main, gallery_window](slint::SharedString endpoint, bool use_saved_password) {
    if (ui_->Window(!gallery_window)->get_lan_open() || lan_connecting_)
      return UiText("Busy");
    try {
      const auto [address, port] = lan::ParseEndpoint(Trim(std::string(endpoint)), 52888);
      if (!LanAvailable()) return UiText(lan_error_.empty() ? "Busy" : lan_error_);
      lan_expected_key_.clear();
      lan_saved_password_ = false;
      main->set_lan_key_change("");
      main->set_lan_prompt_endpoint(UiText(lan::FormatEndpoint(address, port)));
      main->set_lan_remote_address(UiText(address));
      main->set_lan_remote_port(UiText(std::to_string(port)));
      main->set_lan_retry_after(lan_->RetryAfter(address, port));
      // History is newest first. Match both address and port, and only use
      // the latest matching record when an endpoint has been reused.
      for (const auto& [_, recent] : recent_connections_) {
        if (recent.lan.address != address ||
            recent.lan.port != port)
          continue;
        lan_expected_key_ = recent.lan.fingerprint;
        const auto origin = gallery_window ? Thumbnail::ConnectionOrigin::Background
                                           : Thumbnail::ConnectionOrigin::Foreground;
        const auto password = use_saved_password && recent.remember_password
            ? thumbnail_->LoadConnectionPassword(recent.remote_id, origin, lan_expected_key_) : "";
        if (!password.empty()) {
          lan_saved_password_ = true;
          main->set_lan_access_password(UiText(password));
          main->set_lan_remember_password(true);
        }
        break;
      }
      lan_error_.clear();
      main->set_lan_message("");
      return slint::SharedString{};
    } catch (const std::exception& error) {
      return UiText(error.what());
    }
  });
  main->on_lan_cancel_connect([this, main] {
    if (lan_ && lan_connecting_) lan_->Close(lan_connecting_);
    lan_connecting_.reset();
    main->set_lan_connecting(false);
    lan_error_.clear();
    main->set_lan_message("");
  });
  main->on_lan_connect([this, main](slint::SharedString address,
                              slint::SharedString port,
                              slint::SharedString password, bool remember) {
    try {
      ConnectLan(std::string(address), lan::ParsePort(std::string(port)),
                 std::string(password), remember, main->get_gallery_mode());
      if (lan_connecting_) main->set_lan_key_change("");
    } catch (const std::exception& error) {
      lan_error_ = error.what();
    }
    main->set_lan_connecting(lan_connecting_ != nullptr);
    main->set_lan_message(UiText(lan_error_));
  });
  main->on_connect_requested(
      [this](slint::SharedString id) { ConnectFromUi(std::string(id)); });
  main->on_terminal_connect_requested(
      [this](slint::SharedString id) { ConnectTerminalFromUi(std::string(id)); });
  main->on_format_remote_id([](slint::SharedString value) {
    return UiText(FormatRemotePeerIdInput(std::string_view(value)));
  });
  main->on_recent_connect(
      [this](slint::SharedString id) { ConnectFromUi(std::string(id)); });
  main->on_recent_terminal_connect(
      [this](slint::SharedString id) { ConnectTerminalFromUi(std::string(id)); });
  main->on_recent_disconnect([this](slint::SharedString id) {
    const std::string remote_id(id);
    if (auto props = FindRemoteSession(remote_id);
        props && props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
        !props->closing_) {
      DisconnectSession(props->remote_id_);
      SyncMainWindow();
    }
  });
  main->on_recent_edit_alias(
      [this](slint::SharedString id, slint::SharedString alias) {
        const std::string remote_id(id);
        const std::string trimmed = Trim(std::string(alias));
        if (trimmed.empty()) {
          settings_.EraseRecentConnectionAlias(remote_id);
        } else {
          settings_.SetRecentConnectionAlias(remote_id, trimmed);
        }
        settings_.SaveRecentConnectionAliases();
        reload_recent_connections_ = true;
        ui_->gallery_synced = {};
      });
  main->on_save_recent_password([this](slint::SharedString id, bool lock_screen,
                                       slint::SharedString input) -> slint::SharedString {
    const auto error = [this](const char* message) {
      return UiText(localization::Literal(message, localization_language_index_));
    };
    const std::string remote_id(id);
    const auto row = std::find_if(recent_connections_.begin(), recent_connections_.end(),
        [&](const auto& entry) {
          return entry.second.remote_id == remote_id && entry.second.controller_id.empty();
        });
    if (!thumbnail_ || row == recent_connections_.end())
      return error("无法保存密码，请检查系统凭据库后重试。");
    unlock::Secret password;
    password.text.assign(input.data(), input.size());
    if (lock_screen) {
      if ((row->second.platform == HostPlatform::Android ||
           row->second.platform == HostPlatform::IOS) ||
          !unlock::EditPassword(thumbnail_->UnlockHistoryKey(remote_id), password))
        return error("无法保存密码，请检查系统凭据库后重试。");
    } else {
      if (!row->second.lan.address.empty() && !lan::ValidPassword(password.text))
        return error("访问密码必须为 6 位英文字母或数字，区分大小写。");
      if (password.text.empty() || password.text.size() > 6 ||
          password.text.find_first_not_of("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") != std::string::npos)
        return error("请输入 1–6 位英文字母或数字密码");
      const auto result = thumbnail_->EditConnectionPassword(remote_id, password.text);
      if (result == Thumbnail::PasswordEditResult::MissingFingerprint)
        return error("请先通过此域名连接并勾选「保存密码」，以确认设备身份。");
      if (result != Thumbnail::PasswordEditResult::Saved)
        return error("无法保存密码，请检查系统凭据库后重试。");
      ReloadRecentConnections();
    }
    return {};
  });
  main->on_recent_delete([this](slint::SharedString id) {
    const std::string remote_id(id);
    if (FindRemoteSession(remote_id)) {
      DisconnectSession(remote_id);
    }
    const auto connection = std::find_if(
        recent_connections_.begin(), recent_connections_.end(),
        [&](const auto& entry) { return entry.second.remote_id == remote_id; });
    if (connection != recent_connections_.end()) {
      if (thumbnail_->DeleteThumbnail(connection->first) != 0) return;
      if (ui_->gallery.Contains(remote_id) || ui_->gallery.HasAssignments(remote_id)) {
        auto updated = ui_->gallery;
        updated.Remove(remote_id, "");
        updated.Forget(remote_id);
        if (updated.Save(ui_->gallery_path)) {
          ui_->gallery = std::move(updated);
          ui_->gallery_synced = {};
          SyncGallery();
        }
      }
      settings_.EraseRecentConnectionAlias(remote_id);
      settings_.SaveRecentConnectionAliases();
      reload_recent_connections_ = true;
    }
  });
  main->on_browse_save_path([this, main, gallery_window] {
    const auto& title =
        localization::file_transfer_save_path[localization_language_index_];
#if _WIN32
    if (exit_ || ui_->file_dialog_open) return;
    const HWND owner = main->window().win32_hwnd();
    if (!owner) return;
    try {
      std::stop_source stop;
      std::packaged_task<std::string()> select(
          [owner, title, initial_folder = std::string(main->get_file_save_path()),
           token = stop.get_token()] {
            return ChooseWindowsFolder(owner, title, initial_folder, token);
          });
      auto result = select.get_future();
      std::thread(std::move(select)).detach();
      ui_->receive_folder_dialog.emplace(gallery_window, false, std::move(stop),
                                         std::move(result));
      main->set_receive_folder_pending(true);
      ui_->file_dialog_open = true;
    } catch (const std::system_error& error) {
      LOG_WARN("Failed to start the Windows folder picker: {}", error.what());
    }
#elif defined(__APPLE__)
    (void)gallery_window;
    std::weak_ptr<void> lifetime = ui_->file_dialog_lifetime;
    ui_->file_dialog_open = true;
    main->set_receive_folder_pending(true);
    OpenNativeFolderDialog(
        title,
        file_transfer_save_path_buf_[0] ? std::string(file_transfer_save_path_buf_) : std::string{},
        [this, main, lifetime](std::string folder) {
          if (lifetime.expired()) return;
          ui_->file_dialog_open = false;
          main->set_receive_folder_pending(false);
          if (!exit_ && !folder.empty()) {
            main->set_file_save_path(UiText(folder));
            if (!main->get_settings_open() && main->get_sidebar_tab() == 4) {
              SaveSettingsFromUi(main->get_gallery_mode());
            }
          }
        });
#else
    (void)gallery_window;
    const char* folder = tinyfd_selectFolderDialog(
        title.c_str(),
        file_transfer_save_path_buf_[0] ? file_transfer_save_path_buf_
                                        : nullptr);
    if (folder) {
      main->set_file_save_path(folder);
      if (!main->get_settings_open() && main->get_sidebar_tab() == 4) {
        SaveSettingsFromUi(main->get_gallery_mode());
      }
    }
#endif
  });
  BindTrustedDeviceCallbacks(gallery_window);
  main->on_save_settings([this, main] {
    return SaveSettingsFromUi(main->get_gallery_mode());
  });
  main->on_cancel_settings([this, main] {
    ResetSettingsUi(main->get_gallery_mode());
  });
#if defined(__OHOS__)
  main->on_refresh_autostart_status([] { RefreshHarmonyAutostartStatus(); });
#endif
  main->on_save_self_hosted_settings([this, main] {
    // Stage the endpoint until the surrounding settings dialog is confirmed.
    return ValidateSelfHostedSettingsFromUi(main->get_gallery_mode());
  });
  main->on_cancel_self_hosted_settings([this, main] {
    main->set_self_host_settings_error("");
    const std::string host = config_center_->GetSignalServerHost();
    main->set_server_host(UiText(host));
    const int signal_port = config_center_->GetSignalServerPort();
    main->set_server_port(signal_port > 0
                                   ? UiText(std::to_string(signal_port))
                                   : slint::SharedString{});
  });
  main->on_cancel_update([this] {
#if CROSSDESK_HAS_UPDATER
    if (updater_ && updater_->busy()) updater_->Cancel();
#endif
  });
  main->on_open_manual_download([this] {
    const auto& latest = update_checker_->latest();
    OpenUrl(latest && !latest->download_url.empty() ? latest->download_url
                                                   : "https://github.com/AiyaFun/yundesk/releases");
  });
  main->on_open_download([this, main] {
#if CROSSDESK_HAS_UPDATER
    const auto& latest = update_checker_->latest();
    if (updater_ && updater_->busy()) return;
    if (updater_ && latest && updater_->Available(latest->update_envelope)) {
      main->set_about_open(false);
      main->set_update_open(true);
      main->set_update_confirm_open(true);
      return;
    }
#endif
    main->invoke_open_manual_download();
  });
  main->on_confirm_update([this, main] {
    if (!main->get_update_confirm_open()) return;
    for (const auto& window : {ui_->main, ui_->wall})
      window->set_update_confirm_open(false);
#if CROSSDESK_HAS_UPDATER
    const auto& latest = update_checker_->latest();
    if (!updater_ || updater_->busy() || !latest ||
        !updater_->Available(latest->update_envelope)) return;
    updater_->Start(latest->update_envelope);
    // Disable both windows immediately, before the next polling tick.
    for (const auto& window : {ui_->main, ui_->wall}) {
      window->set_update_install_busy(updater_->busy());
      window->set_update_install_failed(
          updater_->state() == updater::Controller::State::Failed);
      window->set_update_install_status("");
      window->set_update_install_progress(0.05f);
    }
#endif
  });
  about::Populate(ui_->Window(gallery_window));
  main->on_open_about_link([this](slint::SharedString url) {
    const std::string link(url);
    if (link.starts_with("https://")) OpenUrl(link);
  });
  main->on_open_website([this] { OpenUrl("https://github.com/AiyaFun/yundesk/releases"); });
  main->on_open_vb_cable_website([this] { OpenUrl("https://vb-audio.com/Cable/"); });
  main->on_open_feedback_github([this, main] {
    if (!OpenUrl("https://github.com/AiyaFun/yundesk/issues")) {
      main->set_feedback_succeeded(false);
      main->set_feedback_status(UiText(localization::Literal(
          "无法打开浏览器，请访问 GitHub 项目页面。", localization_language_index_)));
    }
  });
  main->on_export_diagnostic_logs([this] { ExportDiagnosticLogs(); });
  main->on_open_afdian_sponsor([this] {
    OpenUrl("https://afdian.com/a/kunkundi");
  });
  main->on_open_github_sponsor([this] {
    OpenUrl("https://github.com/sponsors/kunkundi");
  });
  main->on_open_kofi_sponsor([this] {
    OpenUrl("https://ko-fi.com/kunkundi");
  });
  main->on_dismiss_release_welcome([this] {
    ui_->main->set_release_welcome_open(false);
    // Retry if the initial write failed while the dialog was on screen.
    if (config_center_->GetLastPresentedRelease() != CROSSDESK_VERSION &&
        config_center_->SetLastPresentedRelease(CROSSDESK_VERSION) != 0) {
      LOG_WARN("Could not persist the displayed release version");
    }
  });
  main->on_check_for_updates([this] {
    update_checker_->RequestCheck();
    SyncMainWindow();
  });
  main->on_open_account_dialog([this, main] {
    const bool using_pub = IsUsingOfficialPublicService();
    main->set_account_using_public_service(using_pub);
    main->set_account_dialog_tab(using_pub ? 0 : 1);
    main->set_account_feedback("");
    main->set_account_feedback_error(false);
    main->set_account_confirm_delete(false);
    if (public_account_ && public_account_->IsSignedIn()) {
      main->set_account_signed_in(true);
      main->set_account_signed_in_email(Localized(public_account_->SignedInEmail()));
    } else {
      main->set_account_signed_in(false);
      if (public_account_) {
        public_account_->ProbeLocalSsoAsync();
      }
    }
    std::string protected_host = config_center_->IsSelfHosted()
        ? config_center_->GetSignalServerHost()
        : config_center_->GetDefaultServerHost();
    if (protected_host.empty() || protected_host == kOfficialPublicSignalHost) {
      if (path_manager_) {
        const auto [saved_h, saved_p] = LoadLastSelfHostedEndpoint(path_manager_->GetCachePath());
        (void)saved_p;
        if (!saved_h.empty() && saved_h != kOfficialPublicSignalHost) {
          protected_host = saved_h;
        }
      }
      if (protected_host.empty() || protected_host == kOfficialPublicSignalHost) {
        protected_host = config_center_->GetDefaultServerHost();
      }
    }
    const bool has_protected =
        !protected_host.empty() && protected_host != kOfficialPublicSignalHost;
    // Never echo saved self-hosted domain/IP in plaintext into UI inputs
    main->set_account_custom_host("");
    main->set_account_custom_port("9099");
    main->set_account_self_hosted_locked(has_protected);
    main->set_sidebar_tab(3);
  });
  main->on_account_send_code([this, main](slint::SharedString email) {
    if (!public_account_) return;
    main->set_account_feedback("");
    main->set_account_feedback_error(false);
    const std::string lang =
        localization::GetSupportedLanguages()[localization::detail::ClampLanguageIndex(
            localization_language_index_)].code;
    public_account_->SendCodeAsync(std::string(email), lang);
    SyncMainWindow();
  });
  main->on_account_verify_code([this, main](slint::SharedString email, slint::SharedString code) {
    if (!public_account_) return;
    main->set_account_feedback("");
    main->set_account_feedback_error(false);
    std::string dev_name = "YunDesk Desktop";
#if defined(__APPLE__)
    dev_name = "YunDesk Mac";
#elif defined(_WIN32)
    dev_name = "YunDesk Windows";
#elif defined(__linux__)
    dev_name = "YunDesk Linux";
#endif
    public_account_->VerifyCodeAsync(std::string(email), std::string(code), dev_name);
    SyncMainWindow();
  });
  main->on_account_sso_continue([this, main] {
    if (!public_account_) return;
    main->set_account_feedback("");
    main->set_account_feedback_error(false);
    std::string dev_name = "YunDesk Desktop";
#if defined(__APPLE__)
    dev_name = "YunDesk Mac";
#elif defined(_WIN32)
    dev_name = "YunDesk Windows";
#elif defined(__linux__)
    dev_name = "YunDesk Linux";
#endif
    public_account_->LoginWithLocalSsoAsync(dev_name);
    SyncMainWindow();
  });
  main->on_account_browser_login([this, main] {
    if (!public_account_) return;
    main->set_account_feedback("");
    main->set_account_feedback_error(false);
    std::string dev_name = "YunDesk Desktop";
#if defined(__APPLE__)
    dev_name = "YunDesk Mac";
#elif defined(_WIN32)
    dev_name = "YunDesk Windows";
#elif defined(__linux__)
    dev_name = "YunDesk Linux";
#endif
    public_account_->StartBrowserOAuthAsync(
        [this](const std::string& url) { return OpenUrl(url); }, dev_name);
    SyncMainWindow();
  });
  main->on_account_cancel_browser_login([this, main] {
    if (!public_account_) return;
    public_account_->CancelBrowserOAuth();
    main->set_account_feedback(Localized("已取消浏览器授权登录"));
    main->set_account_feedback_error(false);
    SyncMainWindow();
  });
  main->on_account_open_manage([this] {
    if (!public_account_) return;
    OpenUrl(public_account_->BuildManageAccountUrl());
  });
  main->on_account_use_public_service([this, main] {
    if (HasActiveSession()) {
      main->set_account_feedback(UiText(localization::console_settings_busy[localization_language_index_]));
      main->set_account_feedback_error(true);
      return;
    }
    if (SwitchToOfficialPublicService()) {
      main->set_account_feedback(Localized("已切换至官方公共服务"));
      main->set_account_feedback_error(false);
      SyncMainWindow();
    } else {
      main->set_account_feedback(Localized("保存服务配置失败，请重试"));
      main->set_account_feedback_error(true);
    }
  });
  main->on_account_sign_out([this, main] {
    if (!public_account_) return;
    main->set_account_feedback("");
    public_account_->SignOutAsync();
    SyncMainWindow();
  });
  main->on_account_delete_account([this, main] {
    if (!public_account_) return;
    main->set_account_feedback("");
    public_account_->DeleteAccountAsync();
    SyncMainWindow();
  });
  main->on_account_save_self_hosted([this, main](slint::SharedString raw_host, slint::SharedString raw_port) -> bool {
    std::string err;
    if (!SwitchToSelfHostedServer(std::string(raw_host), std::string(raw_port), &err)) {
      main->set_account_feedback(UiText(err));
      main->set_account_feedback_error(true);
      return false;
    }
    main->set_account_custom_host("");
    main->set_account_custom_port("9099");
    main->set_account_self_hosted_locked(true);
    main->set_account_feedback(Localized("已加密保存并切换至自有服务器（域名与端口已隐藏保护）"));
    main->set_account_feedback_error(false);
    SyncMainWindow();
    return true;
  });
  main->on_account_copy_encrypted_endpoint([this, main] {
    std::string target_host = !IsUsingOfficialPublicService()
        ? (config_center_->IsSelfHosted() ? config_center_->GetSignalServerHost()
                                          : config_center_->GetDefaultServerHost())
        : std::string{};
    int target_port = !IsUsingOfficialPublicService()
        ? (config_center_->IsSelfHosted() ? config_center_->GetSignalServerPort()
                                          : config_center_->GetDefaultSignalServerPort())
        : 9099;
    if ((target_host.empty() || target_host == kOfficialPublicSignalHost) && path_manager_) {
      const auto [saved_h, saved_p] = LoadLastSelfHostedEndpoint(path_manager_->GetCachePath());
      if (!saved_h.empty() && saved_h != kOfficialPublicSignalHost) {
        target_host = saved_h;
        target_port = saved_p;
      }
    }
    if (target_host.empty() || target_host == kOfficialPublicSignalHost) {
      target_host = config_center_->GetDefaultServerHost();
      target_port = config_center_->GetDefaultSignalServerPort();
    }
    if (target_port <= 0 || target_port > 65535) target_port = 9099;
    const std::string code = endpoint_shield::EncryptEndpoint(target_host, target_port, false);
    if (code.empty()) {
      main->set_account_feedback(Localized("生成加密接入码失败"));
      main->set_account_feedback_error(true);
      return;
    }
    bool copied = SDL_SetClipboardText(code.c_str());
#ifndef __OHOS__
    if (!copied) copied = Clipboard::SetText(code);
#endif
    main->set_account_feedback(Localized(
        copied ? "已复制加密接入码（粘贴至其他设备服务器地址框即可免暴露域名连接）"
               : "剪贴板写入失败，请重试"));
    main->set_account_feedback_error(!copied);
  });
  main->on_account_restore_saved_self_hosted([this, main] {
    std::string target_host;
    int target_port = 9099;
    if (path_manager_) {
      const auto [saved_h, saved_p] = LoadLastSelfHostedEndpoint(path_manager_->GetCachePath());
      if (!saved_h.empty() && saved_h != kOfficialPublicSignalHost) {
        target_host = saved_h;
        target_port = saved_p;
      }
    }
    if (target_host.empty() || target_host == kOfficialPublicSignalHost) {
      target_host = config_center_->GetDefaultServerHost();
      target_port = config_center_->GetDefaultSignalServerPort();
    }
    if (target_port <= 0 || target_port > 65535) target_port = 9099;
    std::string err;
    if (!SwitchToSelfHostedServer(target_host, std::to_string(target_port), &err)) {
      main->set_account_feedback(UiText(err));
      main->set_account_feedback_error(true);
      return;
    }
    main->set_account_custom_host("");
    main->set_account_custom_port("9099");
    main->set_account_self_hosted_locked(true);
    main->set_account_feedback(Localized("已切换回已加密保存的自有服务器"));
    main->set_account_feedback_error(false);
    SyncMainWindow();
  });
  main->set_cloud_devices(ui_->cloud_devices_model);
  if (path_manager_) {
    try {
      const auto p = path_manager_->GetCachePath() / "account_mutual_control.json";
      std::ifstream ifs(p);
      if (ifs.is_open()) {
        const auto j = nlohmann::json::parse(ifs);
        account_allow_mutual_control_ = j.value("allow_mutual_control", true);
      }
    } catch (...) {}
  }
  main->set_account_allow_mutual_control(account_allow_mutual_control_);
  main->on_set_account_mutual_control([this](bool enabled) {
    account_allow_mutual_control_ = enabled;
    if (path_manager_) {
      try {
        const auto p = path_manager_->GetCachePath() / "account_mutual_control.json";
        std::ofstream ofs(p, std::ios::trunc);
        if (ofs.is_open()) {
          ofs << nlohmann::json{{"allow_mutual_control", enabled}}.dump();
        }
      } catch (...) {}
    }
    if (ui_) {
      for (const auto& w : {ui_->main, ui_->wall}) {
        w->set_account_allow_mutual_control(enabled);
      }
    }
    if (public_account_ && public_account_->IsSignedIn()) {
      if (!enabled) {
        last_reported_device_sig_.clear();
        const std::string key = public_account_->LocalDeviceKey();
        if (!key.empty()) {
          public_account_->RemoveDeviceAsync(key);
        }
      } else {
        ReportLocalDeviceToCloud(true);
        public_account_->FetchDevicesAsync();
      }
    }
  });
  main->on_open_cloud_devices([this, main] {
    if (!public_account_ || !public_account_->IsSignedIn()) {
      main->invoke_open_account_dialog();
      return;
    }
    SyncCloudDevicesModel();
    public_account_->FetchDevicesAsync();
    main->set_cloud_devices_open(true);
  });
  main->on_refresh_cloud_devices([this] {
    if (!public_account_ || !public_account_->IsSignedIn()) return;
    ReportLocalDeviceToCloud(true);
    public_account_->FetchDevicesAsync();
  });
  main->on_connect_cloud_device([this](slint::SharedString peer_id,
                                       slint::SharedString host,
                                       int port) {
    const std::string id = CompactPeerId(std::string(peer_id));
    const std::string h = Trim(std::string(host));
    std::string cur_host;
    int cur_port = 0;
    if (config_center_) {
      const auto [is_sh, sh, sp] = GetSignalServerSettings(*config_center_);
      (void)is_sh;
      cur_host = sh;
      cur_port = sp;
    }
    const bool same_server = !h.empty() && h == cur_host && (port <= 0 || port == cur_port);
    if (same_server && gallery::Workspace::ValidId(id)) {
      // Avoid a redundant blocking single-device presence probe round-trip
      // when initiating a connection directly from a My Devices card.
      device_presence_cache_.SetOnline(id, true);
    }
    if (!h.empty() && port > 0 && !same_server) {
      ConnectFromUi(id + "@" + h + ":" + std::to_string(port));
    } else {
      ConnectFromUi(id);
    }
  });
  main->on_remove_cloud_device([this](slint::SharedString device_key) {
    if (!public_account_ || !public_account_->IsSignedIn()) return;
    public_account_->RemoveDeviceAsync(std::string(device_key));
  });
  main->on_toggle_ip_direct_now([this, main](bool enabled) {
    if (config_center_->SetIpDirectEnabled(enabled) != 0) {
      main->set_ip_direct_enabled_draft(config_center_->IsIpDirectEnabled());
      main->invoke_show_share_code_notice(
          UiText(localization::Literal("无法切换局域网/浏览器直连设置，请重试",
                                       localization_language_index_)),
          true);
      return;
    }
    for (const auto& win : {ui_->main, ui_->wall}) {
      win->set_ip_direct_enabled(enabled);
      win->set_ip_direct_enabled_draft(enabled);
    }
    ApplyLanSettings();
    main->invoke_show_share_code_notice(
        UiText(localization::Literal(
            enabled ? "已开启局域网与免装浏览器直连 (https://IP:52889)"
                    : "已关闭局域网与免装浏览器直连",
            localization_language_index_)),
        false);
  });
  main->on_copy_web_direct_url([this, main] {
    const std::string url(main->get_web_direct_url());
    if (url.empty()) return;
    bool ok = SDL_SetClipboardText(url.c_str());
#ifndef __OHOS__
    if (!ok) ok = Clipboard::SetText(url);
#endif
    if (ok) {
      main->invoke_show_share_code_notice(
          UiText(localization::Format(
              "已复制局域网直连地址：{0}（同一 Wi-Fi/局域网或 Tailscale 下浏览器打开，跨外网请用 9 位本机 ID）",
              localization_language_index_, {url})),
          false);
    } else {
      main->invoke_show_share_code_notice(
          UiText(localization::Literal("复制失败，请重试",
                                       localization_language_index_)),
          true);
    }
  });
  main->on_wake_remote_device([this, main](slint::SharedString raw_id) {
    const std::string target_raw = Trim(std::string(raw_id));
    const std::string compact_id = CompactPeerId(target_raw);
    std::string mac;
    std::string bcast;
    for (const auto& [rec_key, rec] : recent_connections_) {
      if (rec.remote_id == target_raw || rec.remote_id == compact_id ||
          rec_key == target_raw) {
        mac = wol::NormalizeMacAddress(rec.mac_address);
        bcast = rec.subnet_broadcast;
        if (!mac.empty()) break;
      }
    }
    if (mac.empty() && thumbnail_) {
      std::vector<std::pair<std::string, Thumbnail::RecentConnection>> loaded;
      if (thumbnail_->LoadThumbnail(loaded) == 0) {
        for (const auto& [_, rec] : loaded) {
          if (rec.remote_id == target_raw || rec.remote_id == compact_id) {
            mac = wol::NormalizeMacAddress(rec.mac_address);
            bcast = rec.subnet_broadcast;
            if (!mac.empty()) break;
          }
        }
      }
    }
    if (mac.empty()) {
      main->invoke_show_share_code_notice(
          UiText(localization::wake_on_lan_missing_mac[localization_language_index_]),
          true);
      return;
    }

    wol::WakeRequest req;
    req.mac = mac;
    req.broadcast_ip = bcast;
    const auto local_res = wol::SendWakeOnLan(req);

    // Also relay via any currently connected online YunDesk peer (preferring same-subnet peers).
    int relayed_peers = 0;
    const std::string relay_payload = nlohmann::json{
        {"type", "yundesk_wol_relay"},
        {"mac", mac},
        {"broadcast", bcast},
        {"port", 9},
    }.dump();
    {
      std::shared_lock lock(remote_sessions_mutex_);
      for (const auto& [sid, props] : remote_sessions_) {
        if (!props || !props->peer_ || props->closing_ ||
            props->connection_status_.load() !=
                MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
          continue;
        }
        bool same_subnet_or_eligible = true;
        {
          std::lock_guard vlock(props->remote_version_mutex_);
          if (props->remote_platform_ == HostPlatform::Android ||
              props->remote_platform_ == HostPlatform::IOS) {
            same_subnet_or_eligible = false;
          }
        }
        if (!same_subnet_or_eligible) continue;
        if (MiniRtcSendReliableDataFrame(props->peer_, relay_payload.data(),
                                         relay_payload.size(),
                                         props->control_data_label_.c_str()) == 0) {
          ++relayed_peers;
        }
      }
    }

    if (relayed_peers > 0) {
      main->invoke_show_share_code_notice(
          UiText(std::string(localization::wake_on_lan_relayed[localization_language_index_]) +
                 " (" + mac + ")"),
          false);
    } else if (local_res.ok) {
      main->invoke_show_share_code_notice(
          UiText(std::string(localization::wake_on_lan_sent[localization_language_index_]) +
                 " (" + mac + ")"),
          false);
    } else {
      main->invoke_show_share_code_notice(
          UiText("WoL failed: " + local_res.error), true);
    }
  });
  main->on_connection_cancel([this] {
    const auto props = FindRemoteSession(ui_->connection_dialog_remote_id);
    if (!props) {
      show_connection_status_window_ = false;
      return;
    }
    DisconnectSession(props->remote_id_);
    re_enter_remote_id_ = true;
    show_connection_status_window_ = false;
  });
  main->on_connection_acknowledge([this] {
    const auto props = FindRemoteSession(ui_->connection_dialog_remote_id);
    if (props) {
      const MiniRtcConnectionStatus status = props->connection_status_.load();
      if (status == MiniRtcConnectionStatus::MiniRtcConnectionNoSuchTransmissionId ||
          status == MiniRtcConnectionStatus::MiniRtcConnectionRemoteUnavailable) {
        DisconnectSession(props->remote_id_);
        re_enter_remote_id_ = true;
      }
    }
    show_connection_status_window_ = false;
  });
  main->on_connection_submit_password([this](slint::SharedString value,
                                             bool remember) {
    const auto props = FindRemoteSession(ui_->connection_dialog_remote_id);
    const std::string password(value);
    if (!props || password.empty() || password.size() > 6) {
      return;
    }
    if (!props->connection_auth_.Begin(password)) return;
    std::memset(props->remote_password_, 0, sizeof(props->remote_password_));
    std::memcpy(props->remote_password_, password.data(), password.size());
    props->remember_password_ = remember;
    props->rejoin_ = true;
    need_to_rejoin_ = true;
    last_rejoin_check_time_ = {};
    HandlePendingRejoins();
  });
  main->on_open_permissions([this, main] {
#ifdef __APPLE__
    mac_permission_dialog_dismissed_ = false;
    mac_permission_dialog_requested_ = true;
    show_request_permission_window_ = true;
    if (main->get_gallery_mode()) ShowMainWindow();
#endif
  });
  main->on_dismiss_permissions([this] {
#ifdef __APPLE__
    mac_permission_dialog_dismissed_ = true;
    mac_permission_dialog_requested_ = false;
    show_request_permission_window_ = false;
#endif
  });
  main->on_retry_permission_migration([this] {
#ifdef __APPLE__
    StartMacPermissionMigration(true);
#endif
  });
  main->on_request_screen_recording_permission([this] {
#ifdef __APPLE__
    OpenScreenRecordingPreferences();
    mac_screen_recording_permission_requested_ = true;
    RefreshMacPermissionStatus(true);
#endif
  });
  main->on_install_virtual_microphone([this] {
#ifdef __APPLE__
    OpenMacMicrophoneInstaller();
#endif
  });
  main->on_request_accessibility_permission([this] {
#ifdef __APPLE__
    OpenAccessibilityPreferences();
    mac_accessibility_permission_requested_ = true;
    RefreshMacPermissionStatus(true);
#endif
  });
  main->on_open_portable_service([this] {
#if _WIN32 && CROSSDESK_PORTABLE
    if (portable_service_install_state_.load(std::memory_order_acquire) ==
        PortableServiceInstallState::installing) return;
    JoinPortableWindowsServiceInstallThread();
    portable_service_prompt_checked_ = false;
    CheckPortableWindowsService();
    portable_service_needs_repair_ =
        portable_service_needs_repair_ || portable_service_installed_;
    portable_service_install_state_.store(PortableServiceInstallState::idle,
                                          std::memory_order_release);
    show_portable_service_install_window_ = true;
    ShowMainWindow();
#endif
  });
  main->on_install_portable_service([this, main] {
#if _WIN32 && CROSSDESK_PORTABLE
    portable_service_do_not_remind_ = false;
    main->set_portable_service_do_not_remind(false);
    if (main->get_gallery_mode()) ui_->main->show();
    StartPortableWindowsServiceInstall();
#endif
  });
  main->on_cancel_portable_service([this, main] {
#if _WIN32 && CROSSDESK_PORTABLE
    if (portable_service_install_state_.load(std::memory_order_acquire) ==
        PortableServiceInstallState::installing) {
      return;
    }
    portable_service_do_not_remind_ =
        main->get_portable_service_do_not_remind();
    if (portable_service_do_not_remind_ && !portable_service_needs_repair_) {
      portable_service_prompt_suppressed_ = true;
      config_center_->SetPortableServicePromptSuppressed(true);
      show_portable_service_prompt_suppressed_window_ = true;
    }
    show_portable_service_install_window_ = false;
#endif
  });
  main->on_acknowledge_portable_service([this] {
#if _WIN32 && CROSSDESK_PORTABLE
    show_portable_service_install_window_ = false;
    portable_service_installed_ =
        portable_service_install_state_.load(std::memory_order_acquire) ==
        PortableServiceInstallState::succeeded;
    JoinPortableWindowsServiceInstallThread();
#endif
  });
  main->on_acknowledge_portable_service_suppressed([this] {
#if _WIN32 && CROSSDESK_PORTABLE
    show_portable_service_prompt_suppressed_window_ = false;
#endif
  });
}

bool GuiApplication::SaveClipboardSyncSetting(bool enabled) {
  if (config_center_->IsClipboardSyncEnabled() == enabled) return true;
  if (config_center_->SetClipboardSyncEnabled(enabled) != 0) return false;
  clipboard_.SetSyncEnabled(enabled);
  for (const auto& window : {ui_->main, ui_->wall})
    window->set_clipboard_sync_enabled(enabled);
  for (auto& [_, view] : ui_->streams) {
    view.window->set_clipboard_globally_enabled(enabled);
    view.window->set_clipboard_save_error("");
  }
  return true;
}

void GuiApplication::SyncMacosModifierSwapSetting() {
  const bool saved = config_center_->IsSwapMacosCtrlCmd();
  for (const auto& main : {ui_->main, ui_->wall})
    main->invoke_sync_swap_macos_ctrl_cmd(saved);
  for (auto& [_, view] : ui_->streams)
    view.window->set_swap_macos_ctrl_cmd(saved);
}

void GuiApplication::BindStreamCallbacks(StreamView& view) {
  auto& stream = view.window;
  stream->set_session_unlock_can_save(unlock::VaultAvailable());
  stream->on_submit_session_unlock([this, &view](slint::SharedString text, bool remember) {
    if (text.size() > 1024) return;
    auto password = std::make_shared<unlock::Secret>();
    password->text.assign(text.data(), text.size());
    SubmitSessionUnlock(view.session, std::move(password), remember);
  });
  stream->on_cancel_session_unlock([&view] {
    auto& state = view.session->unlock_;
    std::lock_guard lock(state.mutex);
    state.to_save.reset();
    state.saved.reset();
    state.step = unlock::Step::done;
    state.notice.clear();
  });
#if defined(__APPLE__)
  stream->on_fullscreen_video_inset([&view](float width, float height) {
    return StreamWindowVideoTransitionInset(view.window->window().appkit_view(), width, height);
  });
#endif
#ifndef __OHOS__
  stream->set_sensitivity_capture_enabled(true);
  stream->on_toggle_game_mode([this, &view] {
    if (view.window->get_game_mode_enabled()) {
      EndGameMouse(view);
      return;
    }
    if (!view.session->relative_mouse_supported_ || !AcceptStreamInput(view)) return;
    ReleasePressedMouseButtons();
    view.window->invoke_reset_pressed_input();
    keyboard_.TakeEscapePress();
    ResetPointerMotion();
    view.window->set_game_mode_enabled(true);
  });
  stream->on_capture_game_mouse([this, &view](float x, float y) {
    if (!AcceptStreamInput(view) || !view.window->get_game_mode_enabled() ||
        !view.session->relative_mouse_supported_) return;
    // Capture begins over the actual video, even with custom desktop pointer gain.
    if (!MapRemotePointer(*view.session, x, y, false)) return;
    if (!view.window->window().set_relative_mouse_capture(true)) {
      EndGameMouse(view);
      view.window->invoke_show_drop_error(UiText(localization::Literal(
          "无法捕获游戏鼠标", localization_language_index_)));
      return;
    }
    view.game_motion = {};
    view.window->set_game_mouse_active(true);
  });
#endif
  stream->on_pointer_left_video([&view] {
    using Capture = StreamView::SensitivityCapture;
    if (view.sensitivity_capture == Capture::Unavailable ||
        view.sensitivity_capture == Capture::HandoffInside) {
      view.sensitivity_capture = Capture::Ready;
      view.sensitivity_motion = {};
    }
  });
  stream->on_native_cursor_changed([&view] { view.SyncNativeCursor(); });
  stream->on_place_control_pointer([&view](float x, float y) {
    return PlaceStreamControlPointer(view.window->window(), x, y);
  });
  stream->set_clipboard_globally_enabled(config_center_->IsClipboardSyncEnabled());
  stream->set_clipboard_enabled(view.session->clipboard_sync_enabled_.load());
  stream->on_toggle_clipboard([this, &view] {
    if (view.session->view_only_ || !config_center_->IsClipboardSyncEnabled()) return;
    const auto& device = view.session->device_preference_key_;
    const bool enabled = !view.session->clipboard_sync_enabled_.load();
    if (config_center_->SetDeviceClipboardSyncEnabled(device, enabled) != 0) {
      view.window->set_clipboard_save_error(UiText(
          localization::Literal("保存失败，请重试", localization_language_index_)));
      return;
    }
    clipboard_.SetDeviceSyncEnabled(device, enabled);
    for (auto& [_, other] : ui_->streams) {
      if (other.session->device_preference_key_ == device) {
        other.window->set_clipboard_enabled(enabled);
        other.window->set_clipboard_save_error("");
      }
    }
  });
  stream->on_switch_remote_orientation([&view](slint::SharedString mode) {
    const auto& props = view.session;
    if (!props || !props->peer_ || props->closing_ || props->view_only_ ||
        props->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
      return;
    }
    const std::string payload = nlohmann::json{
        {"type", "yundesk_display_orientation"},
        {"display_id", props->selected_display_.load()},
        {"mode", std::string(mode)}}.dump();
    if (MiniRtcSendReliableDataFrame(props->peer_, payload.data(), payload.size(),
                                     props->control_data_label_.c_str()) != 0) {
      LOG_WARN("Could not send remote display orientation request");
    }
  });
#ifdef __APPLE__
  stream->set_native_voice_panel(true);
  const int initial_vs = config_center_->GetVoiceShortcutIndex();
  stream->set_voice_shortcut_index(initial_vs);
  SetMacVoiceShortcutIndex(initial_vs);
  stream->on_save_voice_shortcut([this](int index) {
    config_center_->SetVoiceShortcutIndex(index);
    SetMacVoiceShortcutIndex(index);
    for (auto& [_, other] : ui_->streams) {
      other.window->set_voice_shortcut_index(index);
    }
  });
  stream->on_toggle_voice_panel([this, &view](bool open) {
    if (!open) {
      HideMacVoiceInputPanel();
      UpdateStreamKeyboardCapture(view);
      return;
    }
    ShowVoicePanel(view, /*auto_close_on_commit=*/false);
  });
#endif
  stream->on_switch_to_device([this, &view](slint::SharedString id) {
    const std::string target_id(id);
    if (target_id.empty()) return;
    if (target_id == view.session->remote_id_) return;
    if (auto* target = FindStreamView(target_id)) {
      const auto status = target->session->connection_status_.load();
      if (status == MiniRtcConnectionStatus::MiniRtcConnectionDisconnected ||
          status == MiniRtcConnectionStatus::MiniRtcConnectionFailed ||
          status == MiniRtcConnectionStatus::MiniRtcConnectionClosed) {
        ReconnectSession(target_id);
        return;
      }
      ShowStreamWindow(target->session);
      return;
    }
    // Not connected yet: the connecting state, password prompt and any error
    // are shown in the main window, which the stream window usually covers.
    // Bring it forward so the click visibly does something.
    ShowMainWindow();
    ConnectFromUi(target_id);
  });
  stream->on_send_remote_text([this, &view](slint::SharedString text) {
    auto props = view.session;
    const std::string utf8(text);
    if (utf8.empty() || !props || !props->peer_ || props->closing_ || props->view_only_ ||
        props->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
      return;
    }
    const bool trailing_enter = utf8.size() > 1 && utf8.back() == '\n';
    const std::string body = trailing_enter ? utf8.substr(0, utf8.size() - 1) : utf8;
    RemoteAction action{};
    action.type = ControlType::text_input;
    action.text = body;
    const std::string payload = action.to_json();
    MiniRtcSendReliableDataFrame(props->peer_, payload.data(), payload.size(),
                                 props->keyboard_label_.c_str());
    if (trailing_enter) {
      std::weak_ptr<RemoteSession> weak_props = props;
      slint::Timer::single_shot(std::chrono::milliseconds(55), [weak_props] {
        auto p = weak_props.lock();
        if (!p || !p->peer_ || p->closing_ || p->view_only_ ||
            p->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected) return;
        RemoteAction enter{};
        enter.type = ControlType::text_input;
        enter.text = "\n";
        const std::string enter_payload = enter.to_json();
        MiniRtcSendReliableDataFrame(p->peer_, enter_payload.data(), enter_payload.size(),
                                     p->keyboard_label_.c_str());
      });
    }
  });
  stream->set_mouse_sensitivity_percent(config_center_->GetMouseSensitivityPercent());
  stream->set_wheel_sensitivity_percent(
      config_center_->GetWheelSensitivityPercent(view.session->device_preference_key_));
  stream->on_save_input_sensitivity([this, &view](int mouse, int wheel) {
    auto& window = view.window;
    const int old_mouse = config_center_->GetMouseSensitivityPercent();
    const auto& device = view.session->device_preference_key_;
    const int old_wheel = config_center_->GetWheelSensitivityPercent(device);
    if (mouse == old_mouse && wheel == old_wheel) return;
    if (config_center_->SetInputSensitivity(device, mouse, wheel) != 0) {
      window->set_mouse_sensitivity_percent(old_mouse);
      window->set_wheel_sensitivity_percent(old_wheel);
      window->set_sensitivity_error(UiText(localization::Literal(
          "保存失败，请重试", localization_language_index_)));
      return;
    }
    for (auto& [_, other] : ui_->streams) {
      if (mouse != old_mouse) other.window->set_mouse_sensitivity_percent(mouse);
      if (other.session->device_preference_key_ == device) {
        other.window->set_wheel_sensitivity_percent(wheel);
        other.window->set_sensitivity_error("");
      }
    }
    if (mouse != old_mouse) ResetPointerMotion();
  });
  stream->set_swap_macos_ctrl_cmd(config_center_->IsSwapMacosCtrlCmd());
  stream->on_save_swap_macos_ctrl_cmd([this, &view](bool enabled) {
    auto& window = view.window;
    const bool previous = config_center_->IsSwapMacosCtrlCmd();
    if (enabled == previous) return;
    if (config_center_->SetSwapMacosCtrlCmd(enabled) != 0) {
      window->set_swap_macos_ctrl_cmd(previous);
      window->set_sensitivity_error(UiText(localization::Literal(
          "保存失败，请重试", localization_language_index_)));
      return;
    }
    window->set_sensitivity_error("");
    SyncMacosModifierSwapSetting();
  });
  stream->on_dismiss_remote_update([&view] {
    std::lock_guard lock(view.session->remote_version_mutex_);
    view.session->remote_update_dismissed_ = true;
  });
  const auto close_window = [this, &view] {
    const auto& props = view.session;
    if (ui_) {
      ui_->in_place_reconnect_ids.erase(props->remote_id_);
      ui_->auto_reconnect_budgets.erase(props->remote_id_);
    }
    if (props->wall_managed_) {
      if (ui_->gallery_control_id.empty() && controlled_remote_id_ == props->remote_id_)
        ReleaseControl();
      if (microphone_target_ == props) StopMicrophone();
      props->stream_window_open_ = false;
    } else if (FindRemoteSession(props->remote_id_) == props) {
      DisconnectSession(props->remote_id_);
    }
  };
  stream->window().on_close_requested([close_window] {
    close_window();
    // The next UI tick detaches the renderer and native chrome before hiding.
    return slint::CloseRequestResponse::KeepWindowShown;
  });
  stream->on_close_stream_window(close_window);
  stream->on_stream_title_drag([&view](int phase, float x, float y) {
    DragWindow(view.window, phase, x, y, view.drag);
  });
  stream->on_minimize_stream_window([&view] {
    view.ObserveWindowState();
#if defined(__APPLE__)
    MinimizeMacStreamWindow(view.window->window().appkit_view());
#else
    view.window->window().set_minimized(true);
#endif
  });
  stream->on_toggle_maximize_stream_window([&view] {
    view.ObserveWindowState();
    auto& window = view.window->window();
    const bool maximize = !window.is_maximized();
    view.window->set_window_maximized(maximize);
    window.set_maximized(maximize);
  });
  stream->on_open_display_window([this, &view](int index) {
    const auto& session = view.session;
    const int count = int(view.display_model->row_count());
    if (index < 0 || index >= kMaxResolutionDisplays || index >= count) return;
    // Toggle: the pane's own tab button closes the split again.
    if (view.split_display >= 0 &&
        (index == view.split_display || (index == session->selected_display_ && count <= 2))) {
      CloseSplitDisplay(view);
      return;
    }
    if (!session->display_windows_supported_ || session->closing_ ||
        session->connection_status_ != MiniRtcConnectionConnected || count < 2) return;
    // The host never sends a second stream for the selected display, so
    // splitting on the current tab shows the next display instead.
    if (index == session->selected_display_) index = (index + 1) % count;
    OpenSplitDisplay(view, index);
  });
  stream->on_close_split_display([this, &view] { CloseSplitDisplay(view); });
  stream->on_toggle_display_merge([this, &view] {
    const auto& props = view.session;
    if (!props->peer_ || props->closing_ || props->view_only_ ||
        !props->display_merge_supported_ ||
        props->connection_status_ != MiniRtcConnectionConnected) return;
    const uint64_t now_ms = SDL_GetTicks();
    if (props->display_merge_pending_.load(std::memory_order_acquire) &&
        now_ms - props->display_merge_pending_since_ms_.load(
                     std::memory_order_relaxed) <
            5000) {
      return;
    }
    const bool merge = !props->displays_merged_;
    const std::string payload = nlohmann::json{
        {"type", "yundesk_display_merge"}, {"merged", merge}}.dump();
    if (MiniRtcSendReliableDataFrame(props->peer_, payload.data(), payload.size(),
                                     props->control_data_label_.c_str()) != 0) {
      LOG_WARN("Could not send the display merge request");
      return;
    }
    props->display_merge_pending_since_ms_.store(now_ms,
                                                 std::memory_order_relaxed);
    props->display_merge_pending_.store(true, std::memory_order_release);
    props->display_merge_wanted_ = merge;
    if (merge) CloseSplitDisplay(view);
    view.window->invoke_show_ime_toast(Localized(merge ? "正在合为一屏…" : "正在恢复多屏…"));
  });
  // The right pane controls its display directly (normalized coordinates).
  stream->on_split_pointer_input([&view](int button, int kind, float x, float y) {
    const auto& props = view.session;
    const int index = view.split_display;
    if (index < 0 || !props->peer_ || props->closing_ || props->view_only_ ||
        props->connection_status_ != MiniRtcConnectionConnected) return;
    int flag = -1;
    if (kind == 3) {
      // Coalesce hover moves: each is a reliable frame, and a backlog makes
      // the remote pointer trail behind the local one.
      const auto now = std::chrono::steady_clock::now();
      if (now - view.split_move_sent < std::chrono::milliseconds(8)) return;
      view.split_move_sent = now;
      flag = static_cast<int>(MouseFlag::move);
    } else if (kind == 1) {
      if (button == 1) flag = static_cast<int>(MouseFlag::left_down);
      else if (button == 2) flag = static_cast<int>(MouseFlag::right_down);
      else if (button == 3) flag = static_cast<int>(MouseFlag::middle_down);
    } else if (kind == 2) {
      if (button == 1) flag = static_cast<int>(MouseFlag::left_up);
      else if (button == 2) flag = static_cast<int>(MouseFlag::right_up);
      else if (button == 3) flag = static_cast<int>(MouseFlag::middle_up);
    }
    if (flag < 0) return;
    const std::string payload = nlohmann::json{
        {"type", "yundesk_display_mouse"}, {"display_id", index},
        {"x", x}, {"y", y}, {"s", 0}, {"flag", flag}}.dump();
    MiniRtcSendReliableDataFrame(props->peer_, payload.data(), payload.size(),
                                 props->control_data_label_.c_str());
  });
  stream->on_split_scroll_input([&view](float dx, float dy, float x, float y) {
    const auto& props = view.session;
    const int index = view.split_display;
    if (index < 0 || !props->peer_ || props->closing_ || props->view_only_ ||
        props->connection_status_ != MiniRtcConnectionConnected) return;
    const int wheel = static_cast<int>(std::lround(dy != 0.0f ? dy : dx));
    if (wheel == 0) return;
    const int flag = dy != 0.0f ? static_cast<int>(MouseFlag::wheel_vertical)
                                : static_cast<int>(MouseFlag::wheel_horizontal);
    const std::string payload = nlohmann::json{
        {"type", "yundesk_display_mouse"}, {"display_id", index},
        {"x", x}, {"y", y}, {"s", wheel}, {"flag", flag}}.dump();
    MiniRtcSendReliableDataFrame(props->peer_, payload.data(), payload.size(),
                                 props->control_data_label_.c_str());
  });
  stream->on_switch_display([this, &view](int index) {
    const auto& props = view.session;
    if (!props->peer_ || props->closing_ ||
        props->connection_status_ != MiniRtcConnectionConnected || index < 0) return;
    bool reliable;
    {
      std::lock_guard lock(props->remote_version_mutex_);
      if (index >= static_cast<int>(props->display_info_list_.size())) return;
      // Legacy hosts announce their displays and receive display_id on "data".
      reliable = props->remote_host_info_received_;
    }
    if (controlled_remote_id_ == props->remote_id_) ReleasePressedInput();
    RemoteAction action{};
    action.type = ControlType::display_id;
    action.d = index;
    const auto message = action.to_json();
    const auto& channel = reliable ? props->control_data_label_ : props->data_label_;
    const auto send = reliable ? MiniRtcSendReliableDataFrame : MiniRtcSendDataFrame;
    if (send(props->peer_, message.data(), message.size(), channel.c_str()) != 0) return;
    LOG_DEBUG("Requested display {} for {} on {}", index + 1, props->remote_id_, channel);
    const int previous = props->selected_display_;
    props->selected_display_ = index;
    // Promoting the side pane's display swaps the two halves.
    if (view.split_display == index && previous != index) OpenSplitDisplay(view, previous);
    view.window->set_selected_display(index);
    view.resolution_choices = {};
    view.window->global<ui::RemoteCursor>().invoke_reset();
    if (controlled_remote_id_ == props->remote_id_) ui_->pointer_motion = {};
    {
      std::lock_guard lock(props->remote_cursor_state_mutex_);
      props->cursor_presentation_ = {};
    }
  });
  const auto send_privacy = [&view](bool relock) {
    const auto& props = view.session;
    if (!props->peer_ || props->view_only_ || (!relock && !props->control_mouse_) ||
        props->connection_status_.load() != MiniRtcConnectionStatus::MiniRtcConnectionConnected) return;
    RemoteAction action{};
    action.type = ControlType::privacy_command;
    {
      std::lock_guard lock(props->privacy_status_mutex_);
      const auto& status = props->privacy_status_;
      const uint64_t now = SDL_GetTicks();
      const auto controls = GetPrivacyControlState(
          status, props->privacy_status_received_, props->privacy_command_pending_,
          now - props->privacy_status_tick_, now - props->privacy_command_tick_);
      const bool can_lock = props->privacy_status_received_ && status.supported &&
          now - props->privacy_status_tick_ <= 5000 &&
          (!props->privacy_command_pending_ || now - props->privacy_command_tick_ >= 15000);
      if (!props->privacy_desktop_available_ || !(relock ? can_lock : controls.can_toggle)) return;
      action.pc.flag = relock ? PrivacyCommandFlag::lock
          : controls.active ? PrivacyCommandFlag::disable : PrivacyCommandFlag::enable;
      action.pc.block_local_input = true;
      props->privacy_command_pending_ = true;
      props->privacy_command_tick_ = now;
      props->privacy_request_revision_ = status.revision;
    }
    const auto message = action.to_json();
    if (MiniRtcSendReliableDataFrame(props->peer_, message.data(), message.size(),
                              props->control_data_label_.c_str()) != 0) {
      std::lock_guard lock(props->privacy_status_mutex_);
      props->privacy_command_pending_ = false;
      if (!relock) props->privacy_status_received_ = false;
      LOG_WARN("Privacy command send failed");
    }
  };
  stream->on_toggle_privacy([send_privacy] { send_privacy(false); });
  stream->on_lock_privacy([send_privacy] { send_privacy(true); });
  stream->on_dismiss_privacy_unlock([&view] {
    std::lock_guard lock(view.session->privacy_status_mutex_);
    view.session->privacy_unlock_notice_ = false;
  });
  stream->on_toggle_mouse_control([this, &view] {
    const auto& props = view.session;
    if (!props->connection_established_) {
      return;
    }
    const bool view_only = props->control_mouse_;
    if (controlled_remote_id_ == props->remote_id_ || !gallery_group_control_id_.empty())
      ReleaseControl();
    if (view_only) {
      if (microphone_target_ == props) StopMicrophone();
      props->clipboard_focused_ = false;
    }
    props->view_only_ = view_only;
    if (view_only) clipboard_.RevokeSessionFileOffers(props->remote_id_);
    props->control_mouse_ = !view_only;
    props->enable_mouse_control_ = props->control_mouse_;
    SetStreamKeyboardFocus(view, true);
  });
  stream->on_change_video_settings([&view](int quality, int frame_rate_index,
                                          int preference) {
    const auto& props = view.session;
    if (!props->peer_ ||
        props->connection_status_.load() != MiniRtcConnectionStatus::MiniRtcConnectionConnected)
      return;
    RemoteAction action{};
    action.type = ControlType::video_settings;
    if (frame_rate_index < 0 || frame_rate_index >= int(kVideoFrameRates.size())) return;
    action.vs = {quality, kVideoFrameRates[frame_rate_index], preference};
    if (!ValidVideoSettings(action.vs) ||
        (action.vs.frame_rate > 60 && !props->high_frame_rate_supported_))
      return;
    {
      std::lock_guard lock(props->video_settings_mutex_);
      if (!props->video_settings_supported_) return;
      action.vs.request_id = props->video_settings_.request_id + 1;
      const auto message = action.to_json();
      if (MiniRtcSendReliableDataFrame(props->peer_, message.data(), message.size(),
                                props->control_data_label_.c_str()) != 0)
        return;
      props->video_settings_ = action.vs;
      props->video_settings_pending_ = true;
      props->video_settings_failed_ = false;
      props->video_settings_request_tick_ = SDL_GetTicks();
    }
  });
  stream->on_change_remote_resolution([this, &view](int index) {
    const auto& props = view.session;
    if (!props->peer_ || props->closing_ || props->view_only_ || index < 0 ||
        props->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected ||
        view.resolution_choices.display_id != props->selected_display_ ||
        index >= int(view.resolution_choices.modes.size())) return;
    RemoteAction action;
    action.type = ControlType::display_resolution;
    {
      std::lock_guard lock(props->display_resolution_mutex_);
      auto& state = props->display_resolution_;
      const DisplayResolutionChange selection{props->selected_display_,
          view.resolution_choices.display_key, view.resolution_choices.modes[index]};
      // Explicitly choosing the current mode also establishes a preference.
      const auto current = std::find_if(state.displays.begin(), state.displays.end(),
          [&](const auto& display) {
            return SupportsDisplayResolution(display, selection) &&
                   display.current == selection.resolution;
          });
      if (!state.pending && current != state.displays.end()) {
        if (!remote_resolutions_.Remember(props->device_preference_key_,
                current->CurrentPreference()))
          LOG_WARN("Could not save remote display resolution");
        return;
      }
      if (!state.Begin(selection, SDL_GetTicks())) return;
      action.resolution_change = state.requested;
    }
    const auto message = action.to_json();
    if (MiniRtcSendReliableDataFrame(props->peer_, message.data(), message.size(),
                                    props->control_data_label_.c_str()) != 0) {
      std::lock_guard lock(props->display_resolution_mutex_);
      if (props->display_resolution_.requested.request_id == action.resolution_change.request_id) {
        props->display_resolution_.pending = false;
        props->display_resolution_.failed = true;
      }
    }
  });
  stream->on_toggle_audio([this, &view] {
    const auto& props = view.session;
    if (!props->connection_established_) {
      return;
    }
    if (props->audio_capture_button_pressed_)
      MuteRemoteAudio(props);
    else
      UnmuteRemoteAudio(props);
    SyncAudioPlayback();
  });
  stream->on_toggle_microphone([this, &view] { ToggleMicrophone(view.session); });
  stream->on_select_file([this, &view] {
    OpenFileManager(view.session->remote_id_);
  });
  stream->on_open_terminal([this, &view] {
    OpenRemoteTerminal(view.session->remote_id_, false);
  });
  stream->on_toggle_drop_paste([](bool enabled) {
    LOG_INFO("Stream drop-paste toggled: {}", enabled ? "on" : "off");
  });
  stream->on_toggle_transfer_pause([this, remote_id = view.session->remote_id_] {
    const bool next_paused = !transfers_.IsPaused();
    transfers_.SetPaused(next_paused);
    clipboard_.SetFileTransferPaused(next_paused);
    chat_.SendTransferPause(remote_id, next_paused);
    SyncFileTransferNotifications();
    LOG_INFO("File transfer pause toggled: {}", next_paused ? "paused" : "resumed");
  });
  stream->on_cancel_transfer([this, remote_id = view.session->remote_id_] {
    transfers_.CancelAllActive();
    clipboard_.CancelActiveFileTransfers();
    chat_.SendTransferCancel(remote_id);
    SyncFileTransferNotifications();
    LOG_INFO("File transfer cancelled by user");
  });
#ifndef __OHOS__
  struct DropBatch {
    int x, y;
    std::vector<std::string> paths;
  };
  stream->window().on_file_dropped(
      [this, window = slint::ComponentWeakHandle(stream), session = view.session,
       pending = std::weak_ptr<DropBatch>{}](const slint::SharedString& path) mutable {
        const auto target = window.lock();
        if (!target || (*target)->get_modal_visible() || (*target)->get_fullscreen_transitioning() ||
            !session->stream_window_open_ || session->view_only_ ||
            session->closing_ ||
            session->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected)
          return;
        const auto& stream = *target;
        const auto local = FileDropPosition(stream->window());
        const auto message = UiText(localization::Literal(
            "无法发送到此位置，请在文件管理器中选择目标目录。", localization_language_index_));
        auto fallback_send = [this, window, session, message](
            std::vector<std::string> paths, bool drop_paste, bool has_pt, int drop_x, int drop_y) {
          slint::invoke_from_event_loop(
              [this, window, session, message, paths = std::move(paths),
               drop_paste, has_pt, drop_x, drop_y] {
            if (session->closing_ || session->view_only_ || !session->stream_window_open_ ||
                FindRemoteSession(session->remote_id_) != session) return;
            const auto t = window.lock();
            const bool allow_drop_paste = drop_paste && (!t || (*t)->get_drop_paste_enabled());
            bool queued = false;
            for (const auto& p : paths) {
              if (allow_drop_paste) {
                if (chat_.SendFile(session->remote_id_, p, "drop_paste", true, has_pt,
                                   drop_x, drop_y))
                  queued = true;
              } else if (transfers_.ProcessSelectedFile(p, session, file_label_, session->remote_id_)) {
                queued = true;
              }
            }
            if (!queued) {
              if (t) (*t)->invoke_show_drop_error(message);
            }
          });
        };
        int screen_x = -1, screen_y = -1;
        bool has_drop_point = false;
        if (local) {
          const float y = local->y - stream->get_video_area_top();
          if (!stream->invoke_is_local_control_area(local->x, y)) {
            std::optional<VideoPoint> point;
            {
              std::lock_guard lock(session->video_frame_mutex_);
              point = MapVideoPoint(local->x, y, stream->get_video_area_width(),
                  stream->get_video_area_height(), session->video_width_, session->video_height_);
            }
            if (point) {
              std::lock_guard lock(session->remote_version_mutex_);
              const int index = session->selected_display_;
              if (index >= 0 && index < static_cast<int>(session->display_info_list_.size())) {
                const auto& d = session->display_info_list_[index];
                if (d.width > 0 && d.height > 0) {
                  screen_x = d.left + std::min(static_cast<int>(point->x * d.width), d.width - 1);
                  screen_y = d.top + std::min(static_cast<int>(point->y * d.height), d.height - 1);
                  has_drop_point = true;
                }
              }
              if (!has_drop_point && session->video_width_ > 0 && session->video_height_ > 0) {
                screen_x = std::min(static_cast<int>(point->x * session->video_width_),
                                    session->video_width_ - 1);
                screen_y = std::min(static_cast<int>(point->y * session->video_height_),
                                    session->video_height_ - 1);
                has_drop_point = true;
              }
            }
          }
        }
        LOG_INFO("Stream file drop: local={} has_drop_point={} ({},{}) path={}",
                 local.has_value(), has_drop_point, screen_x, screen_y, std::string(path));
        // Winit delivers one event per path. Resolve the destination once for
        // all paths in this native drop, independent of later pointer motion.
        auto batch = pending.lock();
        if (!batch || batch->x != screen_x || batch->y != screen_y) {
          batch = std::make_shared<DropBatch>(DropBatch{screen_x, screen_y, {}});
          pending = batch;
          slint::invoke_from_event_loop([this, window, session, batch, has_drop_point, fallback_send] {
            if (session->closing_ || session->view_only_ || !session->stream_window_open_ || !window.lock() ||
                FindRemoteSession(session->remote_id_) != session) return;
            if (!has_drop_point) {
              fallback_send(std::move(batch->paths), true, false, 0, 0);
              return;
            }
            auto paths_copy = batch->paths;
            const int drop_x = batch->x;
            const int drop_y = batch->y;
            auto on_drop_error = [fallback_send, paths = std::move(paths_copy),
                                  drop_x, drop_y]() mutable {
              fallback_send(std::move(paths), true, true, drop_x, drop_y);
            };
            if (!transfers_.CopyToPoint(session->remote_id_, std::move(batch->paths),
                                        batch->x, batch->y, on_drop_error)) {
              on_drop_error();
            }
          });
        }
        batch->paths.emplace_back(std::string(path));
      });
#endif
  stream->on_toggle_stats([&view] {
    view.session->net_traffic_stats_button_pressed_ =
        !view.session->net_traffic_stats_button_pressed_;
  });
  auto annotation_model = std::make_shared<slint::VectorModel<ui::AnnotationMark>>();
  stream->set_annotation_marks(annotation_model);
  stream->on_annotation_add_point([annotation_model](float x, float y, int color_index) {
    if (annotation_model->row_count() >= 400) {
      annotation_model->erase(0);
    }
    annotation_model->push_back(ui::AnnotationMark{x, y, color_index});
  });
  stream->on_annotation_clear([annotation_model] {
    annotation_model->set_vector({});
  });
  stream->on_send_android_nav([this, &view](slint::SharedString action) {
    if (!view.session || !view.session->peer_) return;
    const std::string payload = nlohmann::json{
        {"type", "yundesk_android_nav"},
        {"action", std::string(action)},
    }.dump();
    MiniRtcSendReliableDataFrame(view.session->peer_, payload.data(),
                                 payload.size(), control_data_label_.c_str());
  });
  stream->on_switch_remote_ime([this, &view] {
    const auto& props = view.session;
    if (!props || !props->peer_ || props->closing_ || props->view_only_ ||
        props->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
      return;
    }
    const std::string payload = nlohmann::json{{"type", "yundesk_switch_ime"}}.dump();
    if (MiniRtcSendReliableDataFrame(props->peer_, payload.data(), payload.size(),
                                     props->control_data_label_.c_str()) == 0) {
      view.window->invoke_show_ime_toast(Localized("正在切换远端输入法…"));
    }
  });
  stream->on_toggle_fullscreen([this, &view] {
#if defined(__APPLE__)
    if (IsStreamWindowFullscreenTransitioning(view.window->window().appkit_view())) return;
    ui_->mac_main_activation_attempts = 0;
#endif
    EndSensitivityCapture(view);
    view.sensitivity_capture = StreamView::SensitivityCapture::Ready;
    auto& stream = view.window;
    view.ObserveWindowState();
    const bool enter_fullscreen = !stream->get_fullscreen_enabled();
#if !defined(__APPLE__)
    stream->set_fullscreen_enabled(enter_fullscreen);
#endif
    auto& window = stream->window();
#if defined(__APPLE__)
    if (enter_fullscreen) MacActivateWindow(window.appkit_view());
#endif
    window.request_redraw();
#if defined(_WIN32)
    if (!enter_fullscreen)
      stream->set_fullscreen_top_padding(view.windows_fullscreen.Update(window.win32_hwnd(), false));
#endif
    window.set_fullscreen(enter_fullscreen);
#if defined(_WIN32)
    if (enter_fullscreen)
      stream->set_fullscreen_top_padding(view.windows_fullscreen.Update(window.win32_hwnd(), true));
#endif
#if defined(__APPLE__)
    NotifyVideoFrameReady(*view.session);
#endif
  });
  stream->on_reconnect_session([this, &view] {
    if (FindRemoteSession(view.session->remote_id_) == view.session) {
      if (ui_) ui_->auto_reconnect_budgets.erase(view.session->remote_id_);
      ReconnectSession(view.session->remote_id_);
    }
  });
  stream->on_disconnect([this, &view] {
    if (FindRemoteSession(view.session->remote_id_) == view.session)
      DisconnectSession(view.session->remote_id_);
  });
  stream->on_pointer_input([this, &view](slint::PointerEventButton button,
                                        slint::PointerEventKind kind, float x,
                                        float y) {
    if (kind == slint::PointerEventKind::Cancel) {
      // Pointer capture can end while the same window still owns the keyboard.
      if (ui_->gallery_control_id.empty() &&
          controlled_remote_id_ == view.session->remote_id_) {
        ReleasePressedMouseButtons(view.window->get_game_mouse_active());
      }
      return;
    }
    const auto mouse_button = static_cast<int>(button);
    const bool relative = view.window->get_game_mouse_active();
    const bool accepted = AcceptStreamInput(view);
    bool send = false;
    if (accepted && relative) {
      send = kind != slint::PointerEventKind::Move && FlushGameMouseMotion(view);
    } else if (accepted && view.sensitivity_capture == StreamView::SensitivityCapture::Active) {
      send = kind != slint::PointerEventKind::Move && FlushSensitivityCapture(view);
    } else if (accepted) {
      send = kind == slint::PointerEventKind::Up ||
          PrepareSensitivityCapture(view, {x, y}, kind == slint::PointerEventKind::Down);
    }
    if (send) {
      SendPointerInput(mouse_button, static_cast<int>(kind), x, y,
                       view.window->get_pointer_shift(), relative);
    }
    if (button == slint::PointerEventButton::Left && !relative) {
      if (kind == slint::PointerEventKind::Down && accepted &&
          view.window->get_drop_paste_enabled()) {
        const auto pos = view.window->window().position();
        const auto sz = view.window->window().size();
#if defined(__APPLE__)
        const float scale = std::max(1.0f, view.window->window().scale_factor());
        chat_.BeginDragOutWatch(view.session->remote_id_,
            static_cast<int>(pos.x / scale), static_cast<int>(pos.y / scale),
            static_cast<int>(sz.width / scale), static_cast<int>(sz.height / scale));
#else
        chat_.BeginDragOutWatch(view.session->remote_id_,
            pos.x, pos.y, static_cast<int>(sz.width), static_cast<int>(sz.height));
#endif
      } else if (kind == slint::PointerEventKind::Up) {
        chat_.CancelDragOutWatch(view.session->remote_id_);
      }
    }
    // A down over a letterbox or an inactive window never starts a remote drag.
    if (kind == slint::PointerEventKind::Down &&
        (!accepted || !ui_->pressed_mouse_buttons.count(mouse_button))) {
      view.window->invoke_set_remote_button(button, false);
    }
  });
  stream->on_scroll_input([this, &view](float dx, float dy, float x, float y) {
    const bool relative = view.window->get_game_mouse_active();
    if (!AcceptStreamInput(view)) return;
    const bool send = relative ? FlushGameMouseMotion(view)
        : view.sensitivity_capture == StreamView::SensitivityCapture::Active
            ? FlushSensitivityCapture(view)
            : !view.WaitingForSensitivityReentry();
    if (send)
      SendScrollInput(dx, dy, x, y, view.window->get_pointer_shift(),
                      IsPreciseScrollEvent(view.window->window()), relative);
  });
  stream->on_key_input([this, &view](slint::SharedString text, bool pressed,
                              bool control, bool alt, bool shift, bool meta) {
    if (!AcceptStreamInput(view) || !UpdateStreamKeyboardCapture(view)) return;
    SendKeyInput(std::string(text), pressed, control, alt, shift, meta);
  });
  stream->on_keyboard_focus_changed([this, &view](bool focused) {
    SetStreamKeyboardFocus(view, focused);
  });
  stream->on_keyboard_pointer_changed([this, &view] { UpdateStreamKeyboardCapture(view); });
}

void GuiApplication::UpdateTickInterval() {
  const auto visible = [](const auto& window) {
    return window->window().is_visible() && !window->window().is_minimized();
  };
  const bool rendering_video =
      exit_ || !ui_->streams.empty() || visible(ui_->wall)
#if defined(__APPLE__)
      || ui_->mac_main_activation_attempts > 0
#endif
      ;
  const bool hosting_session = HasActiveSession();
  const bool ui_active = visible(ui_->main) || !ui_->file_browsers.empty() ||
      !ui_->batch_operations.empty() || show_connection_status_window_ ||
      !session_cleanup_tasks_.empty() || !controller_cleanup_tasks_.empty() ||
      connection_peer_cleanup_.valid();
  // Reserve 60Hz ticks strictly for active remote video rendering; host-only
  // sessions use 30Hz (matching throttled cursor capture) and static UI 12.5Hz.
  const auto interval = rendering_video ? 16ms
      : hosting_session ? 33ms
      : ui_active ? 80ms
      : 250ms;
  if (ui_->timer.interval() != interval)
    ui_->timer.start(slint::TimerMode::Repeated, interval, [this] { Tick(); });
}

void GuiApplication::Tick() {
#if _WIN32
  bool os_session_ending = false;
  if (ui_) {
    ui_->session_end.Start();  // Retry a transient native-window creation failure.
    if (ui_->session_end.Ending()) {
      os_session_ending = true;
      exit_ = true;
    }
  }
  auto& runtime_daemon = platform::WindowsRuntimeDaemon::Instance();
  if (os_session_ending) runtime_daemon.Shutdown(false);
  else if (!exit_) runtime_daemon.PulseGuiHeartbeat();
#endif
  if (exit_) {
    UpdateTickInterval();
    BeginShutdown();
    if (ShutdownDrained()) slint::quit_event_loop();
    return;
  }
  PollDiagnosticExport();
#ifdef _WIN32
  PollReceiveFolderDialog();
  TickLocalHost();
#endif
  TickLan();
  TickControllerTrust();
  TickMicrophone();
  auto& lan_dialog = ui_->Window(ui_->wall->get_lan_open());
  if (LanAvailable()) {
    const auto address = lan_->identity().settings().value("address", "");
    ui_->main->set_lan_listen_all(lan_->identity().listen_all());
    ui_->main->set_lan_password_pending(lan_->password_pending());
    ui_->main->set_lan_listening(lan_->listening());
    if (lan_connecting_ && lan_connecting_->authorized) {
      lan_dialog->set_lan_open(false);
      lan_connecting_.reset();
    } else if (lan_connecting_ && lan_connecting_->closing) {
      const auto& observed = lan_connecting_->observed_host_key;
      if (!observed.empty()) {
        lan_dialog->set_lan_key_change(
            UiText(lan_expected_key_ + "\n↓\n" + observed));
        lan_dialog->set_lan_access_password("");
        lan_expected_key_ = observed;
        lan_saved_password_ = false;
        lan_error_ = "HostKeyChanged";
      }
      lan_connecting_.reset();
    }
    lan_dialog->set_lan_connecting(lan_connecting_ != nullptr);
    int retry_after = 0;
    if (lan_dialog->get_lan_open()) {
      try {
        retry_after = lan_->RetryAfter(
            std::string(lan_dialog->get_lan_remote_address()),
            lan::ParsePort(std::string(lan_dialog->get_lan_remote_port())));
      } catch (const std::exception&) {
        // An incomplete address has no cooldown; input validation handles it.
      }
    }
    lan_dialog->set_lan_retry_after(retry_after);
    if (auto password = lan_->TakeNewPassword(); !password.empty())
      ui_->main->set_lan_new_password(UiText(password));
    const auto& available_interfaces = lan_->interfaces();
    const auto previous = ui_->main->get_lan_interfaces();
    bool changed = !previous || previous->row_count() != available_interfaces.size();
    for (size_t i = 0; !changed && i < available_interfaces.size(); ++i)
      changed = std::string_view(previous->row_data(i).value()) !=
                available_interfaces[i].address;
    if (changed) {
      std::vector<slint::SharedString> addresses;
      addresses.reserve(available_interfaces.size());
      std::vector<slint::SharedString> labels;
      labels.reserve(available_interfaces.size());
      for (const auto& network_interface : available_interfaces) {
        const auto& ip = network_interface.address;
        addresses.push_back(UiText(ip));
        labels.push_back(
            UiText(ip.find(':') == std::string::npos ? ip : "[" + ip + "]"));
      }
      ui_->main->set_lan_interface_labels(
          std::make_shared<slint::VectorModel<slint::SharedString>>(
              std::move(labels)));
      ui_->main->set_lan_interfaces(
          std::make_shared<slint::VectorModel<slint::SharedString>>(std::move(addresses)));
    }
    // Keep the current displayed address while it remains available, including
    // when a previously missing preferred address returns during a port edit.
    const auto previous_address = std::string(ui_->main->get_lan_listener_ip());
    auto display_address = previous_address.empty() ? address : previous_address;
    int interface_index = -1;
    for (size_t i = 0; i < available_interfaces.size(); ++i)
      if (available_interfaces[i].address == display_address) {
        interface_index = static_cast<int>(i);
        break;
      }
    if (interface_index < 0) {
      interface_index = available_interfaces.empty() ? -1 : 0;
      display_address = interface_index == 0
          ? available_interfaces.front().address : "";
    }
    const auto port =
        UiText(std::to_string(lan_->PortFor(display_address)));
    if (previous_address != display_address) {
      // A disappearing address must not transfer its unfinished port edit to
      // another interface. Explicit selection commits the old edit first.
      if (!previous_address.empty() && ui_->main->get_lan_port_dirty()) {
        ui_->main->set_lan_access_warning_endpoint(UiText(previous_address));
        ui_->main->set_lan_access_warning("Selected LAN interface is unavailable");
      }
      ui_->main->set_lan_port_dirty(false);
      ui_->main->set_lan_endpoint_error("");
      ui_->main->set_lan_local_port(port);
    }
    ui_->main->set_lan_listener_ip(UiText(display_address));
    ui_->main->set_lan_listener_ipv6(display_address.find(':') !=
                                     std::string::npos);
    ui_->main->set_lan_listener_port(port);
    ui_->main->set_lan_interface_index(interface_index);
    ui_->main->set_lan_interface_draft_index(interface_index);
    if (!ui_->main->get_lan_port_editing() && !ui_->main->get_lan_port_dirty())
      ui_->main->set_lan_local_port(port);
    ui_->main->set_lan_listener_error(UiText(
        display_address.empty() && !lan_->identity().listen_all()
                                ? "Selected LAN interface is unavailable"
                                : lan_->ListenerError(display_address)));
    // Show failures one address at a time, without interrupting edits or another
    // dialog. A working listener must not clear another address's error.
    if (ui_->main->get_lan_mode() && ui_->main->get_can_show_release_welcome() &&
        !ui_->main->get_lan_port_editing() && !ui_->main->get_lan_port_dirty()) {
      if (auto issue = lan_->TakeListenerWarning()) {
        ui_->main->set_lan_access_warning_endpoint(
            UiText(lan::FormatEndpoint(issue->address, issue->port)));
        ui_->main->set_lan_access_warning(UiText(issue->error));
      }
    }
  }
  {
    static std::vector<std::string> last_iface_addrs;
    static unsigned last_web_port = 0;
    static std::string cached_web_url;
    static std::string last_pushed_url = "\x01";

    if (LanAvailable() && lan_web_viewer_ && lan_web_viewer_->listening() &&
        lan_web_viewer_->port() > 0) {
      const unsigned cur_port = lan_web_viewer_->port();
      std::vector<std::string> cur_iface_addrs;
      cur_iface_addrs.reserve(lan_->interfaces().size());
      for (const auto& iface : lan_->interfaces()) {
        cur_iface_addrs.push_back(iface.address);
      }
      if (cur_port != last_web_port || cur_iface_addrs != last_iface_addrs ||
          cached_web_url.empty()) {
        last_web_port = cur_port;
        last_iface_addrs = std::move(cur_iface_addrs);

        const auto physical_ifaces =
            lan::LocalIpInterfaces(/*physical_only=*/true);
        const std::string primary_route_ipv4 =
            wol::DiscoverPrimaryHostNetInfo().ipv4;

        std::vector<lan::WebDirectIpCandidate> candidates;
        candidates.reserve(physical_ifaces.size() + lan_->interfaces().size());
        for (const auto& iface : physical_ifaces) {
          candidates.push_back(
              {iface.address, iface.prefix_length, /*physical=*/true});
        }
        for (const auto& iface : lan_->interfaces()) {
          bool already_physical = false;
          for (const auto& phys : physical_ifaces) {
            if (phys.address == iface.address) {
              already_physical = true;
              break;
            }
          }
          if (!already_physical) {
            candidates.push_back(
                {iface.address, iface.prefix_length, /*physical=*/false});
          }
        }

        std::string best_ip =
            lan::SelectPreferredWebDirectIp(candidates, primary_route_ipv4);
        if (best_ip == "127.0.0.1") {
          const std::string listener_ip(ui_->main->get_lan_listener_ip());
          if (!listener_ip.empty() &&
              !lan::IsLikelyVirtualTunIpv4(listener_ip, 0, false)) {
            best_ip = listener_ip;
          }
        }
        const std::string host_part =
            (best_ip.find(':') != std::string::npos && best_ip.front() != '[')
                ? ("[" + best_ip + "]")
                : best_ip;
        cached_web_url =
            "https://" + host_part + ":" + std::to_string(cur_port);
      }
    } else {
      last_web_port = 0;
      last_iface_addrs.clear();
      cached_web_url.clear();
    }

    if (cached_web_url != last_pushed_url) {
      last_pushed_url = cached_web_url;
      ui_->main->set_web_direct_url(UiText(cached_web_url));
      ui_->wall->set_web_direct_url(UiText(cached_web_url));
      slint::Image qr_img;
      if (!cached_web_url.empty()) {
        const auto qr = lan::EncodeQrCode(cached_web_url);
        if (!qr.empty()) {
          constexpr int kBorder = 4;
          const int dim = qr.size + kBorder * 2;
          slint::SharedPixelBuffer<slint::Rgb8Pixel> buf(
              static_cast<uint32_t>(dim), static_cast<uint32_t>(dim));
          auto* px = buf.begin();
          for (int y = 0; y < dim; ++y) {
            for (int x = 0; x < dim; ++x) {
              const uint8_t v =
                  qr.at(x - kBorder, y - kBorder) ? 15 : 255;
              px[y * dim + x] = slint::Rgb8Pixel{v, v, v};
            }
          }
          qr_img = slint::Image(buf);
        }
      }
      ui_->main->set_web_direct_qr_image(qr_img);
    }
  }
  const auto lan_message = lan_error_.rfind("ConnectionFailed", 0) == 0
                               ? std::string("ConnectionFailed")
                               : lan_error_;
  lan_dialog->set_lan_message(UiText(lan_message));
  PollUpdateCheck();
  PollPublicAccount();
  HandleSessionCleanup();
  HandlePasswordChangeResult();
  HandleCredentialRecovery();
  if (!peer_ && (managed_host_frontend_ || IdConnectionsAllowed())) {
    signal_connection_indicator_.Reset();
    CreateConnectionPeer();
  }
#if defined(__linux__) && !defined(__OHOS__)
  HeadlessConsole::Instance().Poll(
      signal_connected_.load(),
      [this](const std::string& password) { RequestPasswordChange(password); },
      [this] {
        const auto password = GenerateRandomPassword(password_saved_);
        if (password) RequestPasswordChange(*password);
        else HeadlessConsole::Instance().NotifyKey("console_random_failed");
      },
      [this] { exit_ = true; });
#endif

  auto clipboard_update = ClipboardController::LocalUpdate::Poll;
  SDL_Event event;
#if defined(__APPLE__)
  // Slint's winit backend owns the macOS AppKit event loop. SDL_PollEvent()
  // implicitly pumps Cocoa events, so calling it from this Slint timer would
  // re-enter winit's event handler and abort the process. Only drain events
  // that are already in SDL's queue; clipboard changes are polled below and
  // tray/window actions use direct Slint callbacks on macOS.
  while (SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_EVENT_FIRST,
                        SDL_EVENT_LAST) > 0) {
#else
  while (SDL_PollEvent(&event)) {
#endif
    if (event.type == SDL_EVENT_QUIT) {
      exit_ = true;
#ifndef __OHOS__
    } else if (event.type == SDL_EVENT_AUDIO_DEVICE_REMOVED) {
      HandleMicrophoneDeviceRemoved(event.adevice.which);
#endif
    } else if (event.type == SDL_EVENT_CLIPBOARD_UPDATE) {
#ifdef __OHOS__
      // Harmony's pasteboard reports content changes without an SDL owner.
      clipboard_update = ClipboardController::LocalUpdate::ExternalChange;
#else
      if (!event.clipboard.owner)
        clipboard_update = ClipboardController::LocalUpdate::ExternalChange;
      else if (clipboard_update == ClipboardController::LocalUpdate::Poll)
        clipboard_update = ClipboardController::LocalUpdate::Check;
#endif
    }
  }
  clipboard_.HandleLocalUpdate(clipboard_update);
  clipboard_.ApplyPendingRemoteText();
  SyncClipDevices();
  clip_sync_.Tick(clipboard_update == ClipboardController::LocalUpdate::ExternalChange);
  SyncClipSyncUi();
  chat_.Poll();
  SyncSessionChatUi();
  SyncRemoteTerminalUi();
  ProcessAutomationRequests();
#ifndef __OHOS__
  std::string activation_token;
  bool activation_requested =
      ui_->activation_receiver && ui_->activation_receiver->TakeRequest(&activation_token);
#ifdef __APPLE__
  if (ui_->tray) {
    const auto reopen = ui_->tray->TakeReopenRequest();
    if (reopen == MacTray::ReopenRequest::MainWindow) activation_requested = true;
    if (reopen == MacTray::ReopenRequest::Dock && !activation_requested)
      ShowWindowForDockReopen();
  }
#endif
  if (activation_requested) ShowMainWindow(activation_token);
#endif
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
  if (ui_->main_activation_attempts > 0) {
    --ui_->main_activation_attempts;
    const auto& window = ui_->main->window();
    if (window.wayland_surface()) {
      if (platform::ActivateWaylandWindow(window.wayland_display(),
              window.wayland_surface(), ui_->main_activation_token))
        ui_->main_activation_attempts = 0;
    } else {
      if (!ui_->x11_focus_display) ui_->x11_focus_display = XOpenDisplay(nullptr);
      if (X11ActivateWindow(ui_->x11_focus_display, "YunDesk"))
        ui_->main_activation_attempts = 0;
    }
    if (ui_->main_activation_attempts == 0) ui_->main_activation_token.clear();
  }
  if (ui_->tray) {
    ui_->tray->ProcessEvents();
  }
#elif defined(_WIN32)
  if (ui_->tray) {
    ui_->tray->ProcessEvents();
  }
#endif
  if (ui_->login_launch_tray.pending()) {
    bool tray_ready_now = false;
#if _WIN32
    tray_ready_now = ui_->tray && ui_->tray->IsReady();
#endif
    const auto poll_time = std::chrono::steady_clock::now();
    if (ui_->login_launch_tray.Poll(poll_time, tray_ready_now) ==
        LoginLaunchTrayPolicy::Action::kRetryMinimizeToTray) {
      if (ui_->login_launch_tray.CompleteRetry(MinimizeMainWindowToTray(),
                                               poll_time) ==
          LoginLaunchTrayPolicy::Action::kShowMainWindow) {
        LOG_WARN(
            "System tray did not become ready during login startup; showing "
            "main window");
        PresentInitialMainWindow();
      }
    }
  }
  const auto now = std::chrono::steady_clock::now();

  if (need_to_rejoin_ && now - last_rejoin_check_time_ >= 1s) {
    last_rejoin_check_time_ = now;
    HandlePendingRejoins();
  }

#ifdef __APPLE__
  if (!ui_->keychain_preparation_started && ui_->main->window().is_visible() &&
      !ui_->main->window().is_minimized()) {
    ui_->keychain_preparation_started = true;
    std::vector<std::string> remembered;
    for (const auto& [_, record] : recent_connections_)
      if (record.remember_password && record.controller_id.empty()) remembered.push_back(record.remote_id);
    ui_->keychain_preparation = std::async(std::launch::async,
        [store = thumbnail_, cache = cache_path_, ids = std::move(remembered)] {
          return store->PrepareMacKeychain(cache, ids);
        });
  }
  if (ui_->keychain_preparation.valid() && ui_->keychain_preparation.wait_for(0ms) ==
      std::future_status::ready && ui_->keychain_preparation.get())
    reload_recent_connections_ = true;
#endif
  const bool was_reloading_recent_connections = reload_recent_connections_;
  HandleRecentConnections();
  if (was_reloading_recent_connections && !reload_recent_connections_) {
    ui_->recent_model_signature.clear();
    ui_->recent_preview_images.clear();
  }
  HandleConnectionStatusChange();
  HandlePendingPresenceProbe();
  HandlePresenceProbeTimeout();
  HandlePrivacy();
  if (privacy_settings_changed_) {
    for (const auto& window : {ui_->main, ui_->wall})
      window->set_privacy_local_unlock_allowed(config_center_->IsPrivacyLocalUnlockAllowed());
    privacy_settings_changed_ = false;
  }
  HandleScreenLock();
  HandleWindowsServiceIntegration();
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
  SyncXWaylandWindowActivation();
#else
  SyncStreamKeyboardFocus();
#endif
  auto* focused_stream = focus_on_stream_window_ ? FindStreamView(controlled_remote_id_) : nullptr;
  if (focused_stream) UpdateStreamKeyboardCapture(*focused_stream);
  SyncCaptureToolkitHotkeys();
  if (devices_.TakeFullscreenToggle() && focused_stream && ui_->gallery_control_id.empty())
    focused_stream->window->invoke_toggle_fullscreen();
  if (const int display_action = devices_.TakeDisplayShortcut();
      display_action != -999 && ui_->gallery_control_id.empty()) {
    auto* target_stream = focused_stream ? focused_stream
                                         : (display_action == -12 ? FindStreamView(controlled_remote_id_) : nullptr);
    if (display_action == -12) {
      if (target_stream) {
        const auto& props = target_stream->session;
        if (props && props->peer_ && !props->closing_ && !props->view_only_ &&
            props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
          const std::string payload = nlohmann::json{{"type", "yundesk_switch_ime"}}.dump();
          if (MiniRtcSendReliableDataFrame(props->peer_, payload.data(), payload.size(),
                                           props->control_data_label_.c_str()) == 0) {
            target_stream->window->invoke_show_ime_toast(Localized("正在切换远端输入法…"));
          }
        }
      }
    } else if (focused_stream) {
#ifdef __APPLE__
    if (display_action == -10 || display_action == -11) {
      const bool one_shot = (display_action == -10);
      if (focused_stream->window->get_voice_bar_open()) {
        if (!one_shot) {
          HideMacVoiceInputPanel();
          focused_stream->window->set_voice_bar_open(false);
          UpdateStreamKeyboardCapture(*focused_stream);
        }
      } else if (focused_stream->session && !focused_stream->session->view_only_) {
        focused_stream->window->set_voice_bar_open(true);
        ShowVoicePanel(*focused_stream, /*auto_close_on_commit=*/one_shot);
      }
    } else
#endif
    {
      const int count = static_cast<int>(focused_stream->display_model->row_count());
      if (count > 1) {
        const int cur = focused_stream->session->selected_display_.load();
        if (display_action >= 0 && display_action < count) {
          focused_stream->window->invoke_switch_display(display_action);
        } else if (display_action == -1) {
          focused_stream->window->invoke_switch_display((cur + count - 1) % count);
        } else if (display_action == -2) {
          focused_stream->window->invoke_switch_display((cur + 1) % count);
        } else if (display_action == -3) {
          for (int i = 0; i < count; ++i) {
            if (i != cur) focused_stream->window->invoke_open_display_window(i);
          }
        }
      }
    }
    }
  }
  devices_.UpdateInteractions(WindowFullscreenKeyDown());
  if (devices_.TakeLocalMuteFailure())
    ui_->main->set_offline_warning(UiText(localization::mute_local_audio_failed[localization_language_index_]));
  if (!ui_->gallery_control_id.empty()) keyboard_.SendHeartbeat(false);
  ShareLocalCursorState();

  CloseDisconnectedSessions();
  UpdateLocalization();
  SyncMainWindow();
  SyncGallery();
  SyncConnectionDialog();
  SyncPlatformDialogs();
  // A background or obstructed launch must not consume the first presentation.
  if (ui_->main->get_release_welcome_pending() &&
      ui_->main->window().is_visible() &&
      !ui_->main->window().is_minimized() &&
      ui_->main->get_can_show_release_welcome() &&
      !ui_->file_dialog_open && !HasActiveSession()) {
    ui_->main->set_release_welcome_open(true);
    auto sync_voice_shortcut_ui = [this]() {
    const std::string spec = config_center_->GetVoiceShortcutSpec();
    std::string label = localization::Literal("Option（单按）", localization_language_index_);
    if (!spec.empty()) {
      const auto p = spec.rfind(':');
      if (p != std::string::npos && p + 1 < spec.size()) {
        label = spec.substr(p + 1);
      }
    }
    ui_->main->set_voice_shortcut_label(UiText(label));
#ifdef __APPLE__
    SetMacVoiceShortcutIndex(config_center_->GetVoiceShortcutIndex());
    SetMacVoiceShortcutSpec(spec);
#endif
  };
  ui_->main->set_voice_shortcut_index(config_center_->GetVoiceShortcutIndex());
  sync_voice_shortcut_ui();
  ui_->main->on_start_record_voice_shortcut([this, sync_voice_shortcut_ui]() {
#ifdef __APPLE__
    StartMacVoiceShortcutCapture(
        [this, sync_voice_shortcut_ui](int kc, int mod_bits, const std::string& label) {
          const std::string spec = "kc:" + std::to_string(kc) + ":" + std::to_string(mod_bits) + ":" + label;
          slint::invoke_from_event_loop([this, spec, sync_voice_shortcut_ui]() {
            config_center_->SetVoiceShortcutSpec(spec);
            ui_->main->set_voice_shortcut_recording(false);
            sync_voice_shortcut_ui();
          });
        },
        [this]() {
          slint::invoke_from_event_loop([this]() {
            ui_->main->set_voice_shortcut_recording(false);
          });
        });
#endif
  });
  ui_->main->on_save_voice_shortcut([this, sync_voice_shortcut_ui](int index) {
    config_center_->SetVoiceShortcutIndex(index);
    config_center_->SetVoiceShortcutSpec("");
    sync_voice_shortcut_ui();
    for (auto& [_, other] : ui_->streams) {
      other.window->set_voice_shortcut_index(index);
    }
  });
  ui_->main->on_record_voice_shortcut([this, sync_voice_shortcut_ui](int mods, slint::SharedString text) {
    const std::string raw(text);
    std::string key;
    if (raw == " ") key = "Space";
    else if (raw == "\t") key = "Tab";
    else if (raw.size() == 3 && static_cast<unsigned char>(raw[0]) == 0xEF &&
             static_cast<unsigned char>(raw[1]) == 0x9C) {
      const int fn = static_cast<unsigned char>(raw[2]) - 0x84 + 1;
      if (fn >= 1 && fn <= 12) key = "F" + std::to_string(fn);
    } else if (raw.size() == 1 && static_cast<unsigned char>(raw[0]) >= 33 &&
               static_cast<unsigned char>(raw[0]) <= 126) {
      key = std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(raw[0]))));
    }
    if (key.empty()) return;
    std::string label;
    if (mods & 2) label += "⌃ + ";
    if (mods & 4) label += "⌥ + ";
    if (mods & 8) label += "⇧ + ";
    if (mods & 1) label += "⌘ + ";
    label += key;
    const std::string spec = std::to_string(mods) + ":" + key + ":" + label;
    config_center_->SetVoiceShortcutSpec(spec);
    sync_voice_shortcut_ui();
  });
  ui_->main->on_reset_voice_shortcut([this, sync_voice_shortcut_ui]() {
    config_center_->SetVoiceShortcutSpec("");
    config_center_->SetVoiceShortcutIndex(0);
    sync_voice_shortcut_ui();
  });
  ConnectCaptureSettings();
  ui_->main->set_release_welcome_pending(false);
    if (config_center_->SetLastPresentedRelease(CROSSDESK_VERSION) != 0) {
      LOG_WARN("Could not persist the displayed release version");
    }
  }
  SyncStreamWindows();
  SyncSessionVideoStats();
  UpdateVideoFrameScheduler();
  SyncIncomingControllers();
  SyncTrustedDevices();
  for (auto it = ui_->file_browsers.begin(); it != ui_->file_browsers.end();) {
    if (!it->second->Tick()) it = ui_->file_browsers.erase(it);
    else {
      if (it->second->Visible())
        it->second->SetPeerName(SessionDisplayName(it->first));
      ++it;
    }
  }
  SyncClipboardNotification();
  SyncFileTransferNotifications();
#if defined(_WIN32)
  bool any_ui_window_visible =
      ui_->main->window().is_visible() || ui_->wall->window().is_visible();
  if (!any_ui_window_visible) {
    for (const auto& [_, view] : ui_->streams) {
      if (view.Visible()) {
        any_ui_window_visible = true;
        break;
      }
    }
  }
  ui_->host_power_guard.Refresh(any_ui_window_visible);
  if (ui_->host_power_guard.TakeWakeEvent()) {
    LOG_INFO("Windows woke from sleep; scheduling signaling reconnect");
    ui_->wake_reconnect_at =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
  }
  if (ui_->wake_reconnect_at &&
      std::chrono::steady_clock::now() >= *ui_->wake_reconnect_at) {
    ui_->wake_reconnect_at.reset();
    next_device_report_at_ = std::chrono::steady_clock::time_point{};
    if ((managed_host_frontend_ || IdConnectionsAllowed()) && peer_) {
      LOG_INFO("Reconnecting signaling server after Windows wake");
      ForceSignalReconnect(false);
    }
  }
#elif defined(__APPLE__)
  if (ui_->host_power_guard.TakeWakeEvent()) {
    LOG_INFO("macOS woke from sleep; scheduling signaling reconnect");
    ui_->wake_reconnect_at = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  }
  if (ui_->wake_reconnect_at &&
      std::chrono::steady_clock::now() >= *ui_->wake_reconnect_at) {
    ui_->wake_reconnect_at.reset();
    if (IdConnectionsAllowed() && peer_) {
      LOG_INFO("Reconnecting signaling server after macOS wake");
      ForceSignalReconnect(false);
    }
  }
  // Native hide/show may complete after its callback. Re-evaluate after all
  // session windows have been synchronized, including the last session close.
  // Slint can reattach the view after the reopen event, especially on wake.
  // Only retry explicit activation. Never reveal a tray-only launch on unlock.
  if (ui_->mac_main_activation_attempts > 0) {
    --ui_->mac_main_activation_attempts;
    auto& window = ui_->main->window();
    if (!window.is_visible() || MacActivateWindow(window.appkit_view()))
      ui_->mac_main_activation_attempts = 0;
  }
  if (ui_->tray && !ui_->mac_main_activation_attempts) ui_->tray->SyncDockVisibility();
#endif
  UpdateTickInterval();
}

bool GuiApplication::IsUsingOfficialPublicService() const {
  const std::string active_host = config_center_->IsSelfHosted()
      ? config_center_->GetSignalServerHost()
      : config_center_->GetDefaultServerHost();
  return active_host.empty() || active_host == kOfficialPublicSignalHost;
}

void GuiApplication::SyncPublicAccountGate() {
  const bool need_login = IsUsingOfficialPublicService() &&
                          (!public_account_ || !public_account_->IsSignedIn());
  public_account_login_required_.store(need_login);
}

bool GuiApplication::SwitchToOfficialPublicService() {
  if (HasActiveSession()) return false;
  if (path_manager_) {
    const auto [was_sh, cur_h, cur_p] = GetSignalServerSettings(*config_center_);
    (void)was_sh;
    if (!cur_h.empty() && cur_h != kOfficialPublicSignalHost) {
      SaveLastSelfHostedEndpoint(path_manager_->GetCachePath(), cur_h, cur_p);
    }
  }
  const auto previous_route = GetSignalingRoute(*config_center_);
  if (config_center_->SetServerEndpoint(kOfficialPublicSignalHost,
                                        kOfficialPublicSignalPort) != 0 ||
      config_center_->SetSelfHosted(true) != 0) {
    return false;
  }
  SyncPublicAccountGate();
  if (public_account_ && public_account_->IsSignedIn()) {
    public_account_->HeartbeatAsync();
    next_public_account_heartbeat_ =
        std::chrono::steady_clock::now() + std::chrono::minutes(4);
  }
  (void)PublishSharedIdentity(true);
  const bool route_changed = previous_route != GetSignalingRoute(*config_center_);
  if (route_changed) {
    if (public_account_ && public_account_->IsSignedIn()) {
      const std::string key = public_account_->LocalDeviceKey();
      if (!key.empty()) public_account_->ReportDeviceOfflineAsync(key);
    }
    signal_connected_ = false;
    client_id_[0] = '\0';
    last_reported_device_sig_.clear();
    next_device_report_at_ = {};
    {
      std::unique_lock<std::shared_mutex> lock(remote_sessions_mutex_);
      remote_signal_overrides_.clear();
    }
  }
  ApplySettingsFromConfig(route_changed || !peer_);
  if (public_account_ && public_account_->IsSignedIn()) {
    public_account_->FetchDevicesAsync();
  }
  return true;
}

bool GuiApplication::SwitchToSelfHostedServer(const std::string& raw_host,
                                              const std::string& raw_port,
                                              std::string* error_out) {
  if (HasActiveSession()) {
    if (error_out) {
      *error_out = localization::console_settings_busy[localization_language_index_];
    }
    return false;
  }
  std::string effective_host = raw_host;
  std::string effective_port = raw_port;
  if (const auto dec = endpoint_shield::DecryptEndpoint(raw_host)) {
    effective_host = dec->first;
    effective_port = std::to_string(dec->second);
  } else if (endpoint_shield::LooksLikeEncryptedEndpoint(raw_host)) {
    if (error_out) {
      *error_out = localization::Literal("加密接入码无效或已损坏，请重新复制", localization_language_index_);
    }
    return false;
  }
  MiniRtcSignalServerAddress address{};
  if (MiniRtcParseSignalServerAddress(effective_host.data(), effective_host.size(), &address) != 0) {
    if (error_out) {
      *error_out = localization::self_hosted_address_invalid[localization_language_index_];
    }
    return false;
  }
  std::optional<int> parsed_port;
  if (address.port) {
    parsed_port = address.port;
  } else {
    parsed_port = ParsePort(UiText(effective_port));
  }
  if (!parsed_port || *parsed_port < 1 || *parsed_port > 65535) {
    if (error_out) {
      *error_out = localization::self_hosted_port_invalid[localization_language_index_];
    }
    return false;
  }
  const std::string normalized_host = std::string(address.host) + address.target;
  if (normalized_host == kOfficialPublicSignalHost) {
    if (error_out) {
      *error_out = localization::Literal("官方公共服务请切回左侧「官方公共服务」通过邮箱验证码登录", localization_language_index_);
    }
    return false;
  }
  const auto previous_route = GetSignalingRoute(*config_center_);
  const bool matches_default =
      !config_center_->GetDefaultServerHost().empty() &&
      normalized_host == config_center_->GetDefaultServerHost() &&
      *parsed_port == config_center_->GetDefaultSignalServerPort();
  if (matches_default) {
    if (config_center_->SetSelfHosted(false) != 0) {
      if (error_out) *error_out = localization::self_hosted_save_failed[localization_language_index_];
      return false;
    }
  } else {
    if (config_center_->SetServerEndpoint(normalized_host, *parsed_port) != 0 ||
        config_center_->SetSelfHosted(true) != 0) {
      if (error_out) *error_out = localization::self_hosted_save_failed[localization_language_index_];
      return false;
    }
  }
  if (path_manager_) {
    SaveLastSelfHostedEndpoint(path_manager_->GetCachePath(), normalized_host, *parsed_port);
  }
  SyncPublicAccountGate();
  (void)PublishSharedIdentity(true);
  const bool route_changed = previous_route != GetSignalingRoute(*config_center_);
  if (route_changed) {
    if (public_account_ && public_account_->IsSignedIn()) {
      const std::string key = public_account_->LocalDeviceKey();
      if (!key.empty()) public_account_->ReportDeviceOfflineAsync(key);
    }
    signal_connected_ = false;
    client_id_[0] = '\0';
    last_reported_device_sig_.clear();
    next_device_report_at_ = {};
    {
      std::unique_lock<std::shared_mutex> lock(remote_sessions_mutex_);
      remote_signal_overrides_.clear();
    }
  }
  ApplySettingsFromConfig(route_changed || !peer_);
  if (public_account_ && public_account_->IsSignedIn()) {
    public_account_->FetchDevicesAsync();
  }
  return true;
}

slint::SharedString GuiApplication::Localized(const std::string& message) const {
  return UiText(localization::Translate(message, localization_language_index_));
}

void GuiApplication::SyncCloudDevicesModel() {
  if (!ui_ || !public_account_) return;
  const std::string local_id = CompactPeerId(client_id_);
  std::string cur_host;
  int cur_port = 0;
  if (config_center_) {
    const auto [is_sh, sh, sp] = GetSignalServerSettings(*config_center_);
    (void)is_sh;
    cur_host = sh;
    cur_port = (sp > 0 && sp <= 65535)
                   ? sp
                   : (cur_host == kOfficialPublicSignalHost ? 443 : 9099);
  }
  const auto devices = public_account_->CloudDevices();
  std::vector<ui::CloudDeviceItem> rows;
  rows.reserve(devices.size());
  std::set<std::string> hosts_to_prewarm;
  for (const auto& d : devices) {
    if (!d.can_host || d.peer_id.empty()) continue;
    if (!d.signal_host.empty()) hosts_to_prewarm.insert(d.signal_host);
    if (!local_id.empty() && d.peer_id == local_id) continue;
    ui::CloudDeviceItem item;
    item.device_key = UiText(d.device_key);
    item.peer_id = UiText(d.peer_id);
    item.formatted_id = UiText(FormatRemotePeerIdInput(d.peer_id));
    item.device_name = UiText(d.device_name);
    item.platform = UiText(d.platform);
    item.server_label = Localized(d.signal_host == kOfficialPublicSignalHost
                                      ? "官方公共服务" : "自有服务器部署");
    item.signal_host = UiText(d.signal_host);
    item.signal_port = d.signal_port;
    bool eff_online = d.online;
    if (!cur_host.empty() && d.signal_host == cur_host && d.signal_port == cur_port) {
      if (const auto live = device_presence_cache_.GetOnline(d.peer_id);
          live.has_value()) {
        eff_online = *live;
      }
    }
    item.online = eff_online;
    rows.push_back(std::move(item));
  }
  ui_->cloud_devices_model->set_vector(std::move(rows));
  if (!hosts_to_prewarm.empty()) {
    static std::mutex dns_cache_mu;
    static std::map<std::string, std::chrono::steady_clock::time_point> dns_warmed;
    const auto now = std::chrono::steady_clock::now();
    std::vector<std::string> due;
    {
      std::lock_guard lock(dns_cache_mu);
      for (const auto& h : hosts_to_prewarm) {
        auto it = dns_warmed.find(h);
        if (it == dns_warmed.end() || (now - it->second) > std::chrono::minutes(3)) {
          dns_warmed[h] = now;
          due.push_back(h);
        }
      }
    }
    if (!due.empty()) {
      std::thread([hosts = std::move(due)] {
        for (const auto& h : hosts) {
          addrinfo hints{};
          hints.ai_socktype = SOCK_STREAM;
          addrinfo* res = nullptr;
          if (getaddrinfo(h.c_str(), nullptr, &hints, &res) == 0 && res) {
            freeaddrinfo(res);
          }
        }
      }).detach();
    }
  }
}

void GuiApplication::ReportLocalDeviceToCloud(bool force) {
  if (!public_account_ || !public_account_->IsSignedIn() || !config_center_) return;
  if (!account_allow_mutual_control_) return;
  const auto now = std::chrono::steady_clock::now();
  // Avoid running power/clamshell queries or signal-setting lookups at 60Hz.
  static auto next_power_probe_at = std::chrono::steady_clock::time_point{};
  if (!force && !last_reported_device_sig_.empty() &&
      now < next_device_report_at_ && now < next_power_probe_at) {
    return;
  }
  next_power_probe_at = now + std::chrono::seconds(2);
#if defined(__APPLE__)
  if (IsMacSleepingOrClamshellClosed()) {
    if (!last_reported_device_sig_.empty()) {
      last_reported_device_sig_.clear();
      const std::string key = public_account_->LocalDeviceKey();
      if (!key.empty()) public_account_->ReportDeviceOfflineAsync(key);
    }
    return;
  }
#elif defined(_WIN32)
  if (ui_ && ui_->host_power_guard.IsSleeping()) {
    if (!last_reported_device_sig_.empty()) {
      last_reported_device_sig_.clear();
      const std::string key = public_account_->LocalDeviceKey();
      if (!key.empty()) public_account_->ReportDeviceOfflineAsync(key);
    }
    return;
  }
#endif
  if (!signal_connected_) return;
  const std::string local_id = CompactPeerId(client_id_);
  if (!gallery::Workspace::ValidId(local_id)) return;
  const std::string host = std::get<1>(GetSignalServerSettings(*config_center_));
  int port = std::get<2>(GetSignalServerSettings(*config_center_));
  if (host.empty()) return;
  if (port <= 0 || port > 65535) {
    port = (host == kOfficialPublicSignalHost) ? 443 : 9099;
  }
  const std::string sig = local_id + "@" + host + ":" + std::to_string(port);
  if (!force && sig == last_reported_device_sig_ && now < next_device_report_at_) {
    return;
  }
  last_reported_device_sig_ = sig;
  next_device_report_at_ = now + std::chrono::seconds(20);
  std::string dev_name;
  char host_buf[128] = {};
  if (gethostname(host_buf, sizeof(host_buf) - 1) == 0 && host_buf[0] != '\0') {
    dev_name = host_buf;
  }
  if (dev_name.empty()) {
#if defined(__APPLE__)
    dev_name = "YunDesk Mac";
#elif defined(_WIN32)
    dev_name = "YunDesk Windows";
#else
    dev_name = "YunDesk Linux";
#endif
  }
  const std::string mutual_tok =
      (account_allow_mutual_control_ && password_saved_[0] != '\0')
          ? endpoint_shield::SealMutualPass(public_account_->SignedInEmail(),
                                            local_id, password_saved_)
          : std::string{};
  public_account_->ReportDeviceAsync(local_id, host, port, dev_name, mutual_tok);
  // Also sync remembered non-temporary outgoing connections (excluding LAN, incoming
  // controllers, and one-time/unremembered temporary sessions) to My Devices so own
  // devices sync across all clients signed into the same account, while temporary
  // one-way sessions to others never pollute My Devices.
  std::vector<PublicAccountClient::CloudDevice> saved_recents;
  for (const auto& [rid, rec] : recent_connections_) {
    if (!rec.lan.address.empty() || !rec.controller_id.empty()) continue;
    if (!rec.remember_password) continue;
    const std::string digits = CompactPeerId(rec.remote_id);
    if (!gallery::Workspace::ValidId(digits) || digits == local_id) continue;
    PublicAccountClient::CloudDevice cd;
    cd.peer_id = digits;
    cd.signal_host = host;
    cd.signal_port = port;
    cd.device_name = !rec.remote_host_name.empty() ? rec.remote_host_name : digits;
    cd.platform = "desktop";
    saved_recents.push_back(std::move(cd));
  }
  if (!saved_recents.empty()) {
    public_account_->ReportSavedDevicesAsync(std::move(saved_recents));
  }
}

void GuiApplication::SyncClipDevices() {
  using clipsync::Roster;
  if (!public_account_) return;
  clip_sync_.SetAccountName(public_account_->VerifiedEmail(), public_account_->SignedInUid());
  PublicAccountClient::ClipIdentity identity;
  if (const auto key = clip_sync_.public_key(); clip_sync_.options().enabled && !key.empty()) {
    identity.public_key = key;
    identity.entry_key = Roster::PlaceholderKey(ClipSyncController::Platform(), key);
    identity.entry_host = Roster::PlaceholderHost(key);
    identity.device_name = ClipSyncController::ComputerName();
    identity.meeting = clip_sync_.self_meeting();
  }
  public_account_->SetClipIdentity(std::move(identity));
  uint64_t revision = 0;
  const auto entries = public_account_->ClipEntries(&revision);
  if (revision == clip_account_revision_) return;
  clip_account_revision_ = revision;
  if (!entries) {
    if (!public_account_->IsSignedIn()) clip_sync_.SetAccountDevices(std::nullopt);
    return;
  }
  std::vector<Roster::AccountEntry> devices;
  bool listed = !clip_sync_.options().enabled;
  for (const auto& entry : *entries) {
    devices.push_back(
        {entry.device_key, entry.identity_key, entry.device_name, entry.platform, entry.meeting});
    listed = listed || Roster::EntryKey(devices.back()) == clip_sync_.public_key();
  }
  if (ui_) {
    if (listed) ui_->clip_unlisted_since = {};
    else if (ui_->clip_unlisted_since == std::chrono::steady_clock::time_point{})
      ui_->clip_unlisted_since = std::chrono::steady_clock::now();
  }
  clip_sync_.SetAccountDevices(std::move(devices));
}

void GuiApplication::PollPublicAccount() {
  SyncPublicAccountGate();
  if (!public_account_) return;
  const auto now = std::chrono::steady_clock::now();
  if (public_account_->IsSignedIn() &&
      now >= next_public_account_heartbeat_) {
    public_account_->HeartbeatAsync();
    next_public_account_heartbeat_ = now + std::chrono::minutes(3);
  }
  if (public_account_->IsSignedIn()) {
    if (!signal_connected_ && !last_reported_device_sig_.empty()) {
      last_reported_device_sig_.clear();
      const std::string key = public_account_->LocalDeviceKey();
      if (!key.empty()) public_account_->ReportDeviceOfflineAsync(key);
    }
    ReportLocalDeviceToCloud(false);
    static auto next_cloud_devices_fetch = std::chrono::steady_clock::time_point{};
    const auto now_fetch = std::chrono::steady_clock::now();
    if (next_cloud_devices_fetch == std::chrono::steady_clock::time_point{} ||
        now_fetch >= next_cloud_devices_fetch) {
      next_cloud_devices_fetch = now_fetch + std::chrono::seconds(25);
      public_account_->FetchDevicesAsync();
    }
  }
  bool live_presence_changed = false;
  if (public_account_->IsSignedIn()) {
    static std::string last_cloud_live_sig;
    std::string sig;
    std::string cur_host;
    int cur_port = 0;
    if (config_center_) {
      const auto [is_sh, sh, sp] = GetSignalServerSettings(*config_center_);
      (void)is_sh;
      cur_host = sh;
      cur_port = (sp > 0 && sp <= 65535)
                     ? sp
                     : (cur_host == kOfficialPublicSignalHost ? 443 : 9099);
    }
    for (const auto& d : public_account_->CloudDevices()) {
      bool eff = d.online;
      if (!cur_host.empty() && d.signal_host == cur_host && d.signal_port == cur_port) {
        if (const auto live = device_presence_cache_.GetOnline(d.peer_id);
            live.has_value()) {
          eff = *live;
        }
      }
      sig += d.device_key;
      sig.push_back(':');
      sig.push_back(eff ? '1' : '0');
      sig.push_back(';');
    }
    if (sig != last_cloud_live_sig) {
      last_cloud_live_sig = std::move(sig);
      live_presence_changed = true;
    }
  }
  if (public_account_->ConsumeDevicesDirty() || live_presence_changed) {
    SyncCloudDevicesModel();
    SyncMainWindow();
  }
  const auto ev = public_account_->PollEvent();
  if (ev.kind == PublicAccountClient::EventKind::kIdle) return;

  auto localize_reason = [](const std::string& r, const std::string& msg) -> std::string {
    if (!msg.empty()) return msg;
    if (r == "INVALID_EMAIL" || r == "INVALID_ACCOUNT") return "请输入有效的邮箱地址";
    if (r == "DISPOSABLE_EMAIL") return "不支持临时邮箱，请使用常用邮箱登录";
    if (r == "COOLDOWN") return "发送过于频繁，请稍后再试";
    if (r == "RATE_LIMITED" || r == "TOO_MANY_ATTEMPTS") return "尝试次数过多，请稍后再试";
    if (r == "CODE_EXPIRED") return "验证码已过期，请重新获取";
    if (r == "INVALID_CODE") return "验证码不正确，请核对后重试";
    if (r == "MISSING_EMAIL_OR_CODE" || r == "MISSING_ACCOUNT_OR_CODE") return "请输入邮箱地址和 6 位数字验证码";
    if (r == "EMAIL_SEND_FAILED" || r == "SEND_CODE_FAILED") return "验证码发送失败，请稍后重试";
    if (r == "SSO_EXPIRED") return "本机免登凭证已过期，请使用浏览器或验证码登录";
    if (r == "OAUTH_TIMEOUT") return "浏览器授权超时，请重试或使用验证码登录";
    if (r == "DELETE_FAILED") return "移除应用授权失败，请检查网络后重试";
    if (r == "NETWORK_ERROR") return "网络请求失败，请检查网络连接";
    return "操作失败，请稍后重试";
  };

  if ( ui_ ) {
    for (const auto& main : {ui_->main, ui_->wall}) {
      switch (ev.kind) {
        case PublicAccountClient::EventKind::kCodeSent:
          main->set_account_feedback(Localized(
              ev.reason == "PHONE" ? "短信验证码已发送，请注意查收"
                                   : "验证码已发送至邮箱，请查收"));
          main->set_account_feedback_error(false);
          break;
        case PublicAccountClient::EventKind::kVerified:
          main->set_account_code_input("");
          main->set_account_feedback(Localized("云磁统一账户登录成功，正在同步「我的设备」…"));
          main->set_account_feedback_error(false);
          break;
        case PublicAccountClient::EventKind::kSignedOut:
          main->set_account_feedback(Localized("已退出统一账户登录"));
          main->set_account_feedback_error(false);
          break;
        case PublicAccountClient::EventKind::kAccountDeleted:
          main->set_account_feedback(Localized("已移除 YunDesk 应用授权并退出登录"));
          main->set_account_feedback_error(false);
          break;
        case PublicAccountClient::EventKind::kSessionExpired:
          main->set_account_feedback(Localized("登录状态已失效，请重新登录云磁统一账户"));
          main->set_account_feedback_error(true);
          break;
        case PublicAccountClient::EventKind::kSsoReady:
          break;
        case PublicAccountClient::EventKind::kOAuthPending:
          main->set_account_feedback(Localized(ev.message));
          main->set_account_feedback_error(false);
          break;
        case PublicAccountClient::EventKind::kDevicesUpdated:
          break;
        case PublicAccountClient::EventKind::kPassCreated: {
          main->set_share_code_pending(false);
          bool copied = false;
          if (!ev.pass_code.empty()) {
            main->set_latest_share_code(UiText(ev.pass_code));
            const std::string share_text = ShareCodeClipboardText(ev.pass_code, localization_language_index_);
            copied = SDL_SetClipboardText(share_text.c_str());
#ifndef __OHOS__
            if (!copied) copied = Clipboard::SetText(share_text);
#endif
          }
          if (copied) {
            main->invoke_show_share_code_notice(
                UiText(localization::Format("已复制跨服码 {0} 和下载链接，直接发给对方即可",
                                            localization_language_index_, {ev.pass_code})), false);
          } else if (!ev.pass_code.empty()) {
            main->invoke_show_share_code_notice(
                UiText(localization::Format("已生成跨服码 {0}（剪贴板写入失败，请点击复制）",
                                            localization_language_index_, {ev.pass_code})), true);
          } else {
            main->invoke_show_share_code_notice(Localized(ev.message), false);
          }
          break;
        }
        case PublicAccountClient::EventKind::kPassResolved:
          main->set_connection_input_error("");
          break;
        case PublicAccountClient::EventKind::kPassError:
          main->set_share_code_pending(false);
          main->invoke_show_share_code_notice(Localized(ev.message), true);
          break;
        case PublicAccountClient::EventKind::kError:
          main->set_account_feedback(Localized(localize_reason(ev.reason, ev.message)));
          main->set_account_feedback_error(true);
          break;
        case PublicAccountClient::EventKind::kIdle:
          break;
      }
    }
    if (ev.kind == PublicAccountClient::EventKind::kDevicesUpdated) {
      SyncCloudDevicesModel();
    }
    SyncMainWindow();
  }

  if (ev.kind == PublicAccountClient::EventKind::kPassResolved) {
    if (!ev.peer_id.empty() && !ev.signal_host.empty() && ev.signal_port > 0) {
      {
        std::unique_lock<std::shared_mutex> lock(remote_sessions_mutex_);
        remote_signal_overrides_[ev.peer_id] = {ev.signal_host, ev.signal_port};
      }
      if (ev.for_terminal) {
        auto existing = FindRemoteSession(ev.peer_id);
        const bool headless_new = !(existing && !existing->closing_ && existing->stream_window_open_);
        if (!existing || existing->closing_) {
          ConnectTo(ev.peer_id, "", false, /*rejoin=*/false, /*background=*/true);
        }
        OpenRemoteTerminal(ev.peer_id, headless_new);
      } else {
        ConnectTo(ev.peer_id, "", false);
      }
    }
  } else if (ev.kind == PublicAccountClient::EventKind::kVerified) {
    // Never overwrite an already-configured self-hosted server when signing into
    // the unified account; unified accounts work seamlessly with self-hosted servers.
    if (IsUsingOfficialPublicService()) {
      SwitchToOfficialPublicService();
    }
    ReportLocalDeviceToCloud(true);
    public_account_->FetchDevicesAsync();
  } else if (ev.kind == PublicAccountClient::EventKind::kSignedOut ||
             ev.kind == PublicAccountClient::EventKind::kAccountDeleted ||
             ev.kind == PublicAccountClient::EventKind::kSessionExpired) {
    last_reported_device_sig_.clear();
    if (ui_) {
      ui_->cloud_devices_model->set_vector({});
      ui_->main->set_cloud_devices_open(false);
    }
    SyncPublicAccountGate();
    if (IsUsingOfficialPublicService()) {
      StopIdConnections();
    }
  }
}

void GuiApplication::PollUpdateCheck() {
  static bool auto_connect_dispatched = false;
  if (!auto_connect_dispatched && signal_connected_ && !public_account_login_required_.load()) {
    auto_connect_dispatched = true;
    if (const char* env_id = std::getenv("YUNDESK_AUTO_CONNECT_ID"); env_id && *env_id) {
      const std::string target_id(env_id);
      LOG_INFO("Auto-connecting to CLI shortcut target {}", target_id);
      ConnectFromUi(target_id);
    }
  }
#if CROSSDESK_HAS_UPDATER
  if (updater_) {
    // The event loop is running and initialization has completed.
    static bool startup_confirmed = false;
    if (!startup_confirmed) {
      updater_->ConfirmStartup();
      startup_confirmed = true;
    }
    if (updater_->Poll()) {
#if defined(_WIN32)
      platform::WindowsRuntimeDaemon::Instance().Shutdown();
#elif defined(__APPLE__)
      platform::MacRuntimeDaemon::Instance().Shutdown();
#endif
      exit_ = true;
      return;
    }
    const auto& latest = update_checker_->latest();
    const bool can_install = latest && updater_->Available(latest->update_envelope);
    const bool failed = updater_->state() == updater::Controller::State::Failed;
    const int language = localization::detail::ClampLanguageIndex(localization_language_index_);
    std::string status;
    float install_progress = 0.0f;
    if (updater_->busy()) {
      status = localization::update_preparing[language];
      if (updater_->state() == updater::Controller::State::Downloading) {
        status += " " + std::to_string(updater_->progress()) + "%";
        install_progress = std::clamp(static_cast<float>(updater_->progress()) / 100.0f, 0.06f, 1.0f);
      } else {
        install_progress = 0.96f;
      }
    } else if (failed) {
      status = (can_install ? localization::update_install_failed[language]
                            : localization::update_install_failed_manual[language]) +
               "\n" + updater_->error();
    }
    for (const auto& main : {ui_->main, ui_->wall}) {
      main->set_update_install_available(can_install);
      main->set_update_install_busy(updater_->busy());
      main->set_update_install_failed(failed);
      main->set_update_install_status(UiText(status));
      main->set_update_install_progress(install_progress);
    }
  }
#endif
  // The first tick runs after show()/event-loop startup. Poll never waits for
  // networking and all application/model changes remain on this UI thread.
  if (!update_checker_->Poll() ||
      (update_checker_->status() != UpdateChecker::Status::Available &&
       update_checker_->status() != UpdateChecker::Status::UpToDate)) {
    return;
  }
  const auto& info = *update_checker_->latest();
  latest_version_ = "v" + info.version;
  release_name_ = info.release_name;
  const bool prefer_zh = (localization_language_index_ == 0 || localization_language_index_ == 3);
  release_notes_ = (prefer_zh || info.release_notes_en.empty())
      ? info.release_notes : info.release_notes_en;
  release_date_ = info.release_date;
  update_available_ = update_checker_->update_available();
  std::vector<ui::ReleaseNoteBlock> blocks;
  for (const auto& parsed : release_notes_text::Parse(release_notes_)) {
    ui::ReleaseNoteBlock block;
    block.content = parsed.content;
    block.section_gap = parsed.section_gap;
    blocks.push_back(std::move(block));
  }
  ui_->release_note_blocks_model->set_vector(std::move(blocks));
}

void GuiApplication::ShareLocalCursorState() {
  constexpr auto kCursorEchoSuppressionInterval = 300ms;
  constexpr auto kCursorStateHeartbeatInterval = 500ms;
  constexpr auto kCursorPositionShareInterval = 16ms;
  constexpr float kCursorPositionEpsilon = 0.00005f;

  struct Controller {
    std::string id;
    uint64_t epoch;
    bool supports_bitmap;
  };
  std::vector<Controller> connected_controllers;
  {
    std::shared_lock lock(connection_status_mutex_);
    connected_controllers.reserve(connection_status_.size());
    for (const auto& [remote_id, status] : connection_status_) {
      if (managed_host_frontend_ && remote_id.rfind("lan/", 0) != 0) continue;
      if (status == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
        const auto epoch = controller_connection_epochs_.find(remote_id);
        if (epoch != controller_connection_epochs_.end())
          connected_controllers.push_back({remote_id, epoch->second,
                                           cursor_image_controllers_.contains(remote_id)});
      }
    }
  }
  if (!is_server_mode_ || connected_controllers.empty()) {
    cursor_delivery_states_.clear();
    return;
  }

  CursorState sampled{};
  std::shared_ptr<const CapturedCursorImage> bitmap;
  const bool needs_bitmap = std::any_of(connected_controllers.begin(), connected_controllers.end(),
                                       [](const auto& controller) { return controller.supports_bitmap; });
  const bool sample_ok = cursor_state_provider_.Sample(
      devices_.display_info_list(), selected_display_, &sampled, needs_bitmap ? &bitmap : nullptr);
  if (!sample_ok) {
    sampled.render_mode = CursorRenderMode::unknown;
    if (sampled.hidden_reason == CursorHiddenReason::unspecified) {
      sampled.hidden_reason = CursorHiddenReason::sampling_failed;
    }
  } else if (sampled.render_mode == CursorRenderMode::legacy) {
    // Providers without platform-specific presentation metadata only need to
    // sample visible/shape; normalize that common case once for every peer.
    sampled.render_mode = sampled.visible ? CursorRenderMode::separate
                                          : CursorRenderMode::hidden;
    sampled.hidden_reason = sampled.visible ? CursorHiddenReason::unspecified
                                            : CursorHiddenReason::system_hidden;
  }

  const std::string* encoded_image = nullptr;
  if (sample_ok && sampled.visible && sampled.render_mode == CursorRenderMode::separate && bitmap) {
    if (last_captured_cursor_image_ != bitmap) {
      last_captured_cursor_image_ = bitmap;
      last_captured_cursor_image_id_ = CursorImageId(*bitmap);
    }
    const auto id = last_captured_cursor_image_id_;
    if (!encoded_cursor_images_.Touch(id))
      encoded_cursor_images_.Insert(id, EncodeCursorImage(*bitmap, id));
    encoded_image = encoded_cursor_images_.Find(id);
    if (!encoded_image->empty()) sampled.image_id = id;
  }

  const auto now = std::chrono::steady_clock::now();

  std::unordered_map<std::string, std::chrono::steady_clock::time_point>
      last_input_times;
  {
    std::lock_guard lock(remote_pointer_input_mutex_);
    for (const auto& controller : connected_controllers) {
      const auto& remote_id = controller.id;
      const auto input_it = last_remote_pointer_input_time_.find(remote_id);
      if (input_it != last_remote_pointer_input_time_.end()) {
        last_input_times.emplace(remote_id, input_it->second);
      }
    }
  }

  std::unordered_set<std::string> connected_ids;
  for (const auto& controller : connected_controllers) connected_ids.insert(controller.id);
  std::erase_if(cursor_delivery_states_, [&](const auto& entry) {
    return connected_ids.find(entry.first) == connected_ids.end();
  });

  struct CursorRecipient {
    std::string remote_id;
    bool include_position = true;
    uint64_t image_id = 0;
  };
  std::vector<CursorRecipient> recipients;
  for (const auto& [remote_id, epoch, supports_bitmap] : connected_controllers) {
    auto& delivery = cursor_delivery_states_[remote_id];
    if (delivery.connection_epoch != epoch) {
      delivery = {};
      delivery.connection_epoch = epoch;
    }
    const auto input_it = last_input_times.find(remote_id);
    const bool suppress_position =
        input_it != last_input_times.end() &&
        input_it->second != std::chrono::steady_clock::time_point{} &&
        now - input_it->second < kCursorEchoSuppressionInterval;
    delivery.feedback_pending =
        delivery.feedback_pending || suppress_position;

    const auto image_id = supports_bitmap ? sampled.image_id : 0;
    const CursorState& previous = delivery.last_sent;
    const bool shape_changed =
        image_id != previous.image_id ||
        !delivery.has_sent || sampled.render_mode != previous.render_mode ||
        sampled.hidden_reason != previous.hidden_reason ||
        (sample_ok &&
         (sampled.visible != previous.visible || sampled.shape != previous.shape ||
          std::abs(sampled.visual_offset_x - previous.visual_offset_x) >
              kCursorPositionEpsilon ||
          std::abs(sampled.visual_offset_y - previous.visual_offset_y) >
              kCursorPositionEpsilon));
    // Preserve sub-point cursor motion. At 10x client zoom, the old roughly
    // one-logical-pixel threshold became several visible phone points.
    const bool position_changed =
        sample_ok &&
        (!delivery.has_sent || sampled.position_valid != previous.position_valid ||
         sampled.display_id != previous.display_id ||
         (sampled.position_valid && previous.position_valid &&
          (std::abs(sampled.x - previous.x) > kCursorPositionEpsilon ||
           std::abs(sampled.y - previous.y) > kCursorPositionEpsilon)));
    const bool position_update_due =
        position_changed &&
        (delivery.last_sent_time.time_since_epoch().count() == 0 ||
         now - delivery.last_sent_time >= kCursorPositionShareInterval);
    const bool heartbeat_due =
        delivery.last_sent_time.time_since_epoch().count() == 0 ||
        now - delivery.last_sent_time >= kCursorStateHeartbeatInterval;
    // Position feedback waits for a good sample and the echo-suppression
    // interval. Appearance changes and heartbeats are independent of both.
    const bool include_position = sample_ok && !suppress_position;
    if (shape_changed || heartbeat_due ||
        (include_position && (delivery.feedback_pending || position_update_due))) {
      recipients.push_back({remote_id, include_position, image_id});
    }
  }
  if (recipients.empty()) return;

  sampled.seq = ++cursor_state_sequence_;
  for (const auto& recipient : recipients) {
    auto& delivery = cursor_delivery_states_[recipient.remote_id];
    CursorState outgoing = sampled;
    outgoing.image_id = recipient.image_id;
    if (!sample_ok) {
      // Explicitly report unknown to new receivers, but retain the last
      // presentation for peers that only understand visible/shape.
      outgoing = delivery.has_sent ? delivery.last_sent : CursorState{};
      if (!delivery.has_sent) {
        outgoing.visible = true;
        outgoing.shape = RemoteCursorShape::default_cursor;
      }
      outgoing.seq = sampled.seq;
      outgoing.image_id = 0;
      outgoing.render_mode = sampled.render_mode;
      outgoing.hidden_reason = sampled.hidden_reason;
    }
    outgoing.position_update = recipient.include_position;
    if (!recipient.include_position) {
      // Keep legacy receivers at their last acknowledged position as well.
      // New receivers honor position_update=false and leave their optimistic
      // local position untouched.
      outgoing.position_valid =
          delivery.has_sent && delivery.last_sent.position_valid;
      outgoing.x = delivery.has_sent ? delivery.last_sent.x : 0.5f;
      outgoing.y = delivery.has_sent ? delivery.last_sent.y : 0.5f;
      outgoing.display_id = delivery.has_sent
                                ? delivery.last_sent.display_id
                                : -1;
    }

    if (outgoing.image_id != 0 && !delivery.sent_images.Find(outgoing.image_id)) {
      const int result = SendControllerData(recipient.remote_id, encoded_image->data(),
                                            encoded_image->size(), kCursorImageStream);
      if (result == 0) {
        delivery.sent_images.Insert(outgoing.image_id, true);
        LOG_DEBUG("Sent cursor image: id={}, bytes={}", outgoing.image_id, encoded_image->size());
      } else {
        LOG_WARN("Send cursor image failed, ret={}", result);
        outgoing.image_id = 0;
      }
    }

    RemoteAction action{};
    action.type = ControlType::cursor_state;
    action.cs = outgoing;
    const std::string message = action.to_json();
    const int result = SendControllerData(recipient.remote_id, message.c_str(),
                                          message.size(), mouse_label_.c_str());
    if (result != 0) {
      LOG_WARN("Send cursor state failed, ret={}", result);
      continue;
    }

    if (!delivery.has_sent ||
        delivery.last_sent.render_mode != outgoing.render_mode ||
        delivery.last_sent.hidden_reason != outgoing.hidden_reason) {
      LOG_INFO("Send cursor presentation: mode={}, reason={}",
               static_cast<int>(outgoing.render_mode),
               static_cast<int>(outgoing.hidden_reason));
    }
    delivery.last_sent = outgoing;
    delivery.has_sent = true;
    if (recipient.include_position) {
      delivery.feedback_pending = false;
    }
    delivery.last_sent_time = now;
  }
}

bool GuiApplication::RequestPasswordChange(const std::string &password) {
  if (!IdConnectionsAllowed()) return false;
#ifdef _WIN32
  if (managed_host_frontend_) {
    if (password.size() != 6 || password.find_first_not_of(
        "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") != std::string::npos)
      return false;
    if (!SendLocalHostCommand({{"op", "password"}, {"password", password}})) {
      offline_warning_text_ = service_host_in_other_session_
          ? localization::host_other_session[localization_language_index_]
          : localization::signal_disconnected[localization_language_index_];
      show_offline_warning_window_ = true;
    }
    return true;
  }
#endif
  const auto notify = [](const std::string& message) {
#if defined(__linux__) && !defined(__OHOS__)
    HeadlessConsole::Instance().NotifyKey(message.c_str());
#else
    (void)message;
#endif
  };
  if (password.size() != 6 ||
      password.find_first_not_of("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") !=
          std::string::npos) {
    notify("console_password_invalid");
    return false;
  }

  if (!peer_ || !signal_connected_) {
    offline_warning_text_ =
        localization::signal_disconnected[localization_language_index_];
    show_offline_warning_window_ = true;
    notify("console_password_offline");
    return true;
  }

  std::string request_id;
  {
    std::lock_guard<std::mutex> lock(password_change_mutex_);
    if (password_change_pending_) {
      notify("console_password_pending");
      return true;
    }
    request_id =
        CreatePasswordChangeRequestId(++next_password_change_request_id_);
    password_change_pending_ = true;
    password_change_result_ready_ = false;
    password_change_succeeded_ = false;
    password_change_result_uncertain_ = false;
    password_change_recovery_ = false;
    password_change_requested_at_ = std::chrono::steady_clock::now();
    pending_password_change_request_id_ = request_id;
    pending_local_password_ = password;
    password_change_error_.clear();
  }

  const bool self_hosted = config_center_->IsSelfHosted();
  const std::string server_host =
      self_hosted ? config_center_->GetSignalServerHost()
                  : config_center_->GetDefaultServerHost();
  const int server_port =
      self_hosted ? config_center_->GetSignalServerPort()
                  : config_center_->GetDefaultSignalServerPort();
  const std::string pending_identity = std::string(client_id_) + "@" + password;
  if (!settings_.StagePendingPasswordChange(
          pending_identity, self_hosted, server_host, server_port, request_id)) {
    std::lock_guard<std::mutex> lock(password_change_mutex_);
    password_change_pending_ = false;
    pending_password_change_request_id_.clear();
    pending_local_password_.clear();
    password_change_error_.clear();
    offline_warning_text_ = localization::failed[localization_language_index_];
    show_offline_warning_window_ = true;
    LOG_ERROR("Could not durably stage password change");
    notify("console_password_stage_failed");
    return true;
  }

  const nlohmann::json request = {{"type", "change_password"},
                                {"request_id", request_id},
                                {"new_password", password}};
  const std::string message = request.dump();
  if (PeerSendSignalMessage(peer_, message.data(), message.size()) != 0) {
    {
      std::lock_guard<std::mutex> lock(password_change_mutex_);
      password_change_pending_ = false;
      pending_password_change_request_id_.clear();
      pending_local_password_.clear();
      offline_warning_text_ =
          localization::signal_disconnected[localization_language_index_];
      show_offline_warning_window_ = true;
    }
    if (!settings_.ClearPendingPasswordChange()) {
      LOG_WARN("Could not clear unsent pending password change");
    }
    notify("console_password_send_failed");
  } else {
    notify("console_password_submitted");
  }
  return true;
}

void GuiApplication::HandlePasswordChangeResult() {
  if (managed_host_frontend_ || !IdConnectionsAllowed()) return;
  bool succeeded = false;
  bool uncertain = false;
  std::string error;

  {
    std::lock_guard<std::mutex> lock(password_change_mutex_);
    if (password_change_pending_ && !password_change_result_ready_ &&
        std::chrono::steady_clock::now() - password_change_requested_at_ >=
            std::chrono::seconds(10)) {
      password_change_result_ready_ = true;
      password_change_succeeded_ = false;
      password_change_result_uncertain_ = true;
      password_change_error_ = "Server did not respond";
    }

    if (!password_change_result_ready_) {
      return;
    }

    succeeded = password_change_succeeded_;
    uncertain = password_change_result_uncertain_;
    error = password_change_error_;
    password_change_pending_ = false;
    password_change_result_ready_ = false;
    password_change_succeeded_ = false;
    password_change_result_uncertain_ = false;
    password_change_recovery_ = false;
    pending_password_change_request_id_.clear();
    pending_local_password_.clear();
    password_change_error_.clear();
  }

  if (!succeeded) {
#if defined(__linux__) && !defined(__OHOS__)
    HeadlessConsole::Instance().NotifyKey(
        uncertain ? "console_password_uncertain" : "console_password_rejected");
#endif
    if (uncertain) {
      LOG_WARN("Password change outcome is unknown; re-authenticating");
    } else {
      LOG_WARN("Password change failed");
      if (!settings_.ClearPendingPasswordChange()) {
        LOG_WARN("Could not clear rejected pending password change");
      }
    }
    offline_warning_text_ = localization::failed[localization_language_index_];
    if (!error.empty()) {
      offline_warning_text_ += ": " + error;
    }
    show_offline_warning_window_ = true;
    if (uncertain && peer_) {
      CloseConnectionPeer();
    }
    return;
  }

  if (!settings_.PromotePendingPasswordChange()) {
    // The pending credential was persisted before the request was sent, so it
    // remains sufficient for recovery even when promotion cannot be written.
    LOG_WARN("Password changed on server; pending recovery record retained");
  }

  LOG_INFO("Password changed successfully");
#if defined(__linux__) && !defined(__OHOS__)
  HeadlessConsole::Instance().NotifyKey("console_password_confirmed");
#endif
  if (peer_) {
    CloseConnectionPeer();
  }
}

void GuiApplication::HandleCredentialRecovery() {
  if (managed_host_frontend_ || !IdConnectionsAllowed()) return;
  CredentialRecoveryAction action;
  {
    std::lock_guard<std::mutex> lock(password_change_mutex_);
    action = std::exchange(credential_recovery_action_, CredentialRecoveryAction::Idle);
    if (action == CredentialRecoveryAction::RetryActive) {
      credential_recovery_attempt_pending_ = false;
    }
  }

  if (action == CredentialRecoveryAction::ResumePending) {
    // Key authentication proves device ownership, not which password committed.
    // Replay the durable request and promote only its successful server reply.
    const bool self_hosted = config_center_->IsSelfHosted();
    std::string request_id;
    const auto identity = settings_.PendingPasswordChangeIdentity(self_hosted,
        self_hosted ? config_center_->GetSignalServerHost() : config_center_->GetDefaultServerHost(),
        self_hosted ? config_center_->GetSignalServerPort() : config_center_->GetDefaultSignalServerPort(),
        &request_id);
    const auto at = identity.find('@');
    if (!peer_ || !signal_connected_ || at == std::string::npos || request_id.empty() ||
        identity.substr(0, at) != client_id_) return;
    const auto password = identity.substr(at + 1);
    {
      std::lock_guard lock(password_change_mutex_);
      if (password_change_pending_) return;
      password_change_pending_ = true;
      password_change_result_ready_ = false;
      password_change_succeeded_ = false;
      password_change_result_uncertain_ = false;
      password_change_recovery_ = true;
      password_change_requested_at_ = std::chrono::steady_clock::now();
      pending_password_change_request_id_ = request_id;
      pending_local_password_ = password;
      password_change_error_.clear();
    }
    const auto message = nlohmann::json{{"type", "change_password"},
        {"request_id", request_id}, {"new_password", password}}.dump();
    if (PeerSendSignalMessage(peer_, message.data(), message.size()) != 0) {
      std::lock_guard lock(password_change_mutex_);
      password_change_result_ready_ = true;
      password_change_result_uncertain_ = true;
      password_change_error_ = "Password recovery connection unavailable";
    }
    return;
  }

  if (action == CredentialRecoveryAction::RetryActive) {
    LOG_INFO("Pending credential was not accepted; retrying active credential");
    if (peer_) {
      CloseConnectionPeer();
    }
    return;
  }

  if (action == CredentialRecoveryAction::PromotePending) {
#if defined(__linux__) && !defined(__OHOS__)
    HeadlessConsole::Instance().NotifyKey("console_password_recovered");
#endif
    if (!settings_.PromotePendingPasswordChange()) {
      LOG_WARN("Recovered credential is active but promotion remains pending");
    } else {
      LOG_INFO("Recovered password change with pending credential");
    }
  } else if (action == CredentialRecoveryAction::ClearPending) {
#if defined(__linux__) && !defined(__OHOS__)
    HeadlessConsole::Instance().NotifyKey("console_password_retained");
#endif
    if (!settings_.ClearPendingPasswordChange()) {
      LOG_WARN("Active credential recovered but pending record could not be "
               "cleared");
    } else {
      LOG_INFO("Password change was not committed; retained active credential");
    }
  } else {
    return;
  }

  std::lock_guard<std::mutex> lock(password_change_mutex_);
  credential_recovery_in_progress_ = false;
  credential_recovery_attempt_pending_ = false;
}

void GuiApplication::UpdateLocalization() {
  const int language =
      localization::detail::ClampLanguageIndex(localization_language_index_);
  if (!ui_ || ui_->localized_language == language) {
    return;
  }
  localization::CurrentLanguage() = language;
  const auto& locale = localization::GetSupportedLanguages()[language].code;
#if _WIN32
  ConfigureWindowsSlintFontFallback(locale);
  const bool available = SupportsServiceAutostart();
  for (const auto& main : {ui_->main, ui_->wall}) {
    main->set_service_autostart_platform(true);
    main->set_autostart_available(available);
    main->set_service_autostart_hint(UiText(localization::Literal(available
        ? "开机后无需登录即可连接；登录后继续使用同一 ID、密码和完整功能。建议为无人值守设备开启“连接断开后锁屏”。"
        : "开机自启需要安装版 Release；便携版和 Debug 不支持无人值守服务。", language)));
  }
#endif
  about::SetInstalledReleaseNotes(ui_->main, locale);
  ui_localization::ApplyMainWindowStrings(ui_->main, language);
  ui_localization::ApplyServerStrings(ui_->main, language);
  ui_localization::ApplyStreamWindowStrings(ui_->main, language);
  ui_localization::ApplyMainWindowStrings(ui_->wall, language);
  ui_localization::ApplyStreamWindowStrings(ui_->wall, language);
  for (auto& [_, view] : ui_->streams)
    ui_localization::ApplyStreamWindowStrings(view.window, language);
  for (auto& [_, browser] : ui_->file_browsers)
    browser->SetLanguage(language);
  if (ui_->chat_window) ui_localization::ApplyLiterals(*ui_->chat_window, language);
  if (ui_->terminal_window) ui_localization::ApplyLiterals(*ui_->terminal_window, language);
  if (config_center_->GetVoiceShortcutSpec().empty())
    ui_->main->set_voice_shortcut_label(Localized("Option（单按）"));
  // Rows that carry translated labels.
  need_to_send_recent_connections_ = true;
  SyncCloudDevicesModel();
  ui_->localized_language = language;
}

void GuiApplication::SyncAnnouncements() {
  if (IdConnectionsAllowed() && signal_connected_) {
    announcements_.Configure(params_.signal_server_ip,
                             params_.signal_server_port, client_id_);
  }
  const auto request = announcements_.TakePendingRequest();
  if (!request.is_null()) {
    const auto payload = request.dump();
    if (!IdConnectionsAllowed() || !peer_ ||
        PeerSendSignalMessage(peer_, payload.data(), payload.size()) != 0)
      announcements_.Failed(request["request_id"]);
  }
  if (ui_->announcement_version == announcements_.Version()) return;
  const auto state = announcements_.Get();
  ui_->announcement_version = state.version;
  for (const auto& main : {ui_->main, ui_->wall}) {
    main->set_announcement_unread(state.unread);
    main->set_announcement_total(state.total);
    main->set_announcement_loading(state.loading);
    main->set_announcement_failed(state.failed);
    main->set_announcement_read_save_failed(state.read_save_failed);
    main->set_announcement_delete_failed(state.delete_failed);
    main->set_announcement_loaded(state.loaded);
    std::vector<ui::AnnouncementItem> rows;
    bool selected_found = false;
    for (const auto& item : state.items) {
      ui::AnnouncementItem row;
      const auto id = std::to_string(item["id"].get<int64_t>());
      const auto revision = std::to_string(item["revision"].get<int64_t>());
      row.id = UiText(id);
      row.revision = UiText(revision);
      row.title = UiText(item["title"].get<std::string>());
      row.date = LocalDateTime(item["updated_at"].get<int64_t>());
      row.read = item["read"].get<bool>();
      if (id == ui_->announcement_selected_id &&
          revision == ui_->announcement_selected_revision) {
        selected_found = true;
        main->set_announcement_selected_id(row.id);
        main->set_announcement_selected_revision(row.revision);
        main->set_announcement_selected_title(row.title);
        main->set_announcement_selected_body(
            announcement_text::Format(item["body"].get<std::string>()));
        main->set_announcement_selected_date(row.date);
        main->set_announcement_selected_read(row.read);
      }
      rows.push_back(std::move(row));
    }
    if (!selected_found) {
      ui_->announcement_selected_id.clear();
      main->set_announcement_selected_id("");
      main->set_announcement_selected_revision("");
      main->set_announcement_selected_body(slint::StyledText{});
    }
    main->set_announcements(
        std::make_shared<slint::VectorModel<ui::AnnouncementItem>>(
            std::move(rows)));
  }
}

void GuiApplication::SyncMainWindow() {
  if (!ui_) {
    return;
  }
  // Messages/Announcements UI removed; skip redundant background sync & server requests.
#if _WIN32
  ConfigureWindowsWindowIcons(ui_->main->window().win32_hwnd());
#endif
#if defined(__APPLE__)
  if (ui_->main_native_titlebar_attempts > 0) {
    if (ConfigureMainWindowChrome(ui_->main->window().appkit_view())) {
      ui_->main_native_titlebar_attempts = 0;
      InstallMacFileDropHandler(ui_->main->window().appkit_view(), [this](std::string path) {
        slint::invoke_from_event_loop([this, p = std::move(path)] {
          if (ui_ && ui_->main_drop_handler) ui_->main_drop_handler(p);
        });
      });
    } else {
      --ui_->main_native_titlebar_attempts;
    }
  }
  if (ui_->gallery_native_titlebar_attempts > 0) {
    if (ConfigureMainWindowChrome(ui_->wall->window().appkit_view(), true)) {
      ui_->gallery_native_titlebar_attempts = 0;
      InstallMacFileDropHandler(ui_->wall->window().appkit_view(), [this](std::string path) {
        slint::invoke_from_event_loop([this, p = std::move(path)] {
          if (ui_ && ui_->main_drop_handler) ui_->main_drop_handler(p);
        });
      });
    } else {
      --ui_->gallery_native_titlebar_attempts;
    }
  }
#endif
  if (re_enter_remote_id_) {
    ui_->main->invoke_reset_remote_id();
    re_enter_remote_id_ = false;
  }
  ui_->main->set_local_id(UiText(FormatPeerId(client_id_)));
  ui_->main->set_local_password(password_saved_);
  ui_->main->set_password_visible(show_password_);
  {
    std::lock_guard<std::mutex> lock(password_change_mutex_);
    ui_->main->set_password_change_pending(password_change_pending_);
  }
  SyncIpOnlyPolicyUi();
  const bool signal_online = IdConnectionsAllowed() && signal_connected_.load();
#ifdef _WIN32
  auto host_presence = ui::HostPresence::Unused;
  if (managed_host_frontend_) {
    const auto online = local_host_ && local_host_->Connected() && local_host_status_.values.contains("online")
        ? std::optional<bool>(signal_online) : service_host_online_;
    host_presence = !online ? ui::HostPresence::Checking
                            : *online ? ui::HostPresence::Online : ui::HostPresence::Offline;
  }
#endif
  const bool identity_rejected = CanRegisterDevice();
  const bool signal_reconnecting = signal_connection_indicator_.Update(signal_online);
  for (const auto& main : {ui_->main, ui_->wall}) {
#if defined(__OHOS__)
    // Only the operating system owns this setting. Never bind it to the local
    // saved checkbox or wait for an ArkTS request in this 16 ms GUI tick.
    switch (GetHarmonyAutostartStatus()) {
      case HarmonyAutostartStatus::checking: main->set_autostart_status(ui::AutostartStatus::Checking); break;
      case HarmonyAutostartStatus::enabled: main->set_autostart_status(ui::AutostartStatus::Enabled); break;
      case HarmonyAutostartStatus::disabled: main->set_autostart_status(ui::AutostartStatus::Disabled); break;
      case HarmonyAutostartStatus::unsupported: main->set_autostart_status(ui::AutostartStatus::Unsupported); break;
      case HarmonyAutostartStatus::failed: main->set_autostart_status(ui::AutostartStatus::Failed); break;
    }
#endif
#ifdef _WIN32
    main->set_host_presence(host_presence);
#endif
    main->set_signal_connected(signal_online);
    main->set_identity_rejected(identity_rejected);
    main->set_signal_reconnecting(signal_reconnecting);
    main->set_signal_tls_error(signal_status_ ==
                                    MiniRtcSignalStatus::MiniRtcSignalTlsCertError);
    main->set_update_available(update_available_);
    switch (update_checker_->status()) {
      case UpdateChecker::Status::Idle:
        main->set_update_check_status(ui::UpdateCheckStatus::Idle);
        break;
      case UpdateChecker::Status::Checking:
        main->set_update_check_status(ui::UpdateCheckStatus::Checking);
        break;
      case UpdateChecker::Status::UpToDate:
        main->set_update_check_status(ui::UpdateCheckStatus::UpToDate);
        break;
      case UpdateChecker::Status::Available:
        main->set_update_check_status(ui::UpdateCheckStatus::Available);
        break;
      case UpdateChecker::Status::Failed:
        main->set_update_check_status(ui::UpdateCheckStatus::Failed);
        break;
      case UpdateChecker::Status::CertificateError:
        main->set_update_check_status(ui::UpdateCheckStatus::CertificateError);
        break;
    }
    main->set_current_version(CROSSDESK_VERSION);
    main->set_latest_version(UiText(latest_version_));
    main->set_release_name(UiText(release_name_));
    main->set_release_date(UiText(release_date_));
    main->set_settings_session_active(HasActiveSession());
    const bool using_pub = IsUsingOfficialPublicService();
    const bool signed_in = public_account_ && public_account_->IsSignedIn();
    main->set_account_using_public_service(using_pub);
    main->set_account_signed_in(signed_in);
    main->set_account_signed_in_email(
        Localized(signed_in ? public_account_->SignedInEmail() : std::string{}));
    const bool has_sso = !signed_in && public_account_ && public_account_->HasSsoCandidate();
    main->set_account_has_sso_candidate(has_sso);
    main->set_account_sso_label(
        Localized(has_sso ? public_account_->SsoCandidateLabel() : std::string{}));
    main->set_account_oauth_waiting(
        public_account_ && public_account_->IsOAuthWaiting());
    main->set_account_cooldown_seconds(
        public_account_ ? public_account_->CooldownSeconds() : 0);
    main->set_account_busy(public_account_ && public_account_->IsBusy());
  }
  if (show_offline_warning_window_) {
    ui_->main->set_offline_warning(UiText(offline_warning_text_));
    show_offline_warning_window_ = false;
  }

  // Keep this filter separate from DeskHub's current group, keyed by name so
  // adding/removing groups does not silently select a different one by index.
  const auto tr_group = [this](const char* zh) {
    return UiText(localization::Literal(zh, localization_language_index_).c_str());
  };
  std::vector<slint::SharedString> recent_groups{
      tr_group("全部设备"),
      tr_group("未分组")};
  const bool lan_mode = ui_->main->get_lan_mode();
  const bool incoming = ui_->main->get_recent_incoming();
  int recent_group_index = 0;
  if (!lan_mode && ui_->recent_group_filter) {
    if (ui_->recent_group_filter->empty()) recent_group_index = 1;
    else {
      const auto found = std::find(ui_->gallery.groups.begin(),
                                  ui_->gallery.groups.end(), *ui_->recent_group_filter);
      if (found == ui_->gallery.groups.end()) ui_->recent_group_filter.reset();
      else recent_group_index = int(found - ui_->gallery.groups.begin()) + 2;
    }
  }
  ui_->recent_filter_groups = ui_->gallery.groups;
  for (const auto& group : ui_->recent_filter_groups)
    recent_groups.push_back(UiText(group));
  const auto old_recent_groups = ui_->main->get_recent_groups();
  bool recent_groups_changed = !old_recent_groups ||
      old_recent_groups->row_count() != recent_groups.size();
  if (!recent_groups_changed)
    for (size_t i = 0; i < recent_groups.size(); ++i)
      recent_groups_changed |= old_recent_groups->row_data(i) != recent_groups[i];
  if (recent_groups_changed) {
    ui_->main->set_recent_groups(
        std::make_shared<slint::VectorModel<slint::SharedString>>(recent_groups));
    for (const auto& window : {ui_->main, ui_->wall}) {
      if (!window->get_rename_group_open()) continue;
      const std::string target(window->get_rename_group_target());
      if (!target.empty() && !ui_->gallery.HasGroup(target)) {
        window->invoke_invalidate_group_rename(tr_group(
            GroupNameErrorMessage(gallery::Workspace::GroupNameError::kNotFound)));
      }
    }
  }
  ui_->main->set_recent_group_index(recent_group_index);

  // Derive group labels from the shared workspace, including devices with
  // multiple memberships. No separate grouping metadata is stored in history.
  std::unordered_map<std::string, std::string> group_labels;
  for (const auto& member : ui_->gallery.members) {
    if (member.group.empty()) continue;
    auto& label = group_labels[member.id];
    if (!label.empty()) label += " · ";
    label += member.group;
  }
  const auto is_connected = [this](const std::string& id) {
    const auto props = FindRemoteSession(id);
    return props && props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
           !props->closing_;
  };
  const auto preview_size = ui_->recent_preview_resolution.Update(
      gallery::PreviewResolution::Viewport(
          ui_->main->get_recent_preview_width(),
          ui_->main->get_recent_preview_height(),
          ui_->main->window().scale_factor()),
      gallery::PreviewResolutionDebouncer::Clock::now());
  const bool save_previews = config_center_->IsSaveRemotePreviews();
  if (!(preview_size == ui_->recent_preview_size) || !save_previews) {
    ui_->recent_preview_size = preview_size;
    ui_->recent_preview_images.clear();
  }
  const auto matches_view = [&](const Thumbnail::RecentConnection& connection) {
    const bool is_lan = connection.incoming_lan || !connection.lan.address.empty();
    return lan_mode == is_lan && incoming == !connection.controller_id.empty() &&
           (incoming || lan_mode ||
            ui_->gallery.MatchesGroup(connection.remote_id, ui_->recent_group_filter));
  };
  const bool cur_self_hosted = config_center_ && config_center_->IsSelfHosted();
  const auto resolve_recent_self_hosted = [&](const Thumbnail::RecentConnection& connection) -> bool {
    if (lan_mode || connection.incoming_lan || !connection.lan.address.empty()) {
      return false;
    }
    std::string host = connection.signal_host;
    if (host.empty() && public_account_) {
      for (const auto& d : public_account_->CloudDevices()) {
        if (d.peer_id == connection.remote_id && !d.signal_host.empty()) {
          host = d.signal_host;
          break;
        }
      }
    }
    if (host.empty()) {
      return cur_self_hosted;
    }
    return !(host == "yundesk-pub.iyunci.cn" || host == "signal.iyunci.cn");
  };
  std::ostringstream signature_builder;
  signature_builder << save_previews << '\n'
                    << preview_size.width << ':' << preview_size.height << '\n'
                    << lan_mode << ':' << incoming << ':' << cur_self_hosted << '\n'
                    << bool(ui_->recent_group_filter) << '\0'
                    << ui_->recent_group_filter.value_or("") << '\n';
  for (const auto& [key, connection] : recent_connections_) {
    if (!matches_view(connection)) continue;
    const bool is_sh = resolve_recent_self_hosted(connection);
    signature_builder << key << '\0' << connection.remote_id << '\0'
                      << connection.lan.address << ':' << connection.lan.port << '\0'
                      << connection.remote_host_name << '\0'
                      << static_cast<int>(connection.platform) << '\0'
                      << settings_.RecentConnectionDisplayName(connection) << '\0'
                      << is_sh << '\0';
    if (incoming) {
      signature_builder << connection.controller_id << '\0' << connection.connected_at << '\n';
      continue;
    }
    signature_builder << group_labels[connection.remote_id] << '\0'
                      << device_presence_cache_.IsOnline(connection.remote_id)
                      << '\0' << is_connected(connection.remote_id)
                      << '\n';
  }
  const std::string signature = signature_builder.str();
  if (ui_->recent_model_signature == signature) {
    return;
  }
  ui_->recent_model_signature = signature;

  std::vector<ui::RecentConnection> model;
  model.reserve(recent_connections_.size());
  for (const auto& [_, connection] : recent_connections_) {
    if (!matches_view(connection)) continue;
    // Slint-generated scalar fields have no defaults. With no image,
    // has_thumbnail must remain false so the remote platform is rendered.
    ui::RecentConnection item{};
    item.remote_id = UiText(connection.remote_id);
    item.host_name = UiText(connection.remote_host_name);
    item.display_name = UiText(settings_.RecentConnectionDisplayName(connection));
    item.platform = UiText(HostPlatformName(connection.platform));
    item.lan = lan_mode;
    item.incoming = incoming;
    item.self_hosted = resolve_recent_self_hosted(connection);
    if (!lan_mode && !incoming) {
      item.server_tag = UiText(localization::Literal(
          item.self_hosted ? "自有部署" : "官方公共",
          localization_language_index_));
    }
    if (incoming) {
      item.source = UiText(connection.controller_id);
      item.last_connected = LocalDateTime(connection.connected_at);
      model.push_back(std::move(item));
      continue;
    }
    item.group_names = UiText(group_labels[connection.remote_id]);
    if (item.lan)
      item.endpoint = UiText(lan::FormatEndpoint(connection.lan.address,
                                                 connection.lan.port));
    item.online =
        !item.lan && device_presence_cache_.IsOnline(connection.remote_id);
    item.connected = is_connected(connection.remote_id);
    if (save_previews && !connection.image_path.empty()) {
      const auto path = connection.image_path.string();
      auto cached = ui_->recent_preview_images.find(path);
      if (cached == ui_->recent_preview_images.end()) {
        std::vector<unsigned char> rgba;
        int image_width = 0, image_height = 0;
        if (thumbnail_->DecodeImage(connection.image_path, preview_size.width,
                                    preview_size.height, &rgba, &image_width,
                                    &image_height)) {
          slint::SharedPixelBuffer<slint::Rgba8Pixel> pixels(image_width,
                                                           image_height);
          std::memcpy(pixels.begin(), rgba.data(), rgba.size());
          cached = ui_->recent_preview_images.emplace(
              path, slint::Image(std::move(pixels))).first;
        }
      }
      if (cached != ui_->recent_preview_images.end()) {
        item.thumbnail = cached->second;
        item.has_thumbnail = true;
      }
    }
    model.push_back(std::move(item));
  }
  // LoadThumbnail already orders connections by last update time. Keep that
  // order within each presence group while placing online devices first.
  std::stable_partition(
      model.begin(), model.end(),
      [](const ui::RecentConnection& connection) { return connection.online; });
  ui_->recent_model->set_vector(std::move(model));
}

void GuiApplication::SyncConnectionDialog() {
  const bool gallery_dialog = !ui_->gallery_auth_id.empty();
  const auto props = show_connection_status_window_
      ? FindRemoteSession(gallery_dialog ? ui_->gallery_auth_id : connection_dialog_target_)
      : nullptr;
  if (!gallery_dialog && ui_->in_place_reconnect_ids.count(connection_dialog_target_) &&
      (!props || !props->connection_auth_.Get().password_required)) {
    show_connection_status_window_ = false;
    ui_->main->set_connection_dialog_open(false);
    return;
  }
  if (!props || props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
    bool waiting_on_presence_probe = false;
    if (!props && !gallery_dialog && show_connection_status_window_ &&
        !connection_dialog_target_.empty()) {
      std::lock_guard lock(pending_presence_probe_mutex_);
      waiting_on_presence_probe =
          pending_presence_probe_ &&
          pending_presence_remote_id_ == connection_dialog_target_;
    }
    if (waiting_on_presence_probe) {
      ui_->connection_dialog_gallery = false;
      ui_->connection_dialog_remote_id = connection_dialog_target_;
      ui_->wall->set_connection_pending(false);
      ui_->wall->set_connection_dialog_open(false);
      ui_->main->set_connection_dialog_open(true);
      ui_->main->set_connection_status_text(UiText(ConnectionStatusText(
          MiniRtcConnectionStatus::MiniRtcConnectionConnecting,
          localization_language_index_)));
      ui_->main->set_connection_pending(true);
      ui_->main->set_connection_password_required(false);
      ui_->main->set_connection_validating(false);
      ui_->connection_password_initialized = false;
      return;
    }
    if (props && !gallery_dialog && props->stream_window_open_) {
      const auto* view = FindStreamView(props->remote_id_);
      if (!view || view->position_attempts > 0) {
        // Keep the connecting dialog visible until the stream window is shown
        // so macOS does not flash back to the main page before the stream appears.
        return;
      }
    }
    if (props) ui_->gallery_auth_id.clear();
    show_connection_status_window_ = false;
    for (const auto& window : {ui_->main, ui_->wall}) {
      window->set_connection_pending(false);
      window->set_connection_dialog_open(false);
    }
    ui_->connection_password_initialized = false;
    return;
  }

  if (ui_->connection_dialog_gallery != gallery_dialog ||
      ui_->connection_dialog_remote_id != props->remote_id_)
    ui_->connection_password_initialized = false;
  ui_->connection_dialog_gallery = gallery_dialog;
  ui_->connection_dialog_remote_id = props->remote_id_;
  auto& dialog = ui_->Window(gallery_dialog);
  auto& other = ui_->Window(!gallery_dialog);
  other->set_connection_pending(false);
  other->set_connection_dialog_open(false);
  const MiniRtcConnectionStatus status = props->connection_status_.load();
  const auto auth = props->connection_auth_.Get();
  const bool password_required = auth.password_required ||
      (status == MiniRtcConnectionStatus::MiniRtcConnectionIncorrectPassword && auth.validating);
  const bool pending = !password_required &&
      (status == MiniRtcConnectionStatus::MiniRtcConnectionConnecting || status == MiniRtcConnectionStatus::MiniRtcConnectionGathering);
  std::string text;
  if (password_required) {
    text = auth.validating
               ? localization::validate_password[localization_language_index_]
           : auth.incorrect_password
               ? localization::reinput_password[localization_language_index_]
               : localization::input_password[localization_language_index_];
  } else if (auth.unresponsive) {
    text = localization::join_unresponsive[localization_language_index_];
  } else if (pending && auth.checking_delivery) {
    text = localization::join_checking[localization_language_index_];
  } else if (pending && auth.received) {
    text = localization::join_received[localization_language_index_];
  } else if (auth.error == MiniRtcJoinFailureKind::Throttled) {
    text = localization::connection_auth_throttled[localization_language_index_];
  } else if (auth.error == MiniRtcJoinFailureKind::Busy) {
    text = localization::connection_service_busy[localization_language_index_];
  } else if (auth.error == MiniRtcJoinFailureKind::NotAuthenticated) {
    text = localization::connection_not_authenticated[localization_language_index_];
  } else {
    text = props->lan_session_ && !props->lan_session_->error.empty()
               ? props->lan_session_->error
               : ConnectionStatusText(status, localization_language_index_);
  }
  if (auth.retry_after > 0) {
    char retry_text[256];
    std::snprintf(retry_text, sizeof(retry_text),
        localization::connection_retry_after[localization_language_index_].c_str(),
        auth.retry_after);
    text += "\n" + std::string(retry_text);
  }

  dialog->set_connection_dialog_open(true);
  dialog->set_connection_status_text(UiText(text));
  dialog->set_connection_pending(pending);
  dialog->set_connection_password_required(password_required);
  dialog->set_connection_validating(auth.validating);
  if (password_required && !auth.validating &&
      !ui_->connection_password_initialized) {
    dialog->set_connection_password(props->remote_password_);
    dialog->set_connection_remember_password(props->remember_password_);
    ui_->connection_password_initialized = true;
  } else if (!password_required) {
    ui_->connection_password_initialized = false;
  }
}

void GuiApplication::SyncPlatformDialogs() {
#if _WIN32 && CROSSDESK_PORTABLE
  CheckPortableWindowsService();
  const PortableServiceInstallState state =
      portable_service_install_state_.load(std::memory_order_acquire);
  if (state == PortableServiceInstallState::succeeded) {
    portable_service_installed_ = true;
  }
  ui_->main->set_portable_service_settings_visible(true);
  ui_->main->set_portable_service_dialog_open(
      show_portable_service_install_window_);
  ui_->main->set_portable_service_suppressed_notice_open(
      show_portable_service_prompt_suppressed_window_);
  ui_->main->set_portable_service_installed(portable_service_installed_);
  ui_->wall->set_portable_service_settings_visible(true);
  ui_->wall->set_portable_service_installed(portable_service_installed_);
  ui_->main->set_portable_service_needs_repair(portable_service_needs_repair_);
  ui_->wall->set_portable_service_needs_repair(portable_service_needs_repair_);
  ui_->wall->set_portable_service_installing(
      state == PortableServiceInstallState::installing);
  ui_->main->set_portable_service_installing(
      state == PortableServiceInstallState::installing);
  ui_->main->set_portable_service_succeeded(
      state == PortableServiceInstallState::succeeded);
  const std::string* status = nullptr;
  if (state == PortableServiceInstallState::installing) {
    status = &(portable_service_needs_repair_
                   ? localization::windows_service_repairing
                   : localization::installing_windows_service)[localization_language_index_];
  } else if (state == PortableServiceInstallState::succeeded) {
    status = &(portable_service_needs_repair_
                   ? localization::windows_service_repair_success
                   : localization::windows_service_install_success)[localization_language_index_];
  } else if (state == PortableServiceInstallState::failed) {
    status = &(portable_service_needs_repair_
                   ? localization::windows_service_repair_failed
                   : localization::windows_service_install_failed)[localization_language_index_];
  }
  ui_->main->set_portable_service_status(status ? UiText(*status)
                                                : slint::SharedString{});
  if (show_portable_service_install_window_) {
    if (!ui_->portable_service_dialog_initialized) {
      ui_->main->set_portable_service_do_not_remind(
          portable_service_do_not_remind_);
      ui_->portable_service_dialog_initialized = true;
    }
  } else {
    ui_->portable_service_dialog_initialized = false;
  }
#else
  ui_->main->set_portable_service_settings_visible(false);
  ui_->main->set_portable_service_dialog_open(false);
  ui_->main->set_portable_service_suppressed_notice_open(false);
#endif
#ifdef __APPLE__
  RefreshMacPermissionStatus(false);
  const bool migration_running = mac_permission_migration_task_.valid();
  const bool permissions_pending = migration_running ||
      mac_permission_migration_failed_ || !mac_screen_recording_permission_granted_ ||
      !mac_accessibility_permission_granted_ || mac_microphone_state_ != MacMicrophoneState::ready;
  show_request_permission_window_ = !mac_permission_dialog_dismissed_ &&
      (mac_permission_dialog_requested_ || permissions_pending);
  ui_->main->set_microphone_installer_available(mac_microphone_installer_available_);
  ui_->main->set_microphone_installed(mac_microphone_state_ != MacMicrophoneState::missing);
  ui_->main->set_microphone_restart_required(mac_microphone_state_ == MacMicrophoneState::restart_required);
  ui_->main->set_mac_permission_settings_visible(true);
  ui_->wall->set_mac_permission_settings_visible(true);
  ui_->main->set_permission_migration_running(migration_running);
  ui_->main->set_permission_migration_failed(mac_permission_migration_failed_);
  ui_->main->set_permission_dialog_open(show_request_permission_window_);
  ui_->main->set_screen_recording_granted(
      mac_screen_recording_permission_granted_);
  ui_->main->set_accessibility_granted(mac_accessibility_permission_granted_);
#else
  ui_->main->set_permission_dialog_open(false);
#endif
}

#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
void GuiApplication::SyncXWaylandWindowActivation() {
  if (!use_xwayland_gui_) {
    SyncStreamKeyboardFocus();
    return;
  }

  const auto now = std::chrono::steady_clock::now();
  if (now - ui_->last_x11_activation_poll < 100ms) {
    return;
  }
  ui_->last_x11_activation_poll = now;

  if (!ui_->x11_focus_display) {
    ui_->x11_focus_display = XOpenDisplay(nullptr);
  }
  Display* display = ui_->x11_focus_display;
  const ::Window active_window = X11GetActiveWindow(display);
  const auto pid = active_window ? X11GetWindowProcessId(display, active_window) : std::nullopt;
  const auto title = active_window && (!pid || *pid == static_cast<unsigned long>(getpid()))
                         ? X11WindowTitle(display, active_window) : std::string{};
  ui_->main->set_window_active(title == "YunDesk");
  const bool wall_active = title == std::string(ui_->wall->get_window_title());
  ui_->wall->set_window_active(wall_active);
  if (!wall_active && !ui_->gallery_control_id.empty()) ReleaseControl();
  for (auto& [_, view] : ui_->streams) {
    const bool active = view.Visible() && title == std::string(view.window->get_session_title());
    view.window->set_window_active(active);
    SetStreamKeyboardFocus(view, active);
  }
}
#endif

#ifdef __APPLE__
void GuiApplication::ShowVoicePanel(StreamView& view, bool auto_close_on_commit) {
  start_keyboard_capturer_ = false;
  SyncCaptureToolkitHotkeys();
  devices_.StopKeyboardCapturer();
  keyboard_.ForceReleasePressedKeys();

  std::weak_ptr<RemoteSession> weak_session = view.session;
  const auto connected = [weak_session]() -> std::shared_ptr<RemoteSession> {
    auto props = weak_session.lock();
    return props && props->peer_ && !props->closing_ && !props->view_only_ &&
                   props->connection_status_ ==
                       MiniRtcConnectionStatus::MiniRtcConnectionConnected
               ? props : nullptr;
  };
  const auto send = [](const RemoteSession& props, const RemoteAction& action) {
    const std::string payload = action.to_json();
    if (MiniRtcSendReliableDataFrame(props.peer_, payload.data(), payload.size(),
                                     props.keyboard_label_.c_str()) != 0)
      LOG_WARN("Failed to send voice panel input");
  };
  slint::ComponentWeakHandle<ui::StreamWindow> weak_window(view.window);
  ShowMacVoiceInputPanel(
      [connected, send](const std::string& utf8) {
        const auto props = connected();
        if (utf8.empty() || !props) return;
        RemoteAction action{};
        action.type = ControlType::text_input;
        action.text = utf8;
        send(*props, action);
      },
      [this, alive = runtime_alive_, connected, send] {
        if (!alive->load(std::memory_order_acquire)) return;
        const auto props = connected();
        if (!props || !props->clipboard_sync_enabled_) return;
        HostPlatform platform;
        {
          std::lock_guard lock(props->remote_version_mutex_);
          platform = props->remote_platform_;
        }
        // Phones insert a copied image themselves once it arrives.
        if (platform == HostPlatform::Android || platform == HostPlatform::IOS) {
          clipboard_.HandleLocalUpdate();
          return;
        }
        // Without it the shortcut would paste whatever was there before.
        if (!clipboard_.SendLocalCopyTo(props->remote_id_)) return;
        const bool mac = platform == HostPlatform::MacOS;
        const auto key = [&](size_t vk, uint32_t scan, bool extended, KeyFlag flag) {
          RemoteAction action{};
          action.type = ControlType::keyboard;
          action.k.key_value = vk;
          action.k.scan_code = scan;
          action.k.extended = extended;
          action.k.flag = flag;
          send(*props, action);
        };
        const auto modifier = [&](KeyFlag flag) {
          if (mac) key(0x5B, 0x5B, true, flag);  // Left Command
          else key(0xA2, 0x1D, false, flag);     // Left Control
        };
        modifier(KeyFlag::key_down);
        key('V', 0x2F, false, KeyFlag::key_down);
        key('V', 0x2F, false, KeyFlag::key_up);
        modifier(KeyFlag::key_up);
      },
      [weak_window] {
        slint::invoke_from_event_loop([weak_window] {
          if (auto window = weak_window.lock()) {
            (*window)->set_voice_bar_open(false);
            MacActivateWindow((*window)->window().appkit_view());
          }
        });
      },
      auto_close_on_commit);
}
#endif

void GuiApplication::SetStreamKeyboardFocus(StreamView& view, bool focused) {
  if (ui_->releasing_input) return;
  const auto& props = view.session;
  const auto& id = props->remote_id_;
#if defined(__APPLE__)
  const bool active = view.Visible() && IsStreamWindowActive(view.window->window().appkit_view());
  // The voice panel suspends remote input only while it holds the keyboard.
  // Once the user is back in the stream window (click, Cmd+Tab), leave voice
  // mode; otherwise voice-bar-open keeps local-input-active set and control
  // never returns until the session is reconnected.
  if (active && view.window->get_voice_bar_open()) {
    HideMacVoiceInputPanel();
    view.window->set_voice_bar_open(false);
  }
#endif
  const bool local_ui = view.window->get_local_input_active();
  focused = focused && view.Visible() && props->stream_window_open_ &&
      !props->closing_ && !local_ui &&
      props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected;
#if defined(__APPLE__)
#elif defined(_WIN32)
  const auto hwnd = view.Visible() ? view.window->window().win32_hwnd() : nullptr;
  const bool active = hwnd && GetForegroundWindow() == hwnd;
#endif
#if defined(__APPLE__) || defined(_WIN32)
  view.window->set_window_active(active);
  focused = focused && active;
#elif defined(__OHOS__)
  focused = focused && IsHarmonyWindowActive(view.window->window());
#else
  focused = focused && view.window->get_window_active() && view.window->get_video_input_focused();
#endif
  if (!focused) {
    if (ui_->gallery_control_id.empty() && controlled_remote_id_ == id) {
      UpdateStreamKeyboardFocus(false, local_ui, focus_on_stream_window_,
          [this](bool preserve_local_ui) { ReleaseControl(preserve_local_ui); });
    }
    return;
  }
  if (focus_on_stream_window_ && controlled_remote_id_ == id) return;
  if (!controlled_remote_id_.empty()) ReleaseControl();
  controlled_remote_id_ = id;
  focus_on_stream_window_ = true;
#if defined(_WIN32) || defined(__APPLE__)
  // The hook may see the next shortcut before Slint dispatches a pointer leave.
  const auto target = StreamKeyboardTarget(view.window->window());
  devices_.SetKeyboardCaptureFilter(target);
  view.window->on_keyboard_pointer_inside(target);
#endif
  UpdateStreamKeyboardCapture(view);
#if defined(__linux__) && !defined(__OHOS__)
  auto& window = view.window->window();
  keyboard_.SetWaylandSurface(window.wayland_surface());
  if (!keyboard_.UsesWaylandWindow() && IsWaylandSession()) {
    if (!ui_->x11_focus_display) ui_->x11_focus_display = XOpenDisplay(nullptr);
    const auto xid = ActiveX11StreamWindow(ui_->x11_focus_display, window);
    if (xid && X11WindowTitle(ui_->x11_focus_display, xid) ==
                   std::string(view.window->get_session_title())) {
      devices_.SetXWaylandKeyboardWindow(xid);
    }
  }
#endif
  {
    std::unique_lock lock(remote_sessions_mutex_);
    for (const auto& [_, session] : remote_sessions_)
      session->last_focused_stream_ = session == props;
    props->clipboard_focused_ = props->control_mouse_;
  }
  if (props->control_mouse_) clipboard_.HandleLocalUpdate();
}

bool GuiApplication::UpdateStreamKeyboardCapture(StreamView& view) {
  if (!focus_on_stream_window_ || controlled_remote_id_ != view.session->remote_id_)
    return false;
  const bool capture = view.session->control_mouse_ &&
                       !view.window->get_local_input_active() &&
                       view.window->invoke_keyboard_pointer_inside();
  if (std::exchange(start_keyboard_capturer_, capture) && !capture) {
    devices_.StopKeyboardCapturer();
    keyboard_.ForceReleasePressedKeys();
  }
  SyncCaptureToolkitHotkeys();
  return capture;
}

void GuiApplication::SyncCaptureToolkitHotkeys() {
  if (!ui_ || !ui_->capture_toolkit) return;
  const bool stream_control =
      focus_on_stream_window_ && start_keyboard_capturer_ &&
      ui_->gallery_control_id.empty();
  const bool gallery_control =
      !ui_->gallery_control_id.empty() && !ui_->gallery_transition.Active();
  const bool pause =
      !exit_ && !privacy_.Snapshot().input_blocked &&
      (stream_control || gallery_control);
  ui_->capture_toolkit->SetHotkeysPaused(pause);
}

bool GuiApplication::AcceptStreamInput(StreamView& view) {
  SetStreamKeyboardFocus(view, true);
  const bool accepted = !ui_->releasing_input && focus_on_stream_window_ &&
                        view.session->control_mouse_ &&
                        controlled_remote_id_ == view.session->remote_id_;
  if (accepted) ui_->last_stream_input_at = std::chrono::steady_clock::now();
  return accepted;
}

bool GuiApplication::RequestWindowFullscreen(StreamView& view) {
  // A shortcut can be the first input after switching between session windows.
  SetStreamKeyboardFocus(view, true);
  if (ui_->releasing_input || !focus_on_stream_window_ || !ui_->gallery_control_id.empty() ||
      controlled_remote_id_ != view.session->remote_id_ || view.window->get_local_input_active() ||
      !view.window->invoke_keyboard_pointer_inside() ||
      (keyboard_capturer_is_started_ && !keyboard_capturer_uses_window_events_)) return false;
  devices_.RequestFullscreenToggle();
  return true;
}

bool GuiApplication::WindowFullscreenKeyDown() {
#if defined(_WIN32) || defined(__APPLE__)
  auto* view = FindStreamView(controlled_remote_id_);
  if (!view || !ui_->gallery_control_id.empty()) return false;
#if defined(_WIN32)
  return ui_->window_shortcut.InProgress(view->window->window().win32_hwnd());
#else
  return IsStreamWindowFullscreenKeyDown(view->window->window().appkit_view());
#endif
#else
  return false;
#endif
}

void GuiApplication::SyncStreamKeyboardFocus() {
#if defined(__OHOS__)
  ui_->main->set_window_active(IsHarmonyWindowActive(ui_->main->window()));
  ui_->wall->set_window_active(IsHarmonyWindowActive(ui_->wall->window()));
#endif
  if (!ui_->gallery_control_id.empty()) {
#if defined(__APPLE__)
    if (!IsGalleryWindowActive()) ReleaseControl();
#elif defined(_WIN32)
    if (GetForegroundWindow() != ui_->wall->window().win32_hwnd()) ReleaseControl();
#elif defined(__OHOS__)
    if (!IsHarmonyWindowActive(ui_->wall->window())) ReleaseControl();
#endif
  }
  for (auto& [_, view] : ui_->streams) {
#if defined(__OHOS__)
    view.window->set_window_active(IsHarmonyWindowActive(view.window->window()));
#endif
    SetStreamKeyboardFocus(view, true);
  }
}

GuiApplication::StreamView* GuiApplication::FindStreamView(const std::string& id) {
  if (!ui_) return nullptr;
  auto it = ui_->streams.find(id);
  return it == ui_->streams.end() ? nullptr : &it->second;
}

void GuiApplication::SyncStreamCursor(StreamView& view) {
  auto& stream = view.window;
  const auto& props = view.session;
  HostPlatform platform;
  int cursor_space_width = 0;
  int cursor_space_height = 0;
  {
    std::lock_guard lock(props->remote_version_mutex_);
    platform = props->remote_platform_;
    const auto& displays = props->display_info_list_;
    if (props->selected_display_ >= 0 &&
        props->selected_display_ < static_cast<int>(displays.size())) {
      cursor_space_width = displays[props->selected_display_].width;
      cursor_space_height = displays[props->selected_display_].height;
    }
  }
  const bool use_remote_cursor = config_center_->UseRemoteCursor();
  auto shape = RemoteCursorShape::default_cursor;
  bool active = false;
  bool suppressed = false;
  uint64_t id = 0;
  std::shared_ptr<const CapturedCursorImage> bitmap;
  {
    std::lock_guard lock(props->remote_cursor_state_mutex_);
    if (props->connection_status_ == MiniRtcConnectionConnected &&
        props->control_mouse_ && props->remote_cursor_state_received_) {
      const auto& state = props->remote_cursor_state_;
      active = use_remote_cursor;
      if (active) shape = props->cursor_presentation_.Resolve(SDL_GetTicks(), platform);
      suppressed = CursorPresentation::SuppressCursor(state, shape);
      if (active && !suppressed && state.visible &&
          (state.render_mode == CursorRenderMode::separate ||
           state.render_mode == CursorRenderMode::legacy)) {
        id = state.image_id;
        if (const auto* image = props->cursor_images_.Find(id)) bitmap = *image;
      }
    }
  }
  view.native_cursor_bitmap = bitmap;
  view.native_cursor_image_id = id;
  if (props->connection_status_ == MiniRtcConnectionConnected) {
    view.UpdateNativeCursorWindow();
  } else {
    view.DetachNativeCursor();
  }
  stream->set_use_remote_cursor(use_remote_cursor);
  stream->set_remote_cursor_active(active);
  stream->set_remote_cursor_shape(static_cast<int>(shape));
  stream->set_remote_cursor_suppressed(suppressed);
  const bool was_bitmap = stream->get_remote_cursor_use_bitmap();

  int frame_width, frame_height;
  {
    std::lock_guard lock(props->video_frame_mutex_);
    frame_width = props->video_width_;
    frame_height = props->video_height_;
  }
  stream->set_remote_cursor_frame_width(frame_width);
  stream->set_remote_cursor_frame_height(frame_height);
  stream->set_remote_cursor_scale_factor(
      bitmap ? std::max(bitmap->scale_factor, 0.01f) : 1.0f);
  stream->set_remote_cursor_display_width(cursor_space_width);
  stream->set_remote_cursor_display_height(cursor_space_height);

  if (bitmap && bitmap != view.stream_cursor_pixels.lock()) {
    const auto* texture = view.cursor_textures.Find(id);
    if (!texture || texture->pixels.lock() != bitmap) {
      slint::SharedPixelBuffer<slint::Rgba8Pixel> pixels(bitmap->width, bitmap->height);
      std::memcpy(pixels.begin(), bitmap->rgba.data(), bitmap->rgba.size());
      view.cursor_textures.Insert(id, {bitmap, slint::Image(std::move(pixels))});
      texture = view.cursor_textures.Find(id);
    } else {
      view.cursor_textures.Touch(id);
    }
    stream->set_remote_cursor_image(texture->image);
    stream->set_remote_cursor_image_width(bitmap->width);
    stream->set_remote_cursor_image_height(bitmap->height);
    stream->set_remote_cursor_hotspot_x(bitmap->hotspot_x);
    stream->set_remote_cursor_hotspot_y(bitmap->hotspot_y);
    view.stream_cursor_pixels = bitmap;
  } else if (!bitmap && was_bitmap) {
    stream->set_remote_cursor_image({});
    view.stream_cursor_pixels.reset();
  }
  stream->set_remote_cursor_use_bitmap(bool(bitmap));
  view.SyncNativeCursor();
}

void GuiApplication::SyncStreamWindows() {
  std::map<std::string, std::shared_ptr<RemoteSession>> open;
  {
    std::shared_lock lock(remote_sessions_mutex_);
    for (const auto& [id, session] : remote_sessions_)
      if (!session->closing_ && session->stream_window_open_ &&
          (session->was_connected_ || ui_->in_place_reconnect_ids.count(id)))
        open.emplace(id, session);
  }
  for (auto it = ui_->streams.begin(); it != ui_->streams.end();) {
    auto session = open.find(it->first);
    if (session != open.end() && session->second == it->second.session) {
      ++it;
      continue;
    }
    if (ui_->in_place_reconnect_ids.count(it->first)) {
      if (session != open.end() && session->second != it->second.session) {
        // Seamlessly bind the replacement session into the existing StreamWindow
        // so the user stays in-place without flashing back to the main window.
        it->second.session = session->second;
        it->second.session->stream_window_open_ = true;
        it->second.auto_reconnect_triggered = false;
        it->second.session->SetVideoRenderer(it->second.renderer);
        {
          std::lock_guard lock(it->second.session->remote_cursor_state_mutex_);
          it->second.session->refresh_cursor_image_ =
              [this, weak = slint::ComponentWeakHandle(it->second.window),
               id = it->second.session->remote_id_] {
                slint::invoke_from_event_loop([this, weak, id] {
                  if (auto handle = weak.lock()) {
                    if (auto* stream_view = FindStreamView(id);
                        stream_view && &*stream_view->window == &**handle)
                      SyncStreamCursor(*stream_view);
                  }
                });
              };
        }
        SyncStreamWindow(it->second);
        ++it;
        continue;
      }
      if (pending_reconnects_.count(it->first) ||
          session_cleanup_tasks_.count(it->first)) {
        // Keep the last rendered frame completely clean during silent in-place
        // reconnect; only show status text if no frame has arrived yet.
        if (!it->second.window->get_has_frame()) {
          it->second.window->set_status_text(UiText(localization::Literal(
              "Reconnecting…", localization_language_index_)));
        } else {
          it->second.window->set_status_text({});
        }
        ++it;
        continue;
      }
      ui_->in_place_reconnect_ids.erase(it->first);
    }
    if (ui_->gallery_control_id.empty() && controlled_remote_id_ == it->first)
      ReleaseControl();
    if (it->second.split_display >= 0) {
      CloseSplitDisplay(it->second);
      SyncDisplayWindows(it->second);
    }
    it->second.SaveSize(*config_center_);
    it->second.window->hide();
    // Extract the map node without moving or destroying StreamView so both
    // StreamView (referenced as `&view` by Slint callbacks) and its StreamWindow
    // stay alive together until after TimerList::activate_expired returns.
    auto retired_node = std::make_shared<decltype(ui_->streams)::node_type>(
        ui_->streams.extract(it++));
    slint::invoke_from_event_loop([retired_node]() mutable { retired_node.reset(); });
  }
  std::vector<std::string> auto_reconnect_ids;
  const auto now = std::chrono::steady_clock::now();
  const bool sig_now = signal_connected_.load();
  const bool sig_just_recovered = sig_now && !ui_->last_signal_connected;
  ui_->last_signal_connected = sig_now;
  for (const auto& [id, session] : open) {
    auto [it, created] = ui_->streams.try_emplace(id, session);
    if (created) InitializeStreamWindow(it->second);
    SyncStreamWindow(it->second);
    const auto status = session->connection_status_.load();
    auto& budget = ui_->auto_reconnect_budgets[id];
    if (sig_just_recovered && !session->lan_session_) {
      budget.signal_recovered_at = now;
      budget.attempts = 0;
      if (budget.next_attempt_at != std::chrono::steady_clock::time_point{}) {
        budget.next_attempt_at = now;
      }
    }
    if (status == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
      ui_->in_place_reconnect_ids.erase(id);
      budget.next_attempt_at = {};
      budget.connecting_since = {};
      it->second.window->set_status_text({});
      if (budget.connected_since == std::chrono::steady_clock::time_point{}) {
        budget.connected_since = now;
        clipboard_.OnSessionConnected(id);
      } else if (now - budget.connected_since >= std::chrono::seconds(15)) {
        budget.attempts = 0;
        budget.exhausted = false;
      }
      // Fast first-frame keyframe watchdog: if Connected for >=200ms without a
      // rendered frame (e.g. packet lost during ICE relay->P2P upgrade), request
      // a fresh IDR keyframe so first frame arrives without GOP delay.
      if (!it->second.window->get_has_frame() && session->peer_ && !session->closing_ &&
          now - budget.connected_since >= std::chrono::milliseconds(200)) {
        MiniRtcRequestVideoKeyFrame(
            session->peer_,
            MakeDisplayStreamId(session->selected_display_.load()).c_str());
      }
      // If signaling just recovered after a network flap while ICE still thinks
      // it is Connected (before the 30s consent timeout), check if media stats
      // went stale for >3s and trigger an immediate silent reconnect so the
      // screen never stays frozen.
      if (!session->lan_session_ && !it->second.auto_reconnect_triggered &&
          !session->closing_ && !session->remote_close_pending_ &&
          budget.signal_recovered_at != std::chrono::steady_clock::time_point{} &&
          now - budget.signal_recovered_at >= std::chrono::seconds(3)) {
        budget.signal_recovered_at = {};
        if (!session->net_traffic_stats_.HasRecentReport(now)) {
          LOG_INFO("Network recovered but media path is stale; triggering silent reconnect for {}", id);
          it->second.auto_reconnect_triggered = true;
          auto_reconnect_ids.push_back(id);
        }
      }
    } else if (!it->second.auto_reconnect_triggered &&
               !session->closing_ &&
               !session->remote_close_pending_ &&
               (status == MiniRtcConnectionStatus::MiniRtcConnectionConnecting ||
                ui_->in_place_reconnect_ids.count(id)) &&
               status != MiniRtcConnectionStatus::MiniRtcConnectionDisconnected &&
               status != MiniRtcConnectionStatus::MiniRtcConnectionFailed) {
      // Connecting-stall watchdog: if a silent reconnect attempt hangs in
      // Connecting for >=12s (e.g. lost offer/answer right after network return),
      // tear it down and retry instead of freezing forever.
      budget.connected_since = {};
      if (it->second.window->get_has_frame()) {
        it->second.window->set_status_text({});
      }
      const bool network_ready =
          session->lan_session_ ? LanAvailable() : sig_now;
      if (!network_ready) {
        budget.connecting_since = {};
      } else if (budget.connecting_since == std::chrono::steady_clock::time_point{}) {
        budget.connecting_since = now;
      } else if (now - budget.connecting_since >= std::chrono::seconds(12)) {
        LOG_WARN("Silent reconnect stalled in Connecting for 12s; retrying {}", id);
        budget.connecting_since = {};
        ++budget.attempts;
        it->second.auto_reconnect_triggered = true;
        auto_reconnect_ids.push_back(id);
      }
    } else if (!it->second.auto_reconnect_triggered &&
               !session->closing_ &&
               !session->remote_close_pending_ &&
               (status == MiniRtcConnectionStatus::MiniRtcConnectionDisconnected ||
                status == MiniRtcConnectionStatus::MiniRtcConnectionFailed)) {
      budget.connected_since = {};
      budget.connecting_since = {};
      const bool network_ready =
          session->lan_session_ ? LanAvailable() : sig_now;
      // Never pop a blocking reconnect overlay over an existing remote frame.
      if (it->second.window->get_has_frame()) {
        it->second.window->set_status_text({});
      }
      if (!network_ready) {
        // Stay silently on the current frozen frame while offline; reset backoff
        // so signaling/network recovery triggers an immediate silent reconnect.
        budget.attempts = 0;
        budget.next_attempt_at = {};
        budget.exhausted = false;
      } else {
        // Never give up on poor mobile/rail networks: retry silently in the
        // background with capped exponential backoff until connected or closed.
        budget.exhausted = false;
        if (budget.next_attempt_at == std::chrono::steady_clock::time_point{}) {
          static constexpr int kBackoffSeconds[] = {1, 2, 4, 8, 12, 15};
          const int delay_s = kBackoffSeconds[std::min(budget.attempts, 5)];
          budget.next_attempt_at = now + std::chrono::seconds(delay_s);
          LOG_INFO("Remote stream dropped; scheduling silent reconnect attempt {} in {}s",
                   budget.attempts + 1, delay_s);
        } else if (now >= budget.next_attempt_at) {
          ++budget.attempts;
          budget.next_attempt_at = {};
          it->second.auto_reconnect_triggered = true;
          auto_reconnect_ids.push_back(id);
        }
      }
    }
  }
  for (const auto& id : auto_reconnect_ids) {
    LOG_INFO("Remote stream dropped unexpectedly; auto-reconnecting");
    ReconnectSession(id);
  }
}

void GuiApplication::InitializeStreamWindow(StreamView& view) {
  auto& stream = view.window;
  if (const auto& direct = view.session->lan_session_) {
    view.endpoint = lan::FormatEndpoint(direct->target.address, direct->target.port);
    // LAN permits simultaneous connections to the same address. Give each
    // window a stable title even when the other connection closes first.
    for (const auto& [_, other] : ui_->streams)
      if (&view != &other && other.endpoint == view.endpoint)
        view.endpoint_window_number = std::max(view.endpoint_window_number,
                                               other.endpoint_window_number + 1);
  } else {
    view.endpoint = FormatPeerId(view.session->remote_id_.c_str());
  }
#if defined(__linux__) && !defined(__OHOS__)
  stream->window().set_xdg_app_id("crossdesk-remote-control");
  stream->set_custom_titlebar(use_xwayland_gui_);
#endif
#if defined(_WIN32)
  stream->set_windows_titlebar(true);
  stream->set_fullscreen_shortcut_label("Ctrl+Alt+F");
#elif defined(__APPLE__)
  stream->set_fullscreen_shortcut_label("Ctrl+Cmd+F");
#endif
  stream->set_control_hand_cursor_supported(SupportsControlHandCursor(ui_->main->window()));
  RegisterFontAwesome(stream->window());
  ui_localization::ApplyStreamWindowStrings(stream, localization_language_index_);
  stream->set_display_full_names(view.display_model);
  stream->set_displays(view.display_tab_model);
  stream->set_quick_switch_devices(view.quick_switch_model);
  stream->set_remote_resolutions(view.resolution_model);
  stream->set_stats_rows(view.stats_model);
  stream->set_native_cursor_supported(kHasNativeStreamCursor);
  BindStreamCallbacks(view);
  {
    std::lock_guard lock(view.session->remote_cursor_state_mutex_);
    view.session->refresh_cursor_image_ =
        [this, weak = slint::ComponentWeakHandle(stream), id = view.session->remote_id_] {
          slint::invoke_from_event_loop([this, weak, id] {
            if (auto handle = weak.lock()) {
              if (auto* stream_view = FindStreamView(id);
                  stream_view && &*stream_view->window == &**handle)
                SyncStreamCursor(*stream_view);
            }
          });
        };
  }
  view.presenter.PrepareWindow(stream, [this, &view] {
    NotifyVideoFrameReady(*view.session);
  });
  view.session->SetVideoRenderer(view.renderer);
  if (stream->get_custom_titlebar()) view.normal_size.height += kWaylandTitlebarLogicalHeight;
  if (auto saved = config_center_->GetStreamWindowSize(view.session->device_preference_key_))
    view.normal_size = *saved;
  stream->window().set_size(slint::LogicalSize({
      static_cast<float>(view.normal_size.width), static_cast<float>(view.normal_size.height)}));
}

void GuiApplication::SyncSessionUnlock(StreamView& view) {
  using unlock::Step;
  auto& state = view.session->unlock_;
  std::shared_ptr<unlock::Secret> automatic;
  bool prompt = false, linux_host = false;
  std::string confirm_account, notice;
  {
    std::lock_guard lock(state.mutex);
    linux_host = state.offer.IsLinux();
    if (!view.session->CanPromptForSessionUnlock() ||
        ((state.step == Step::loading || state.step == Step::prompt || state.step == Step::submitted) &&
          unlock::Clock::now() >= state.deadline)) {
      if (state.step != Step::idle) state.step = Step::done;
      state.to_save.reset();
    }
    if (state.step == Step::offered && !view.unlock_lookup.valid()) {
      state.step = Step::loading;
      view.lookup_nonce = state.offer.nonce;
      const auto history = view.session->history_store_->UnlockHistoryKey(view.session->DeviceRecordId());
      std::packaged_task<std::shared_ptr<unlock::SavedPassword>()> task([history, target = state.target] {
        return unlock::LookupPassword(history, target);
      });
      view.unlock_lookup = task.get_future();
      std::thread(std::move(task)).detach();
    }
    if (view.unlock_lookup.valid() && view.unlock_lookup.wait_for(0ms) == std::future_status::ready) {
      auto value = view.unlock_lookup.get();
      if (state.step == Step::loading && state.offer.nonce == view.lookup_nonce) {
        state.step = Step::prompt;
        state.saved = std::move(value);
        if (!state.saved->confirm && !state.saved->password.text.empty()) {
          automatic = std::make_shared<unlock::Secret>();
          automatic->text = state.saved->password.text;
        }
      }
    }
    if (state.step == Step::accepted || state.step == Step::rejected) {
      const bool accepted = state.step == Step::accepted;
      if (state.saved && (state.to_save || !state.saved->password.text.empty())) {
        std::packaged_task<bool()> task([saved = state.saved, value = std::move(state.to_save), accepted] {
          return unlock::FinishPassword(*saved, accepted, value.get());
        });
        view.unlock_saved = task.get_future();
        std::thread(std::move(task)).detach();
      }
      state.to_save.reset();
      if (!accepted) state.notice = linux_host ? "Linux 拒绝了密码，请在远端登录界面重试。"
                                             : "Windows 拒绝了密码，请在远端登录界面重试。";
      state.step = Step::done;
    }
    if (view.unlock_saved.valid() && view.unlock_saved.wait_for(0ms) == std::future_status::ready &&
        !view.unlock_saved.get()) state.notice = "无法保存密码，请检查系统凭据库后重试。";
    prompt = state.step == Step::prompt && !automatic;
    if (prompt && state.saved && state.saved->confirm) {
      const auto& account = state.offer.account;
      confirm_account = linux_host ? account.substr(account.find(':', 6) + 1) : account;
    }
    if (state.step == Step::done) state.saved.reset();
    notice = state.notice;
  }
  if (automatic) SubmitSessionUnlock(view.session, std::move(automatic), false);
  auto window = view.window;
  if (prompt || !notice.empty()) {
    window->set_session_unlock_confirm_label(UiText(localization::Literal(linux_host ? "确认使用已填写的密码解锁此 Linux 账号" : "确认使用已填写的密码解锁此 Windows 账号", localization_language_index_)));
    window->set_session_unlock_password_label(UiText(localization::Literal(linux_host ? "Linux 账号密码" : "Windows 账号密码", localization_language_index_)));
    window->set_session_unlock_title(UiText(localization::Literal(linux_host ? "远端 Linux 已锁屏" : "远端 Windows 已锁屏", localization_language_index_)));
    window->set_session_unlock_remember_label(UiText(localization::Literal("下次直接登录", localization_language_index_)));
    window->set_session_unlock_submit_label(UiText(localization::Literal("解锁", localization_language_index_)));
  }
  window->set_session_unlock_notice(notice.empty() ? slint::SharedString{} :
      UiText(localization::Literal(notice.c_str(), localization_language_index_)));
  window->set_session_unlock_confirm_account(UiText(confirm_account));
  window->set_session_unlock_prompt(prompt);
}

void GuiApplication::OpenSplitDisplay(StreamView& view, int index) {
  if (index < 0 || index == view.split_display) return;
  auto& session = *view.session;
  if (view.split_display >= 0) session.display_windows_.Close(view.split_display);
  view.split_display = index;
  view.split_frame = session.display_windows_.Open(index);
  view.split_has_frame = false;
  view.window->set_split_has_frame(false);
  view.window->set_split_status(UiText(localization::receiving_screen[localization_language_index_]));
  view.window->set_split_display(index);
  view.presenter.Invalidate();
  SyncDisplayWindows(view);
}

void GuiApplication::CloseSplitDisplay(StreamView& view) {
  if (view.split_display < 0) return;
  view.session->display_windows_.Close(view.split_display);
  view.split_display = -1;
  view.split_frame.reset();
  view.split_has_frame = false;
  view.window->set_split_display(-1);
  view.window->set_split_has_frame(false);
  view.window->set_split_frame(slint::Image());
  view.presenter.Invalidate();
  SyncDisplayWindows(view);
}

void GuiApplication::SyncDisplayWindows(StreamView& view) {
  auto& session = *view.session;
  const bool available = session.display_windows_supported_ && !session.closing_ &&
      session.connection_status_ == MiniRtcConnectionConnected;
  if (session.display_subscription_reset_.exchange(false)) {
    view.subscribed_displays.clear();
    if (view.split_display < 0) session.display_windows_.Reset();
  }
  if (view.split_display < 0 && view.subscribed_displays.empty()) return;
  const auto now = std::chrono::steady_clock::now();
  std::vector<int> requested;
  const int slot = view.split_display;
  if (slot >= 0 && (!available || size_t(slot) >= view.display_model->row_count() ||
                    view.display_model->row_count() < 2)) {
    view.split_display = -1;
    view.split_frame.reset();
    view.split_has_frame = false;
    view.window->set_split_display(-1);
    view.window->set_split_has_frame(false);
    view.window->set_split_frame(slint::Image());
    session.display_windows_.Close(slot);
  } else if (slot >= 0 && view.split_frame) {
    auto& frame = *view.split_frame;
    const bool visible = view.Visible();
    frame.visible.store(visible, std::memory_order_relaxed);
    if (visible) {
      // Decode-side downscale to the pane's physical size (keeps aspect).
      const float scale = view.window->window().scale_factor();
      const float pane_width = view.window->get_video_area_right_inset();
      const float pane_height = view.window->get_video_area_height();
      const bool laid_out = pane_width >= 16 && pane_height >= 16;
      frame.target_width.store(laid_out ? int(std::lround(pane_width * scale)) : 0,
                               std::memory_order_relaxed);
      frame.target_height.store(laid_out ? int(std::lround(pane_height * scale)) : 0,
                                std::memory_order_relaxed);
      requested.push_back(slot);
      std::unique_lock lock(frame.mutex, std::try_to_lock);
      if (lock && frame.dirty) {
        slint::SharedPixelBuffer<slint::Rgba8Pixel> pixels(frame.width, frame.height);
        std::memcpy(pixels.begin(), frame.rgba.data(), frame.rgba.size());
        frame.dirty = false;
        lock.unlock();
        view.window->set_split_frame(slint::Image(std::move(pixels)));
        if (!view.split_has_frame) {
          view.split_has_frame = true;
          view.window->set_split_has_frame(true);
          view.window->set_split_status("");
        }
      } else if (lock && view.split_has_frame && now - frame.updated > std::chrono::seconds(4)) {
        view.split_has_frame = false;
        view.window->set_split_has_frame(false);
        view.window->set_split_status(UiText(localization::receiving_screen[localization_language_index_]));
      }
    }
  }
  if (!available) {
    view.subscribed_displays.clear();
    session.display_windows_.Reset();
  } else if (requested != view.subscribed_displays && session.peer_ &&
             now >= view.retry_display_subscription) {
    RemoteAction action{};
    action.type = ControlType::display_windows;
    action.window_displays = requested;
    const auto message = action.to_json();
    if (MiniRtcSendReliableDataFrame(session.peer_, message.data(), message.size(),
                                     session.control_data_label_.c_str()) == 0)
      view.subscribed_displays = std::move(requested);
    else
      view.retry_display_subscription = now + std::chrono::milliseconds(250);
  }
}

void GuiApplication::SyncStreamDisplayTabs(StreamView& view, bool connected) {
  auto& stream = view.window;
  const auto& props = view.session;
  std::vector<slint::SharedString> displays;
  std::vector<slint::SharedString> tab_labels;
  {
    std::lock_guard lock(props->remote_version_mutex_);
    const char* reason = props->display_windows_reported_ ? "设备不支持" : "被控端版本过低，请升级到最新版本。";
    if (!connected || props->closing_) reason = "未连接";
    stream->set_display_window_disabled_hint(UiText(localization::Literal(reason, localization_language_index_)));
    displays.reserve(props->display_info_list_.size());
    tab_labels.reserve(props->display_info_list_.size());
    for (size_t index = 0; index < props->display_info_list_.size(); ++index) {
      const auto& name = props->display_info_list_[index].name;
      const auto& type = name == kCrossDeskVirtualDisplayName
          ? localization::Literal("虚拟屏", localization_language_index_)
          : localization::display_screen[localization_language_index_];
      tab_labels.emplace_back(UiText(type + " " + std::to_string(index + 1)));
      displays.emplace_back(UiText(localization::FormatDisplayLabel(
          index, name, localization_language_index_)));
    }
    if (props->selected_display_ >= int(displays.size())) props->selected_display_ = 0;
  }
  const bool can_open = connected && !props->closing_ && props->display_windows_supported_;
  const int selected = props->selected_display_.load();
  stream->set_display_windows_supported(can_open);
  stream->set_display_merge_supported(connected && !props->closing_ && !props->view_only_ &&
                                      props->display_merge_supported_);
  stream->set_displays_merged(props->displays_merged_);
  {
    std::vector<ui::QuickSwitchDevice> quick_items;
    quick_items.reserve(6);
    std::set<std::string> seen_ids;
    const std::string local_id = CompactPeerId(client_id_);
    std::string cur_host;
    int cur_port = 0;
    if (config_center_) {
      const auto [is_sh, sh, sp] = GetSignalServerSettings(*config_center_);
      (void)is_sh;
      cur_host = sh;
      cur_port = (sp > 0 && sp <= 65535)
                     ? sp
                     : (cur_host == kOfficialPublicSignalHost ? 443 : 9099);
    }
    struct CloudOnlineState {
      bool online = false;
      std::string signal_host;
      int signal_port = 0;
      std::string device_name;
    };
    std::unordered_map<std::string, CloudOnlineState> cloud_map;
    std::vector<PublicAccountClient::CloudDevice> cloud_devices;
    if (public_account_ && public_account_->IsSignedIn()) {
      cloud_devices = public_account_->CloudDevices();
      for (const auto& d : cloud_devices) {
        if (!d.can_host || d.peer_id.empty()) continue;
        if (!local_id.empty() && d.peer_id == local_id) continue;
        cloud_map[d.peer_id] = CloudOnlineState{
            d.online, d.signal_host, d.signal_port, d.device_name};
      }
    }
    const auto is_session_live = [&](const std::string& id) -> bool {
      if (id.empty()) return false;
      if (id == props->remote_id_) return connected && !props->closing_;
      const auto target = FindRemoteSession(id);
      return target && !target->closing_ &&
             target->connection_status_.load() ==
                 MiniRtcConnectionStatus::MiniRtcConnectionConnected;
    };
    const auto is_peer_online = [&](const std::string& id,
                                    const std::string& rec_host,
                                    bool is_lan) -> bool {
      if (is_session_live(id)) return true;
      if (is_lan) return false;
      const bool same_or_unknown_server =
          rec_host.empty() || (!cur_host.empty() && rec_host == cur_host);
      if (same_or_unknown_server) {
        if (const auto live = device_presence_cache_.GetOnline(id);
            live.has_value()) {
          return *live;
        }
        if (const auto it = cloud_map.find(id); it != cloud_map.end()) {
          if (it->second.signal_host.empty() ||
              it->second.signal_host == cur_host || !rec_host.empty()) {
            return it->second.online;
          }
        }
        return false;
      }
      if (const auto it = cloud_map.find(id); it != cloud_map.end()) {
        return it->second.online;
      }
      return false;
    };

    if (!props->remote_id_.empty()) {
      std::string active_label = SessionDisplayName(props->remote_id_);
      if (active_label.empty()) {
        active_label =
            view.endpoint.empty() ? props->remote_id_ : view.endpoint;
      }
      seen_ids.insert(props->remote_id_);
      quick_items.push_back(ui::QuickSwitchDevice{
          UiText(props->remote_id_),
          UiText(active_label),
          true,
          connected && !props->closing_,
      });
    }

    for (const auto& [_, recent] : recent_connections_) {
      if (!recent.controller_id.empty() || recent.remote_id.empty()) continue;
      if (!local_id.empty() && recent.remote_id == local_id) continue;
      if (seen_ids.count(recent.remote_id)) continue;
      if (quick_items.size() >= 6) break;
      const bool is_lan = recent.incoming_lan || !recent.lan.address.empty();
      const bool live_conn = is_session_live(recent.remote_id);
      const bool online =
          is_peer_online(recent.remote_id, recent.signal_host, is_lan);
      if (!live_conn && !online) continue;
      std::string label = settings_.RecentConnectionDisplayName(recent);
      if (label.empty()) {
        label = recent.remote_host_name.empty() ? recent.remote_id
                                                : recent.remote_host_name;
      }
      seen_ids.insert(recent.remote_id);
      quick_items.push_back(ui::QuickSwitchDevice{
          UiText(recent.remote_id),
          UiText(label),
          false,
          live_conn,
      });
    }

    for (const auto& d : cloud_devices) {
      if (quick_items.size() >= 6) break;
      if (!d.can_host || d.peer_id.empty()) continue;
      if (!local_id.empty() && d.peer_id == local_id) continue;
      if (seen_ids.count(d.peer_id)) continue;
      const bool live_conn = is_session_live(d.peer_id);
      bool eff_online = d.online;
      if (!cur_host.empty() && d.signal_host == cur_host &&
          (d.signal_port <= 0 || d.signal_port == cur_port)) {
        if (const auto live = device_presence_cache_.GetOnline(d.peer_id);
            live.has_value()) {
          eff_online = *live;
        }
      }
      if (!live_conn && !eff_online) continue;
      const std::string label =
          d.device_name.empty() ? d.peer_id : d.device_name;
      seen_ids.insert(d.peer_id);
      quick_items.push_back(ui::QuickSwitchDevice{
          UiText(d.peer_id),
          UiText(label),
          false,
          live_conn,
      });
    }
    ui::UpdateModelRows(*view.quick_switch_model, std::move(quick_items));
  }
#if defined(__APPLE__)
  auto* metal = dynamic_cast<MacMetalVideoRenderer*>(view.renderer.get());
  const bool native_tabs = metal && metal->IsAttached();
  const auto& strings = stream->global<ui::StreamStrings>();
  const auto open_label = strings.get_open_display_window();
  const auto open_help = can_open ? strings.get_display_window_quality_hint() : stream->get_display_window_tooltip();
  if (native_tabs &&
      (stream->get_native_display_tabs() != native_tabs || view.titlebar_labels != tab_labels ||
       view.titlebar_full_names != displays ||
       view.titlebar_open_label != open_label ||
       view.titlebar_open_help != open_help || view.titlebar_can_open != can_open)) {
    view.titlebar_labels = tab_labels;
    view.titlebar_full_names = displays;
    view.titlebar_selection = selected;
    view.titlebar_open_label = open_label;
    view.titlebar_open_help = open_help;
    view.titlebar_can_open = can_open;
    metal->SetDisplayTabs(std::vector<std::string>(tab_labels.begin(), tab_labels.end()),
        std::vector<std::string>(displays.begin(), displays.end()),
        selected, can_open, std::string(open_label), std::string(open_help),
        [weak = slint::ComponentWeakHandle(stream)](int index, bool open) {
          if (auto window = weak.lock()) (*window)->invoke_activate_display_tab(index, open);
        });
  } else if (native_tabs && view.titlebar_selection != selected) {
    view.titlebar_selection = selected;
    metal->SetSelectedDisplayTab(selected);
  }
  const auto hover = native_tabs && view.Visible() && !stream->get_fullscreen_transitioning()
      ? metal->HoveredDisplayTab() : MacMetalVideoRenderer::DisplayTabHover{};
  stream->set_native_display_hint_x(hover.x);
  stream->set_native_display_hint_y(hover.y);
  stream->set_native_display_hint_label(hover.label_index);
  stream->set_native_display_tabs(native_tabs);
#endif
  ui::UpdateModelRows(*view.display_model, std::move(displays));
  ui::UpdateModelRows(*view.display_tab_model, std::move(tab_labels));
  stream->set_selected_display(selected);
}

void GuiApplication::SyncStreamWindow(StreamView& view) {
  SyncSessionUnlock(view);
  auto& stream = view.window;
  const auto& props = view.session;
  const auto name = SessionDisplayName(props->remote_id_);
  auto title = "YunDesk — " + (name.empty() ? view.endpoint : name + " (" + view.endpoint + ")");
  if (view.endpoint_window_number > 1) title += " #" + std::to_string(view.endpoint_window_number);
  stream->set_session_title(UiText(title));
#if _WIN32
  ConfigureWindowsStreamTaskbar(stream->window().win32_hwnd());
  ConfigureWindowsWindowIcons(stream->window().win32_hwnd());
#elif defined(__APPLE__)
  if (view.chrome_attempts > 0) {
    if (ConfigureStreamWindowLiveResize(stream->window().appkit_view(),
            [weak = slint::ComponentWeakHandle(stream), session = std::weak_ptr(props)](bool active) {
              if (auto handle = weak.lock()) {
                (*handle)->set_fullscreen_transitioning(active);
                if (!active) {
                  StreamView::ApplyMacWindowState(**handle);
                  if (auto props = session.lock()) props->frame_dirty_.store(true);
                }
                return (*handle)->get_native_video_enabled();
              }
              return false;
            }, [this, id = props->remote_id_] {
              auto* view = FindStreamView(id);
              return view && RequestWindowFullscreen(*view);
            })) {
      view.chrome_attempts = 0;
    } else {
      --view.chrome_attempts;
    }
  }
#endif
  const bool attached_now = view.presenter.EnsureAttached();
#if defined(__APPLE__)
  if (attached_now) stream->set_native_display_tabs(false);
#endif
  const MiniRtcConnectionStatus status = props->connection_status_.load();
  SyncStreamDisplayTabs(view, status == MiniRtcConnectionConnected);
  if (view.position_attempts > 0 && NativeWindowReady(stream->window())) {
    if (PositionWindowAtCenter(stream->window(), ui_->main->window(),
            view.normal_size.width, view.normal_size.height))
      --view.position_attempts;
    else
      view.position_attempts = 0;
    if (view.position_attempts == 0) {
      stream->show();
#if defined(__APPLE__)
      // Cancel any pending MainWindow activation retries and bring the newly
      // opened control window to the foreground so macOS never jumps back.
      ui_->mac_main_activation_attempts = 0;
      view.mac_activation_attempts =
          MacActivateWindow(stream->window().appkit_view()) ? 0 : 15;
#endif
    }
  }
#if defined(__APPLE__)
  if (view.mac_activation_attempts > 0) {
    --view.mac_activation_attempts;
    ui_->mac_main_activation_attempts = 0;
    if (MacActivateWindow(stream->window().appkit_view()))
      view.mac_activation_attempts = 0;
  }
#endif
  const bool visible = view.Visible();
  const bool became_visible = visible && !view.was_visible;
  if (became_visible) view.presenter.Invalidate();
  if (attached_now || became_visible) {
    NotifyVideoFrameReady(*props);
  }
  view.was_visible = visible;
  bool remote_update_available = false;
  bool wayland_share_ended = false;
  HostPlatform remote_platform = HostPlatform::Unknown;
  if (status == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
    std::lock_guard lock(props->remote_version_mutex_);
    remote_platform = props->remote_platform_;
    wayland_share_ended = props->wayland_share_ended_;
    // Wait for host_info: a version still in transit is not a legacy peer.
    if (props->remote_host_info_received_ && !props->remote_update_dismissed_) {
      const auto& latest = update_checker_->latest();
      std::string target_ver;
      if (latest) {
        if (remote_platform == HostPlatform::Windows && !latest->windows_version.empty())
          target_ver = latest->windows_version;
        else if (remote_platform == HostPlatform::MacOS && !latest->macos_version.empty())
          target_ver = latest->macos_version;
        else if (remote_platform == HostPlatform::Linux && !latest->linux_version.empty())
          target_ver = latest->linux_version;
        else
          target_ver = latest->version;
      }
      remote_update_available = props->remote_app_version_.empty() ||
          (!target_ver.empty() && IsNewerVersion(props->remote_app_version_, target_ver));
    }
  }
  stream->set_remote_update_visible(remote_update_available);
#ifndef __OHOS__
  const bool game_mouse_available = visible && props->relative_mouse_supported_ &&
      props->control_mouse_ && !props->view_only_ &&
      status == MiniRtcConnectionStatus::MiniRtcConnectionConnected;
  stream->set_game_mouse_available(game_mouse_available);
  if (stream->get_game_mode_enabled()) {
    if (game_mouse_available && focus_on_stream_window_ &&
        controlled_remote_id_ == props->remote_id_ && !stream->get_local_input_active())
      FlushGameMouseMotion(view);
    else
      EndGameMouse(view);
  }
  if (view.sensitivity_capture == StreamView::SensitivityCapture::Active) {
    if (visible && focus_on_stream_window_ && controlled_remote_id_ == props->remote_id_ &&
        ui_->gallery_control_id.empty() && props->control_mouse_ && !props->view_only_ &&
        status == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
        !stream->get_local_input_active() && !stream->get_fullscreen_transitioning()) {
      FlushSensitivityCapture(view);
    } else {
      EndSensitivityCapture(view);
    }
  }
#endif
  stream->set_swap_macos_ctrl_cmd_visible(
      MacosModifierSwap::AppliesTo(remote_platform));
  stream->set_remote_is_android(remote_platform == HostPlatform::Android);
  {
    std::string ime_toast, notice;
    {
      std::lock_guard lock(props->ime_toast_mutex_);
      ime_toast.swap(props->pending_ime_toast_);
      notice.swap(props->pending_host_notice_);
    }
    if (!notice.empty()) stream->invoke_show_ime_toast(Localized(notice));
    if (!ime_toast.empty()) {
      stream->invoke_show_ime_toast(UiText(localization::Format(
          "远端输入法：{0}", localization_language_index_,
          {localization::Translate(ime_toast, localization_language_index_)})));
    }
  }
  stream->set_service_warning(UiText(
      status == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
              remote_platform == HostPlatform::Windows &&
              GetRemoteUnlockState(*props) == RemoteUnlockState::service_unavailable
          ? localization::remote_service_unavailable_message[localization_language_index_]
          : std::string{}));
  const auto codecs = props->net_traffic_stats_.LoadVideoCodecs();
  const bool hevc_timeout = status == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
      !codecs.hevc_timeout_stream.empty() &&
      codecs.hevc_timeout_stream == MakeDisplayStreamId(props->selected_display_);
  stream->set_video_warning(UiText(wayland_share_ended
      ? localization::wayland_share_ended[localization_language_index_]
      : hevc_timeout ? localization::remote_hevc_timeout[localization_language_index_]
                     : std::string{}));
  const bool waiting_for_frame =
      status == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
      !hevc_timeout && !wayland_share_ended && !stream->get_has_frame();
  // Once the peer is connected, the frame-waiting hint replaces the
  // connection status. Keeping these states mutually exclusive also avoids a
  // transient overlap when both properties are synchronized in one tick.
  stream->set_status_text(UiText(
          status == MiniRtcConnectionStatus::MiniRtcConnectionConnected
              ? std::string{}
              : ConnectionStatusText(status, localization_language_index_)));
  stream->set_receiving_text(UiText(
          waiting_for_frame
              ? localization::receiving_screen[localization_language_index_]
              : std::string{}));
  stream->set_mouse_control_enabled(props->control_mouse_);
  stream->set_view_only(props->view_only_);
  {
    std::lock_guard lock(props->privacy_status_mutex_);
    const auto& status = props->privacy_status_;
    const uint64_t now = SDL_GetTicks();
    const auto controls = GetPrivacyControlState(
        status, props->privacy_status_received_, props->privacy_command_pending_,
        now - props->privacy_status_tick_, now - props->privacy_command_tick_);
    const bool connected =
        props->connection_status_.load() == MiniRtcConnectionStatus::MiniRtcConnectionConnected;
    stream->set_privacy_unlock_visible(connected && props->privacy_unlock_notice_);
    stream->set_privacy_can_lock(connected && !props->view_only_ && props->privacy_desktop_available_ &&
        props->privacy_status_received_ && status.supported &&
        now - props->privacy_status_tick_ <= 5000 &&
        (!props->privacy_command_pending_ || now - props->privacy_command_tick_ >= 15000));
    stream->set_privacy_active(controls.active);
    stream->set_privacy_off(connected && controls.off);
    stream->set_privacy_unsupported(controls.unsupported);
    stream->set_privacy_visible(props->privacy_desktop_available_);
    stream->set_privacy_can_toggle(
        props->privacy_desktop_available_ && props->control_mouse_ &&
        connected && controls.can_toggle);
    const int language = localization_language_index_;
    std::string text = !connected || !props->privacy_status_received_
        ? localization::privacy_screen[language]
        : controls.unsupported ? localization::privacy_unsupported[language]
        : controls.enabled ? localization::privacy_on[language]
        : controls.off ? localization::privacy_off[language]
        : localization::privacy_screen[language];
    stream->set_privacy_status_text(UiText(text));
  }
  std::optional<VideoPoint> game_cursor;
  if (stream->get_game_mouse_active()) {
    std::lock_guard lock(props->remote_cursor_state_mutex_);
    const bool remote_cursor_active =
        status == MiniRtcConnectionStatus::MiniRtcConnectionConnected && props->control_mouse_ &&
        props->remote_cursor_state_received_;
    if (remote_cursor_active) {
      const auto& cursor = props->remote_cursor_state_;
      if (cursor.position_valid &&
          cursor.display_id == props->selected_display_ && cursor.visible &&
          (cursor.render_mode == CursorRenderMode::separate ||
           cursor.render_mode == CursorRenderMode::legacy) &&
          cursor.shape != RemoteCursorShape::none) {
        game_cursor = VideoPoint{cursor.x + cursor.visual_offset_x, cursor.y + cursor.visual_offset_y};
      }
    }
  }
  float game_cursor_x = -1;
  if (game_cursor) {
    std::lock_guard lock(props->video_frame_mutex_);
    if (props->video_width_ > 0 && props->video_height_ > 0) {
      const float width = stream->get_video_area_width(), height = stream->get_video_area_height();
      const float scale = std::min(width / props->video_width_, height / props->video_height_);
      game_cursor_x = width * 0.5f + (game_cursor->x - 0.5f) * props->video_width_ * scale;
      stream->set_game_cursor_y(height * 0.5f + (game_cursor->y - 0.5f) * props->video_height_ * scale);
    }
  }
  stream->set_game_cursor_x(game_cursor_x);
  stream->set_audio_enabled(props->audio_capture_button_pressed_);
  using MicUi = RemoteSession::MicrophoneUi;
  const auto mic = props->microphone_ui_;
#ifndef __OHOS__
  stream->set_microphone_visible(status == MiniRtcConnectionConnected && props->microphone_supported_);
#endif
  stream->set_microphone_active(mic == MicUi::sending);
  stream->set_microphone_pending(mic == MicUi::waiting);
  stream->set_microphone_error(mic == MicUi::busy || mic == MicUi::remote_error ||
                               mic == MicUi::local_error || mic == MicUi::connection_error);
  const int mic_language = localization_language_index_;
  const bool windows_host = remote_platform == HostPlatform::Windows;
  const auto mic_tooltip = [&] {
    switch (mic) {
      case MicUi::sending: return localization::microphone_disable[mic_language];
      case MicUi::waiting: return localization::microphone_pending[mic_language];
      case MicUi::busy: return localization::microphone_busy[mic_language];
      case MicUi::remote_error:
        if (windows_host) return localization::microphone_windows_remote_error[mic_language];
        return remote_platform == HostPlatform::MacOS
            ? localization::microphone_mac_remote_error[mic_language]
            : localization::microphone_remote_error[mic_language];
      case MicUi::local_error: return localization::microphone_local_error[mic_language];
      case MicUi::connection_error: return localization::microphone_connection_error[mic_language];
      default: return windows_host ? localization::microphone_windows_enable[mic_language]
                                   : localization::microphone_enable[mic_language];
    }
  };
  stream->set_microphone_tooltip(UiText(mic_tooltip()));
  stream->set_microphone_setup_needed(windows_host && mic == MicUi::remote_error &&
                                     stream->get_microphone_visible() && !props->view_only_);
  {
    std::lock_guard lock(props->video_settings_mutex_);
    // Preview subscriptions share the requested settings. Reverting on a
    // delayed reply would send the previous frame rate back to the host.
    const bool waiting_for_reply = props->video_settings_pending_ &&
        SDL_GetTicks() - props->video_settings_request_tick_ > 5000;
    stream->set_video_settings_enabled(status == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
                                     props->video_settings_supported_);
    stream->set_video_settings_feedback(UiText(
        props->video_settings_failed_
            ? localization::video_settings_failed[localization_language_index_]
            : waiting_for_reply
                ? localization::video_settings_pending[localization_language_index_]
                : ""));
    view.confirmed_frame_rate = props->confirmed_frame_rate_.Get();
    stream->set_video_quality_index(props->video_settings_.quality);
    stream->set_high_frame_rate_supported(props->high_frame_rate_supported_);
    stream->set_frame_rate_index(int(std::find(kVideoFrameRates.begin(), kVideoFrameRates.end(),
        props->video_settings_.frame_rate) - kVideoFrameRates.begin()));
    stream->set_adaptation_policy_index(props->video_settings_.preference);
  }
  view.ObserveWindowState();
  stream->set_stats_visible(props->net_traffic_stats_button_pressed_);

  SyncDisplayWindows(view);
  {
    std::lock_guard lock(props->display_resolution_mutex_);
    auto& state = props->display_resolution_;
    state.Expire(SDL_GetTicks());
    view.resolution_choices = {};
    int selected = -1;
    std::vector<slint::SharedString> resolutions;
    for (const auto& display : state.displays) {
      if (display.display_id != props->selected_display_) continue;
      view.resolution_choices = display;
      for (const auto& mode : display.modes) {
        if (mode == display.current) selected = int(resolutions.size());
        resolutions.emplace_back(UiText(FormatResolution(mode.width, mode.height)));
      }
      break;
    }
    const bool visible = status == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
                         !resolutions.empty();
    ui::UpdateModelRows(*view.resolution_model, std::move(resolutions));
    stream->set_remote_resolution_visible(visible);
    stream->set_remote_resolution_enabled(visible && !props->view_only_ && !state.pending);
    stream->set_remote_resolution_index(selected);
    stream->set_remote_resolution_feedback(UiText(
        state.failed ? localization::video_settings_failed[localization_language_index_] : ""));
  }

  SyncStreamCursor(view);

  const auto net = props->net_traffic_stats_.Load();
  stream->set_stats_encoder(UiText(
      status == MiniRtcConnectionStatus::MiniRtcConnectionConnected && !codecs.remote_encoder.empty()
          ? codecs.remote_encoder : "—"));
  stream->set_stats_decoder(UiText(
      status == MiniRtcConnectionStatus::MiniRtcConnectionConnected && !codecs.local_decoder.empty()
          ? codecs.local_decoder : "—"));
  stream->set_stats_encryption_enabled(
      status == MiniRtcConnectionStatus::MiniRtcConnectionConnected && net.srtp_active);
  std::vector<ui::NetworkStatsRow> stats_rows;
  stats_rows.reserve(4);
  const auto append_stats_row = [&](const std::string& label,
                                    const auto& inbound, const auto& outbound) {
    ui::NetworkStatsRow row;
    row.label = UiText(label);
    row.inbound = UiText(FormatBitrate(inbound.bitrate));
    row.outbound = UiText(FormatBitrate(outbound.bitrate));
    row.loss_rate = UiText(FormatLossRate(inbound.loss_rate));
    stats_rows.push_back(std::move(row));
  };
  append_stats_row(localization::video[localization_language_index_],
                   net.video_inbound_stats, net.video_outbound_stats);
  append_stats_row(localization::audio[localization_language_index_],
                   net.audio_inbound_stats, net.audio_outbound_stats);
  append_stats_row(localization::data[localization_language_index_],
                   net.data_inbound_stats, net.data_outbound_stats);
  append_stats_row(localization::total[localization_language_index_],
                   net.total_inbound_stats, net.total_outbound_stats);
  ui::UpdateModelRows(*view.stats_model, std::move(stats_rows));
  {
    std::lock_guard lock(props->video_frame_mutex_);
    stream->set_stats_resolution(UiText(FormatResolution(props->video_width_, props->video_height_)));
    if (props->video_width_ > 0 && props->video_height_ > 0) {
      stream->set_remote_is_portrait(props->video_height_ > props->video_width_);
    }
  }
  const bool connected = status == MiniRtcConnectionConnected;
  const auto mode = props->lan_session_ ? MiniRtcTraversalP2P : props->traversal_mode_.load();
  const bool direct = connected && mode == MiniRtcTraversalP2P;
  const bool relay = connected && mode == MiniRtcTraversalRelay;
  const auto is_lan_endpoint_pair = [](std::string_view local_ep, std::string_view remote_ep) {
    auto is_private_ip = [](std::string_view ep) {
      if (ep.empty()) return false;
      std::string_view host = ep;
      if (host.front() == '[') {
        const auto close = host.find(']');
        if (close == std::string_view::npos) return false;
        host = host.substr(1, close - 1);
      } else {
        const auto colon = host.rfind(':');
        if (colon != std::string_view::npos && host.find(':') == colon)
          host = host.substr(0, colon);
      }
      if (host.rfind("192.168.", 0) == 0 || host.rfind("10.", 0) == 0 ||
          host.rfind("169.254.", 0) == 0 || host.rfind("fe80:", 0) == 0 ||
          host.rfind("FE80:", 0) == 0 || host.rfind("fc", 0) == 0 ||
          host.rfind("fd", 0) == 0 || host.rfind("FC", 0) == 0 ||
          host.rfind("FD", 0) == 0)
        return true;
      if (host.rfind("172.", 0) == 0) {
        const auto dot = host.find('.', 4);
        if (dot != std::string_view::npos && dot > 4 && dot <= 7) {
          int second = 0;
          for (size_t i = 4; i < dot; ++i) {
            if (host[i] < '0' || host[i] > '9') return false;
            second = second * 10 + (host[i] - '0');
          }
          return second >= 16 && second <= 31;
        }
      }
      return false;
    };
    return is_private_ip(local_ep) && is_private_ip(remote_ep);
  };
  const bool lan_direct = props->lan_session_ ||
      (direct && is_lan_endpoint_pair(net.local_endpoint, net.remote_endpoint));
  stream->set_stats_connection_mode(UiText(direct
      ? (lan_direct
          ? localization::Literal("局域网连接", localization_language_index_)
          : localization::connection_mode_direct[localization_language_index_])
      : relay ? localization::connection_mode_relay[localization_language_index_] : "—"));
  stream->set_can_retry_direct(relay && !config_center_->IsForceRelay());
  stream->set_stats_local_endpoint(UiText(direct ? net.local_endpoint : ""));
  std::string remote_endpoint = direct ? net.remote_endpoint : "";
  const auto& session = props->lan_session_;
  if (!remote_endpoint.empty() && session &&
      lan::IsDnsName(session->target.address))
    remote_endpoint =
        lan::FormatEndpoint(session->target.address, session->target.port) +
        " → " + remote_endpoint;
  stream->set_stats_remote_endpoint(UiText(remote_endpoint));

  stream->set_stats_fps(UiText(std::to_string(props->fps_)));
  if (props->net_traffic_stats_button_pressed_) {
    const auto decoded = props->received_video_stats_.Get();
    stream->set_stats_decode_fps(UiText(decoded.fps ? std::to_string(*decoded.fps) : "—"));
    stream->set_stats_target_fps(UiText(view.confirmed_frame_rate ? std::to_string(*view.confirmed_frame_rate) : "—"));
  }
  const auto now = std::chrono::steady_clock::now();
  if (relay && !config_center_->IsForceRelay() && !props->lan_session_) {
    if (view.relay_since == std::chrono::steady_clock::time_point{}) {
      view.relay_since = now;
      view.next_lan_probe_at = now + std::chrono::seconds(5);
    }
    const bool idle_2s = ui_->last_stream_input_at == std::chrono::steady_clock::time_point{} ||
                         (now - ui_->last_stream_input_at) >= std::chrono::seconds(2);
    const bool idle_3s = ui_->last_stream_input_at == std::chrono::steady_clock::time_point{} ||
                         (now - ui_->last_stream_input_at) >= std::chrono::seconds(3);
    if (LanAvailable() && thumbnail_) {
      if (view.lan_probe_future.valid() &&
          view.lan_probe_future.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const bool reachable = view.lan_probe_future.get();
        if (reachable) {
          if (idle_2s && !lan_connecting_) {
            const auto password = thumbnail_->LoadConnectionPassword(
                view.lan_probe_record_id, Thumbnail::ConnectionOrigin::Foreground,
                view.lan_probe_fingerprint);
            if (!password.empty()) {
              const auto address = view.lan_probe_address;
              const auto port = view.lan_probe_port;
              const auto fingerprint = view.lan_probe_fingerprint;
              const auto old_id = props->remote_id_;
              view.next_lan_probe_at = now + std::chrono::minutes(5);
              LOG_INFO("LAN endpoint {}:{} reachable while on relay; switching session {} to LAN",
                       address, port, old_id);
              try {
                lan_expected_key_ = fingerprint;
                DisconnectSession(old_id);
                ConnectLan(address, port, password, true, false);
                return;
              } catch (const std::exception& error) {
                LOG_WARN("Auto-switch from relay to LAN failed: {}", error.what());
              }
            }
          } else {
            view.next_lan_probe_at = now + std::chrono::seconds(5);
          }
        }
      } else if (!view.lan_probe_future.valid() && now >= view.next_lan_probe_at) {
        view.next_lan_probe_at = now + std::chrono::seconds(30);
        const std::string host_name = props->remote_host_name_;
        if (!host_name.empty()) {
          for (const auto& [_, recent] : recent_connections_) {
            if (!recent.lan.address.empty() && recent.lan.port > 0 &&
                recent.remember_password && recent.remote_host_name == host_name) {
              view.lan_probe_address = recent.lan.address;
              view.lan_probe_port = recent.lan.port;
              view.lan_probe_fingerprint = recent.lan.fingerprint;
              view.lan_probe_record_id = recent.remote_id;
              const std::string addr = recent.lan.address;
              const unsigned port = recent.lan.port;
              view.lan_probe_future = std::async(std::launch::async, [addr, port] {
                return lan::ProbeLanEndpoint(addr, port, 300);
              });
              break;
            }
          }
        }
      }
    }
    // Stay on the active relay session instead of blindly tearing it down and
    // popping up a reconnect dialog that would only land back on relay.
    // Direct upgrades happen silently via MiniRTC's in-session ICE relay-upgrade
    // / UDP Punch, or via the background LAN probe above once direct reachability
    // is verified. Users can still trigger a manual retry from the stats panel.
  } else {
    view.relay_since = {};
    view.next_lan_probe_at = {};
    if (direct) ui_->relay_direct_retries.erase(props->remote_id_);
  }
  const bool show_latency = props->net_traffic_stats_button_pressed_ &&
                            status == MiniRtcConnectionConnected;
  const bool refresh_latency = show_latency &&
      (props->last_latency_refresh_ == std::chrono::steady_clock::time_point{} ||
       now - props->last_latency_refresh_ >= 1s);
  if (!show_latency) {
    props->last_latency_refresh_ = {};
    props->video_latency_snapshot_.reset();
  } else if (refresh_latency) {
    props->last_latency_refresh_ = now;
    props->video_latency_snapshot_ = props->video_latency_->Get(now);
  }
  const auto& latency = props->video_latency_snapshot_;
  stream->set_stats_video_latency(UiText(
          latency ? std::to_string(
                        static_cast<int>(std::lround(latency->average_ms))) +
                        " ms"
                  : "—"));
  const auto display_rtt = props->net_traffic_stats_.SmoothedRttMs(now);
  std::string connection_latency = "—";
  if (show_latency && display_rtt) {
    connection_latency =
        *display_rtt < 1
            ? "<1 ms"
            : std::to_string(static_cast<int>(std::lround(*display_rtt))) + " ms";
  }
  stream->set_stats_connection_latency(UiText(connection_latency));
  if (refresh_latency) {
    LOG_DEBUG("Latency stats: remote={} video_ms={} video_samples={} video_endpoint={} "
              "rtt_raw_ms={} rtt_display_ms={}",
              props->remote_id_, latency ? latency->average_ms : -1,
              latency ? latency->samples : 0,
              !latency ? "unavailable" : latency->estimated ? "estimated" : "presented",
              net.rtt_ms,
              display_rtt.value_or(-1));
  }
}

void GuiApplication::SyncSessionVideoStats() {
  const auto now = VideoLatencyFrame::Clock::now();
  const bool log = last_video_frame_gap_log_time_ ==
                       VideoLatencyFrame::Clock::time_point{} ||
      now - last_video_frame_gap_log_time_ >= std::chrono::seconds(5);
  if (log) last_video_frame_gap_log_time_ = now;
  std::shared_lock lock(remote_sessions_mutex_);
  for (const auto& [id, props] : remote_sessions_) {
    if (!props) continue;
    const bool connected = props->connection_status_ == MiniRtcConnectionConnected;
    props->UpdatePresentationFps(connected, now);
    const bool paused = props->preview_subscription_supported_ &&
                        props->preview_requested_.fps == 0;
    const auto* view = FindStreamView(id);
    const bool active = connected && view && view->Visible() && !props->closing_ && !paused;
    LogVideoFrameDiagnostics(id,
        props->video_latency_->SetFrameGapTrackingEnabled(
            active, props->selected_display_, now));
    if (active && log) {
      LogVideoFrameDiagnostics(id, props->video_latency_->TakeDiagnostics(now));
    }
  }
}

void GuiApplication::SyncStreamVideoFrame(
    StreamView& view, std::optional<double> timer_lateness_ms) {
  const auto& props = view.session;
  props->video_latency_->RecordRenderTick(timer_lateness_ms);

  SlintVideoPresenter::Frame frame;
  {
    std::lock_guard lock(props->video_frame_mutex_);
    frame.nv12 = props->front_frame_;
    frame.width = props->video_width_;
    frame.height = props->video_height_;
    frame.sequence = props->video_frame_sequence_;
    frame.timing = props->video_frame_timing_;
  }

  const auto result = view.presenter.Present(frame);
  if (result.width > 0 && result.height > 0) {
    view.window
        ->set_stats_resolution(UiText(FormatResolution(result.width, result.height)));
    view.window->set_remote_is_portrait(result.height > result.width);
  }
  props->frame_count_ += result.new_frames;
}

void GuiApplication::PresentPendingVideoFrame(std::optional<double> timer_lateness_ms) {
  for (auto& [_, view] : ui_->streams) {
    if (view.Visible() && (view.session->frame_dirty_.exchange(false) || view.presenter.NeedsRedraw()))
      SyncStreamVideoFrame(view, timer_lateness_ms);
  }
}

void GuiApplication::RequestVideoPresent() {
  if (!video_present_enabled_.load(std::memory_order_relaxed)) return;
  // A decoder thread can produce frames faster than the UI drains wakeups, and
  // the post itself allocates on the event queue. Coalesce to one in-flight
  // task; the newest frame is picked up when it runs because presentation reads
  // the session's latest frame, not a queued copy.
  if (video_present_queued_.exchange(true, std::memory_order_acq_rel)) return;
  const auto queued_at = std::chrono::steady_clock::now();
  // Safe to capture this: the task only runs while the event loop is running,
  // and Cleanup() (which resets ui_) runs after run_event_loop() returns.
  slint::invoke_from_event_loop([this, queued_at] {
    video_present_queued_.store(false, std::memory_order_release);
    if (exit_ || !ui_) return;
    const double queued_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - queued_at).count();
    for (auto& [_, view] : ui_->streams) {
      if (view.Visible() && view.session->frame_dirty_)
        view.session->video_latency_->RecordFrameWake(queued_ms);
    }
    PresentPendingVideoFrame();
  });
}

void GuiApplication::UpdateVideoFrameScheduler() {
#if defined(__APPLE__)
  if (ui_->video_scheduler.IsRunning()) {
    bool visible = false, pending = false;
    for (auto& [_, view] : ui_->streams) {
      if (!view.Visible()) continue;
      visible = true;
      pending |= view.session->frame_dirty_ || view.presenter.NeedsRedraw();
    }
    ui_->video_scheduler.SetEnabled(visible);
    if (pending) ui_->video_scheduler.Request();
    return;
  }
#endif
  const bool visible = std::any_of(ui_->streams.begin(), ui_->streams.end(),
      [](const auto& entry) { return entry.second.Visible(); });
  video_present_enabled_.store(visible, std::memory_order_relaxed);
  if (!visible) {
    if (ui_->video_timer.running()) ui_->video_timer.stop();
    next_video_frame_time_ = {};
  } else if (!ui_->video_timer.running()) {
    ScheduleNextVideoFrame();
  }
}

void GuiApplication::ScheduleNextVideoFrame() {
  // Frame arrival can already wake the UI immediately. This timer picks up
  // pending work between wakeups and is shared by all visible stream windows.
  // Use the fastest confirmed target; legacy peers start at the previous 60 Hz.
  int refresh_rate = 0;
  for (const auto& [_, view] : ui_->streams) {
    if (view.Visible())
      refresh_rate = std::max(refresh_rate, view.confirmed_frame_rate.value_or(60));
  }
  if (refresh_rate == 0) refresh_rate = 60;  // All streams are paused or hidden.
  const auto frame_interval = std::chrono::nanoseconds(1'000'000'000 / refresh_rate);
  const auto now = std::chrono::steady_clock::now();
  if (next_video_frame_time_ == std::chrono::steady_clock::time_point{}) {
    next_video_frame_time_ = now;
  }

  if (now >= next_video_frame_time_) {
    const double lateness_ms = std::chrono::duration<double, std::milli>(
        now - next_video_frame_time_).count();
    for (auto& [_, view] : ui_->streams) {
      if (!view.Visible()) continue;
      view.session->video_latency_->RecordSchedulerTick(
          lateness_ms, (now - next_video_frame_time_) / frame_interval);
    }
    // Measure a long stall before resynchronizing, without replaying missed
    // frames. Otherwise the most important scheduler delays appear as zero.
    if (now - next_video_frame_time_ > 250ms) next_video_frame_time_ = now;
    PresentPendingVideoFrame(lateness_ms);
    do {
      next_video_frame_time_ += frame_interval;
    } while (next_video_frame_time_ <= now);
  }

  const auto after_render = std::chrono::steady_clock::now();
  const auto remaining = std::max(next_video_frame_time_ - after_render,
                                  std::chrono::steady_clock::duration::zero());
  const auto delay_ns =
      std::chrono::duration_cast<std::chrono::nanoseconds>(remaining).count();
  const auto delay_ms = std::max<int64_t>(1, (delay_ns + 999'999) / 1'000'000);
  ui_->video_timer.start(slint::TimerMode::SingleShot,
                         std::chrono::milliseconds(delay_ms),
                         [this] { ScheduleNextVideoFrame(); });
}

void GuiApplication::BindTrustedDeviceCallbacks(bool gallery_window) {
  const auto main = ui_->Window(gallery_window);
  main->on_trust_action([this, main](
      slint::SharedString action, slint::SharedString id, slint::SharedString key) {
    const auto message = [this](const char* text) {
      return UiText(localization::Literal(text, localization_language_index_));
    };
    const bool copying = action == "copy";
    const auto set_error = [&](const char* text) {
      if (copying) main->set_trust_copy_error(message(text));
      else main->set_trusted_devices_error(message(text));
    };
    if (copying || action == "open" || action == "close") {
      main->set_trust_copy_error("");
      main->set_trust_copy_notice("");
    }
    if (!copying) {
      main->set_trusted_devices_error("");
      main->set_trusted_devices_notice("");
    }
    if (action == "open" || action == "close") {
      main->set_trust_pairing_input("");
      SyncTrustedDevices();
      return;
    }
    if (!trusted_devices_) {
      set_error("无法读取设备身份或可信列表，请修复后再启用。");
      return;
    }
    if (action == "edit") return;
    try {
      if (copying) {
        const auto text = trusted_devices_->PairingInfo(client_id_, GetHostName());
        if (SDL_SetClipboardText(text.c_str()))
          main->set_trust_copy_notice(message("配对信息已复制。"));
        else set_error("无法访问剪贴板，请重试。");
      } else if (action == "import") {
        const auto input = std::string(main->get_trust_pairing_input());
        if (input.empty()) return;
        const auto device = TrustedDevices::ParsePairingInfo(input);
        if (!device) {
          set_error("配对信息无效，请从控制端重新复制。");
          return;
        }
        // The Add action approves the current input. Import only updates the
        // list; a live connection must still complete its own authentication.
        const bool existing = trusted_devices_->Contains(device->public_key);
        if (existing ? PublishSharedIdentity() : AddTrustedDevice(*device)) {
          main->set_trusted_devices_notice(message(existing
              ? "已在可信列表中" : "已加入可信设备。"));
          main->set_trust_pairing_input("");
        } else set_error("无法更新可信设备，请检查列表容量和存储权限后重试。");
      } else if ((action == "add" && !TrustController(std::string(id), std::string(key))) ||
                 (action == "remove" && !RemoveTrustedDevice(std::string(key)))) {
        set_error("无法更新可信设备，请检查列表容量和存储权限后重试。");
      }
    } catch (const std::exception&) {
      set_error(copying ? "无法复制配对信息，请重试。"
                        : "无法更新可信设备，请检查列表容量和存储权限后重试。");
    }
    SyncTrustedDevices();
  });
}

void GuiApplication::SyncTrustedDevices() {
  if (!ui_->main->get_trusted_devices_open() && !ui_->wall->get_trusted_devices_open()) return;
  std::vector<ui::TrustedDeviceEntry> saved, candidates;
  if (trusted_devices_) {
    for (const auto& device : trusted_devices_->List()) saved.push_back(TrustRow(device));
    for (const auto& id : ConnectedControllers())
      if (const auto device = VerifiedController(id);
          device && !trusted_devices_->Contains(device->public_key))
        candidates.push_back(TrustRow(*device, id));
  }
  std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
    return std::string(a.remote_id) < std::string(b.remote_id);
  });
  std::string signature = trusted_devices_ ? "ready" : "unavailable";
  for (const auto* rows : {&saved, &candidates}) {
    signature += "|";
    for (const auto& device : *rows)
      signature += std::string(device.remote_id) + '\0' + std::string(device.public_key) + '\0' +
          std::string(device.display_name) + '\0' + std::string(device.device_id) + '\0';
  }
  if (signature != ui_->trusted_device_signature) {
    // Tick runs frequently. Hash keys and update Slint only when the rows change.
    for (auto* rows : {&saved, &candidates})
      for (auto& device : *rows)
        device.fingerprint = TrustFingerprint(TrustedDevices::Fingerprint(std::string(device.public_key)));
    ui_->trusted_device_model->set_vector(std::move(saved));
    ui_->trust_candidate_model->set_vector(std::move(candidates));
    ui_->trusted_device_signature = std::move(signature);
    const auto fingerprint = TrustFingerprint(trusted_devices_ ? trusted_devices_->Fingerprint() : "");
    for (auto& window : {ui_->main, ui_->wall}) {
      window->set_trusted_devices(ui_->trusted_device_model);
      window->set_trust_candidates(ui_->trust_candidate_model);
      window->set_device_fingerprint(fingerprint);
    }
  }
  if (!trusted_devices_) {
    for (auto& window : {ui_->main, ui_->wall})
      window->set_trusted_devices_error(UiText(localization::Literal(
          "无法读取设备身份或可信列表，请修复后再启用。", localization_language_index_)));
  }
}

void GuiApplication::SyncIncomingControllers() {
  const bool changed = incoming_controllers_changed_.exchange(false);
  if (changed) {
    std::vector<ui::ControllerEntry> controllers;
    {
      std::shared_lock lock(connection_status_mutex_);
      controllers.reserve(connection_status_.size());
      for (const auto& [id, status] : connection_status_) {
        if (status != MiniRtcConnectionStatus::MiniRtcConnectionConnected) continue;
        const auto host = connection_host_names_.find(id);
        const std::string name =
            host != connection_host_names_.end() && !host->second.empty()
                ? host->second : id;
        controllers.push_back({UiText(id), UiText(name)});
      }
    }
    // Stable ordering and model identity preserve radio selection, hover and
    // scrolling while the 16 ms UI timer reconciles asynchronous peer events.
    std::sort(controllers.begin(), controllers.end(), [](const auto& a, const auto& b) {
      return std::string(a.remote_id) < std::string(b.remote_id);
    });
    std::vector<std::string> ids;
    ids.reserve(controllers.size());
    for (const auto& controller : controllers) ids.emplace_back(controller.remote_id);
    if (ids != ui_->controller_ids) {
      ui_->main->set_confirming_disconnect(false);
      ui_->wall->set_confirming_disconnect(false);
      // Never redirect an unfinished choice when a peer leaves or joins.
      ui_->pending_drops.clear();
      ui_->main->set_pending_drop_count(0);
      ui_->wall->set_pending_drop_count(0);
      const std::string recipient(ui_->main->get_drop_default());
      if (!recipient.empty() && std::find(ids.begin(), ids.end(), recipient) == ids.end()) {
        ui_->main->set_drop_default({});
        ui_->wall->set_drop_default({});
        ui_->confirm_next_drop = !ids.empty();
      }
      if (ids.empty()) ui_->confirm_next_drop = false;
    }
    if (ids.empty()) {
      ui_->main->set_controller_panel_open(false);
      ui_->wall->set_controller_panel_open(false);
    }
    ui_->controller_ids = std::move(ids);
    ui::UpdateModelRows(*ui_->controller_model, std::move(controllers));
    const int selected = server_window_state::ReconcileSelectedController(
        ui_->controller_ids, &selected_server_remote_id_);
    ui_->main->set_selected_controller(selected);
    ui_->wall->set_selected_controller(selected);
  }

  // Run on EVERY UI tick (not only on controller-list change!) so staged
  // workspace files auto-deliver as soon as the newly connected peer completes
  // device-trust admission and its file transfer channel settles.
  if (!ui_->staged_mobile_drops.empty()) {
    std::string best_target;
    uint64_t best_epoch = 0;
    {
      std::shared_lock lock(connection_status_mutex_);
      for (const auto& cid : ui_->controller_ids) {
        const auto eit = controller_connection_epochs_.find(cid);
        const uint64_t ep = (eit != controller_connection_epochs_.end()) ? eit->second : 0;
        if (best_target.empty() || ep >= best_epoch) {
          best_epoch = ep;
          best_target = cid;
        }
      }
    }
    if (best_target.empty() || !IsAuthorizedController(best_target)) {
      ui_->staged_drop_flush_target.clear();
      ui_->staged_drop_flush_at = {};
      ui_->staged_drop_flush_retries = 0;
    } else {
      const auto now = std::chrono::steady_clock::now();
      if (ui_->staged_drop_flush_target != best_target) {
        ui_->staged_drop_flush_target = best_target;
        ui_->staged_drop_flush_at = now + std::chrono::milliseconds(600);
        ui_->staged_drop_flush_retries = 0;
      } else if (now >= ui_->staged_drop_flush_at) {
        const std::string target = ui_->staged_drop_flush_target;
        std::vector<std::string> remaining;
        LOG_INFO("Auto-delivering {} staged workspace file(s) to connected peer {}",
                 ui_->staged_mobile_drops.size(), target);
        for (const auto& p : ui_->staged_mobile_drops) {
          bool ok = chat_.SendFile(target, p, "drop_paste", false);
          if (!ok) {
            ok = transfers_.OpenBrowser(target) && transfers_.BrowserConnected(target) &&
                 transfers_.ProcessSelectedFile(p, nullptr, file_label_, target);
          }
          if (!ok) {
            LOG_WARN("Deferred staged file {} for retry to {}", p, target);
            remaining.push_back(p);
          }
        }
        if (!remaining.empty() && ++ui_->staged_drop_flush_retries < 8) {
          ui_->staged_mobile_drops = std::move(remaining);
          ui_->staged_drop_flush_at = now + std::chrono::milliseconds(600);
          const int cnt = static_cast<int>(ui_->staged_mobile_drops.size());
          ui_->main->set_staged_drop_count(cnt);
          ui_->wall->set_staged_drop_count(cnt);
        } else {
          ui_->staged_mobile_drops.clear();
          ui_->staged_drop_flush_target.clear();
          ui_->staged_drop_flush_at = {};
          ui_->staged_drop_flush_retries = 0;
          ui_->main->set_staged_drop_count(0);
          ui_->main->set_staged_drop_preview({});
          ui_->wall->set_staged_drop_count(0);
          ui_->wall->set_staged_drop_preview({});
        }
      }
    }
  }
}

void GuiApplication::CancelFileTransfer(uint32_t file_id) {
  using Status = RemoteSession::FileTransferStatus;
  const auto found = ui_->transfer_notifications.find(file_id);
  if (found == ui_->transfer_notifications.end()) return;
  auto& info = found->second.info;
  if (info.receiving || (info.status != Status::Queued && info.status != Status::Sending))
    return;
  // DeskHub tasks waiting for a concurrency slot have no sender yet.
  for (auto& operation : ui_->batch_operations) {
    if (operation.file_id == file_id &&
        operation.state == SlintUi::BatchOperation::State::Queued) {
      operation.state = SlintUi::BatchOperation::State::Finished;
      info.status = Status::Cancelled;
      info.rate_bps = 0;
      return;
    }
  }
  if (transfers_.CancelSend(file_id)) {
    info.status = Status::Cancelling;
    info.rate_bps = 0;
  }
}

std::string GuiApplication::SessionDisplayName(const std::string& remote) {
  Thumbnail::RecentConnection device{};
  device.remote_id = remote;
  if (const auto props = FindRemoteSession(remote)) {
    device.remote_id = props->DeviceRecordId();
    std::lock_guard lock(props->remote_version_mutex_);
    device.remote_host_name = props->remote_host_name_;
  } else {
    std::shared_lock lock(connection_status_mutex_);
    if (const auto host = connection_host_names_.find(remote);
        host != connection_host_names_.end())
      device.remote_host_name = host->second;
  }
  if (device.remote_host_name.empty() || device.remote_host_name == "unknown") {
    for (const auto& [_, recent] : recent_connections_) {
      if (recent.remote_id == device.remote_id) {
        device.remote_host_name = recent.remote_host_name;
        break;
      }
    }
  }
  const auto name = settings_.RecentConnectionDisplayName(device);
  // Keep transport IDs out of the header while peer information is arriving.
  return name == device.remote_id ? std::string{} : name;
}

void GuiApplication::OpenSessionChat(const std::string& remote) {
  if (remote.empty() || !ui_) return;
  if (!ui_->chat_window) {
    ui_->chat_window = ui::SessionChatWindow::create();
    auto& win = *ui_->chat_window;
    ui_localization::ApplyLiterals(win, localization_language_index_);
    win->set_items(ui_->chat_model);
    win->on_send_text([this](slint::SharedString text, bool auto_paste) {
      if (ui_->chat_remote_id.empty()) return;
      if (chat_.SendText(ui_->chat_remote_id, std::string(text), auto_paste)) {
        (*ui_->chat_window)->set_status_hint(Localized(auto_paste ? "已发送并粘贴到对方框" : "已发送"));
      }
    });
    win->on_send_clipboard([this](bool auto_paste) {
      if (ui_->chat_remote_id.empty()) return;
      const bool ok = chat_.SendFromClipboard(ui_->chat_remote_id, auto_paste);
      (*ui_->chat_window)->set_status_hint(Localized(
          ok ? (auto_paste ? "已发送剪贴板并贴进对方框" : "已发送剪贴板内容")
             : "当前剪贴板为空或无可用内容"));
    });
    win->on_paste_clipboard_media([this](bool auto_paste) -> bool {
      if (ui_->chat_remote_id.empty()) return false;
#ifndef __OHOS__
      const auto files = Clipboard::GetFiles();
      const bool has_files = files && !files->empty();
      const bool has_image = !has_files && !Clipboard::GetImagePngBase64().empty();
      if (!has_files && !has_image) {
        return false;  // Let standard LineEdit paste plain text into draft box
      }
#endif
      const bool ok = chat_.SendFromClipboard(ui_->chat_remote_id, auto_paste);
      if (ok && ui_->chat_window) {
        (*ui_->chat_window)->set_status_hint(Localized(
            auto_paste ? "已粘贴发送截图/文件并自动贴进对方框" : "已粘贴发送截图/文件"));
      }
      return ok;
    });
    win->on_pick_and_send_file([this](bool auto_paste) {
      if (ui_->chat_remote_id.empty()) return;
      const std::string target_remote = ui_->chat_remote_id;
      OpenFileDialog(localization::Literal("选择要发送的图片 / 视频 / 文件", localization_language_index_),
          [this, target_remote, auto_paste](std::string chosen) {
            if (chosen.empty()) return;
            const bool ok = chat_.SendFile(target_remote, chosen, "", auto_paste);
            if (ui_->chat_window) {
              (*ui_->chat_window)->set_status_hint(Localized(
                  ok ? (auto_paste ? "正在传输并准备贴进对方框…" : "已加入发送队列")
                     : "发送失败，请检查连接状态"));
            }
          });
    });
    win->on_toggle_recording([this](bool auto_paste) {
      if (ui_->chat_remote_id.empty()) return;
      if (chat_.IsRecording()) {
        chat_.StopRecording();
        (*ui_->chat_window)->set_status_hint(Localized("录屏已结束，正在自动发送视频…"));
      } else {
        const bool ok = chat_.StartRecording(ui_->chat_remote_id, auto_paste);
        (*ui_->chat_window)->set_status_hint(Localized(
            ok ? "正在录制屏幕（再次点击停止并自动发送）"
               : "无法启动录屏，请检查屏幕录制权限"));
      }
    });
    win->on_copy_item([this](slint::SharedString item_id) {
      if (ui_->chat_remote_id.empty()) return;
      const bool ok = chat_.CopyItemToClipboard(ui_->chat_remote_id, std::string(item_id));
      (*ui_->chat_window)->set_status_hint(Localized(
          ok ? "已复制到剪贴板，可直接 ⌘V / Ctrl+V 粘贴到任意对话框"
             : "复制失败"));
    });
    win->on_paste_item_remote([this](slint::SharedString item_id) {
      if (ui_->chat_remote_id.empty()) return;
      const bool ok = chat_.PasteItemToRemote(ui_->chat_remote_id, std::string(item_id));
      (*ui_->chat_window)->set_status_hint(Localized(
          ok ? "已发送到对方当前输入框" : "发送失败"));
    });
    win->on_open_item([](slint::SharedString path) {
      SessionChatController::OpenLocalPath(std::string(path));
    });
    win->on_reveal_item([](slint::SharedString path) {
      SessionChatController::RevealLocalPath(std::string(path));
    });
#ifndef __OHOS__
    win->window().on_file_dropped([this](const slint::SharedString& path) {
      if (!ui_ || !ui_->chat_window || ui_->chat_remote_id.empty()) return;
      const bool auto_paste = (*ui_->chat_window)->get_auto_paste_remote();
      const bool ok = chat_.SendFile(ui_->chat_remote_id, std::string(path), "", auto_paste);
      (*ui_->chat_window)->set_status_hint(Localized(
          ok ? (auto_paste ? "已拖入，正在传输并贴进对方框…" : "已拖入并开始发送")
             : "发送失败"));
    });
#endif
    win->window().on_close_requested([this] {
      if (ui_) ui_->chat_visible = false;
      return slint::CloseRequestResponse::HideWindow;
    });
  }

  ui_->chat_remote_id = remote;
  ui_->chat_visible = true;
  ui_->chat_synced_revision = 0;
  chat_.MarkRead(remote);
  const std::string display_name = SessionDisplayName(remote);
  auto& win = *ui_->chat_window;
  win->set_remote_id(UiText(remote));
  win->set_peer_name(UiText(display_name.empty() ? remote : display_name));
  win->set_status_hint(UiText(""));
  SyncSessionChatUi();
  win->show();
}

void GuiApplication::SyncSessionChatUi() {
  if (!ui_) return;
  if (!ui_->chat_visible || !ui_->chat_window || ui_->chat_remote_id.empty()) return;
  auto& win = *ui_->chat_window;
  const bool rec = chat_.IsRecording();
  const int rec_sec = rec ? chat_.RecordingSeconds() : 0;
  if (win->get_recording() != rec) win->set_recording(rec);
  if (rec_sec != ui_->chat_last_recording_sec) {
    ui_->chat_last_recording_sec = rec_sec;
    win->set_recording_seconds(rec_sec);
  }
  const uint64_t rev = chat_.Revision();
  if (rev == ui_->chat_synced_revision) return;
  ui_->chat_synced_revision = rev;
  chat_.MarkRead(ui_->chat_remote_id);
  const auto items = chat_.ItemsFor(ui_->chat_remote_id);
  std::vector<ui::SessionChatEntry> rows;
  rows.reserve(items.size());
  for (const auto& item : items) {
    ui::SessionChatEntry row;
    row.id = UiText(item.id);
    row.outgoing = item.outgoing;
    row.kind = UiText(item.kind);
    row.text = UiText(item.text);
    row.file_name = UiText(item.file_name);
    row.file_size_text = UiText(item.file_size > 0 ? SessionChatController::FormatSize(item.file_size) : "");
    row.local_path = UiText(item.local_path);
    row.timestamp = UiText(item.timestamp);
    row.ready = item.ready;
    rows.push_back(std::move(row));
  }
  ui_->chat_model->set_vector(std::move(rows));
}

void GuiApplication::ConnectTerminalFromUi(const std::string& input) {
  if (PublicAccountClient::IsCrossServerPassCode(input) && public_account_) {
    ui_->main->set_connection_input_error(Localized("正在兑换一次性跨服凭证…"));
    public_account_->ResolveCrossServerPassAsync(input, /*for_terminal=*/true);
    return;
  }
  const auto parsed = PublicAccountClient::ParseConnectTarget(input);
  if (!parsed.has_server_override && !IdConnectionsAllowed()) {
    ui_->main->set_connection_input_error(
        UiText(localization::ip_only_id_disabled[localization_language_index_]));
    return;
  }
  const std::string remote_id = parsed.valid ? parsed.peer_id : CompactPeerId(input);
  if (!gallery::Workspace::ValidId(remote_id)) {
    ui_->main->set_connection_input_error(
        UiText(localization::Literal("请输入有效的 9 位设备 ID 或跨服口令 (ID@主机:端口)", localization_language_index_)));
    return;
  }
  {
    std::string override_host;
    int override_port = 0;
    if (parsed.has_server_override) {
      override_host = parsed.signal_host;
      override_port = parsed.signal_port;
    } else {
      std::string cur_host;
      int cur_port = 0;
      if (config_center_) {
        const auto [is_sh, sh, sp] = GetSignalServerSettings(*config_center_);
        (void)is_sh;
        cur_host = sh;
        cur_port = sp;
      }
      if (public_account_ && public_account_->IsSignedIn()) {
        for (const auto& d : public_account_->CloudDevices()) {
          if (d.peer_id == remote_id && !d.signal_host.empty() && d.signal_port > 0) {
            const bool same_srv = (d.signal_host == cur_host && d.signal_port == cur_port);
            if (!same_srv) {
              override_host = d.signal_host;
              override_port = d.signal_port;
              if (d.online) break;
            }
          }
        }
      }
      if (override_host.empty()) {
        for (const auto& [_, rec] : recent_connections_) {
          if (rec.remote_id == remote_id && !rec.signal_host.empty() && rec.signal_port > 0) {
            if (rec.signal_host != cur_host || rec.signal_port != cur_port) {
              override_host = rec.signal_host;
              override_port = rec.signal_port;
            }
            break;
          }
        }
      }
    }
    std::unique_lock<std::shared_mutex> lock(remote_sessions_mutex_);
    if (!override_host.empty() && override_port > 0) {
      remote_signal_overrides_[remote_id] = {override_host, override_port};
    } else {
      remote_signal_overrides_.erase(remote_id);
    }
  }
  ui_->main->set_connection_input_error("");
  auto existing = FindRemoteSession(remote_id);
  const bool headless_new = !(existing && !existing->closing_ && existing->stream_window_open_);
  if (!existing || existing->closing_) {
    auto password =
        thumbnail_ ? thumbnail_->LoadConnectionPassword(remote_id, Thumbnail::ConnectionOrigin::Foreground)
                   : std::string{};
    bool known_cloud_online = false;
    if (public_account_ && public_account_->IsSignedIn()) {
      const std::string email = public_account_->SignedInEmail();
      for (const auto& d : public_account_->CloudDevices()) {
        if (d.peer_id == remote_id) {
          if (d.online) known_cloud_online = true;
          if (account_allow_mutual_control_ && !d.mutual_token.empty()) {
            const std::string unsealed =
                endpoint_shield::UnsealMutualPass(email, remote_id, d.mutual_token);
            if (!unsealed.empty()) {
              password = unsealed;
              break;
            }
          }
        }
      }
    }
    ConnectTo(remote_id, password.c_str(), !password.empty(), /*bypass_presence_check=*/known_cloud_online, /*background=*/true);
  }
  OpenRemoteTerminal(remote_id, headless_new);
}

void GuiApplication::OpenRemoteTerminal(const std::string& remote, bool headless_initiated) {
  if (!ui_ || remote.empty()) return;
  if (!ui_->terminal_window) {
    ui_->terminal_window = ui::RemoteTerminalWindow::create();
    auto& win = *ui_->terminal_window;
    ui_localization::ApplyLiterals(win, localization_language_index_);
    win->set_lines(ui_->terminal_model);
    win->on_run_command([this](slint::SharedString cmd) {
      if (ui_->terminal_remote_id.empty()) return;
      terminal_.ExecuteCommand(ui_->terminal_remote_id, std::string(cmd));
      SyncRemoteTerminalUi();
    });
    win->on_send_interrupt([this] {
      if (ui_->terminal_remote_id.empty()) return;
      terminal_.SendInterrupt(ui_->terminal_remote_id);
      SyncRemoteTerminalUi();
    });
    win->on_clear_terminal([this] {
      if (ui_->terminal_remote_id.empty()) return;
      terminal_.ClearOutput(ui_->terminal_remote_id);
      SyncRemoteTerminalUi();
    });
    win->on_copy_all_output([this] {
      if (ui_->terminal_remote_id.empty()) return;
      const auto txt = terminal_.ExportPlainText(ui_->terminal_remote_id);
      if (!txt.empty()) clipboard_.SetLocalTextWithoutSync(txt);
    });
    win->on_open_remote_desktop([this] {
      if (ui_->terminal_remote_id.empty()) return;
      const std::string target = ui_->terminal_remote_id;
      ui_->terminal_headless_owned = false;
      if (auto props = FindRemoteSession(target);
          props && !props->closing_ && props->connection_established_) {
        props->wall_managed_ = false;
        props->control_mouse_ = true;
        props->enable_mouse_control_ = true;
        ShowStreamWindow(props);
        props->preview_needs_sync_ = true;
      } else {
        ConnectFromUi(target);
      }
    });
    win->on_submit_password([this](slint::SharedString value) {
      if (ui_->terminal_remote_id.empty()) return;
      const auto props = FindRemoteSession(ui_->terminal_remote_id);
      const std::string pwd(value);
      if (!props || pwd.empty() || pwd.size() > 64) return;
      if (!props->connection_auth_.Begin(pwd)) return;
      std::memset(props->remote_password_, 0, sizeof(props->remote_password_));
      std::memcpy(props->remote_password_, pwd.data(),
                  std::min(pwd.size(), sizeof(props->remote_password_) - 1));
      props->remember_password_ = true;
      props->rejoin_ = true;
      need_to_rejoin_ = true;
      (*ui_->terminal_window)->set_password_input("");
      (*ui_->terminal_window)->set_needs_password(false);
      (*ui_->terminal_window)->set_password_error("");
    });
    win->window().on_close_requested([this] {
      if (ui_) {
        ui_->terminal_visible = false;
        const std::string target = ui_->terminal_remote_id;
        const bool close_headless = ui_->terminal_headless_owned;
        ui_->terminal_headless_owned = false;
        ui_->terminal_open_sent = false;
        if (close_headless && !target.empty()) {
          if (auto props = FindRemoteSession(target);
              props && !props->stream_window_open_ &&
              !ui_->wall->window().is_visible()) {
            DisconnectSession(target);
          }
        }
      }
      return slint::CloseRequestResponse::HideWindow;
    });
  }

  if (ui_->terminal_remote_id != remote) {
    ui_->terminal_open_sent = false;
    ui_->terminal_synced_revision = 0;
  }
  ui_->terminal_remote_id = remote;
  ui_->terminal_visible = true;
  ui_->terminal_headless_owned = headless_initiated;
  const std::string display_name = SessionDisplayName(remote);
  auto& win = *ui_->terminal_window;
  win->set_remote_id(UiText(remote));
  win->set_peer_name(UiText(display_name.empty() ? remote : display_name));
  SyncRemoteTerminalUi();
  win->show();
}

void GuiApplication::SyncRemoteTerminalUi() {
  if (!ui_ || !ui_->terminal_visible || !ui_->terminal_window ||
      ui_->terminal_remote_id.empty()) {
    return;
  }
  auto& win = *ui_->terminal_window;
  const std::string remote = ui_->terminal_remote_id;
  const auto props = FindRemoteSession(remote);
  const bool connected = props && !props->closing_ &&
      props->connection_status_.load() == MiniRtcConnectionStatus::MiniRtcConnectionConnected;

  bool needs_pwd = false;
  std::string pwd_err;
  std::string status_txt = "正在建立加密终端连接…";
  if (props && !connected) {
    const auto st = props->connection_status_.load();
    if (st == MiniRtcConnectionStatus::MiniRtcConnectionIncorrectPassword) {
      needs_pwd = true;
      pwd_err = "访问密码错误，请重新输入：";
      status_txt = "密码校验未通过";
    } else if (props->remote_password_[0] == '\0') {
      needs_pwd = true;
      status_txt = "等待输入访问密码";
    } else if (st == MiniRtcConnectionStatus::MiniRtcConnectionNoSuchTransmissionId ||
               st == MiniRtcConnectionStatus::MiniRtcConnectionRemoteUnavailable) {
      status_txt = "远端设备当前离线或不可达";
    }
  } else if (!props) {
    status_txt = "连接已关闭";
  }

  if (connected && !ui_->terminal_open_sent) {
    if (terminal_.RequestOpen(remote, !props->stream_window_open_)) {
      ui_->terminal_open_sent = true;
    }
  } else if (!connected) {
    ui_->terminal_open_sent = false;
  }

  if (win->get_connected() != connected) win->set_connected(connected);
  if (win->get_needs_password() != needs_pwd) win->set_needs_password(needs_pwd);
  win->set_password_error(Localized(pwd_err));
  win->set_status_text(Localized(status_txt));

  const auto snap = terminal_.Snapshot(remote);
  if (win->get_terminal_ready() != snap.ready) win->set_terminal_ready(snap.ready);
  if (win->get_command_running() != snap.running) win->set_command_running(snap.running);
  if (!snap.remote_os.empty()) win->set_remote_os(UiText(snap.remote_os));
  if (!snap.cwd.empty()) win->set_current_cwd(UiText(snap.cwd));
  if (!snap.remote_host.empty()) {
    const std::string summary = snap.remote_user + "@" + snap.remote_host +
                                " · " + snap.remote_os + " (" + snap.remote_shell + ")";
    win->set_host_summary(UiText(summary));
  }
  if (snap.revision != ui_->terminal_synced_revision) {
    ui_->terminal_synced_revision = snap.revision;
    std::vector<ui::TerminalLogLine> rows;
    rows.reserve(snap.lines.size());
    for (const auto& l : snap.lines) {
      rows.push_back({UiText(l.kind), UiText(l.text)});
    }
    ui_->terminal_model->set_vector(std::move(rows));
  }
}

void GuiApplication::OpenFileManager(const std::string& remote, bool expand_tasks) {
  if (!transfers_.OpenBrowser(remote)) return;
  if (!transfers_.BrowserSupported(remote)) {
    // Host information from older clients omits the capability. Use their
    // existing file protocol and picker directly, without a directory RPC.
    const auto generation = transfers_.browser().Generation(remote);
    OpenFileDialog(std::string(localization::select_file[localization_language_index_]),
        [this, remote, generation](std::string path) {
          if (path.empty() || !transfers_.BrowserConnected(remote) ||
              transfers_.browser().Generation(remote) != generation) return;
          const auto props = FindRemoteSession(remote);
          transfers_.ProcessSelectedFile(path, props,
              props ? props->file_label_ : file_label_, remote);
        });
    return;
  }
  auto& browser = ui_->file_browsers[remote];
  if (browser && !browser->Tick()) browser.reset();
  if (!browser) {
    const bool controller = static_cast<bool>(FindRemoteSession(remote));
    browser = std::make_unique<FileBrowserWindow>(transfers_, remote, controller,
        localization_language_index_);
  }
  browser->SetPeerName(SessionDisplayName(remote));
  browser->Show(expand_tasks);
  ui_->next_transfer_sync = {};
  SyncFileTransferNotifications();
}

void GuiApplication::SyncClipboardNotification() {
  using Status = file_transfer::ReceiveStatus;
  const auto snapshot = clipboard_.NotificationSnapshot();
  const auto hide = [this] {
    if (ui_->clipboard_notification) (*ui_->clipboard_notification)->hide();
    ui_->clipboard_notification.reset();
    ui_->clipboard_notification_id = 0;
    ui_->clipboard_notification_display = 0;
  };
  // Never pop up the bulky bottom-right card; transfer progress is shown as a
  // slim single-line bar directly under the stream window navigation bar.
  hide();
  if (!snapshot) return;
  const auto& progress = snapshot->transfer;
  const bool active = progress.status == Status::Receiving;
  const bool failed = progress.status == Status::Failed;
  const auto now = std::chrono::steady_clock::now();
  if (!active && now - snapshot->updated > (failed ? 2s : 1s)) {
    clipboard_.DismissNotification(snapshot->id);
  }
}

void GuiApplication::SyncFileTransferNotifications() {
  using Status = RemoteSession::FileTransferStatus;
  using namespace transfer_notification;
  const auto now = std::chrono::steady_clock::now();
  if (now < ui_->next_transfer_sync) return;
  ui_->next_transfer_sync = now + std::chrono::milliseconds(150);
  std::set<uint32_t> live;
  for (auto& info : transfers_.TransferTasks()) {
    if (info.parent_id || !info.notify_locally) continue;
    live.insert(info.file_id);
    ui_->transfer_notifications[info.file_id].info = std::move(info);
  }
  for (const auto& operation : ui_->batch_operations)
    if (operation.file_id && operation.state != SlintUi::BatchOperation::State::Finished)
      live.insert(operation.file_id);

  auto& ids = ui_->visible_transfer_ids;
  ids.clear();
  uint64_t bytes = 0, total = 0, rate = 0;
  size_t active = 0, failed = 0, cancelled = 0, done_files = 0, file_count = 0;
  ui_->transfer_details_peer.clear();
  std::erase_if(ui_->transfer_notifications, [&](const auto& item) {
    const auto& notification = item.second;
    return !live.count(item.first) && (notification.info.batch ||
        notification.presentation.dismissed || notification.presentation.result_seen);
  });
  for (auto& [id, notification] : ui_->transfer_notifications) {
    auto& info = notification.info;
    if (!live.count(id) && info.status != Status::Completed &&
        info.status != Status::Failed && info.status != Status::Cancelled)
      info.status = Status::Failed;
    const auto browser = ui_->file_browsers.find(info.remote_id);
    const bool in_browser = browser != ui_->file_browsers.end() && browser->second->PresentsTransfers();
    const bool presented = in_browser && browser->second->PresentsResult(id, info.status);
    if (!notification.presentation.ShowNotification(in_browser, presented)) continue;
    if (info.status == Status::Completed) {
      if (notification.completed_at == std::chrono::steady_clock::time_point{})
        notification.completed_at = now;
      if (now - notification.completed_at >= std::chrono::seconds(4)) {
        notification.presentation.dismissed = true;
        continue;
      }
    }
    ids.push_back(id);
    failed += info.batch ? std::max(size_t(info.status == Status::Failed), info.batch->failed)
                         : size_t(info.status == Status::Failed);
    cancelled += info.batch ? info.batch->cancelled : size_t(info.status == Status::Cancelled);
    if (info.status != Status::Failed && info.status != Status::Cancelled && info.status != Status::Completed)
      ++active;
    total += info.file_size;
    bytes += info.sent_bytes;
    rate += info.rate_bps;
    done_files += info.batch ? info.batch->completed : size_t(info.status == Status::Completed);
    file_count += info.batch ? info.batch->files : 1;
    if (ui_->transfer_details_peer.empty() && transfers_.BrowserSupported(info.remote_id) &&
        transfers_.BrowserConnected(info.remote_id))
      ui_->transfer_details_peer = info.remote_id;
  }
  if (ui_->transfer_window && (*ui_->transfer_window)->window().is_visible())
    (*ui_->transfer_window)->hide();
  ui_->transfer_display = 0;

  bool line_visible = false;
  float line_progress = 0.0f;
  bool line_failed = false;
  std::string line_text;
  uint64_t all_bytes = 0, all_total = 0, all_rate = 0;
  size_t all_active = 0;
  for (const auto& info : transfers_.TransferTasks()) {
    if (info.parent_id) continue;
    if (info.status == Status::Queued || info.status == Status::Sending ||
        info.status == Status::Receiving) {
      ++all_active;
      all_bytes += info.sent_bytes;
      all_total += info.file_size;
      all_rate += info.rate_bps;
    }
  }
  auto format_line_stats = [this](uint64_t cur, uint64_t tot, uint64_t bps, bool fail) -> std::string {
    if (fail) return localization::Literal("传输失败", localization_language_index_);
    std::string out;
    if (tot > 0) {
      const int pct = static_cast<int>(std::min<uint64_t>(cur, tot) * 100 / tot);
      out = std::to_string(pct) + "% · " + SessionChatController::FormatSize(cur) +
            " / " + SessionChatController::FormatSize(tot);
    } else if (cur > 0) {
      out = SessionChatController::FormatSize(cur);
    }
    if (bps > 0) {
      if (!out.empty()) out += " · ";
      out += SessionChatController::FormatSize(bps) + "/s";
    }
    return out;
  };
  if (all_active > 0) {
    line_visible = true;
    line_progress = all_total > 0
        ? static_cast<float>(std::min<uint64_t>(all_bytes, all_total)) / static_cast<float>(all_total)
        : 0.15f;
    line_text = format_line_stats(all_bytes, all_total, all_rate, false);
  } else if (!ids.empty()) {
    line_visible = true;
    line_failed = (failed > 0 && active == 0);
    line_progress = total > 0
        ? static_cast<float>(std::min<uint64_t>(bytes, total)) / static_cast<float>(total)
        : 1.0f;
    line_text = format_line_stats(bytes, total, rate, line_failed);
  }
  if (const auto clip = clipboard_.NotificationSnapshot()) {
    const bool clip_active = clip->transfer.status == file_transfer::ReceiveStatus::Receiving;
    const bool clip_failed = clip->transfer.status == file_transfer::ReceiveStatus::Failed;
    if (clip_active || (!line_visible && clip_failed)) {
      line_visible = true;
      line_failed = clip_failed;
      line_progress = clip->transfer.total > 0
          ? static_cast<float>(std::min<uint64_t>(clip->transfer.received, clip->transfer.total)) /
                static_cast<float>(clip->transfer.total)
          : (clip_active ? 0.15f : 1.0f);
      line_text = format_line_stats(clip->transfer.received, clip->transfer.total, 0, clip_failed);
    }
  }
  const bool line_paused = transfers_.IsPaused();
  if (line_paused && line_visible && !line_failed && !line_text.empty()) {
    line_text = localization::Literal("已暂停", localization_language_index_) + " · " + line_text;
  }
  for (auto& [_, view] : ui_->streams) {
    view.window->set_transfer_line_visible(line_visible);
    view.window->set_transfer_line_progress(line_progress);
    view.window->set_transfer_line_failed(line_failed);
    view.window->set_transfer_line_paused(line_paused);
    view.window->set_transfer_line_text(UiText(line_text));
  }
}

bool GuiApplication::ValidateSelfHostedSettingsFromUi(bool gallery_window) {
  auto& main = ui_->Window(gallery_window);
  const auto input = std::string(main->get_server_host());
  MiniRtcSignalServerAddress address{};
  if (MiniRtcParseSignalServerAddress(input.data(), input.size(), &address) != 0) {
    main->set_self_host_settings_error(UiText(
        localization::self_hosted_address_invalid[localization_language_index_]));
    return false;
  }
  const auto port = address.port ? std::optional<int>(address.port) : ParsePort(main->get_server_port());
  if (!port) {
    main->set_self_host_settings_error(UiText(
        localization::self_hosted_port_invalid[localization_language_index_]));
    return false;
  }
  main->set_server_host(UiText(std::string(address.host) + address.target));
  main->set_server_port(UiText(std::to_string(*port)));
  main->set_self_host_settings_error("");
  return true;
}

bool GuiApplication::SaveSettingsFromUi(bool gallery_window) {
#if _WIN32
  if (ui_->Window(gallery_window)->get_receive_folder_pending()) return false;
#endif
  const auto previous_route = GetSignalingRoute(*config_center_);
  const auto previous_turn_mode = config_center_->GetTurnMode();
  const bool saved = PersistSettingsFromUi(gallery_window);
  const bool route_changed = previous_route != GetSignalingRoute(*config_center_);
  auto& other = ui_->Window(!gallery_window);
  if (previous_route.second != config_center_->GetSignalingProxy() &&
      std::string(other->get_signaling_proxy()) == previous_route.second)
    other->set_signaling_proxy(UiText(config_center_->GetSignalingProxy()));
  // Individual settings are committed separately. Even if a later setter
  // fails, the saved endpoint and preview preference already apply.
  if (saved || route_changed || previous_turn_mode != config_center_->GetTurnMode())
    ApplySettingsFromConfig(route_changed);
  else settings_.ApplyPreviewPreference();
  if (saved) {
    ResetSettingsUi(gallery_window);
    ui_->gallery_synced = {};
  }
  return saved;
}

void GuiApplication::StopIdConnections() {
  // Never close or recreate the LAN manager, its sessions, or the local host
  // IPC proxy. The Windows SYSTEM process closes its own network peer.
  if (!managed_host_frontend_) CloseConnectionPeer();
  else announcements_.Reset();
#ifdef _WIN32
  local_reconnect_deadline_ = 0;
  local_reconnect_on_attach_ = false;
#endif
  pending_reconnects_.clear();
  need_to_rejoin_ = false;
  {
    std::lock_guard lock(pending_presence_probe_mutex_);
    pending_presence_probe_ = pending_presence_result_ready_ = pending_presence_online_ = false;
    pending_presence_remote_id_.clear();
    pending_presence_password_.clear();
    pending_presence_remember_password_ = false;
  }
  {
    std::lock_guard lock(password_change_mutex_);
    // The ID password journal remains on disk for recovery when ID is restored.
    password_change_pending_ = password_change_result_ready_ = false;
    credential_recovery_in_progress_ = credential_recovery_attempt_pending_ = false;
    credential_recovery_action_ = CredentialRecoveryAction::Idle;
    pending_password_change_request_id_.clear();
    pending_local_password_.clear();
  }
  if (connection_dialog_target_.rfind("lan/", 0) != 0) {
    connection_dialog_target_.clear();
    show_connection_status_window_ = false;
  }
  RetryFailedIdPeerCloses();
  // The unattended host owns incoming controllers only.
  if (!ui_) return;
  std::vector<std::string> viewers;
  {
    std::shared_lock lock(remote_sessions_mutex_);
    for (const auto& [id, session] : remote_sessions_)
      if (!session->lan_session_) viewers.push_back(id);
  }
  for (const auto& id : viewers) DisconnectSession(id);
}

bool GuiApplication::CanChangeIpOnlyPolicy() const {
#if defined(__OHOS__)
  return false;
#elif defined(_WIN32)
  if (managed_host_frontend_)
    return local_host_ && local_host_->Connected() && host_ip_policy_.Ready();
  // A separate persistent installation cannot be controlled from a portable
  // or alternate frontend. Do not claim that a per-user switch stopped it.
  bool enabled = false;
  return QueryUnattendedEnabled(enabled) && !enabled &&
      !SharedHostIdentity::Configured() && !IsSharedIdentityServiceConfigured();
#elif defined(__linux__)
  return !HeadlessConsole::Instance().active() && !std::getenv("CROSSDESK_HEADLESS_ACTIVE");
#else
  return true;
#endif
}

bool GuiApplication::SaveIpOnlyPolicy(bool only) {
  if (only == config_center_->IsIpDirectOnly()) return true;
  if (!CanChangeIpOnlyPolicy()) return false;
#ifdef _WIN32
  if (managed_host_frontend_) {
    const auto request = host_ip_policy_.Begin(only);
    if (!request) return false;
    if (!SendLocalHostCommand({{"op", "ip_policy"}, {"request", *request}, {"only", only}})) {
      host_ip_policy_.Reject(*request);
      return false;
    }
    host_ip_policy_deadline_ = GetTickCount64() + 15000;
    return true;
  }
#endif
  if (config_center_->SetIpDirectOnly(only) != 0) return false;
  if (only) StopIdConnections();
  return true;
}

void GuiApplication::SyncIpOnlyPolicyUi() {
  const bool id_blocked = !IdConnectionsAllowed();
  bool confirmed_only = IdConnectionsStopped();
  bool cleanup_failed = IdPeerCleanupFailed();
  bool host_unconfirmed = false;
#ifdef _WIN32
  if (managed_host_frontend_) {
    const bool attached = local_host_ && local_host_->Connected();
    confirmed_only &= attached && host_ip_policy_.ConfirmedOnly();
    host_unconfirmed = id_blocked && (!attached || !host_ip_policy_.HasReport());
    cleanup_failed |= attached && local_host_status_.values.value("ip_cleanup_failed", false);
  } else if (id_blocked) {
    // The existence of an independently configured host is not evidence it
    // applied this profile's policy (e.g. when launching a portable copy).
    const auto now = GetTickCount64();
    if (now >= next_ip_only_conflict_check_) {
      ip_only_conflict_ = !CanChangeIpOnlyPolicy();
      next_ip_only_conflict_check_ = now + 2000;
    }
    host_unconfirmed = ip_only_conflict_;
    confirmed_only &= !host_unconfirmed;
  }
#endif
  auto& main = ui_->main;
  if (main->get_id_connections_blocked() != id_blocked) {
    main->set_id_connections_blocked(id_blocked);
    main->invoke_set_connection_mode(id_blocked || config_center_->GetConnectionMode() ==
                                                    ConfigCenter::CONNECTION_MODE::DIRECT_IP);
  }
  ui_->wall->set_id_connections_blocked(id_blocked);
  for (const auto& window : {ui_->main, ui_->wall}) {
    const bool saved = config_center_->IsIpDirectOnly();
    if (saved != window->get_ip_only_saved()) {
      // A reply can arrive after settings were reopened or in the other
      // window. Never turn a stale draft into an implicit restore-ID action.
      window->set_ip_only_saved(saved);
      window->set_ip_only_draft(saved);
    }
#ifdef _WIN32
    if (managed_host_frontend_)
      window->set_can_change_ip_only(CanChangeIpOnlyPolicy());
#endif
    window->set_ip_only_status(id_blocked ? UiText((cleanup_failed
        ? localization::ip_only_apply_failed : confirmed_only
        ? localization::ip_only_active : host_unconfirmed
        ? localization::ip_only_host_unconfirmed : localization::ip_only_applying)
            [localization_language_index_]) : slint::SharedString{});
  }
}

bool GuiApplication::PersistSettingsFromUi(bool gallery_window) {
#ifdef _WIN32
  // A later setter can fail after earlier values were persisted. Reconcile
  // with the host on the next status even when no config request was sent.
  if (managed_host_frontend_)
    local_host_status_.config_dirty = local_host_status_.identity_dirty = true;
#endif
  const bool previous_ip_enabled = config_center_->IsIpDirectEnabled();
  const auto previous_connection_mode = config_center_->GetConnectionMode();
  auto& main = ui_->Window(gallery_window);
  main->set_settings_save_error("");
  const bool ip_only = main->get_ip_only_draft();
  const bool saved_ip_only = config_center_->IsIpDirectOnly();
  const bool change_ip_only = ip_only != saved_ip_only;
  if (change_ip_only && !CanChangeIpOnlyPolicy()) {
    main->set_settings_save_error(UiText(localization::ip_only_unavailable[localization_language_index_]));
    return false;
  }
  if (ip_only && !main->get_ip_direct_enabled_draft()) {
    main->set_settings_save_error(UiText(localization::ip_only_requires_ip[localization_language_index_]));
    return false;
  }
  if (change_ip_only && ((saved_ip_only && !main->get_ip_direct_enabled_draft()) ||
                        main->get_autostart_enabled() != config_center_->IsEnableAutostart())) {
    main->set_settings_save_error(UiText(localization::ip_only_save_separately[localization_language_index_]));
    return false;
  }
  if (main->get_trusted_devices_only() && !trusted_devices_) {
    main->set_settings_save_error(UiText(localization::Literal(
        "无法读取设备身份或可信列表，请修复后再启用。", localization_language_index_)));
    return false;
  }
  const auto proxy = ConfigCenter::NormalizeSignalingProxy(std::string(main->get_signaling_proxy()));
  if (!proxy) {
    main->set_settings_tab(0);
    main->set_settings_save_error(UiText(localization::signaling_proxy_invalid[localization_language_index_]));
    return false;
  }
  const bool proxy_changed = *proxy != config_center_->GetSignalingProxy();
  if (proxy_changed) {
    std::lock_guard lock(password_change_mutex_);
    if (HasActiveSession() || password_change_pending_ || credential_recovery_in_progress_) {
      main->set_settings_save_error(UiText(localization::console_settings_busy[localization_language_index_]));
      return false;
    }
  }
  const bool has_endpoint = main->get_self_hosted_enabled() ||
      !std::string(main->get_server_host()).empty() ||
      !std::string(main->get_server_port()).empty();
  if (has_endpoint && !ValidateSelfHostedSettingsFromUi(gallery_window)) {
    main->set_settings_tab(0);
    main->set_self_host_settings_open(true);
    return false;
  }
  if (change_ip_only && (proxy_changed || main->get_self_hosted_enabled() != config_center_->IsSelfHosted() ||
      (has_endpoint && (std::string(main->get_server_host()) != config_center_->GetSignalServerHost() ||
                       *ParsePort(main->get_server_port()) != config_center_->GetSignalServerPort())))) {
    main->set_settings_save_error(UiText(localization::ip_only_save_separately[localization_language_index_]));
    return false;
  }
  const auto wall_settings = gallery::StreamSettings::FromIndices(
      main->get_gallery_resolution_draft(), main->get_gallery_frame_rate_draft(),
      main->get_gallery_bandwidth_draft());
  const bool wall_changed = wall_settings &&
      (wall_settings->resolution != ui_->gallery.stream_settings.resolution ||
       wall_settings->frame_rate != ui_->gallery.stream_settings.frame_rate ||
       wall_settings->bandwidth_mbps != ui_->gallery.stream_settings.bandwidth_mbps);
  const auto shared_wall_path = std::filesystem::path(cache_path_) / "deskhub.json";
  gallery::Workspace previous_wall;
  const bool wall_readable = !wall_changed || previous_wall.Load(shared_wall_path);
  auto updated_wall = previous_wall;
  if (wall_settings) updated_wall.stream_settings = *wall_settings;
  // Persist the draft first, but leave live sessions unchanged until the
  // common save succeeds. Restore the previous wall file if it fails.
  if (!wall_settings || (wall_changed && (!wall_readable || !updated_wall.Save(shared_wall_path)))) {
    main->set_gallery_settings_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    main->set_settings_tab(1);
    return false;
  }
  if ((has_endpoint && config_center_->SetServerEndpoint(
          std::string(main->get_server_host()), *ParsePort(main->get_server_port())) != 0) ||
      config_center_->SetSelfHosted(main->get_self_hosted_enabled()) != 0) {
    if (wall_changed && !previous_wall.Save(shared_wall_path))
      LOG_ERROR("Failed to restore DeskHub settings after common save failure");
    main->set_self_host_settings_error(UiText(
        localization::self_hosted_save_failed[localization_language_index_]));
    main->set_settings_tab(0);
    main->set_self_host_settings_open(true);
    return false;
  }
  if (proxy_changed && config_center_->SetSignalingProxy(*proxy) != 0) {
    if (wall_changed) previous_wall.Save(shared_wall_path);
    main->set_settings_save_error(UiText(localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  if (config_center_->SetIpDirectEnabled(main->get_ip_direct_enabled_draft()) != 0) {
    if (wall_changed && !previous_wall.Save(shared_wall_path))
      LOG_ERROR("Failed to restore DeskHub settings after IP direct save failure");
    main->set_settings_save_error(UiText(
        localization::Literal("无法保存 IP 连接设置，请重试。", localization_language_index_)));
    return false;
  }
#if defined(_WIN32) || defined(__APPLE__) || (defined(__linux__) && !defined(__OHOS__))
  if (config_center_->SetLockOnDisconnect(main->get_lock_on_disconnect_enabled()) != 0) {
    if (wall_changed && !previous_wall.Save(shared_wall_path))
      LOG_ERROR("Failed to restore DeskHub settings after lock preference save failure");
    main->set_settings_save_error(UiText(
        localization::Literal("无法保存断开后锁屏设置，请重试。", localization_language_index_)));
    return false;
  }
#endif
  if (config_center_->SetPrivacyLocalUnlock(main->get_privacy_local_unlock_allowed()) != 0) {
    if (wall_changed) previous_wall.Save(shared_wall_path);
    main->set_settings_save_error(UiText(
        localization::Literal("无法保存隐私屏解锁设置，请重试。", localization_language_index_)));
    return false;
  }
#ifdef __APPLE__
  if (config_center_->SetAutoVirtualDisplay(main->get_auto_virtual_display()) != 0) {
    if (wall_changed) previous_wall.Save(shared_wall_path);
    main->set_settings_save_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  const bool immersive = main->get_immersive_fullscreen();
  if (immersive != config_center_->IsMacosImmersiveFullscreenEnabled()) {
    if (config_center_->SetMacosImmersiveFullscreen(immersive) != 0) {
      if (wall_changed) previous_wall.Save(shared_wall_path);
      main->set_settings_save_error(UiText(localization::Literal("保存失败，请重试", localization_language_index_)));
      return false;
    }
    SetMacStreamImmersiveFullscreen(immersive);
    ui_->Window(!gallery_window)->set_immersive_fullscreen(immersive);
  }
#endif
  if (!SaveClipboardSyncSetting(main->get_clipboard_sync_enabled())) {
    if (wall_changed) previous_wall.Save(shared_wall_path);
    main->set_settings_save_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  if (main->get_swap_macos_ctrl_cmd_edited() &&
      config_center_->SetSwapMacosCtrlCmd(main->get_swap_macos_ctrl_cmd()) != 0) {
    if (wall_changed) previous_wall.Save(shared_wall_path);
    main->set_settings_save_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  SyncMacosModifierSwapSetting();
  const int mode_index = main->get_privacy_mode_index();
  const auto& modes = kPrivacyScreenModes;
  if (main->get_privacy_setting_available() &&
      (mode_index < 0 || mode_index >= static_cast<int>(std::size(modes)) ||
       config_center_->SetPrivacyScreenMode(modes[mode_index]) != 0)) {
    if (wall_changed) previous_wall.Save(shared_wall_path);
    main->set_settings_save_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  if (config_center_->SetDesktopRealtimeRateControl(main->get_desktop_realtime_rate_control()) != 0) {
    if (wall_changed) previous_wall.Save(shared_wall_path);
    main->set_settings_save_error(UiText(localization::Literal(
        "保存失败，请重试", localization_language_index_)));
    return false;
  }
  if (config_center_->SetPauseVideoWhenMinimized(main->get_pause_video_when_minimized()) != 0) {
    if (wall_changed && !previous_wall.Save(shared_wall_path))
      LOG_ERROR("Failed to restore DeskHub settings after video pause preference save failure");
    main->set_settings_save_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  try {
    const bool listen_all = main->get_lan_listen_all_draft();
    if (LanAvailable() && main->get_ip_direct_enabled_draft()) {
      lan_->SetListenAll(listen_all);
    } else if (lan_) {
      // Persist the preference without rebinding a disabled/stopping listener.
      if (listen_all != lan_->identity().listen_all())
        lan_->identity().SaveListenerMode(listen_all, {});
    } else if (listen_all != main->get_lan_listen_all()) {
      // Do not open/create an inactive identity when this preference is unchanged.
      lan::Identity identity(path_manager_->GetConfigPath() / "lan");
      identity.Load();
      if (listen_all != identity.listen_all())
        identity.SaveListenerMode(listen_all, {});
    }
  } catch (const std::exception& error) {
    if (config_center_->IsIpDirectEnabled() != previous_ip_enabled &&
        (config_center_->SetIpDirectEnabled(previous_ip_enabled) != 0 ||
         config_center_->SetConnectionMode(previous_connection_mode) != 0))
      LOG_ERROR("Failed to restore IP availability after listener settings failure");
    if (wall_changed && !previous_wall.Save(shared_wall_path))
      LOG_ERROR("Failed to restore DeskHub settings after listener settings failure");
    main->set_settings_tab(0);
    main->set_settings_save_error(
        main->global<ui::LanStrings>().invoke_error_message(UiText(error.what())));
    return false;
  }
  language_button_value_ =
      std::clamp(main->get_language_index(), 0, localization::kSystemLanguage);
  video_encode_format_button_value_ = std::clamp(
      main->get_codec_index(), 0, static_cast<int>(ConfigCenter::kVideoEncodeFormats.size()) - 1);
  enable_self_hosted_ = main->get_self_hosted_enabled();
#if !defined(__OHOS__)
  enable_autostart_ = main->get_autostart_enabled();
#endif
  enable_daemon_ = main->get_daemon_enabled();

  localization_language_ =
      static_cast<ConfigCenter::LANGUAGE>(language_button_value_);
  localization_language_index_ = localization::detail::ClampLanguageIndex(language_button_value_);
  config_center_->SetLanguage(localization_language_);
  SyncPrivacyScreenSettings();
  if (config_center_->SetVideoEncodeFormat(
          ConfigCenter::kVideoEncodeFormats[video_encode_format_button_value_]) != 0) {
    if (wall_changed) previous_wall.Save(shared_wall_path);
    main->set_settings_save_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  const auto turn_mode = config_center_->GetTurnMode();
  const bool relay_disabled = main->get_disable_relay_enabled();
  const bool force_relay = main->get_force_relay_enabled();
  const int ip_proto_raw = std::clamp(main->get_ip_protocol_index(), 0, 2);
  const auto ip_proto = static_cast<ConfigCenter::IP_PROTOCOL_MODE>(ip_proto_raw);
  if (ip_proto != config_center_->GetIpProtocolMode()) {
    if (config_center_->SetIpProtocolMode(ip_proto) != 0) {
      if (wall_changed) previous_wall.Save(shared_wall_path);
      main->set_settings_save_error(UiText(
          localization::Literal("保存失败，请重试", localization_language_index_)));
      return false;
    }
    const char* mode_str = ip_proto == ConfigCenter::IP_PROTOCOL_MODE::IPV4_ONLY ? "ipv4"
                         : ip_proto == ConfigCenter::IP_PROTOCOL_MODE::IPV6_ONLY ? "ipv6" : "auto";
#ifdef _WIN32
    _putenv_s("YUNDESK_IP_MODE", mode_str);
#else
    setenv("YUNDESK_IP_MODE", mode_str, 1);
#endif
  }
  if (relay_disabled != (turn_mode == ConfigCenter::TURN_MODE::DISABLED) ||
      force_relay != config_center_->IsForceRelay()) {
    const int result = relay_disabled
        ? config_center_->SetTurnMode(ConfigCenter::TURN_MODE::DISABLED)
        : config_center_->SetForceRelay(force_relay);
    if (result != 0) {
      if (wall_changed) previous_wall.Save(shared_wall_path);
      main->set_settings_save_error(UiText(
          localization::Literal("保存失败，请重试", localization_language_index_)));
      return false;
    }
  }
#if !defined(__OHOS__)
#ifdef _WIN32
  std::string autostart_error;
  const bool autostart_saved = SetGuiAutostart(enable_autostart_, autostart_error);
#else
  const bool autostart_saved = config_center_->SetAutostart(enable_autostart_) == 0;
#endif
  if (!autostart_saved) {
    enable_autostart_ = config_center_->IsEnableAutostart();
    main->set_autostart_enabled(enable_autostart_);
#ifdef _WIN32
    const auto& translated = localization::Literal(autostart_error, localization_language_index_);
    main->set_settings_save_error(UiText(translated.empty() ? autostart_error : translated));
#else
    main->set_settings_save_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
#endif
    return false;
  }
#endif
  if (config_center_->SetDaemon(enable_daemon_) != 0) {
    enable_daemon_ = config_center_->IsEnableDaemon();
    main->set_daemon_enabled(enable_daemon_);
    main->set_settings_save_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  if (config_center_->SetSaveRemotePreviews(main->get_save_remote_previews()) != 0) {
    LOG_ERROR("Failed to save remote preview preference");
  }
  reload_recent_connections_ = true;
#if defined(_WIN32) || defined(__APPLE__) || (defined(__linux__) && !defined(__OHOS__))
  if (main->get_mute_local_audio_available() &&
      config_center_->SetMuteLocalAudio(main->get_mute_local_audio()) != 0) {
    main->set_settings_save_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  if (config_center_->SetPrivacyScreen(main->get_privacy_on_connect_enabled()) !=
      0) {
    main->set_privacy_on_connect_enabled(
        config_center_->IsEnablePrivacyScreen());
  }
#endif

  const std::string path(main->get_file_save_path());
  std::memset(file_transfer_save_path_buf_, 0,
              sizeof(file_transfer_save_path_buf_));
  std::strncpy(file_transfer_save_path_buf_, path.c_str(),
               sizeof(file_transfer_save_path_buf_) - 1);
  config_center_->SetFileTransferSavePath(path);

  if (wall_changed) {
    ui_->gallery.stream_settings = *wall_settings;
    std::shared_lock lock(remote_sessions_mutex_);
    for (const auto& [_, props] : remote_sessions_)
      if (props && !props->closing_ && props->wall_managed_)
        props->preview_needs_sync_ = true;
    ui_->gallery_synced = {};
  }
  if (config_center_->SetTrustedDevicesOnly(main->get_trusted_devices_only()) != 0) {
    main->set_settings_save_error(UiText(localization::Literal(
        "无法保存可信设备设置，请重试。", localization_language_index_)));
    return false;
  }
  TickControllerTrust();
  if (!PublishSharedIdentity(true)) {
    main->set_settings_save_error(UiText(localization::Literal(
        "保存失败，请重试", localization_language_index_)));
    return false;
  }
  if (change_ip_only && !SaveIpOnlyPolicy(ip_only)) {
    main->set_settings_save_error(UiText(localization::ip_only_save_failed[localization_language_index_]));
    return false;
  }
  if (config_center_->SetUseRemoteCursor(main->get_use_remote_cursor()) != 0) {
    main->set_settings_save_error(UiText(localization::Literal(
        "保存失败，请重试", localization_language_index_)));
    return false;
  }
  const auto previous_backend = config_center_->GetSlintBackend();
  const auto backend = static_cast<SlintBackendPreference>(main->get_slint_backend_index());
  if (config_center_->SetSlintBackend(backend) != 0) {
    main->set_settings_save_error(UiText(localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  auto& other_window = ui_->Window(!gallery_window);
  if (other_window->get_slint_backend_index() == static_cast<int>(previous_backend))
    other_window->set_slint_backend_index(static_cast<int>(backend));
  return true;
}

void GuiApplication::LoadHistoryWorkspace() {
  ui_->gallery = {};
  ui_->gallery_path = settings_.HistoryDirectory() / "deskhub.json";
  if (!ui_->gallery.Load(ui_->gallery_path))
    LOG_WARN("Could not load DeskHub workspace; original file retained");
  gallery::Workspace shared;
  if (shared.Load(std::filesystem::path(cache_path_) / "deskhub.json"))
    ui_->gallery.stream_settings = shared.stream_settings;
}

void GuiApplication::ApplySettingsFromConfig(bool reconnect) {
  const bool changed_history = settings_.SelectHistoryServer();
  settings_.ApplyPreviewPreference();
  if (changed_history) {
    if (ui_) ReleaseControl();
    CloseAllRemoteSessions();
    ReloadRecentConnections();
    device_presence_cache_.SetSignalConnected(false);
    gallery_presence_ids_.clear();
    {
      std::lock_guard lock(pending_presence_probe_mutex_);
      pending_presence_probe_ = false;
      pending_presence_result_ready_ = false;
      pending_presence_remote_id_.clear();
      pending_presence_password_.clear();
      pending_presence_remember_password_ = false;
    }
    connection_dialog_target_.clear();
    show_connection_status_window_ = false;
    if (ui_) {
      ui_->recent_group_filter.reset();
      ui_->recent_preview_images.clear();
      ui_->recent_model_signature.clear();
      ui_->recent_model->set_vector({});
      ui_->gallery_previews.clear();
      ui_->gallery_pending_previews.clear();
      ui_->gallery_ids.clear();
      ui_->gallery_focus.clear();
      ui_->gallery_auth_id.clear();
      ui_->gallery_requested_auth.clear();
      ui_->batch_operations.clear();
      ui_->gallery_hidden_active_ids.clear();
      ui_->gallery_recent_model->set_vector({});
      ui_->gallery_network_model->set_vector({});
      ui_->gallery_model->set_vector({});
      ui_->gallery_selected_model->set_vector({});
      ui_->wall->set_gallery_group_index(0);
      ui_->wall->invoke_reset_gallery_transient();
      for (const auto& window : {ui_->main, ui_->wall})
        window->invoke_reset_history_view();
      LoadHistoryWorkspace();
      ui_->gallery_synced = {};
      SyncMainWindow();
    }
  }
  language_button_value_ = static_cast<int>(config_center_->GetLanguage());
  localization_language_index_ = localization::detail::ClampLanguageIndex(language_button_value_);
  localization_language_ = config_center_->GetLanguage();
  video_encode_format_button_value_ = config_center_->GetVideoEncodeFormatIndex();
  enable_self_hosted_ = config_center_->IsSelfHosted();
  enable_autostart_ = config_center_->IsEnableAutostart();
  enable_daemon_ = config_center_->IsEnableDaemon();
  SyncPrivacyScreenSettings();
  const auto path = config_center_->GetFileTransferSavePath();
  std::snprintf(file_transfer_save_path_buf_, sizeof(file_transfer_save_path_buf_), "%s", path.c_str());
  const auto host = config_center_->GetSignalServerHost();
  std::snprintf(signal_server_ip_self_, sizeof(signal_server_ip_self_), "%s", host.c_str());
  const int port = config_center_->GetSignalServerPort();
  const auto port_text = port > 0 ? std::to_string(port) : std::string{};
  std::snprintf(signal_server_port_self_, sizeof(signal_server_port_self_), "%s", port_text.c_str());
  language_button_value_last_ = language_button_value_;
  video_encode_format_button_value_last_ = video_encode_format_button_value_;
  enable_self_hosted_last_ = enable_self_hosted_;
  enable_autostart_last_ = enable_autostart_;
  enable_daemon_last_ = enable_daemon_;
  file_transfer_save_path_last_ = path;
#if defined(__linux__) && !defined(__OHOS__)
  HeadlessConsole::Instance().SetLanguage(localization_language_index_);
#endif
  if (ui_) {
    ui_->localized_language = -1;
    for (const auto& window : {ui_->main, ui_->wall})
      window->set_ip_direct_enabled(config_center_->IsIpDirectEnabled());
    if (!ui_->main->get_settings_open() && ui_->main->get_sidebar_tab() != 4) ResetSettingsUi();
    if (!ui_->wall->get_settings_open()) ResetSettingsUi(true);
  }
  ApplyLanSettings();
  if (changed_history) return;
  if (reconnect && !HasActiveSession()) {
    // Tick recreates the peer after asynchronous cleanup, using the committed
    // configuration. Keep the application and its console running throughout.
    CloseAllRemoteSessions();
  } else {
    MiniRtcConnectionParams params{};
    params.video_codec = config_center_->GetPreferredVideoCodec();
    params.hardware_acceleration = true;
    params.turn_mode = static_cast<MiniRtcTurnMode>(config_center_->GetTurnMode());
    params.desktop_encoding_mode = config_center_->GetDesktopEncodingMode();
    if (params.video_codec != preferred_video_codec_ || params.turn_mode != params_.turn_mode ||
        params.desktop_encoding_mode != params_.desktop_encoding_mode) {
      // Keep the outgoing peer template in sync with the listener.
      if (!peer_ || PeerUpdateConnectionParams(peer_, params) == 0) {
        preferred_video_codec_ = params.video_codec;
        params_.turn_mode = params.turn_mode;
        params_.desktop_encoding_mode = params.desktop_encoding_mode;
      } else {
        LOG_ERROR("Failed to apply connection settings without reconnecting");
      }
    }
  }
}

void GuiApplication::ConnectFromUi(const std::string& input) {
  ui_->gallery_auth_id.clear();
  if (input.rfind("lan-", 0) == 0) {
    if (!LanAvailable()) return;
    if (auto existing = FindRemoteSession(input);
        existing && existing->connection_established_) {
      ShowStreamWindow(existing);
      return;
    }
    for (const auto& [_, recent] : recent_connections_)
      if (recent.remote_id == input && !recent.lan.address.empty()) {
        ui_->main->invoke_request_lan_connection(
            UiText(lan::FormatEndpoint(recent.lan.address, recent.lan.port)), "", false);
        return;
      }
    return;
  }
  if (PublicAccountClient::IsCrossServerPassCode(input) && public_account_) {
    ui_->main->set_connection_input_error(Localized("正在兑换一次性跨服凭证…"));
    public_account_->ResolveCrossServerPassAsync(input, /*for_terminal=*/false);
    return;
  }
  const auto parsed = PublicAccountClient::ParseConnectTarget(input);
  if (!parsed.has_server_override && !IdConnectionsAllowed()) {
    ui_->main->set_connection_input_error(UiText(localization::ip_only_id_disabled[localization_language_index_]));
    return;
  }
  const std::string remote_id = parsed.valid ? parsed.peer_id : CompactPeerId(input);
  if (!gallery::Workspace::ValidId(remote_id)) {
    ui_->main->set_connection_input_error(
        UiText(localization::Literal("请输入有效的 9 位设备 ID 或跨服口令 (ID@主机:端口)", localization_language_index_)));
    return;
  }
  {
    std::string override_host;
    int override_port = 0;
    if (parsed.has_server_override) {
      override_host = parsed.signal_host;
      override_port = parsed.signal_port;
    } else {
      std::string cur_host;
      int cur_port = 0;
      if (config_center_) {
        const auto [is_sh, sh, sp] = GetSignalServerSettings(*config_center_);
        (void)is_sh;
        cur_host = sh;
        cur_port = sp;
      }
      if (public_account_ && public_account_->IsSignedIn()) {
        for (const auto& d : public_account_->CloudDevices()) {
          if (d.peer_id == remote_id && !d.signal_host.empty() && d.signal_port > 0) {
            const bool same_srv = (d.signal_host == cur_host && d.signal_port == cur_port);
            if (!same_srv) {
              override_host = d.signal_host;
              override_port = d.signal_port;
              if (d.online) break;
            }
          }
        }
      }
      if (override_host.empty()) {
        for (const auto& [_, rec] : recent_connections_) {
          if (rec.remote_id == remote_id && !rec.signal_host.empty() && rec.signal_port > 0) {
            if (rec.signal_host != cur_host || rec.signal_port != cur_port) {
              override_host = rec.signal_host;
              override_port = rec.signal_port;
            }
            break;
          }
        }
      }
    }
    std::unique_lock<std::shared_mutex> lock(remote_sessions_mutex_);
    if (!override_host.empty() && override_port > 0) {
      remote_signal_overrides_[remote_id] = {override_host, override_port};
    } else {
      remote_signal_overrides_.erase(remote_id);
    }
  }
  ui_->main->set_connection_input_error("");
  if (IdConnectionsAllowed() && peer_) {
    PeerResumeSignal(peer_);
  }
  if (auto existing = FindRemoteSession(remote_id);
      existing && !existing->closing_ && existing->connection_established_) {
    ShowStreamWindow(existing);
    return;
  }

  auto password = thumbnail_->LoadConnectionPassword(remote_id, Thumbnail::ConnectionOrigin::Foreground);
  bool known_cloud_online = false;
  if (public_account_ && public_account_->IsSignedIn()) {
    const std::string email = public_account_->SignedInEmail();
    for (const auto& d : public_account_->CloudDevices()) {
      if (d.peer_id == remote_id) {
        if (d.online) known_cloud_online = true;
        if (account_allow_mutual_control_ && !d.mutual_token.empty()) {
          const std::string unsealed =
              endpoint_shield::UnsealMutualPass(email, remote_id, d.mutual_token);
          if (!unsealed.empty()) {
            password = unsealed;
            break;
          }
        }
      }
    }
  }
  ConnectTo(remote_id, password.c_str(), !password.empty(), /*bypass_presence_check=*/known_cloud_online);
}

void GuiApplication::ShowStreamWindow(const std::shared_ptr<RemoteSession>& session) {
  session->stream_window_open_ = true;
  if (auto* view = FindStreamView(session->remote_id_)) {
    // Let the initial presentation install the display tabs and position the window.
    if (view->position_attempts > 0) return;
    auto& window = view->window->window();
    window.set_minimized(false);
    view->window->show();
#if defined(__APPLE__)
    ui_->mac_main_activation_attempts = 0;
    view->mac_activation_attempts =
        MacActivateWindow(window.appkit_view()) ? 0 : 15;
#elif defined(_WIN32)
    SetForegroundWindow(window.win32_hwnd());
#elif defined(__linux__) && !defined(__OHOS__)
    if (window.wayland_surface()) {
      platform::ActivateWaylandWindow(window.wayland_display(), window.wayland_surface(), {});
    } else {
      if (!ui_->x11_focus_display) ui_->x11_focus_display = XOpenDisplay(nullptr);
      X11ActivateWindow(ui_->x11_focus_display, std::string(view->window->get_session_title()));
    }
#endif
  }
}

#if defined(__APPLE__)
void GuiApplication::ShowWindowForDockReopen() {
  const StreamView* target = nullptr;
  std::uint64_t latest_order = 0;
  for (const auto& [_, view] : ui_->streams) {
    const auto& window = view.window->window();
    if (view.session->closing_ || !view.session->stream_window_open_ ||
        !NativeWindowReady(window) ||
        (!window.is_visible() && !window.is_minimized()))
      continue;

    const auto order = StreamWindowActivationOrder(window.appkit_view());
    if (!target || order > latest_order ||
        (order == latest_order && view.Visible() && !target->Visible())) {
      target = &view;
      latest_order = order;
    }
  }

  if (target) ShowStreamWindow(target->session);
  else ShowMainWindow();
}
#endif

void GuiApplication::CloseDisconnectedSessions() {
  std::vector<std::shared_ptr<RemoteSession>> closed;
  {
    std::shared_lock lock(remote_sessions_mutex_);
    for (const auto& [id, props] : remote_sessions_) {
      if (props && props->remote_close_pending_.exchange(false)) {
        closed.push_back(props);
      }
    }
  }
  // CloseRemoteSession drains transport callbacks and takes the session map
  // lock. Do this on the UI thread, outside both the callback and map lock.
  for (const auto& props : closed) {
    if (props->remote_trust_rejected_) {
      const auto target = props->lan_session_
          ? lan::FormatEndpoint(props->lan_session_->target.address, props->lan_session_->target.port)
          : FormatPeerId(props->remote_id_.c_str());
      ui_->Window(props->wall_managed_)->set_untrusted_target(UiText(target));
    }
    DisconnectSession(props->remote_id_);
  }
}

void GuiApplication::DisconnectSession(const std::string& id) {
  const auto props = FindRemoteSession(id);
  const std::string remote_id = props ? props->remote_id_ : id;
  // A user disconnect also cancels work that could reconnect this device.
  // Mark in place: this can run while SyncGallery is iterating the queue.
  for (auto& operation : ui_->batch_operations) {
    if (operation.id == id || (props && operation.id == props->DeviceRecordId())) {
      operation.state = SlintUi::BatchOperation::State::Finished;
      operation.password.reset();
    }
  }
  CancelPendingConnection(remote_id);
  if (ui_->gallery_requested_auth == remote_id)
    ui_->gallery_requested_auth.clear();
  if (ui_->gallery_auth_id == remote_id) {
    ui_->gallery_auth_id.clear();
    show_connection_status_window_ = false;
  }
  if (!props) {
    return;
  }
  if (controlled_remote_id_ == remote_id)
    ReleaseControl();
  else if (!gallery_group_control_id_.empty())
    ReleasePressedInput();
  keyboard_.ReleaseRemotePressedKeys(remote_id, "stream_window_closed");
  CloseRemoteSession(props);
  ResetRemoteSessionResources(props);
  {
    std::unique_lock lock(remote_sessions_mutex_);
    remote_sessions_.erase(remote_id);
  }
  if (connection_dialog_target_ == remote_id) connection_dialog_target_.clear();
}

void GuiApplication::ReconnectSession(const std::string& id) {
  const auto props = FindRemoteSession(id);
  if (!props) {
    ConnectFromUi(id);
    return;
  }
  const std::string remote_id = props->remote_id_;
  if (props->lan_session_) {
    const auto endpoint = lan::FormatEndpoint(
        props->lan_session_->target.address, props->lan_session_->target.port);
    const std::string password = props->remote_password_;
    const bool remember = props->remember_password_;
    DisconnectSession(remote_id);
    if (LanAvailable() && !endpoint.empty()) {
      slint::Timer::single_shot(
          std::chrono::milliseconds(150),
          [this, endpoint, password, remember] {
            if (ui_) {
              ui_->main->invoke_request_lan_connection(
                  UiText(endpoint), UiText(password), remember);
            }
          });
    }
    return;
  }

  std::string password = props->remote_password_;
  if (password.empty() && thumbnail_) {
    password = thumbnail_->LoadConnectionPassword(
        remote_id, Thumbnail::ConnectionOrigin::Foreground);
  }
  const bool remember = props->remember_password_ || !password.empty();
  const bool background = props->wall_managed_;
  const bool keep_stream_in_place = !background && ui_ && FindStreamView(remote_id) != nullptr;
  if (keep_stream_in_place) {
    ui_->in_place_reconnect_ids.insert(remote_id);
  }

  if (controlled_remote_id_ == remote_id)
    ReleaseControl();
  else if (!gallery_group_control_id_.empty())
    ReleasePressedInput();
  keyboard_.ReleaseRemotePressedKeys(remote_id, "stream_reconnect");

  pending_reconnects_[remote_id] = {password, remember, background};
  CloseRemoteSession(props);
  ResetRemoteSessionResources(props);
  {
    std::unique_lock lock(remote_sessions_mutex_);
    remote_sessions_.erase(remote_id);
  }
  if (connection_dialog_target_ == remote_id) connection_dialog_target_.clear();

  if (session_cleanup_tasks_.find(remote_id) == session_cleanup_tasks_.end()) {
    pending_reconnects_.erase(remote_id);
    ConnectTo(remote_id, password.c_str(), remember, false, background);
    if (keep_stream_in_place) show_connection_status_window_ = false;
  }
  LOG_INFO("Queued reconnect for remote session");
}

bool GuiApplication::TryStartGalleryControl(const std::string& value, bool group) {
  auto props = FindRemoteSession(value);
  if (value.empty() || value != ui_->gallery_focus || !props || props->view_only_ ||
      !props->peer_ || props->closing_ ||
      props->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected)
    return false;
  {
    std::lock_guard lock(props->gallery_frame_mutex_);
    if (!props->gallery_rgba_) return false;
  }
  ReleaseControl();
  ui_->gallery_previous_mouse_control = props->control_mouse_;
  ui_->gallery_control_id = props->remote_id_;
  controlled_remote_id_ = props->remote_id_;
  if (group) gallery_group_control_id_ = props->remote_id_;
  ui_->wall->set_gallery_group_controlling(!gallery_group_control_id_.empty());
  props->control_mouse_ = true;
  props->enable_mouse_control_ = true;
  props->clipboard_focused_ = true;
  // The gallery window FocusScope owns keyboard input. Native capture stays
  // off so local toolbar/menu events never leak into this remote session.
  start_keyboard_capturer_ = false;
#if defined(__linux__) && !defined(__OHOS__)
  keyboard_.SetWaylandSurface(ui_->wall->window().wayland_surface());
#endif
  ui_->wall->set_gallery_controlling(true);
  SyncCaptureToolkitHotkeys();
  return true;
}

void GuiApplication::ResetPointerMotion() {
  ui_->pointer_motion = {};
  ui_->wall->global<ui::RemoteCursor>().invoke_reset();
  if (auto* view = FindStreamView(controlled_remote_id_); view && ui_->gallery_control_id.empty()) {
    EndSensitivityCapture(*view);
    view->sensitivity_capture = StreamView::SensitivityCapture::Ready;
    view->sensitivity_motion = {};
    view->window->global<ui::RemoteCursor>().invoke_reset();
  }
}

bool GuiApplication::PrepareSensitivityCapture(StreamView& view, VideoPoint local, bool pressed) {
#ifndef __OHOS__
  using Capture = StreamView::SensitivityCapture;
  auto& stream = view.window;
  if (config_center_->GetMouseSensitivityPercent() == 100) return true;
  const auto bounds = view.VideoFrame();
  if (!bounds || view.session->view_only_ || stream->get_fullscreen_transitioning()) return false;
  auto& state = view.sensitivity_capture;
  if (view.WaitingForSensitivityReentry()) {
    if (!bounds->Contains(local)) {
      if (state == Capture::WarpedEdge) return false;
      state = Capture::Ready;
      return false;
    }
    if (state == Capture::WarpedEdge) {
      // A queued move can still carry the coordinates from before the warp.
      constexpr float kReentryInset = 2;
      const auto edge = *view.sensitivity_exit_edge;
      if (!bounds->HasReenteredFrom(local, edge, kReentryInset)) return false;
      auto native = StreamPointerPosition(stream->window());
      if (!native) return false;
      native->y -= stream->get_video_area_top();
      if (!bounds->HasReenteredFrom(*native, edge, kReentryInset) ||
          stream->invoke_is_local_control_area(native->x, native->y)) return false;
      local = *native;
    } else if (!pressed) {
      if (state == Capture::Handoff) state = Capture::HandoffInside;
      return false;
    }
    state = Capture::Ready;
  }
  if (state == Capture::Ready && bounds->Contains(local) &&
      !stream->invoke_is_local_control_area(local.x, local.y)) {
    if (!stream->window().set_relative_mouse_capture(true)) {
      state = Capture::Unavailable;
    } else {
      keyboard_.TakeEscapePress();
      state = Capture::Active;
      view.sensitivity_motion.Start(local, *bounds);
      auto& cursor = stream->global<ui::RemoteCursor>();
      cursor.set_adjusted_y(local.y);
      cursor.set_adjusted_x(local.x);
      cursor.set_outside_video(false);
      stream->set_sensitivity_capture_active(true);
    }
  }
#endif
  return true;
}

void GuiApplication::EndSensitivityCapture(StreamView& view, std::optional<VideoPoint> handoff,
                                           std::optional<VideoEdge> edge) {
#ifndef __OHOS__
  using Capture = StreamView::SensitivityCapture;
  if (view.sensitivity_capture != Capture::Active) return;
  view.sensitivity_capture = Capture::Handoff;
  if (ui_->gallery_control_id.empty() && controlled_remote_id_ == view.session->remote_id_)
    ReleasePressedMouseButtons();
  auto& stream = view.window;
  const auto& window = stream->window();
  const auto place_handoff = [&] {
    if (!handoff) return false;
    const auto video_top = stream->get_video_area_top();
    if (edge) {
      if (const auto bounds = view.VideoFrame()) {
        constexpr float kEdgeExitOffset = 4;
        const auto outside = bounds->OffsetFromEdge(view.sensitivity_motion.Position(), *edge,
                                                    kEdgeExitOffset);
        const float pixel = 1 / std::max(1.0f, window.scale_factor());
        const auto inside = bounds->Clamp(bounds->OffsetFromEdge(*handoff, *edge, -pixel));
        // At the outermost display edge, land just inside the frame.
        if (PlaceStreamControlPointer(window, outside.x, video_top + outside.y, true) ||
            PlaceStreamControlPointer(window, inside.x, video_top + inside.y, true)) return true;
      }
    }
    return PlaceStreamControlPointer(window, handoff->x, video_top + handoff->y);
  };
  stream->invoke_reset_pressed_input();
  bool placed = false;
#if defined(__APPLE__)
  // Quartz can place the cursor while it is still disassociated.
  placed = place_handoff();
  window.set_relative_mouse_capture(false);
#else
  // Windows and X11 must remove confinement before moving the hidden cursor.
  window.release_relative_mouse_capture([&] { placed = place_handoff(); });
#endif
  view.sensitivity_exit_edge = placed ? edge : std::nullopt;
  stream->global<ui::RemoteCursor>().invoke_reset();
  stream->set_sensitivity_capture_active(false);
  view.sensitivity_motion = {};
  if (placed) {
    if (edge) {
      view.sensitivity_capture = Capture::WarpedEdge;
    } else if (stream->invoke_is_local_control_area(handoff->x, handoff->y)) {
      view.sensitivity_capture = Capture::Ready;
    }
  }
#endif
}

bool GuiApplication::FlushSensitivityCapture(StreamView& view) {
#ifndef __OHOS__
  auto& stream = view.window;
  const auto bounds = view.VideoFrame();
  const int percent = config_center_->GetMouseSensitivityPercent();
  double dx = 0, dy = 0;
  if (!bounds || percent == 100 || !stream->window().take_relative_mouse_motion(dx, dy)) {
    EndSensitivityCapture(view);
    return false;
  }
  if (keyboard_.TakeEscapePress()) {
    EndSensitivityCapture(view, bounds->Clamp(view.sensitivity_motion.Position()));
    return false;
  }
  const auto previous = view.sensitivity_motion.Position();
  const auto point = view.sensitivity_motion.Move(dx, dy, *bounds, percent);
  // Keep the remote drag captured until its last button-up has been sent.
  const bool can_handoff = ui_->pressed_mouse_buttons.empty();
  // The toolbar can sit over a black bar. Use the attempted motion only for
  // local hit testing, and keep the displayed and forwarded hotspot in-frame.
  const VideoBounds surface{0, 0, stream->get_video_area_width(), stream->get_video_area_height()};
  const auto toolbar_target = surface.Clamp(view.sensitivity_motion.ProjectedPosition());
  if (can_handoff && stream->invoke_is_local_control_area(toolbar_target.x, toolbar_target.y)) {
    EndSensitivityCapture(view, toolbar_target);
    return false;
  }
  if (point.x != previous.x || point.y != previous.y) {
    auto& cursor = stream->global<ui::RemoteCursor>();
    cursor.set_adjusted_y(point.y);
    cursor.set_adjusted_x(point.x);
    SendPointerInput(static_cast<int>(slint::PointerEventButton::Other),
                     static_cast<int>(slint::PointerEventKind::Move), point.x, point.y, false);
  }
  const auto edge = view.sensitivity_motion.ExitEdge();
  if (can_handoff && edge && !stream->get_fullscreen_enabled()) {
    // Native placement can round to a physical pixel. Stay at least one
    // physical pixel inside the exclusive frame edges.
    const float pixel = 1 / std::max(0.01f, stream->window().scale_factor());
    const VideoPoint target{std::min(point.x, std::max(bounds->left, bounds->right - pixel)),
                            std::min(point.y, std::max(bounds->top, bounds->bottom - pixel))};
    EndSensitivityCapture(view, target, edge);
    return false;
  }
#endif
  return true;
}

std::optional<VideoPoint> GuiApplication::MapRemotePointer(
    RemoteSession& session, float x, float y, bool apply_sensitivity) {
  const bool gallery = !ui_->gallery_control_id.empty();
  auto* view = FindStreamView(session.remote_id_);
  if (!gallery && !view) return std::nullopt;
  const auto width = gallery ? ui_->wall->get_gallery_video_width()
                             : view->window->get_video_area_width();
  const auto height = gallery ? ui_->wall->get_gallery_video_height()
                              : view->window->get_video_area_height();
  std::optional<VideoBounds> bounds;
  if (gallery) {
    std::lock_guard lock(session.video_frame_mutex_);
    bounds = ContainedVideoBounds(width, height, session.video_width_, session.video_height_);
  } else {
    bounds = view->VideoFrame();
  }
  if (!bounds) return std::nullopt;
  if (!apply_sensitivity) return bounds->Normalize({x, y});
  if (!gallery && view->sensitivity_capture == StreamView::SensitivityCapture::Active)
    return bounds->Normalize(view->sensitivity_motion.Position());

  const auto& cursor = gallery ? ui_->wall->global<ui::RemoteCursor>()
                               : view->window->global<ui::RemoteCursor>();
  if (!std::isfinite(width) || !std::isfinite(height) ||
      !(width > 0 && height > 0 && x >= 0 && x < width && y >= 0 && y < height)) {
    cursor.set_adjusted_x(-1);
    cursor.set_outside_video(true);
    return std::nullopt;
  }
  const int percent = config_center_->GetMouseSensitivityPercent();
  if (percent != 100) {
    auto& motion = gallery ? ui_->pointer_motion : view->sensitivity_motion;
    if (!cursor.get_adjusted()) {
      if (!bounds->Contains({x, y})) return std::nullopt;
      motion.Start({x, y}, *bounds);
    }
    const auto adjusted = motion.Update({x, y}, *bounds, percent);
    x = adjusted.x;
    y = adjusted.y;
    cursor.set_adjusted_y(y);
    cursor.set_adjusted_x(x);
  }
  auto point = bounds->Normalize({x, y});
  cursor.set_outside_video(!point);
  // The stream takes over local hover after this callback. Do not send the
  // covered move, press or scroll to the peer.
  if (percent != 100 && !gallery && ui_->pressed_mouse_buttons.empty() &&
      view->window->invoke_is_local_control_area(x, y)) {
    return std::nullopt;
  }
  if (point && !gallery && view && view->video_rotation_degrees != 0) {
    const float u = point->x;
    const float v = point->y;
    switch (view->video_rotation_degrees) {
      case 90:
        point->x = v;
        point->y = 1.0f - u;
        break;
      case 180:
        point->x = 1.0f - u;
        point->y = 1.0f - v;
        break;
      case 270:
        point->x = 1.0f - v;
        point->y = u;
        break;
      default:
        break;
    }
  }
  return point;
}

void GuiApplication::SyncPointerShift(bool shift) {
  if (ui_->gallery_control_id.empty() && !start_keyboard_capturer_) return;
  if (keyboard_capturer_is_started_ && !keyboard_capturer_uses_window_events_) {
    // A native Shift edge may already be queued for the next UI tick.
    devices_.DrainCapturedKeyboardInput();
  } else {
    keyboard_.SyncPointerShift(shift);
  }
}

void GuiApplication::EndGameMouse(StreamView& view) {
  if (!view.window->get_game_mode_enabled()) return;
  view.window->set_game_mode_enabled(false);
  if (view.window->get_game_mouse_active()) {
    if (controlled_remote_id_ == view.session->remote_id_ && ui_->gallery_control_id.empty())
      ReleasePressedMouseButtons(true);
    view.window->set_game_mouse_active(false);
#ifndef __OHOS__
    view.window->window().set_relative_mouse_capture(false);
#endif
  }
  view.window->invoke_reset_pressed_input();
}

bool GuiApplication::FlushGameMouseMotion(StreamView& view) {
#ifndef __OHOS__
  double dx = 0, dy = 0;
  if (keyboard_.TakeEscapePress()) {
    EndGameMouse(view);
    return false;
  }
  if (!view.window->get_game_mouse_active()) return true;
  if (view.window->window().take_relative_mouse_motion(dx, dy)) {
    if (dx || dy) {
      const float gain = config_center_->GetMouseSensitivityPercent() / 100.0f;
      RemoteAction action{};
      action.type = ControlType::mouse;
      action.m = view.game_motion.Move(dx * gain, dy * gain);
      if (action.m.dx || action.m.dy) SendRemoteInput(action);
    }
    return true;
  }
#endif
  EndGameMouse(view);
  return false;
}

void GuiApplication::SendPointerInput(int button, int kind, float x, float y,
                                      bool shift, bool relative) {
  auto props = FindRemoteSession(controlled_remote_id_);
  if (!props || !props->peer_ || !props->control_mouse_) {
    return;
  }
  if (kind == 0) {
    ReleaseControl();
    return;
  }
  if (kind == 2 && !ui_->pressed_mouse_buttons.count(button)) return;
  auto point = relative ? VideoPoint{} : MapRemotePointer(*props, x, y);
  if (!point) {
    if (kind != 2) return;
    point = VideoPoint{ui_->pointer_x, ui_->pointer_y};
  }

  RemoteAction action{};
  action.type = ControlType::mouse;
  action.m.x = point->x;
  action.m.y = point->y;
  action.m.relative = relative;
  // Slint enum order: Cancel=0, Down=1, Up=2, Move=3 and
  // Other=0, Left=1, Right=2, Middle=3.
  if (kind == 3) {
    action.m.flag = MouseFlag::move;
  } else if (kind == 1) {
    if (button == 1)
      action.m.flag = MouseFlag::left_down;
    else if (button == 2)
      action.m.flag = MouseFlag::right_down;
    else if (button == 3)
      action.m.flag = MouseFlag::middle_down;
    else
      return;
  } else if (kind == 2) {
    if (button == 1)
      action.m.flag = MouseFlag::left_up;
    else if (button == 2)
      action.m.flag = MouseFlag::right_up;
    else if (button == 3)
      action.m.flag = MouseFlag::middle_up;
    else
      return;
  } else {
    return;
  }

  if (kind == 1) {
    SyncPointerShift(shift);
    ui_->pressed_mouse_buttons.insert(button);
  }
  if (kind == 2) ui_->pressed_mouse_buttons.erase(button);
  ui_->pointer_x = point->x;
  ui_->pointer_y = point->y;
  SendRemoteInput(action);
}

void GuiApplication::SendScrollInput(float delta_x, float delta_y, float x,
                                     float y, bool shift, bool precise, bool relative) {
  auto props = FindRemoteSession(controlled_remote_id_);
  if (!props || !props->peer_ || !props->control_mouse_) {
    return;
  }
  const auto point = relative ? VideoPoint{} : MapRemotePointer(*props, x, y);
  if (!point) {
    return;
  }
  RemoteAction action{};
  action.type = ControlType::mouse;
  action.m.x = point->x;
  action.m.y = point->y;
  action.m.relative = relative;
  const bool vertical = std::abs(delta_y) >= std::abs(delta_x);
  const float delta = vertical ? delta_y : delta_x;
  action.m.flag =
      vertical ? MouseFlag::wheel_vertical : MouseFlag::wheel_horizontal;
  ui_->pointer_x = point->x;
  ui_->pointer_y = point->y;
  SyncPointerShift(shift);
  SendRemoteInput(action, delta, precise);
}

void GuiApplication::SendKeyInput(const std::string& text, bool pressed,
                                  bool control, bool alt, bool shift,
                                  bool meta) {
  (void)control;
  (void)alt;
  (void)meta;
  auto props = FindRemoteSession(controlled_remote_id_);
  if (!props || !props->peer_ || !props->control_mouse_ ||
      props->connection_status_.load() != MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
    return;
  }


  // Native capture forwards the event independently. Slint keyboard events
  // are used only by platforms whose native capture backend is unavailable.
  if (keyboard_capturer_is_started_ && !keyboard_capturer_uses_window_events_) {
    return;
  }

  const int virtual_key = SlintKeyToWindowsVk(text);
  keyboard_.SendWindowKey(virtual_key, pressed, shift, text == "\x13");
}

void GuiApplication::OpenFileDialog(const std::string& title,
                                   std::function<void(std::string)> completion) {
  if (!ui_ || exit_) return;
  if (ui_->file_dialog_open) {
    completion({});
    return;
  }
  ui_->file_dialog_open = true;
  std::weak_ptr<void> lifetime = ui_->file_dialog_lifetime;
  auto finished = [this, lifetime, completion = std::move(completion)](std::string path) {
    // Native callbacks can arrive after cancellation during application exit.
    if (lifetime.expired()) return;
    ui_->file_dialog_open = false;
    if (!exit_) completion(std::move(path));
  };
#if defined(__APPLE__)
  OpenNativeFileDialog(title, std::move(finished));
#else
  const char* path =
      tinyfd_openFileDialog(title.c_str(), "", 0, nullptr, nullptr, 0);
  finished(path ? path : "");
#endif
}

#if _WIN32
void GuiApplication::CancelReceiveFolderDialog() {
  auto& picker = ui_->receive_folder_dialog;
  if (!picker) return;
  picker->stop.request_stop();
  ui_->Window(picker->gallery)->set_receive_folder_pending(false);
  picker.reset();
  ui_->file_dialog_open = false;
}

void GuiApplication::PollReceiveFolderDialog() {
  auto& picker = ui_->receive_folder_dialog;
  if (!picker || picker->result.wait_for(0ms) != std::future_status::ready) return;

  auto& window = ui_->Window(picker->gallery);
  try {
    const auto path = picker->result.get();
    if (picker->for_clip_sync) {
      if (!path.empty()) {
        auto options = clip_sync_.options();
        options.save_dir = path;
        if (!clip_sync_.SetOptions(options)) {
          LOG_WARN("The clipboard sync settings were not saved");
        }
        ui_->clip_revision = UINT64_MAX;
      }
    } else if ((window->get_settings_open() || window->get_sidebar_tab() == 4) && !path.empty()) {
      window->set_file_save_path(UiText(path));
      if (!window->get_settings_open() && window->get_sidebar_tab() == 4) {
        SaveSettingsFromUi(picker->gallery);
      }
    }
  } catch (const std::exception& error) {
    LOG_WARN("Windows folder selection failed: {}", error.what());
  }
  window->set_receive_folder_pending(false);
  picker.reset();
  ui_->file_dialog_open = false;
}
#endif

void GuiApplication::ExportDiagnosticLogs() {
  if (!ui_ || exit_ || ui_->file_dialog_open || ui_->diagnostic_export.valid()) return;
  ui_->file_dialog_open = true;
  for (const auto& window : {ui_->main, ui_->wall}) {
    window->set_feedback_exporting(true);
    window->set_feedback_status("");
    window->set_feedback_saved_path("");
    window->set_feedback_succeeded(false);
  }
  const auto filename = feedback::DiagnosticFileName();
  const auto title = localization::Literal("导出诊断日志", localization_language_index_);
  std::weak_ptr<void> lifetime = ui_->file_dialog_lifetime;
  auto finished = [this, lifetime](std::string path) {
    if (lifetime.expired()) return;
    ui_->file_dialog_open = false;
    if (exit_) return;
    if (path.empty()) {
      for (const auto& window : {ui_->main, ui_->wall}) window->set_feedback_exporting(false);
      return;
    }
    try {
      auto destination = PathFromUtf8(path);
      auto extension = destination.extension().string();
      std::transform(extension.begin(), extension.end(), extension.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      if (extension != ".zip") {
        destination += ".zip";
        path += ".zip";
        // The save dialog only confirms replacement of the original path.
        if (std::filesystem::exists(destination)) throw std::runtime_error("Destination exists");
      }
#ifdef __OHOS__
      // The folder picker cannot confirm replacement of an existing archive.
      if (std::filesystem::exists(destination)) throw std::runtime_error("Destination exists");
#endif
      ui_->diagnostic_saved_path = path;
      get_logger()->flush();
      std::optional<std::filesystem::path> host_logs;
#ifdef _WIN32
      if (managed_host_frontend_) {
        host_logs.emplace();
        if (local_host_ && local_host_->Connected()) {
          const auto directory = local_host_status_.values.value(
              "diagnostic_log_directory", std::string{});
          if (!directory.empty()) host_logs = PathFromUtf8(directory);
        }
      }
#endif
      ui_->diagnostic_export = std::async(std::launch::async,
          [logs = path_manager_->GetLogPath(), destination, host_logs] {
            return feedback::ExportDiagnostics(logs, logs, destination, CROSSDESK_VERSION,
                                               std::time(nullptr), host_logs);
          });
    } catch (...) {
      for (const auto& window : {ui_->main, ui_->wall}) {
        window->set_feedback_exporting(false);
        window->set_feedback_status(UiText(localization::Literal(
            "无法保存诊断包，请选择其他位置重试。", localization_language_index_)));
      }
    }
  };
#if defined(__APPLE__)
  SaveNativeFileDialog(title, filename, std::move(finished));
#elif defined(__OHOS__)
  const char* folder = tinyfd_selectFolderDialog(title.c_str(), "");
  finished(folder ? std::string(folder) + "/" + filename : "");
#else
  const char* filters[] = {"*.zip"};
  const char* path = tinyfd_saveFileDialog(title.c_str(), filename.c_str(), 1,
                                         filters, "ZIP archive");
  finished(path ? path : "");
#endif
}

void GuiApplication::PollDiagnosticExport() {
  if (!ui_->diagnostic_export.valid() ||
      ui_->diagnostic_export.wait_for(0ms) != std::future_status::ready) return;
  feedback::ExportResult result{feedback::ExportError::write_failed};
  try { result = ui_->diagnostic_export.get(); } catch (...) {}
  const char* message = "无法保存诊断包，请选择其他位置重试。";
  switch (result.error) {
    case feedback::ExportError::none:
      message = "诊断日志已导出，请将 ZIP 附到 GitHub Issue。"; break;
    case feedback::ExportError::no_logs:
      message = "没有找到可导出的日志。"; break;
    case feedback::ExportError::read_failed:
      message = "无法读取日志，请稍后重试。"; break;
    case feedback::ExportError::too_large:
      message = "日志文件过大，无法导出。"; break;
    case feedback::ExportError::write_failed: break;
  }
  const bool succeeded = result.error == feedback::ExportError::none;
  for (const auto& window : {ui_->main, ui_->wall}) {
    window->set_feedback_exporting(false);
    window->set_feedback_succeeded(succeeded);
    window->set_feedback_status(UiText(localization::Literal(message, localization_language_index_)));
    window->set_feedback_saved_path(UiText(succeeded ? ui_->diagnostic_saved_path : ""));
  }
}

bool GuiApplication::OpenUrl(const std::string& url) {
  return SDL_OpenURL(url.c_str());
}

void GuiApplication::SyncAudioPlayback() {
  const bool wall_open = ui_ && ui_->wall->window().is_visible();

  std::lock_guard delivery_lock(audio_delivery_mutex_);
  std::shared_lock lock(remote_sessions_mutex_);
  for (const auto& [id, props] : remote_sessions_) {
    const bool allowed = !props->closing_ &&
        props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
        props->audio_capture_button_pressed_ &&
        (props->stream_window_open_ || (wall_open && props->wall_managed_));
    if (props->audio_allowed_.exchange(allowed) != allowed)
      props->preview_needs_sync_ = true;
    if (!allowed) devices_.ClearAudio(id);
  }
}

void GuiApplication::ReleasePressedInput(bool preserve_local_ui) {
  {
    std::shared_lock lock(remote_sessions_mutex_);
    for (const auto& [_, session] : remote_sessions_) session->scroll_ = {};
  }
  ResetPointerMotion();
  keyboard_.ForceReleasePressedKeys();
  auto* view = FindStreamView(controlled_remote_id_);
  if (view && ui_->gallery_control_id.empty()) EndGameMouse(*view);
  ReleasePressedMouseButtons();
  if (view && ui_->gallery_control_id.empty()) {
    if (preserve_local_ui) view->window->invoke_reset_pressed_input();
    else view->window->invoke_reset_input_state();
  }
}

void GuiApplication::ReleasePressedMouseButtons(bool relative) {
  for (int button : ui_->pressed_mouse_buttons) {
    RemoteAction action{};
    action.type = ControlType::mouse;
    action.m.relative = relative;
    action.m.x = ui_->pointer_x;
    action.m.y = ui_->pointer_y;
    action.m.flag = button == 1   ? MouseFlag::left_up
                    : button == 2 ? MouseFlag::right_up
                                  : MouseFlag::middle_up;
    SendRemoteInput(action);
  }
  ui_->pressed_mouse_buttons.clear();
}

void GuiApplication::ReleaseControl(bool preserve_local_ui) {
  if (ui_->releasing_input) return;
  ui_->releasing_input = true;
  focus_on_stream_window_ = false;
  const auto gallery_target = ui_->gallery_control_id;
  devices_.StopKeyboardCapturer();
#if defined(__linux__) && !defined(__OHOS__)
  keyboard_.SetWaylandSurface(nullptr);
  devices_.SetXWaylandKeyboardWindow(0);
#endif
  ReleasePressedInput(preserve_local_ui);
  gallery_group_control_id_.clear();
  ui_->wall->set_gallery_group_controlling(false);
  ui_->wall->set_gallery_remote_cursor_shape(
      static_cast<int>(RemoteCursorShape::default_cursor));
  if (!ui_->gallery_control_id.empty()) {
    ui_->gallery_control_id.clear();
    ui_->wall->set_gallery_controlling(false);
  }
  if (auto props = FindRemoteSession(controlled_remote_id_)) {
    ++props->input_generation_;
    props->clipboard_focused_ = false;
    if (props->remote_id_ == gallery_target) {
      props->control_mouse_ = ui_->gallery_previous_mouse_control;
      props->enable_mouse_control_ = props->control_mouse_;
    }
  }
  controlled_remote_id_.clear();
  start_keyboard_capturer_ = false;
  SyncCaptureToolkitHotkeys();
  ui_->releasing_input = false;
}

void GuiApplication::ShowGalleryWindow() {
  if (!ui_) return;
  auto& window = ui_->wall->window();
  if (!window.is_visible()) {
    ReleaseControl();
    std::vector<std::shared_ptr<RemoteSession>> sessions;
    {
      std::shared_lock lock(remote_sessions_mutex_);
      for (const auto& [_, props] : remote_sessions_)
        if (props && !props->closing_) sessions.push_back(props);
    }
    for (const auto& props : sessions) MuteRemoteAudio(props);
    if (!ui_->gallery_shown) {
      ui_->gallery_window.BeginRestore();
      RestoreWindowGeometry(true, true);
      ui_->gallery_shown = true;
    }
    need_to_send_recent_connections_ = true;
    ui_->wall->show();
  }
  window.set_minimized(false);
#if defined(__APPLE__)
  ConfigureMainWindowChrome(window.appkit_view(), true);
  MacActivateWindow(window.appkit_view());
  ui_->gallery_native_titlebar_attempts = 30;
#elif defined(_WIN32)
  ConfigureWindowsWindowIcons(window.win32_hwnd());
  SetForegroundWindow(window.win32_hwnd());
#elif defined(__linux__) && !defined(__OHOS__)
  if (!ui_->x11_focus_display) ui_->x11_focus_display = XOpenDisplay(nullptr);
  X11ActivateWindow(ui_->x11_focus_display, std::string(ui_->wall->get_window_title()));
#endif
  ui_->gallery_synced = {};
  SyncGallery();
}

void GuiApplication::CloseGalleryWindow() {
  if (!ui_) return;
  if (ui_->wall->get_lan_open()) {
    ui_->wall->invoke_lan_cancel_connect();
    ui_->wall->set_lan_open(false);
  }
  ReleaseControl();
  // Snapshot all receivers, not just the current wall page/group. Include
  // requests without a live session so no queued work can reconnect on close.
  std::set<std::string> disconnect_ids;
  {
    std::shared_lock lock(remote_sessions_mutex_);
    for (const auto& [id, _] : remote_sessions_) disconnect_ids.insert(id);
  }
  for (const auto& [id, _] : pending_reconnects_) disconnect_ids.insert(id);
  for (const auto& operation : ui_->batch_operations)
    disconnect_ids.insert(operation.id);
  {
    std::lock_guard lock(pending_presence_probe_mutex_);
    if (!pending_presence_remote_id_.empty())
      disconnect_ids.insert(pending_presence_remote_id_);
  }
  // Reuse explicit disconnect: cancel retries, release input/media resources,
  // and queue peer teardown without waiting for the transport on the UI thread.
  for (const auto& id : disconnect_ids) DisconnectSession(id);
  need_to_rejoin_ = false;
  ui_->wall->invoke_reset_gallery_transient();
  ui_->wall->set_alias_open(false);
  ui_->wall->set_rename_group_open(false);
  ui_->wall->set_delete_open(false);
  ui_->wall->set_device_group_open(false);
  ui_->wall->set_self_host_settings_open(false);
  ui_->wall->set_settings_open(false);
  ui_->wall->set_about_open(false);
  ui_->wall->set_messages_open(false);
  ResetSettingsUi(true);
  ui_->gallery_requested_auth.clear();
  ui_->gallery_auth_id.clear();
  show_connection_status_window_ = false;
  SyncConnectionDialog();
  SyncWindowGeometry(true);
  ui_->gallery_transition.Cancel();
  ui_->wall->set_gallery_transitioning(false);
  ui_->window_saved = {};
  SaveGalleryWindowState();
#if defined(__APPLE__)
  // Restore application presentation options while the wall is hidden. Its
  // remembered fullscreen preference is applied again on the next open.
  if (IsGalleryWindowFullscreen()) {
    SetGalleryWindowFullscreen(false);
    ui_->gallery_window.BeginRestore();
  }
#endif
  ui_->wall->hide();
  ui_->gallery_synced = {};
  SyncGallery();
  SyncStreamWindows();
}

void GuiApplication::ToggleGalleryFullscreen() {
  if (!ui_ || !ui_->wall->window().is_visible() ||
      ui_->gallery_transition.Active()) return;
#if defined(__APPLE__)
  const bool fullscreen = IsGalleryWindowFullscreen();
#else
  const bool fullscreen = ui_->wall->window().is_fullscreen();
#endif
  const bool target = !(ui_->gallery_window.Restoring()
                            ? ui_->gallery_window.wall_fullscreen : fullscreen);
  ui_->gallery_transition.Begin(target, std::chrono::steady_clock::now());
  // Fullscreen only changes presentation. End held gestures before blocking
  // input, but retain the controlled session and its keyboard focus.
  if (!ui_->gallery_control_id.empty()) ReleasePressedInput();
  ui_->wall->set_gallery_transitioning(true);
  ui_->gallery_synced = {};
}

void GuiApplication::SaveGalleryWindowState() {
  if (ui_->wall->get_gallery_resizing() || ui_->connection_window.Restoring() ||
      (ui_->wall->window().is_visible() && ui_->gallery_window.Restoring()) ||
      ui_->gallery_transition.Active()) return;
  const auto now = std::chrono::steady_clock::now();
  if (now - ui_->window_saved > 1s || exit_) {
    const float scale = ui_->loaded_window_scale[1] > 0
        ? ui_->loaded_window_scale[1]
        : std::max(ui_->wall->window().scale_factor(), 1.0f);
    const float connection_scale = std::max(ui_->main->window().scale_factor(), 1.0f);
    nlohmann::json state{{"version", 2},
                         {"tile_width", ui_->wall->get_gallery_tile_width()},
                         {"focus_rail_height", ui_->wall->get_gallery_focus_rail_height()},
                         {"fullscreen", ui_->gallery_window.wall_fullscreen},
                         {"maximized", ui_->gallery_window.wall_maximized}};
    if (ui_->gallery_window.wall_size) {
      state["width"] = int(std::lround(ui_->gallery_window.wall_size->width));
      state["height"] = int(std::lround(ui_->gallery_window.wall_size->height));
    }
    if (ui_->gallery_window.wall_position) {
      state["wall_x"] = ui_->gallery_window.wall_position->x / scale;
      state["wall_y"] = ui_->gallery_window.wall_position->y / scale;
    }
    if (ui_->connection_window.connection_position) {
      state["connection_x"] =
          ui_->connection_window.connection_position->x / connection_scale;
      state["connection_y"] =
          ui_->connection_window.connection_position->y / connection_scale;
    }
    const auto text = state.dump();
    if (text != ui_->saved_window_signature &&
        gallery::WriteAtomically(std::filesystem::path(cache_path_) / "deskhub.json.window", text))
      ui_->saved_window_signature = text;
    ui_->window_saved = now;
  }
}

bool GuiApplication::AddGalleryDevice(const std::string& input,
                                      const std::string& password,
                                      const std::string& group,
                                      bool remember_password, bool direct) {
  const auto error = [this](const char* zh) {
    ui_->wall->set_gallery_notice(UiText(
        localization::Literal(zh, localization_language_index_).c_str()));
    return false;
  };
  auto updated = ui_->gallery;
  std::string id;
  if (direct) {
    if (!LanAvailable()) return error("IP 连接未就绪");
    try {
      id = updated.RegisterLanEndpoint(Trim(input));
    } catch (const std::exception& e) {
      ui_->wall->set_gallery_notice(
          ui_->wall->global<ui::LanStrings>().invoke_error_message(UiText(e.what())));
      return false;
    }
    if (!lan::ValidPassword(password))
      return error("访问密码必须为 6 位英文字母或数字，区分大小写。");
  } else {
    id = gallery::Workspace::NormalizeId(input);
    if (!gallery::Workspace::ValidId(id))
      return error("请输入有效的 9 位设备 ID");
    if (password.empty() || password.size() > 6 ||
        password.find_first_not_of(
            "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") !=
            std::string::npos)
      return error("请输入 1–6 位英文字母或数字密码");
    if (!signal_connected_ && !DetachedHostFrontend())
      return error("尚未连接服务器，请稍后重试");
  }
  using State = SlintUi::BatchOperation::State;
  for (const auto& operation : ui_->batch_operations)
    if (operation.id == id && operation.action == "connect" &&
        (operation.state == State::Queued || operation.state == State::Running))
      return error("该设备正在连接，请稍候");

  auto target_group = group;
  const auto validation = ui_->gallery.ResolveAssignmentGroup(
      target_group, ReservedGroupNames(localization_language_index_));
  if (const auto* message = GroupNameErrorMessage(validation)) return error(message);
  updated.Add(id, target_group);
  if (!updated.Save(ui_->gallery_path))
    return error("保存失败，请重试");
  ui_->gallery = std::move(updated);
  ui_->gallery_hidden_active_ids.erase(id);
  if (auto props = FindRemoteSession(id)) {
    props->wall_managed_ = true;
    MuteRemoteAudio(props);
  }
  for (auto& operation : ui_->batch_operations)
    if (operation.id == id && operation.action == "connect" &&
        operation.state == State::AwaitingPassword)
      operation.state = State::Finished;
  SlintUi::BatchOperation operation;
  operation.id = id;
  operation.action = "connect";
  operation.password = password;
  operation.remember_password = remember_password;
  ui_->batch_operations.push_back(std::move(operation));
  if (!direct) ui_->gallery_requested_auth = id;
  ui_->gallery_focus.clear();
  ui_->wall->set_gallery_group_index(0);
  const auto ids = ui_->gallery.Ids();
  ui_->gallery.page = (std::find(ids.begin(), ids.end(), id) - ids.begin()) /
                      ui_->gallery.capacity;
  ui_->gallery_synced = {};
  ui_->wall->set_gallery_notice("");
  return true;
}

bool GuiApplication::ImportGalleryRecent(const std::string& input_group) {
  auto updated = ui_->gallery;
  std::vector<std::string> ids;
  for (size_t i = 0; i < ui_->gallery_recent_model->row_count(); ++i) {
    const auto device = ui_->gallery_recent_model->row_data(i);
    if (device && device->selected && !device->added &&
        !ui_->gallery.Contains(std::string(device->id))) {
      if (device->endpoint.empty()) {
        ids.emplace_back(device->id);
      } else {
        try {
          ids.push_back(updated.RegisterLanEndpoint(std::string(device->endpoint)));
        } catch (const std::exception& e) {
          ui_->wall->set_gallery_notice(
              ui_->wall->global<ui::LanStrings>().invoke_error_message(UiText(e.what())));
          return false;
        }
      }
    }
  }
  if (ids.empty()) return false;
  auto group = input_group;
  const auto validation = ui_->gallery.ResolveAssignmentGroup(
      group, ReservedGroupNames(localization_language_index_));
  if (const auto* message = GroupNameErrorMessage(validation)) {
    ui_->wall->set_gallery_notice(
        UiText(localization::Literal(message, localization_language_index_)));
    return false;
  }
  updated.AddMany(ids, group);
  if (!updated.Save(ui_->gallery_path)) {
    ui_->wall->set_gallery_notice(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  ui_->gallery = std::move(updated);
  // Import only membership. Existing recent credentials remain in their own
  // store and are looked up by the normal connect action when requested.
  for (const auto& id : ids) {
    ui_->gallery_hidden_active_ids.erase(id);
    if (auto props = FindRemoteSession(id)) {
      props->wall_managed_ = true;
      MuteRemoteAudio(props);
    }
  }
  ui_->gallery_focus.clear();
  ui_->gallery.selected.clear();
  ui_->wall->set_gallery_batch(false);
  const int group_index = group.empty() ? 0 :
      int(std::find(ui_->gallery.groups.begin(), ui_->gallery.groups.end(), group) -
          ui_->gallery.groups.begin()) + 1;
  ui_->wall->set_gallery_group_index(group_index);
  const auto visible = ui_->gallery.Ids(group);
  ui_->gallery.page = (std::find(visible.begin(), visible.end(), ids.front()) -
                      visible.begin()) / ui_->gallery.capacity;
  ui_->gallery_synced = {};
  ui_->wall->set_gallery_notice("");
  return true;
}

void GuiApplication::DeviceGroupAction(const std::string& action,
                                      const std::string& value,
                                      bool gallery_window) {
  auto& editor = ui_->group_editors[gallery_window];
  auto& main = ui_->Window(gallery_window);
  main->set_device_group_error("");
  if (action == "close") {
    editor.id.clear();
    editor.options->set_vector({});
  } else if (action == "open") {
    editor.id = value;
    std::vector<ui::DeviceGroupOption> options;
    options.push_back({"", true});
    for (const auto& name : ui_->gallery.groups) {
      const bool selected = std::any_of(
          ui_->gallery.members.begin(), ui_->gallery.members.end(),
          [&](const auto& m) { return m.id == value && m.group == name; });
      options.push_back({UiText(name), selected});
      if (selected) options.front().selected = false;
    }
    editor.options->set_vector(options);
    main->set_device_group_options(editor.options);
  } else if (action == "toggle" && !editor.id.empty()) {
    bool grouped = false;
    for (size_t i = 1; i < editor.options->row_count(); ++i) {
      auto option = *editor.options->row_data(i);
      if (value.empty()) option.selected = false;
      else if (std::string(option.name) == value) option.selected = !option.selected;
      grouped |= option.selected;
      editor.options->set_row_data(i, option);
    }
    editor.options->set_row_data(0, {"", !grouped});
    if (value.empty()) main->set_device_group_new_name("");
  }
}

bool GuiApplication::SaveDeviceGroups(const std::string& new_group,
                                      bool gallery_window) {
  auto& editor = ui_->group_editors[gallery_window];
  auto& main = ui_->Window(gallery_window);
  const auto& id = editor.id;
  if (!gallery::Workspace::ValidMemberId(id)) return false;
  std::vector<std::string> names;
  for (size_t i = 0; i < editor.options->row_count(); ++i) {
    const auto option = *editor.options->row_data(i);
    if (option.selected && !option.name.empty()) names.emplace_back(option.name);
  }
  auto name = new_group;
  const auto validation = ui_->gallery.ResolveAssignmentGroup(
      name, ReservedGroupNames(localization_language_index_));
  if (const auto* message = GroupNameErrorMessage(validation)) {
    main->set_device_group_error(
        UiText(localization::Literal(message, localization_language_index_)));
    return false;
  }
  if (!name.empty()) names.push_back(name);

  auto updated = ui_->gallery;
  if (!updated.SetGroups(id, names) || !updated.Save(ui_->gallery_path)) {
    main->set_device_group_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  // Removing an empty group shifts indices. Retain the filter by name instead
  // of accidentally switching to a different group at the old index.
  const int index = ui_->wall->get_gallery_group_index();
  const auto current = index > 0 && index <= int(ui_->gallery.groups.size())
                           ? ui_->gallery.groups[index - 1] : std::string{};
  ui_->gallery = std::move(updated);
  const auto found = std::find(ui_->gallery.groups.begin(),
                               ui_->gallery.groups.end(), current);
  ui_->wall->set_gallery_group_index(
      found == ui_->gallery.groups.end() ? 0
      : int(found - ui_->gallery.groups.begin()) + 1);
  // Group edits never enroll or unhide a device, or take ownership of an
  // existing session. Only the explicit wall-add actions do that.
  ui_->gallery_synced = {};
  main->set_device_group_error("");
  SyncMainWindow();
  SyncGallery();
  return true;
}

bool GuiApplication::RenameGroup(const std::string& old_name,
                                 const std::string& new_name,
                                 bool gallery_window) {
  auto& window = ui_->Window(gallery_window);
  const auto fail = [&](const char* key) {
    window->set_rename_group_error(
        UiText(localization::Literal(key, localization_language_index_)));
    return false;
  };
  const auto trimmed = gallery::Workspace::TrimGroupName(new_name);
  if ((new_name == old_name || trimmed == old_name) && ui_->gallery.HasGroup(old_name)) {
    window->set_rename_group_error("");
    return true;
  }
  const auto validation = ui_->gallery.ValidateRenameGroup(
      old_name, new_name, ReservedGroupNames(localization_language_index_));
  if (const auto* message = GroupNameErrorMessage(validation)) return fail(message);

  auto updated = ui_->gallery;
  if (!updated.RenameGroup(old_name, trimmed) ||
      !updated.Save(ui_->gallery_path)) {
    return fail("保存失败，请重试");
  }

  const int wall_index = ui_->wall->get_gallery_group_index();
  std::string wall_group =
      wall_index > 0 && wall_index <= int(ui_->gallery.groups.size())
          ? ui_->gallery.groups[wall_index - 1]
          : std::string{};
  if (wall_group == old_name) wall_group = trimmed;

  ui_->gallery = std::move(updated);
  if (wall_group.empty()) {
    ui_->wall->set_gallery_group_index(0);
  } else {
    const auto found = std::find(ui_->gallery.groups.begin(),
                                 ui_->gallery.groups.end(), wall_group);
    ui_->wall->set_gallery_group_index(
        found == ui_->gallery.groups.end()
            ? 0
            : int(found - ui_->gallery.groups.begin()) + 1);
  }
  if (ui_->recent_group_filter == old_name)
    ui_->recent_group_filter = trimmed;
  if (std::string(ui_->wall->get_gallery_import_group()) == old_name)
    ui_->wall->set_gallery_import_group(UiText(trimmed));

  // Keep any open device group dialogs in both windows synchronized in place.
  for (auto& editor : ui_->group_editors) {
    for (size_t row = 1; row < editor.options->row_count(); ++row) {
      auto option = *editor.options->row_data(row);
      if (std::string(option.name) == old_name) {
        option.name = UiText(trimmed);
        editor.options->set_row_data(row, option);
      }
    }
  }
  window->set_rename_group_error("");
  ui_->gallery_synced = {};
  SyncMainWindow();
  SyncGallery();
  return true;
}

bool GuiApplication::DeleteGroup(const std::string& name) {
  auto updated = ui_->gallery;
  if (!updated.DeleteGroup(name)) return true;
  if (!updated.Save(ui_->gallery_path)) return false;

  const auto removed = std::find(ui_->gallery.groups.begin(), ui_->gallery.groups.end(), name);
  const int removed_index = int(removed - ui_->gallery.groups.begin()) + 1;
  const int selected = ui_->wall->get_gallery_group_index();
  ui_->gallery = std::move(updated);
  if (selected == removed_index) ui_->wall->set_gallery_group_index(0);
  else if (selected > removed_index) ui_->wall->set_gallery_group_index(selected - 1);
  if (ui_->recent_group_filter == name) ui_->recent_group_filter.reset();

  // A device editor can still be open in the other window.
  for (auto& editor : ui_->group_editors) {
    if (editor.options->row_count() == 0) continue;
    std::vector<ui::DeviceGroupOption> options;
    for (size_t row = 0; row < editor.options->row_count(); ++row) {
      auto option = *editor.options->row_data(row);
      if (std::string(option.name) != name) options.push_back(option);
    }
    options.front().selected = std::none_of(options.begin() + 1, options.end(),
        [](const auto& option) { return option.selected; });
    editor.options->set_vector(options);
  }
  ui_->gallery_synced = {};
  SyncMainWindow();
  SyncGallery();
  return true;
}

void GuiApplication::GalleryAction(const std::string& action,
                                   const std::string& value,
                                   bool gallery_window) {
  using OperationState = SlintUi::BatchOperation::State;
  auto& wall = ui_->gallery;
  ui_->gallery_synced = {};
  if (action == "settings-open") {
    ReleaseControl();
    ResetSettingsUi(gallery_window);
    return;
  }
  if (action == "network-open") {
    ReleaseControl();
    ui_->gallery_network_synced = {};
    return;
  }
  const auto tr = [this](const char* zh) {
    return UiText(localization::Literal(zh, localization_language_index_).c_str());
  };
  if (action == "recent-open") {
    ReleaseControl();
    need_to_send_recent_connections_ = true;
    ui_->wall->set_gallery_notice("");
    const int group_index = ui_->wall->get_gallery_group_index();
    ui_->wall->set_gallery_import_group(UiText(
        group_index > 0 && group_index <= int(wall.groups.size())
            ? wall.groups[group_index - 1] : ""));
    std::vector<ui::GalleryRecentDevice> devices;
    std::set<std::string> seen;
    int available = 0;
    for (const auto& [_, recent] : recent_connections_) {
      if (!recent.controller_id.empty()) continue;
      const bool direct = !recent.lan.address.empty();
      const auto id = direct ? Thumbnail::LanRecordId(recent.lan.address, recent.lan.port)
                             : recent.remote_id;
      if (!gallery::Workspace::ValidMemberId(id) || !seen.insert(id).second) continue;
      ui::GalleryRecentDevice device{};
      device.id = UiText(id);
      if (direct) device.endpoint = UiText(lan::FormatEndpoint(recent.lan.address, recent.lan.port));
      device.name = UiText(settings_.RecentConnectionDisplayName(recent));
      device.online = !direct && device_presence_cache_.IsOnline(id);
      device.added = wall.Contains(id);
      device.selected = device.added;
      if (!device.added) ++available;
      devices.push_back(std::move(device));
    }
    ui_->gallery_recent_model->set_vector(std::move(devices));
    ui_->wall->set_gallery_recent_devices(ui_->gallery_recent_model);
    ui_->wall->set_gallery_recent_selected(0);
    ui_->wall->set_gallery_recent_available(available);
    return;
  }
  if (action == "recent-close") {
    ui_->gallery_recent_model->set_vector({});
    ui_->wall->set_gallery_recent_selected(0);
    ui_->wall->set_gallery_recent_available(0);
    ui_->wall->set_gallery_notice("");
    return;
  }
  if (action == "recent-select" || action == "recent-all") {
    const bool select_all = ui_->wall->get_gallery_recent_selected() <
                           ui_->wall->get_gallery_recent_available();
    int count = 0;
    for (size_t i = 0; i < ui_->gallery_recent_model->row_count(); ++i) {
      auto device = *ui_->gallery_recent_model->row_data(i);
      if (device.added) continue;
      if (action == "recent-all" || std::string(device.id) == value) {
        device.selected = action == "recent-all" ? select_all : !device.selected;
        ui_->gallery_recent_model->set_row_data(i, device);
      }
      if (device.selected) ++count;
    }
    ui_->wall->set_gallery_recent_selected(count);
    return;
  }
  if (action == "add-open") {
    ui_->wall->set_gallery_notice("");
    return;
  } else if (action == "group") {
    ReleaseControl();
    wall.page = 0;
    wall.selected.clear();
    ui_->gallery_focus.clear();
    ui_->gallery_auto_control_pending = false;
  } else if (action == "selection" || action == "view-mode") {
    ReleaseControl();
    wall.selected.clear();
    ui_->gallery_focus.clear();
    ui_->gallery_auto_control_pending = false;
  } else if (action == "select") {
    if (!wall.selected.erase(value)) wall.selected.insert(value);
  } else if (action == "all-select") {
    wall.ToggleSelectAll(ui_->gallery_ids);
  } else if (action == "page") {
    ReleaseControl();
    wall.page += value == "next" ? 1 : -1;
    ui_->gallery_focus.clear();
    ui_->gallery_auto_control_pending = false;
  } else if (action == "focus") {
    ReleaseControl();
    ui_->gallery_focus = value;
    ui_->gallery_auto_control_pending = !value.empty();
    if (!value.empty() && TryStartGalleryControl(value, false)) {
      ui_->gallery_auto_control_pending = false;
    }
  } else if (action == "group-release") {
    // Flush releases to the old group before returning to single-device input.
    ReleasePressedInput();
    gallery_group_control_id_.clear();
    ui_->wall->set_gallery_group_controlling(false);
  } else if (action == "control" || action == "group-control") {
    ui_->gallery_auto_control_pending = false;
    TryStartGalleryControl(value, action == "group-control");
  } else if (action == "remove") {
    ReleaseControl();
    auto updated = wall;
    const int group_index = ui_->wall->get_gallery_group_index();
    const std::string group =
        group_index > 0 && group_index <= int(wall.groups.size())
            ? wall.groups[group_index - 1]
            : "";
    updated.Remove(value, group);
    if (updated.Save(ui_->gallery_path)) {
      wall = std::move(updated);
      const auto retained =
          std::find(wall.groups.begin(), wall.groups.end(), group);
      ui_->wall->set_gallery_group_index(
          retained == wall.groups.end() ? 0
          : int(retained - wall.groups.begin()) + 1);
      // Only removing from All devices hides an active session. Removing a
      // group assignment still leaves the device enrolled in the wall.
      if (group.empty()) {
        ui_->gallery_hidden_active_ids.insert(value);
        if (auto props = FindRemoteSession(value);
            props && !props->stream_window_open_) {
          DisconnectSession(value);
        }
      }
      ui_->gallery_focus.clear();
    }
  } else if (action == "release") {
    ui_->gallery_auto_control_pending = false;
    ReleaseControl();
  } else if (action == "connect" || action == "disconnect" || action == "mute" ||
             action == "unmute" || action == "file") {
    std::vector<std::string> ids;
    if (!value.empty())
      ids.push_back(value);
    else
      for (const auto& id : ui_->gallery_ids)
        if (wall.selected.count(id)) ids.push_back(id);
    if (ids.empty()) return;
    if (action == "mute" || action == "unmute") {
      for (const auto& id : ids) {
        if (auto props = FindRemoteSession(id);
            props && !props->closing_ &&
            props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
          if (action == "mute") {
            MuteRemoteAudio(props);
          } else {
            UnmuteRemoteAudio(props);
          }
        }
      }
      SyncGallery();
      return;
    }
    if (action == "connect" && gallery::Workspace::ValidId(value))
      ui_->gallery_requested_auth = value;
    ReleaseControl();
    if (action == "disconnect") {
      // Disconnect must not wait for long-running file transfers to finish.
      for (const auto& id : ids) DisconnectSession(id);
      SyncGallery();
      return;
    }
    // Capture the selection before the asynchronous file picker opens.
    const auto enqueue = [this, ids, action, value](const std::string& file) {
      RemoteSession::FileTransferInfo queued_file;
      if (action == "file") {
        queued_file.file_path = PathFromUtf8(file);
        const auto name = queued_file.file_path.filename().u8string();
        queued_file.file_name.assign(name.begin(), name.end());
        std::error_code ec;
        if (std::filesystem::is_regular_file(queued_file.file_path, ec)) {
          const auto size = std::filesystem::file_size(queued_file.file_path, ec);
          if (!ec) queued_file.file_size = size;
        } else {
          queued_file.status = RemoteSession::FileTransferStatus::Failed;
        }
        if (ec) queued_file.status = RemoteSession::FileTransferStatus::Failed;
      }
      for (const auto& id : ids) {
        if (action == "connect" && !value.empty()) {
          if (auto props = FindRemoteSession(id);
              props && props->connection_auth_.Get().password_required) {
            ui_->gallery_auth_id = id;
            show_connection_status_window_ = true;
          }
        }
        const bool pending =
            std::any_of(ui_->batch_operations.begin(),
                        ui_->batch_operations.end(), [&](const auto& t) {
                          return t.id == id && t.action == action &&
                                 (t.state == OperationState::Queued ||
                                  t.state == OperationState::Running ||
                                  t.state == OperationState::AwaitingPassword);
                        });
        // Repeated file selections are distinct transfers, even to a busy peer.
        if (pending && action != "file") continue;
        SlintUi::BatchOperation operation;
        operation.id = id;
        operation.action = action;
        operation.file = file;
        if (action == "file") {
          operation.file_id = file_transfer::Session::NextFileId();
          auto& notification = ui_->transfer_notifications[operation.file_id];
          notification.info = queued_file;
          notification.info.file_id = operation.file_id;
          notification.info.remote_id = id;
          if (queued_file.status == RemoteSession::FileTransferStatus::Failed)
            operation.state = OperationState::Finished;
        }
        ui_->batch_operations.push_back(std::move(operation));
      }
      SyncGallery();
    };
    if (action == "file") {
      OpenFileDialog(std::string(tr("选择分发文件")),
          [enqueue](std::string file) {
            if (!file.empty()) enqueue(file);
          });
    } else {
      enqueue({});
    }
    return;
  }
  SyncGallery();
}

void GuiApplication::RestoreWindowGeometry(bool before_show,
                                           bool gallery_window) {
  if (!ui_) return;
  auto& placement = gallery_window ? ui_->gallery_window : ui_->connection_window;
  if (!placement.RestoringNormal()) return;
  auto& component = ui_->Window(gallery_window);
  auto& window = component->window();
  const auto current_size = window.size();
  const bool wall_mode = gallery_window;
  const float compact_width = component->get_minimum_window_width();
  const float compact_height = component->get_minimum_window_height();
  if (!before_show && ui_->loaded_window_scale[gallery_window] > 0) {
    const float ratio = window.scale_factor() / ui_->loaded_window_scale[gallery_window];
    if (placement.wall_position) {
      placement.wall_position->x *= ratio;
      placement.wall_position->y *= ratio;
    }
    if (placement.connection_position) {
      placement.connection_position->x *= ratio;
      placement.connection_position->y *= ratio;
    }
    ui_->loaded_window_scale[gallery_window] = 0;
  }
  auto target_size = placement.RestoreSize(wall_mode, window.scale_factor(),
                                         compact_height, compact_width);
  const auto& position = gallery_window
                             ? placement.wall_position
                             : placement.connection_position;
  auto restore_position = position;
  if (position) {
    auto safe_position = *position;
    // Clamp the requested geometry, never a stale size read immediately
    // after set_size while the compositor is still applying constraints.
    auto safe_size = target_size;
    SDL_Rect available{};
    int display_count = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&display_count);
    bool found = false;
    for (int i = 0; displays && i < display_count; ++i) {
      SDL_Rect bounds{};
      if (!SDL_GetDisplayUsableBounds(displays[i], &bounds)) continue;
#if defined(__APPLE__)
      const float scale = window.scale_factor();
      bounds.x *= scale;
      bounds.y *= scale;
      bounds.w *= scale;
      bounds.h *= scale;
#endif
      if (i == 0) available = bounds;
      if (position->x < bounds.x + bounds.w - 60 &&
          position->x + int(safe_size.width) > bounds.x + 60 &&
          position->y >= bounds.y && position->y < bounds.y + bounds.h - 60) {
        available = bounds;
        found = true;
        break;
      }
    }
    SDL_free(displays);
    // Preserve a reachable window's anchor, including intentional edge
    // placement. Only recover coordinates when its display is unavailable.
    if (!found && available.w > 0 && available.h > 0) {
      const auto margin = uint32_t(32 * window.scale_factor());
      const auto minimum = placement.RestoreSize(false, window.scale_factor(),
                                               compact_height, compact_width);
      safe_size.width = std::max(minimum.width,
          std::min(safe_size.width, uint32_t(available.w)));
      safe_size.height = std::max(minimum.height, std::min(
          safe_size.height, uint32_t(std::max(1, available.h - int(margin)))));
      safe_position.x = std::clamp(
          safe_position.x, available.x,
          available.x + std::max(0, available.w - int(safe_size.width)));
      safe_position.y = std::clamp(
          safe_position.y, available.y,
          available.y +
              std::max(0, available.h - int(safe_size.height) - int(margin)));
      if (wall_mode) target_size = safe_size;
    }
    restore_position = safe_position;
  }
  if (before_show) {
    float initial_y_offset = 0;
#if defined(__APPLE__)
    initial_y_offset = MainWindowInitialPositionYOffset();
#endif
    placement.PrepareForShow(window, wall_mode, target_size, restore_position,
                            initial_y_offset);
    return;
  }
  const bool normal_restored = placement.NormalSizeRestored(current_size, target_size);
  if (!normal_restored) window.set_size(target_size);
  if (restore_position) window.set_position(*restore_position);
  if (normal_restored && wall_mode) {
    if (placement.wall_maximized &&
        !placement.wall_fullscreen) {
#if defined(__APPLE__)
      MaximizeGalleryWindowWithoutAnimation();
#else
      window.set_maximized(true);
#endif
    }
    if (placement.wall_fullscreen) {
#if defined(__APPLE__)
      ConfigureMainWindowChrome(window.appkit_view(), true);
      SetGalleryWindowFullscreen(true);
#else
      window.set_fullscreen(true);
#endif
    }
  }
}

void GuiApplication::SyncWindowGeometry(bool gallery_window) {
  auto& component = ui_->Window(gallery_window);
  auto& window = component->window();
  if (!window.is_visible() || window.is_minimized()) return;
  const auto current_size = window.size();
  auto& placement = gallery_window ? ui_->gallery_window : ui_->connection_window;
  const bool wall_mode = gallery_window;
  const bool transitioning = gallery_window && ui_->gallery_transition.Active();
  const float compact_width = component->get_minimum_window_width();
  const float compact_height = component->get_minimum_window_height();
#if defined(__APPLE__)
  const bool fullscreen = gallery_window && IsGalleryWindowFullscreen();
  const bool maximized = gallery_window && IsGalleryWindowMaximized();
#else
  const bool fullscreen = window.is_fullscreen();
  const bool maximized = window.is_maximized();
#endif
  if (!transitioning && placement.RecoverSizeMismatch(wall_mode, window.position(), current_size,
                                 window.scale_factor(), window.is_visible(),
                                 window.is_minimized(), fullscreen, maximized,
                                 compact_height, compact_width)) {
    ui_->restore_ticks[gallery_window] = 0;
    const auto target = placement.RestoreSize(wall_mode, window.scale_factor(),
                                               compact_height, compact_width);
    LOG_WARN("DeskHub window size mismatch: wall={} client={}x{} scale={}; restoring={}x{}",
             wall_mode, current_size.width, current_size.height,
             window.scale_factor(), target.width, target.height);
  }
  if (placement.Restoring() && ++ui_->restore_ticks[gallery_window] == 120) {
    const auto target = placement.RestoreSize(wall_mode, window.scale_factor(),
                                            compact_height, compact_width);
    LOG_WARN("DeskHub window restore delayed: wall={} client={}x{} target={}x{} scale={} fullscreen={} maximized={}",
             wall_mode, current_size.width, current_size.height, target.width,
             target.height, window.scale_factor(), fullscreen, maximized);
  }
  if (placement.RestoringNormal()) {
    RestoreWindowGeometry(false, gallery_window);
  } else if (placement.Restoring()) {
    if (placement.FinishRestore(wall_mode, current_size, fullscreen, maximized))
      LOG_INFO("DeskHub window restored: {}; client={}x{} scale={} fullscreen={} maximized={}",
               wall_mode ? "wall" : "connection", current_size.width,
               current_size.height, window.scale_factor(), fullscreen, maximized);
  } else if (window.is_visible() && !window.is_minimized() && !transitioning) {
    placement.Observe(wall_mode, window.position(), current_size, window.scale_factor(),
                      fullscreen, maximized, compact_height, compact_width);
  }
}

void GuiApplication::SyncGallery() {
  using OperationState = SlintUi::BatchOperation::State;
  if (!ui_) return;
  SyncAudioPlayback();
  SyncWindowGeometry(false);
  SyncWindowGeometry(true);
  auto& window = ui_->wall->window();
  const auto current_size = window.size();
  if (ui_->observed_gallery_size &&
      (current_size.width != ui_->observed_gallery_size->width ||
       current_size.height != ui_->observed_gallery_size->height)) {
    if (!ui_->gallery_control_id.empty() && !ui_->gallery_transition.Active())
      ReleaseControl();
    // Native resize can redraw before the usual 200ms preview refresh.
    ui_->gallery_synced = {};
  }
  ui_->observed_gallery_size = current_size;
  const bool wall_mode = window.is_visible();
  const bool visible = wall_mode && !window.is_minimized();
  auto& placement = ui_->gallery_window;
  auto& transition = ui_->gallery_transition;
  if (!visible) transition.Cancel();
#if defined(__APPLE__)
  const bool fullscreen = IsGalleryWindowFullscreen();
#else
  const bool fullscreen = window.is_fullscreen();
#endif
  // Apply publishes the requested layout once. A resize notification can
  // still describe the old native state while the fullscreen switch is pending.
  if (wall_mode && !placement.Restoring() && !transition.Active() &&
      fullscreen != ui_->wall->get_gallery_fullscreen()) {
    ReleaseControl();
    ui_->wall->set_gallery_fullscreen(fullscreen);
  }
  const bool use_remote_cursor = config_center_->UseRemoteCursor();
  auto cursor_shape = RemoteCursorShape::default_cursor;
  bool cursor_suppressed = false;
  if (!ui_->gallery_control_id.empty()) {
    // Only the selected control source owns the wall cursor, including group
    // control. Followers can report different shapes without replacing it.
    auto controlled = FindRemoteSession(ui_->gallery_control_id);
    if (!visible || !controlled || controlled->closing_ ||
        controlled->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
      ReleaseControl();
    } else {
      HostPlatform platform;
      {
        std::lock_guard lock(controlled->remote_version_mutex_);
        platform = controlled->remote_platform_;
      }
      std::lock_guard lock(controlled->remote_cursor_state_mutex_);
      if (controlled->remote_cursor_state_received_) {
        cursor_suppressed =
            controlled->remote_cursor_state_.render_mode == CursorRenderMode::embedded;
        if (use_remote_cursor && !cursor_suppressed)
          cursor_shape = controlled->cursor_presentation_.Resolve(SDL_GetTicks(), platform);
      }
    }
  }
  ui_->wall->set_gallery_use_remote_cursor(use_remote_cursor);
  ui_->wall->set_gallery_remote_cursor_suppressed(cursor_suppressed);
  ui_->wall->set_gallery_remote_cursor_shape(static_cast<int>(cursor_shape));
  const auto now = std::chrono::steady_clock::now();
  const float scale = window.scale_factor();
  // A native fullscreen exit can briefly report an icon-sized client. Keep
  // normal geometry recovery out of the transition until that size settles.
  const bool undersized_normal =
      transition.Active() && !fullscreen && !window.is_maximized() &&
      gallery::WindowState::IsUndersized(current_size, scale,
          ui_->wall->get_minimum_window_height(), ui_->wall->get_minimum_window_width());
  const bool size_valid = current_size.width && current_size.height && !undersized_normal;
  const auto action = transition.Advance(now, current_size.width, current_size.height,
                                         scale, fullscreen, placement.Restoring(), size_valid);
  if (action == gallery::FullscreenTransition::Action::Apply) {
    // Keep previews visible while native resizing and the gallery model catch
    // up. Only input and geometry persistence wait for the window to settle.
    ui_->wall->set_gallery_fullscreen(transition.Target());
#if defined(__APPLE__)
    if (!SetGalleryWindowFullscreen(transition.Target())) {
      ui_->wall->set_gallery_fullscreen(fullscreen);
      transition.Cancel();
    } else
#else
    window.set_fullscreen(transition.Target());
#endif
    {
      placement.wall_fullscreen = transition.Target();
    }
    ui_->gallery_synced = {};
  } else if (action == gallery::FullscreenTransition::Action::TimedOut) {
    LOG_WARN("DeskHub fullscreen transition timed out: target={} fullscreen={} client={}x{} scale={}",
             transition.Target(), fullscreen, current_size.width, current_size.height, scale);
    if (!transition.Target() && undersized_normal && !placement.Restoring()) {
      // Recover with the last valid normal position as well as its size.
      placement.wall_fullscreen = false;
      placement.wall_maximized = false;
      placement.BeginRestore();
      ui_->restore_ticks[true] = 0;
    }
  }
  ui_->wall->set_gallery_transitioning(transition.Active());
  if (!transition.Active() && now - ui_->gallery_synced <
      (visible ? 16ms : 200ms))
    return;
  ui_->gallery_synced = now;
  // Track every group, including devices that have never connected, without
  // replacing the recent-device subscription or starting an interactive probe.
  auto presence_ids = ui_->gallery.Ids();
  if (public_account_ && public_account_->IsSignedIn() && config_center_) {
    const auto [is_sh, sh, sp] = GetSignalServerSettings(*config_center_);
    (void)is_sh;
    const int cur_port = (sp > 0 && sp <= 65535)
                             ? sp
                             : (sh == kOfficialPublicSignalHost ? 443 : 9099);
    for (const auto& d : public_account_->CloudDevices()) {
      if (!sh.empty() && d.signal_host == sh && d.signal_port == cur_port &&
          gallery::Workspace::ValidId(d.peer_id)) {
        if (std::find(presence_ids.begin(), presence_ids.end(), d.peer_id) ==
            presence_ids.end()) {
          presence_ids.push_back(d.peer_id);
        }
      }
    }
  }
  std::erase_if(presence_ids, [](const auto& id) { return !gallery::Workspace::ValidId(id); });
  if (gallery_presence_ids_ != presence_ids) {
    gallery_presence_ids_ = presence_ids;
    need_to_send_recent_connections_ = true;
  }
  if (ui_->wall->get_gallery_importing()) {
    // Keep the picker selection and ordering stable when presence changes.
    int available = 0, selected = 0;
    for (size_t i = 0; i < ui_->gallery_recent_model->row_count(); ++i) {
      auto device = *ui_->gallery_recent_model->row_data(i);
      const auto props = device.endpoint.empty() ? nullptr : FindRemoteSession(std::string(device.id));
      const bool online = device.endpoint.empty()
          ? device_presence_cache_.IsOnline(std::string(device.id))
          : props && props->connection_status_ == MiniRtcConnectionConnected && !props->closing_;
      const bool added = ui_->gallery.Contains(std::string(device.id));
      if (device.online != online || device.added != added) {
        device.online = online;
        if (device.added != added) device.selected = added;
        device.added = added;
        ui_->gallery_recent_model->set_row_data(i, device);
      }
      if (!device.added) {
        ++available;
        if (device.selected) ++selected;
      }
    }
    ui_->wall->set_gallery_recent_available(available);
    ui_->wall->set_gallery_recent_selected(selected);
  }
  const auto tr = [this](const char* zh) -> std::string {
    return localization::Literal(zh, localization_language_index_).c_str();
  };
  const auto endpoint = [this](const std::string& id, const std::shared_ptr<RemoteSession>& props) {
    const auto found = ui_->gallery.lan_endpoints.find(id);
    if (found != ui_->gallery.lan_endpoints.end()) return found->second;
    if (props && props->lan_session_) {
      const auto& target = props->lan_session_->target;
      return lan::FormatEndpoint(target.address, target.port);
    }
    return std::string{};
  };
  const auto name = [this, &endpoint](const std::string& id) {
    for (const auto& [_, recent] : recent_connections_)
      if (recent.remote_id == id)
        return settings_.RecentConnectionDisplayName(recent);
    Thumbnail::RecentConnection device{};
    device.remote_id = id;
    const auto props = FindRemoteSession(id);
    if (props) {
      std::lock_guard lock(props->remote_version_mutex_);
      device.remote_host_name = props->remote_host_name_;
    }
    const auto label = settings_.RecentConnectionDisplayName(device);
    return label == id && Thumbnail::IsLanRecordId(id) ? endpoint(id, props) : label;
  };
  if (visible && ui_->wall->get_gallery_network_open() &&
      now - ui_->gallery_network_synced >= 1s) {
    ui_->gallery_network_synced = now;
    // This list follows live connections, independently of the wall's current
    // group and page. Never show saved, queued or still-connecting devices.
    std::vector<std::string> connected_ids;
    {
      std::shared_lock lock(remote_sessions_mutex_);
      for (const auto& [id, props] : remote_sessions_)
        if (props && !props->closing_ &&
            props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected)
          connected_ids.push_back(id);
    }
    std::sort(connected_ids.begin(), connected_ids.end());
    std::vector<ui::GalleryNetworkDevice> devices;
    for (const auto& id : connected_ids) {
      const auto props = FindRemoteSession(id);
      if (!props || props->closing_ ||
          props->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected)
        continue;
      ui::GalleryNetworkDevice device{};
      device.name = UiText(name(props->DeviceRecordId()));
      device.id = UiText(props->lan_session_ ? endpoint(props->DeviceRecordId(), props)
                                             : FormatPeerId(id.c_str()));
      const auto mode = props->lan_session_ ? MiniRtcTraversalP2P : props->traversal_mode_.load();
      const auto stats = props->net_traffic_stats_.Load();
      const auto is_private_ip = [](std::string_view ep) {
        if (ep.empty()) return false;
        std::string_view host = ep;
        if (host.front() == '[') {
          const auto close = host.find(']');
          if (close == std::string_view::npos) return false;
          host = host.substr(1, close - 1);
        } else {
          const auto colon = host.rfind(':');
          if (colon != std::string_view::npos && host.find(':') == colon)
            host = host.substr(0, colon);
        }
        if (host.rfind("192.168.", 0) == 0 || host.rfind("10.", 0) == 0 ||
            host.rfind("169.254.", 0) == 0 || host.rfind("fe80:", 0) == 0 ||
            host.rfind("FE80:", 0) == 0 || host.rfind("fc", 0) == 0 ||
            host.rfind("fd", 0) == 0 || host.rfind("FC", 0) == 0 ||
            host.rfind("FD", 0) == 0)
          return true;
        if (host.rfind("172.", 0) == 0) {
          const auto dot = host.find('.', 4);
          if (dot != std::string_view::npos && dot > 4 && dot <= 7) {
            int second = 0;
            for (size_t i = 4; i < dot; ++i) {
              if (host[i] < '0' || host[i] > '9') return false;
              second = second * 10 + (host[i] - '0');
            }
            return second >= 16 && second <= 31;
          }
        }
        return false;
      };
      const bool lan_direct = props->lan_session_ ||
          (mode == MiniRtcTraversalMode::MiniRtcTraversalP2P &&
           is_private_ip(stats.local_endpoint) && is_private_ip(stats.remote_endpoint));
      device.mode = UiText(mode == MiniRtcTraversalMode::MiniRtcTraversalP2P
          ? tr(lan_direct ? "局域网连接" : "直连")
          : mode == MiniRtcTraversalMode::MiniRtcTraversalUnknown
              ? tr("等待统计")
              : tr("中继"));
      device.inbound = device.outbound = device.loss = "—";
      device.video_latency = "—";
      // Prefer the wall's own frame path. An independently displayed stream
      // may still supply a measurement for a device outside the current page.
      auto video_latency = props->gallery_video_latency_->Get(now);
      if (!video_latency) video_latency = props->video_latency_->Get(now);
      if (video_latency) {
        const auto ms = video_latency->average_ms;
        device.video_latency = UiText(ms < 1 ? "<1 ms"
            : std::to_string(static_cast<int>(std::lround(ms))) + " ms");
      }
      const auto video = props->received_video_stats_.Get(now);
      device.resolution = video.width > 0 && video.height > 0
          ? UiText(FormatResolution(video.width, video.height))
          : UiText("—");
      device.fps = video.fps ? UiText(std::to_string(*video.fps) + " FPS") : UiText("—");
      const auto codecs = props->net_traffic_stats_.LoadVideoCodecs();
      device.encoder = UiText(codecs.remote_encoder.empty() ? "—" : codecs.remote_encoder);
      device.decoder = UiText(codecs.local_decoder.empty() ? "—" : codecs.local_decoder);
      const bool has_report = props->net_traffic_stats_.HasRecentReport(now);
      if (mode == MiniRtcTraversalP2P && has_report) {
        device.local_endpoint = UiText(stats.local_endpoint);
        device.remote_endpoint = UiText(stats.remote_endpoint);
      }
      // Use negotiated transport state, never the local encryption preference.
      // Missing/stale reports cannot confirm either encrypted or plaintext.
      device.encryption_known = has_report;
      device.encryption_enabled = has_report && stats.srtp_active;
      if (mode != MiniRtcTraversalMode::MiniRtcTraversalUnknown && has_report) {
        device.inbound = UiText(FormatBitrate(stats.total_inbound_stats.bitrate));
        device.outbound = UiText(FormatBitrate(stats.total_outbound_stats.bitrate));
        // MiniRTC's total loss is a sum of media fractions, not an aggregate.
        // Report video loss explicitly, and only after receiving video packets.
        if (stats.video_inbound_stats.rtp_packet_count > 0 &&
            std::isfinite(stats.video_inbound_stats.loss_rate)) {
          char loss[24];
          std::snprintf(loss, sizeof(loss), "%.1f%%",
              std::clamp(stats.video_inbound_stats.loss_rate, 0.0f, 1.0f) * 100.0f);
          device.loss = UiText(loss);
        }
      }
      devices.push_back(std::move(device));
    }
    if (ui_->gallery_network_model->row_count() != devices.size())
      ui_->gallery_network_model->set_vector(std::move(devices));
    else
      for (size_t i = 0; i < devices.size(); ++i)
        ui_->gallery_network_model->set_row_data(i, devices[i]);
  }
  // Limit simultaneous operations without keeping a user-facing operation list
  // or operation history. Targets stay fixed when the selection changes.
  int running = std::count_if(
      ui_->batch_operations.begin(), ui_->batch_operations.end(),
      [](const auto& t) { return t.state == OperationState::Running; });
  std::string next_lan_endpoint, next_lan_password;
  bool remember_lan_password = false;
  for (auto& operation : ui_->batch_operations) {
    if (!IdConnectionsAllowed() && operation.action == "connect" &&
        !Thumbnail::IsLanRecordId(operation.id) && operation.state != OperationState::Finished) {
      if (config_center_->IsIpDirectOnly()) {
        operation.state = OperationState::Finished;
        operation.password.reset();
        ui_->wall->set_gallery_notice(UiText(localization::ip_only_id_disabled[localization_language_index_]));
        continue;
      }
      // Keep queued requests intact until the host accepts or rejects the change.
      if (operation.state == OperationState::Queued) continue;
    }
    if (operation.state == OperationState::Queued && running < 4) {
      if (operation.action == "connect" && Thumbnail::IsLanRecordId(operation.id)) {
        if (const auto active = FindRemoteSession(operation.id)) {
          active->wall_managed_ = true;
          MuteRemoteAudio(active);
        } else {
          if (!next_lan_endpoint.empty() || lan_connecting_ || ui_->main->get_lan_open() ||
              ui_->wall->get_lan_open() || ui_->wall->get_connection_pending() ||
              ui_->wall->get_connection_dialog_open())
            continue;
          if (LanAvailable()) {
            if (const auto found = ui_->gallery.lan_endpoints.find(operation.id);
                found != ui_->gallery.lan_endpoints.end()) {
              next_lan_endpoint = found->second;
              if (operation.password) next_lan_password = std::move(*operation.password);
              remember_lan_password = operation.remember_password;
            }
          } else {
            ui_->wall->set_offline_warning(UiText(tr("IP 连接未就绪")));
          }
        }
        operation.state = OperationState::Finished;
        continue;
      }
      if (operation.action == "connect" &&
          session_cleanup_tasks_.count(operation.id))
        continue;
      operation.started = now;
      operation.state = OperationState::Running;
      ++running;
      auto props = FindRemoteSession(operation.id);
      if (operation.action == "connect") {
        if (props && !props->closing_) {
          // A wall connect can reuse an already connected/connecting peer.
          props->wall_managed_ = true;
          MuteRemoteAudio(props);
        }
        const auto status = props ? props->connection_status_.load()
                                  : MiniRtcConnectionStatus::MiniRtcConnectionClosed;
        const bool usable = props && props->peer_ && !props->closing_;
        const bool connecting = usable &&
            (status == MiniRtcConnectionStatus::MiniRtcConnectionConnecting ||
             status == MiniRtcConnectionStatus::MiniRtcConnectionGathering);
        if (!signal_connected_ && !DetachedHostFrontend())
          operation.state = OperationState::Finished;
        else if (!(usable && status == MiniRtcConnectionStatus::MiniRtcConnectionConnected) &&
                 (!connecting || operation.password)) {
          std::string password = operation.password.value_or("");
          bool remember = operation.remember_password;
          if (!operation.password) {
            password = thumbnail_->LoadConnectionPassword(operation.id, Thumbnail::ConnectionOrigin::Background);
            remember = !password.empty();
          }
          // Join itself determines availability. Background probes must never
          // overwrite the interactive page's single pending presence probe.
          ConnectTo(operation.id, password.c_str(), remember, true, true);
          props = FindRemoteSession(operation.id);
          if (props && props->closing_) {
            // ConnectTo retained these credentials in pending_reconnects_.
            operation.password.reset();
            operation.state = OperationState::Queued;
            --running;
            continue;
          }
          operation.password.reset();
        }
      } else if (!props || !props->peer_ ||
                 props->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
        operation.state = OperationState::Finished;
      } else if (operation.action == "file") {
        if (!transfers_.ProcessSelectedFile(operation.file, props,
                                            props->file_label_, {}, operation.file_id))
          operation.state = OperationState::Finished;
      }
      operation.session = props;
    }
    auto props = operation.session.lock();
    if (props && ui_->gallery_requested_auth == operation.id &&
        props->connection_auth_.Get().password_required) {
      ui_->gallery_auth_id = operation.id;
      ui_->gallery_requested_auth.clear();
      show_connection_status_window_ = true;
    }
    if (operation.state == OperationState::Running ||
        operation.state == OperationState::AwaitingPassword) {
      if (!props || props->closing_)
        operation.state = OperationState::Finished;
      else if (operation.action == "connect") {
        const auto status = props->connection_status_.load();
        const auto auth = props->connection_auth_.Get();
        if (status == MiniRtcConnectionStatus::MiniRtcConnectionConnected)
          operation.state = OperationState::Finished;
        else if (auth.password_required && !auth.validating)
          operation.state = OperationState::AwaitingPassword;
        else if (status != MiniRtcConnectionStatus::MiniRtcConnectionConnecting &&
                 status != MiniRtcConnectionStatus::MiniRtcConnectionGathering && !auth.validating)
          operation.state = OperationState::Finished;
        else if (operation.state == OperationState::AwaitingPassword) {
          operation.state = OperationState::Running;
          operation.started = now;
        } else if (now - operation.started > 30s) {
          operation.state = OperationState::Finished;
          DisconnectSession(operation.id);
        }
      } else if (props->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected)
        operation.state = OperationState::Finished;
      else if (operation.action == "file") {
        std::lock_guard lock(props->file_transfer_.file_transfer_list_mutex_);
        const auto& files = props->file_transfer_.file_transfer_list_;
        const auto file = std::find_if(files.begin(), files.end(), [&](const auto& info) {
          return info.file_id == operation.file_id;
        });
        if (file == files.end() ||
            file->status == RemoteSession::FileTransferStatus::Completed ||
            file->status == RemoteSession::FileTransferStatus::Failed ||
            file->status == RemoteSession::FileTransferStatus::Cancelled)
          operation.state = OperationState::Finished;
      }
    }
  }
  std::erase_if(ui_->batch_operations, [](const auto& operation) {
    return operation.state == OperationState::Finished;
  });
  // Opening the shared password dialog can re-enter the UI. Dispatch after
  // removing the queued request, outside iteration over batch_operations.
  if (!next_lan_endpoint.empty())
    ui_->wall->invoke_request_lan_connection(UiText(next_lan_endpoint), UiText(next_lan_password),
                                             remember_lan_password);
  SaveGalleryWindowState();

  auto& wall = ui_->gallery;
  std::unordered_map<std::string, std::string> group_labels;
  for (const auto& member : wall.members) {
    if (member.group.empty()) continue;
    auto& label = group_labels[member.id];
    if (!label.empty()) label += " · ";
    label += member.group;
  }
  std::vector<slint::SharedString> groups{
      UiText(tr("全部设备"))};
  for (const auto& group : wall.groups) groups.push_back(UiText(group));
  const auto old_groups = ui_->wall->get_gallery_groups();
  bool changed_groups = !old_groups || old_groups->row_count() != groups.size();
  if (!changed_groups)
    for (size_t i = 0; i < groups.size(); ++i)
      changed_groups |= old_groups->row_data(i) != groups[i];
  if (changed_groups)
    ui_->wall->set_gallery_groups(
        std::make_shared<slint::VectorModel<slint::SharedString>>(groups));
  const int group_index = std::clamp(ui_->wall->get_gallery_group_index(), 0,
                                     int(wall.groups.size()));
  auto ids = wall.Ids(group_index == 0 ? "" : wall.groups[group_index - 1]);
  if (group_index == 0) {
    std::shared_lock lock(remote_sessions_mutex_);
    std::vector<std::string> active;
    std::set<std::string> seen(ids.begin(), ids.end());
    for (const auto& [_, props] : remote_sessions_) {
      if (!props || props->closing_) continue;
      const auto& id = props->DeviceRecordId();
      if (!ui_->gallery_hidden_active_ids.count(id) && seen.insert(id).second)
        active.push_back(id);
    }
    std::sort(active.begin(), active.end());
    ids.insert(ids.end(), active.begin(), active.end());
  }
  ids = wall.OrderIds(ids);
  ui_->gallery_ids = ids;
  std::erase_if(wall.selected, [&](const auto& id) {
    return std::find(ids.begin(), ids.end(), id) == ids.end();
  });
  const int columns = std::max(1, ui_->wall->get_gallery_columns());
  const int rows = std::max(1, ui_->wall->get_gallery_rows());
  wall.ResizePage(columns * rows, ids.size());
  // Resizing/fullscreen changes page capacity. Keep the focused device in
  // the page model so the rail shows the other devices on the same page.
  if (!ui_->gallery_focus.empty()) {
    const auto focused = std::find(ids.begin(), ids.end(), ui_->gallery_focus);
    if (focused != ids.end())
      wall.page = std::distance(ids.begin(), focused) / wall.capacity;
    else {
      ReleaseControl();
      ui_->gallery_focus.clear();
    }
  }
  ui_->wall->set_gallery_page(wall.page);
  ui_->wall->set_gallery_pages(
      std::max(1, (int(ids.size()) + wall.capacity - 1) / wall.capacity));
  ui_->wall->set_gallery_count(ids.size());
  int connected = 0, selected_on_page = 0;
  const auto gallery_viewport = visible && !ui_->gallery_focus.empty()
      ? gallery::PreviewResolution::Viewport(
            ui_->wall->get_gallery_video_width(),
            ui_->wall->get_gallery_video_height(), window.scale_factor())
      : gallery::PreviewResolution{};
  const auto gallery_preview_viewport = visible
      ? gallery::PreviewResolution::Viewport(
            ui_->wall->get_gallery_preview_width(),
            ui_->wall->get_gallery_preview_height(), window.scale_factor())
      : gallery::PreviewResolution{};
  std::set<std::string> preview_ids;
  std::vector<ui::GalleryTile> tiles;
  std::vector<VideoLatencyFrame> submitted_previews;
  const auto make_tile = [&](const std::string& id, bool preview) {
    ui::GalleryTile tile{};
    tile.id = UiText(id);
    tile.name = UiText(name(id));
    tile.group_names = UiText(group_labels[id]);
    tile.selected = wall.selected.count(id);
    auto props = FindRemoteSession(id);
    tile.endpoint = UiText(endpoint(id, props));
    for (const auto& [_, recent] : recent_connections_) {
      if (recent.remote_id != id) continue;
      tile.host_name = UiText(recent.remote_host_name);
      break;
    }
    if (props && tile.host_name.empty()) {
      std::lock_guard lock(props->remote_version_mutex_);
      tile.host_name = UiText(props->remote_host_name_);
    }
    tile.connected = props &&
                     props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
                     !props->closing_;
    const auto online = device_presence_cache_.GetOnline(id);
    tile.online = tile.connected || online.value_or(false);
    tile.presence_known = tile.connected || online.has_value();
    tile.status = UiText(
        tile.connected ? tr("等待画面")
                       : tr("未连接"));
    const bool queued = !tile.connected && std::any_of(
        ui_->batch_operations.begin(), ui_->batch_operations.end(),
        [&](const auto& operation) {
          return operation.id == id && operation.action == "connect" &&
                 operation.state == OperationState::Queued;
        });
    // A queued retry takes precedence over errors from the previous session.
    if (queued)
      tile.status = UiText(tr("队列中"));
    else if (props && props->connection_auth_.Get().password_required)
      tile.status = UiText(tr("需要密码"));
    else if (props && !tile.connected)
      tile.status = UiText(ConnectionStatusText(
          props->connection_status_.load(), localization_language_index_));
    if (preview && visible && tile.connected) {
      preview_ids.insert(id);
      const auto viewport = ui_->gallery_focus == id
          ? gallery_viewport : gallery_preview_viewport;
      const int target_width =
          std::max({320, viewport.width, viewport.height});
      props->gallery_preview_width_ = target_width;
      bool needs_seed = false;
      {
        std::lock_guard lock(props->gallery_frame_mutex_);
        needs_seed = !props->gallery_rgba_;
      }
      if (needs_seed) {
        // Seed gallery preview from the latest decoded NV12 frame (CPU or
        // native renderer) so already-connected or static remote screens do not
        // show a black tile while waiting for a new change frame.
        std::vector<unsigned char> seed_nv12;
        int w = 0, h = 0;
        {
          std::lock_guard lock(props->video_frame_mutex_);
          if (props->front_frame_ && !props->front_frame_->empty() &&
              props->video_width_ > 0 && props->video_height_ > 0) {
            seed_nv12 = *props->front_frame_;
            w = props->video_width_;
            h = props->video_height_;
          }
        }
        if (seed_nv12.empty()) {
          if (auto native_renderer = props->GetVideoRenderer()) {
            native_renderer->CopyLatestNv12(props->remote_id_, &seed_nv12, &w, &h);
          }
        }
        const size_t expected_bytes =
            (w > 0 && h > 0) ? static_cast<size_t>(w) * h * 3 / 2 : 0;
        if (!seed_nv12.empty() && seed_nv12.size() >= expected_bytes &&
            w > 0 && h > 0 && w <= 16384 && h <= 16384 && !(w % 2) && !(h % 2)) {
          const double scale = std::min(
              {1.0, double(target_width) / w, double(target_width) / h});
          const int dw = std::max(2, int(w * scale) & ~1);
          const int dh = std::max(2, int(h * scale) & ~1);
          std::vector<unsigned char> scaled(static_cast<size_t>(dw) * dh * 3 / 2);
          std::vector<unsigned char> scratch;
          if (ScaleNv12ViaI420(seed_nv12.data(), w, seed_nv12.data() + w * h, w,
                               w, h, scaled.data(), dw,
                               scaled.data() + dw * dh, dw, dw, dh,
                               libyuv::kFilterBilinear, &scratch) == 0) {
            auto rgba = std::make_shared<std::vector<unsigned char>>(
                static_cast<size_t>(dw) * dh * 4);
            if (libyuv::NV12ToABGR(scaled.data(), dw, scaled.data() + dw * dh,
                                   dw, rgba->data(), dw * 4, dw, dh) == 0) {
              std::lock_guard lock(props->gallery_frame_mutex_);
              if (!props->gallery_rgba_) {
                props->gallery_rgba_ = std::move(rgba);
                props->gallery_width_ = dw;
                props->gallery_height_ = dh;
                props->gallery_frame_at_ = now;
                ++props->gallery_sequence_;
              }
            }
          }
        }
      }
      std::lock_guard lock(props->gallery_frame_mutex_);
      if (props->gallery_rgba_) {
        auto& cached = ui_->gallery_previews[id];
        if (cached.sequence != props->gallery_sequence_ ||
            cached.session.lock() != props) {
          slint::SharedPixelBuffer<slint::Rgba8Pixel> pixels(
              props->gallery_width_, props->gallery_height_);
          std::memcpy(pixels.begin(), props->gallery_rgba_->data(),
                      props->gallery_rgba_->size());
          cached.image = slint::Image(std::move(pixels));
          cached.sequence = props->gallery_sequence_;
          cached.session = props;
          submitted_previews.push_back(props->gallery_frame_timing_);
        }
        tile.frame = cached.image;
        tile.has_frame = true;
        tile.stale = now - props->gallery_frame_at_ > 5s;
        tile.status =
            UiText(tile.stale ? tr("画面已停留")
                              : tr("只读预览"));
      }
    }
    return tile;
  };
  for (size_t i = 0; i < ids.size(); ++i) {
    const auto props = FindRemoteSession(ids[i]);
    if (props && props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
        !props->closing_) {
      ++connected;
    }
    if (i >= size_t(wall.page * wall.capacity) &&
        i < size_t((wall.page + 1) * wall.capacity)) {
      if (wall.selected.count(ids[i])) ++selected_on_page;
      tiles.push_back(make_tile(ids[i], true));
    }
  }
  if (ui_->gallery_model->row_count() != tiles.size())
    ui_->gallery_model->set_vector(std::move(tiles));
  else
    for (size_t i = 0; i < tiles.size(); ++i)
      ui_->gallery_model->set_row_data(i, tiles[i]);
  ui_->wall->set_gallery_focused(ui_->gallery_focus.empty()
                                     ? ui::GalleryTile{}
                                     : make_tile(ui_->gallery_focus, true));
  if (visible && !ui_->gallery_focus.empty() && ui_->gallery_control_id.empty() &&
      ui_->gallery_auto_control_pending) {
    if (TryStartGalleryControl(ui_->gallery_focus, false)) {
      ui_->gallery_auto_control_pending = false;
    }
  }
  // Count each newly submitted image once, including conversion and UI queue
  // time. Slint image submission does not confirm physical screen presentation.
  for (const auto& timing : submitted_previews) timing.MarkSubmitted();
  ui_->wall->set_gallery_connected(connected);
  if (!ui_->wall->get_gallery_adding() && !ui_->wall->get_gallery_importing())
    ui_->wall->set_gallery_notice("");
  ui_->wall->set_gallery_selected(wall.selected.size());
  ui_->wall->set_gallery_hidden_selected(wall.selected.size() -
                                         selected_on_page);
  std::vector<ui::GalleryActionDevice> selected_devices;
  bool selected_audio_available = false, selected_audio_muted = true;
  for (const auto& id : ids)
    if (wall.selected.count(id)) {
      ui::GalleryActionDevice device{};
      device.id = UiText(id);
      device.name = UiText(name(id));
      const auto props = FindRemoteSession(id);
      device.endpoint = UiText(endpoint(id, props));
      device.connected = props && !props->closing_ &&
                         props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected;
      if (device.connected) {
        selected_audio_available = true;
        selected_audio_muted &= !props->audio_capture_button_pressed_;
      }
      selected_devices.push_back(std::move(device));
    }
  ui_->wall->set_gallery_selected_audio_available(selected_audio_available);
  ui_->wall->set_gallery_selected_audio_muted(selected_audio_available &&
                                             selected_audio_muted);
  if (ui_->gallery_selected_model->row_count() != selected_devices.size())
    ui_->gallery_selected_model->set_vector(std::move(selected_devices));
  else
    for (size_t i = 0; i < selected_devices.size(); ++i) {
      const auto old = *ui_->gallery_selected_model->row_data(i);
      const auto& device = selected_devices[i];
      if (old.id != device.id || old.name != device.name ||
          old.connected != device.connected)
        ui_->gallery_selected_model->set_row_data(i, device);
    }
  auto& pending_previews = ui_->gallery_pending_previews;
  auto& bandwidth_demands = ui_->gallery_bandwidth_demands;
  pending_previews.clear();
  bandwidth_demands.clear();
  {
    std::shared_lock lock(remote_sessions_mutex_);
    pending_previews.reserve(remote_sessions_.size());
    bandwidth_demands.reserve(remote_sessions_.size());
    for (const auto& [id, props] : remote_sessions_) {
      if (!props || props->closing_) continue;
      const auto& gallery_id = props->DeviceRecordId();
      if (!preview_ids.count(gallery_id)) {
        props->gallery_preview_width_ = 0;
        std::unique_lock conversion_lock(props->gallery_conversion_mutex_,
                                         std::try_to_lock);
        if (conversion_lock.owns_lock()) {
          std::vector<unsigned char>().swap(props->gallery_nv12_);
          std::vector<unsigned char>().swap(props->gallery_scaled_);
          std::vector<unsigned char>().swap(props->gallery_scratch_);
        }
        std::lock_guard frame_lock(props->gallery_frame_mutex_);
        props->gallery_rgba_.reset();
      }
      if (props->preview_subscription_supported_ &&
          props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
        if (wall_mode && !ui_->gallery_hidden_active_ids.count(gallery_id))
          props->wall_managed_ = true;
        // Keep session quality and audio; wall bandwidth, resolution and
        // cadence requests never overwrite session preferences.
        PreviewSubscription demand;
        {
          std::lock_guard settings_lock(props->video_settings_mutex_);
          demand = PreviewSubscription::Interactive(
              props->video_settings_.quality, props->video_settings_.frame_rate,
              props->video_settings_.preference, props->audio_allowed_.load());
        }
        const bool needs_sync = props->preview_needs_sync_.exchange(false);
        const auto* view = FindStreamView(id);
        const bool stream_visible = view && view->Visible() && props->stream_window_open_;
        const bool stream_needs_video = view && props->stream_window_open_ &&
            (stream_visible || !view->subscribed_displays.empty() || !config_center_->IsPauseVideoWhenMinimized());
        const bool wall_preview = props->wall_managed_ && !stream_needs_video;
        if (wall_preview)
          wall.stream_settings.ApplyFrameRate(demand, props->preview_fps15_supported_);
        if (!props->high_frame_rate_supported_) demand.frame_rate = std::min(demand.frame_rate, 60);
        if (props->preview_resolution_supported_) {
          const auto wall_viewport = !preview_ids.count(gallery_id)
              ? gallery::PreviewResolution{}
              : ui_->gallery_focus == gallery_id ? gallery_viewport
                                        : gallery_preview_viewport;
          const auto resolution = props->preview_resolution_.Update(
              wall.stream_settings.Resolution(wall_preview, wall_viewport, {}),
              now, needs_sync);
          demand.version = 2;
          demand.width = resolution.width;
          demand.height = resolution.height;
        }
        if (!preview_ids.count(gallery_id) && !stream_needs_video)
          demand.fps = 0;
        gallery::PreviewBandwidthDemand bandwidth;
        if (props->preview_bandwidth_supported_) {
          demand.max_bitrate_bps = 0;
          if (wall_preview && demand.fps > 0) {
            bandwidth = {
                gallery::PreviewBandwidthDemand::Estimate(
                    demand.width, demand.height,
                    demand.fps == 60 ? demand.frame_rate : demand.fps),
                visible && ui_->gallery_focus == gallery_id};
          }
        }
        bandwidth_demands.push_back(bandwidth);
        pending_previews.push_back({props, demand, needs_sync});
      }
    }
  }
  const auto& allocations = ui_->gallery_bandwidth_allocator.Allocate(
      bandwidth_demands, wall.stream_settings.bandwidth_mbps * 1'000'000);
  for (size_t i = 0; i < pending_previews.size(); ++i) {
    if (bandwidth_demands[i].desired_bps == 0) continue;
    auto& demand = pending_previews[i].demand;
    // Quantize down to avoid resending subscriptions for sub-kbit rounding.
    const int bitrate = allocations[i] / 1000 * 1000;
    demand.max_bitrate_bps = bitrate;
    if (!bitrate) demand.fps = 0;
  }
  for (auto& pending : pending_previews) {
    auto& props = pending.props;
    auto& demand = pending.demand;
    std::lock_guard lock(props->video_settings_mutex_);
    const bool acknowledged = props->confirmed_frame_rate_.PreviewAcknowledged(props->preview_request_);
    if (pending.needs_sync || !demand.SameSettings(props->preview_requested_) ||
        (!acknowledged && now - props->preview_request_at_ > 5s)) {
      demand.request_id = ++props->preview_request_;
      if (!demand.request_id) demand.request_id = ++props->preview_request_;
      const auto message = demand.ToJson().dump();
      if (MiniRtcSendReliableDataFrame(props->peer_, message.data(), message.size(),
                                props->control_data_label_.c_str()) == 0) {
        props->preview_requested_ = demand;
        props->confirmed_frame_rate_.PreviewSent(demand);
      }
      props->preview_request_at_ = now;
    }
  }
  // Reuse capacity without retaining disconnected sessions between refreshes.
  pending_previews.clear();
  std::erase_if(ui_->gallery_previews, [&](const auto& item) {
    return !preview_ids.count(item.first);
  });
}

void GuiApplication::Cleanup() {
  // Deactivate queued presentation work before sessions/renderers are released.
  // This covers every platform: the wakeup may be invoked from a decoder thread
  // that outlives the window.
  video_present_enabled_.store(false, std::memory_order_relaxed);
  std::atomic_store_explicit(&runtime_wakeup_,
      std::shared_ptr<const std::function<void()>>{}, std::memory_order_release);
  std::atomic_store_explicit(&video_frame_wakeup_,
      std::shared_ptr<const std::function<void()>>{}, std::memory_order_release);
#if defined(__APPLE__)
  if (ui_) ui_->video_scheduler.Stop();
#endif
  clipboard_.paste_gate().Suspend();
  BeginShutdown();
  while (!ShutdownDrained())
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  virtual_microphone_.Close();
  remote_input_.Stop();
#if _WIN32
  windows_rdp_handoff_allowed_->store(false, std::memory_order_relaxed);
  windows_rdp_handoff_connected_->store(false, std::memory_order_relaxed);
  if (windows_service_worker_) windows_service_worker_->Reset();
#endif
#if defined(__linux__) && !defined(__OHOS__)
  HeadlessConsole::Instance().BindSettings(nullptr, {}, {});
#endif
  if (!ui_) {
    SDL_Quit();
    return;
  }
  ui_->file_dialog_lifetime.reset();
#if _WIN32
  ui_->host_power_guard.Stop();
  CancelReceiveFolderDialog();
#endif
#if defined(__APPLE__)
  SetMacWindowCapsLockHandler({});
  CancelNativeFileDialog();
#endif
  SaveGalleryWindowState();
#if defined(__APPLE__)
  SetGalleryWindowFullscreen(false);
#endif
  ui_->wall->hide();
  if (ui_->chat_window) (*ui_->chat_window)->hide();
  ui_->chat_window.reset();
  if (ui_->terminal_window) (*ui_->terminal_window)->hide();
  ui_->terminal_window.reset();
  if (ui_->transfer_window) (*ui_->transfer_window)->hide();
  ui_->transfer_window.reset();
  ui_->transfer_notifications.clear();
  if (ui_->clipboard_notification) (*ui_->clipboard_notification)->hide();
  ui_->clipboard_notification.reset();
  ui_->timer.stop();
  ui_->video_timer.stop();
#if _WIN32 && CROSSDESK_PORTABLE
  JoinPortableWindowsServiceInstallThread();
#endif
  privacy_.Disable();
  capture::RecordingReady::Set({});
  ui_->clip_card.reset();
  clip_sync_.Shutdown();
  clipboard_.Shutdown();
  ReleaseControl();
  keyboard_.ReleaseAllRemotePressedKeys("application_exit");
  devices_.DestroyDevices();
  privacy_.Shutdown();
  HandleScreenLock();
  devices_.DestroyFactories();
  CloseAllRemoteSessions();
  WaitForSessionCleanup();
  devices_.DestroyAudioOutput();
  for (auto& [_, view] : ui_->streams) view.SaveSize(*config_center_);
  ui_->streams.clear();
#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__)
  if (ui_->tray) {
    ui_->tray->RemoveTrayIcon();
    ui_->tray.reset();
  }
#endif
  ui_.reset();
  if (update_checker_) {
    update_checker_->Stop();
  }
  public_account_.reset();
#if CROSSDESK_HAS_UPDATER
  updater_.reset();
#endif
  SDL_Quit();
}

}  // namespace crossdesk

#include "features/chat/session_chat_controller.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <shared_mutex>
#include <thread>

#include "clipboard.h"
#include "filesystem_utf8.h"
#include "rd_log.h"
#include "runtime/gui_runtime.h"
#include "stream_names.h"

#if defined(__APPLE__)
#include <ApplicationServices/ApplicationServices.h>
#include <cstdlib>
#include <unistd.h>
#elif defined(_WIN32)
#include <windows.h>
#include <shellapi.h>
#endif

namespace crossdesk {
namespace {

constexpr size_t kMaxHistoryPerPeer = 200;

std::string LowerExt(const std::string& name) {
  const auto dot = name.find_last_of('.');
  if (dot == std::string::npos) return "";
  std::string ext = name.substr(dot);
  for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return ext;
}

std::string BaseNameUtf8(const std::string& path) {
  const auto p = PathFromUtf8(path).filename().u8string();
  return std::string(p.begin(), p.end());
}

std::vector<uint8_t> DecodeBase64Simple(const std::string& in) {
  static constexpr int8_t kDec[256] = {
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
      52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
      -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
      15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
      -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
      41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
  };
  std::vector<uint8_t> out;
  out.reserve((in.size() * 3) / 4);
  int val = 0, valb = -8;
  for (unsigned char c : in) {
    if (c == '=') break;
    const int d = kDec[c];
    if (d == -1) continue;
    val = (val << 6) + d;
    valb += 6;
    if (valb >= 0) {
      out.push_back(static_cast<uint8_t>((val >> valb) & 0xFF));
      valb -= 8;
    }
  }
  return out;
}

std::string EncodeBase64Simple(const uint8_t* data, size_t len) {
  static constexpr char kTable[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((len + 2) / 3) * 4);
  for (size_t i = 0; i < len; i += 3) {
    const uint32_t b0 = data[i];
    const uint32_t b1 = (i + 1 < len) ? data[i + 1] : 0;
    const uint32_t b2 = (i + 2 < len) ? data[i + 2] : 0;
    const uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
    out.push_back(kTable[(triple >> 18) & 0x3F]);
    out.push_back(kTable[(triple >> 12) & 0x3F]);
    out.push_back((i + 1 < len) ? kTable[(triple >> 6) & 0x3F] : '=');
    out.push_back((i + 2 < len) ? kTable[triple & 0x3F] : '=');
  }
  return out;
}

bool LoadFileAsBase64(const std::string& path, size_t max_bytes, std::string& out_b64) {
  std::error_code ec;
  const auto p = PathFromUtf8(path);
  const auto sz = std::filesystem::file_size(p, ec);
  if (ec || sz == 0 || sz > max_bytes) return false;
  std::ifstream in(p, std::ios::binary);
  if (!in.is_open()) return false;
  std::vector<uint8_t> buf(static_cast<size_t>(sz));
  in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
  if (!in) return false;
  out_b64 = EncodeBase64Simple(buf.data(), buf.size());
  return !out_b64.empty();
}

bool GetGlobalPointerState(bool& left_down, int& x, int& y) {
#if defined(__APPLE__)
  left_down = CGEventSourceButtonState(kCGEventSourceStateCombinedSessionState,
                                       kCGMouseButtonLeft);
  if (CGEventRef cur = CGEventCreate(nullptr)) {
    const CGPoint pt = CGEventGetLocation(cur);
    CFRelease(cur);
    x = static_cast<int>(pt.x);
    y = static_cast<int>(pt.y);
    return true;
  }
  return false;
#elif defined(_WIN32)
  left_down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
  POINT pt{};
  if (GetCursorPos(&pt)) {
    x = pt.x;
    y = pt.y;
    return true;
  }
  return false;
#else
  (void)left_down; (void)x; (void)y;
  return false;
#endif
}

bool IsPointOverSelfProcess(int x, int y) {
#if defined(__APPLE__)
  const CGPoint pt = CGPointMake(static_cast<CGFloat>(x), static_cast<CGFloat>(y));
  const pid_t self_pid = getpid();
  bool over_self = false;
  if (CFArrayRef wins = CGWindowListCopyWindowInfo(
          kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
          kCGNullWindowID)) {
    const CFIndex count = CFArrayGetCount(wins);
    for (CFIndex i = 0; i < count; ++i) {
      auto dict = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(wins, i));
      int layer = 0;
      if (auto ln = static_cast<CFNumberRef>(CFDictionaryGetValue(dict, kCGWindowLayer))) {
        CFNumberGetValue(ln, kCFNumberIntType, &layer);
      }
      if (layer != 0) continue;
      CGRect bounds{};
      if (auto bd = static_cast<CFDictionaryRef>(CFDictionaryGetValue(dict, kCGWindowBounds))) {
        if (CGRectMakeWithDictionaryRepresentation(bd, &bounds) &&
            CGRectContainsPoint(bounds, pt)) {
          int owner_pid = 0;
          if (auto pn = static_cast<CFNumberRef>(CFDictionaryGetValue(dict, kCGWindowOwnerPID))) {
            CFNumberGetValue(pn, kCFNumberIntType, &owner_pid);
          }
          over_self = (owner_pid == static_cast<int>(self_pid));
          break;
        }
      }
    }
    CFRelease(wins);
  }
  return over_self;
#elif defined(_WIN32)
  POINT pt{x, y};
  if (HWND hwnd = WindowFromPoint(pt)) {
    DWORD owner_pid = 0;
    GetWindowThreadProcessId(hwnd, &owner_pid);
    return owner_pid == GetCurrentProcessId();
  }
  return false;
#else
  (void)x; (void)y;
  return false;
#endif
}

void CancelLocalDragOnly() {
#if defined(__APPLE__)
  CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStateCombinedSessionState);
  auto post_key = [&](CGKeyCode code, bool down, CGEventFlags flags) {
    if (CGEventRef ev = CGEventCreateKeyboardEvent(source, code, down)) {
      if (flags) CGEventSetFlags(ev, flags);
      CGEventPost(kCGHIDEventTap, ev);
      CFRelease(ev);
    }
  };
  // Cancel Finder drag with Escape, then release left mouse button.
  post_key(0x35, true, 0);
  std::this_thread::sleep_for(std::chrono::milliseconds(15));
  post_key(0x35, false, 0);
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  if (CGEventRef cur = CGEventCreate(nullptr)) {
    const CGPoint pt = CGEventGetLocation(cur);
    CFRelease(cur);
    if (CGEventRef up = CGEventCreateMouseEvent(source, kCGEventLeftMouseUp, pt, kCGMouseButtonLeft)) {
      CGEventPost(kCGHIDEventTap, up);
      CFRelease(up);
    }
  }
  if (source) CFRelease(source);
#elif defined(_WIN32)
  INPUT esc[2]{};
  esc[0].type = INPUT_KEYBOARD; esc[0].ki.wVk = VK_ESCAPE;
  esc[1].type = INPUT_KEYBOARD; esc[1].ki.wVk = VK_ESCAPE; esc[1].ki.dwFlags = KEYEVENTF_KEYUP;
  SendInput(2, esc, sizeof(INPUT));
  std::this_thread::sleep_for(std::chrono::milliseconds(25));
  INPUT up{};
  up.type = INPUT_MOUSE; up.mi.dwFlags = MOUSEEVENTF_LEFTUP;
  SendInput(1, &up, sizeof(INPUT));
#endif
}

void SendLocalCopyShortcut() {
#if defined(__APPLE__)
  CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStateCombinedSessionState);
  auto post_key = [&](CGKeyCode code, bool down, CGEventFlags flags) {
    if (CGEventRef ev = CGEventCreateKeyboardEvent(source, code, down)) {
      if (flags) CGEventSetFlags(ev, flags);
      CGEventPost(kCGHIDEventTap, ev);
      CFRelease(ev);
    }
  };
  // Send Cmd+C (kVK_Command = 0x37, kVK_ANSI_C = 0x08).
  post_key(0x37, true, kCGEventFlagMaskCommand);
  std::this_thread::sleep_for(std::chrono::milliseconds(15));
  post_key(0x08, true, kCGEventFlagMaskCommand);
  std::this_thread::sleep_for(std::chrono::milliseconds(15));
  post_key(0x08, false, kCGEventFlagMaskCommand);
  std::this_thread::sleep_for(std::chrono::milliseconds(15));
  post_key(0x37, false, 0);
  if (source) CFRelease(source);
#elif defined(_WIN32)
  INPUT copy[4]{};
  copy[0].type = INPUT_KEYBOARD; copy[0].ki.wVk = VK_CONTROL;
  copy[1].type = INPUT_KEYBOARD; copy[1].ki.wVk = 'C';
  copy[2].type = INPUT_KEYBOARD; copy[2].ki.wVk = 'C'; copy[2].ki.dwFlags = KEYEVENTF_KEYUP;
  copy[3].type = INPUT_KEYBOARD; copy[3].ki.wVk = VK_CONTROL; copy[3].ki.dwFlags = KEYEVENTF_KEYUP;
  SendInput(4, copy, sizeof(INPUT));
#endif
}

void InjectLocalPasteShortcutOnly() {
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
#if defined(__APPLE__)
  CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStateCombinedSessionState);
  if (CGEventRef cmd_down = CGEventCreateKeyboardEvent(source, 0x37, true)) {
    CGEventSetFlags(cmd_down, kCGEventFlagMaskCommand);
    CGEventPost(kCGHIDEventTap, cmd_down);
    CFRelease(cmd_down);
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(15));
  if (CGEventRef down = CGEventCreateKeyboardEvent(source, 0x09, true)) {
    CGEventSetFlags(down, kCGEventFlagMaskCommand);
    CGEventPost(kCGHIDEventTap, down);
    CFRelease(down);
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(15));
  if (CGEventRef up = CGEventCreateKeyboardEvent(source, 0x09, false)) {
    CGEventSetFlags(up, kCGEventFlagMaskCommand);
    CGEventPost(kCGHIDEventTap, up);
    CFRelease(up);
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(15));
  if (CGEventRef cmd_up = CGEventCreateKeyboardEvent(source, 0x37, false)) {
    CGEventPost(kCGHIDEventTap, cmd_up);
    CFRelease(cmd_up);
  }
  if (source) CFRelease(source);
#elif defined(_WIN32)
  INPUT paste[4]{};
  paste[0].type = INPUT_KEYBOARD;
  paste[0].ki.wVk = VK_CONTROL;
  paste[1].type = INPUT_KEYBOARD;
  paste[1].ki.wVk = 'V';
  paste[2].type = INPUT_KEYBOARD;
  paste[2].ki.wVk = 'V';
  paste[2].ki.dwFlags = KEYEVENTF_KEYUP;
  paste[3].type = INPUT_KEYBOARD;
  paste[3].ki.wVk = VK_CONTROL;
  paste[3].ki.dwFlags = KEYEVENTF_KEYUP;
  SendInput(4, paste, sizeof(INPUT));
#endif
}

void InjectLocalClickAndPaste(bool has_drop_point, int drop_x, int drop_y) {
#if defined(__APPLE__)
  CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStateCombinedSessionState);
  CGPoint pt{};
  bool should_click = false;
  if (has_drop_point) {
    pt = CGPointMake(static_cast<CGFloat>(drop_x), static_cast<CGFloat>(drop_y));
    should_click = true;
  } else if (CGEventRef cur = CGEventCreate(nullptr)) {
    // Fallback to current cursor location so hovering over a dialog box
    // without clicking first still activates and focuses it before Cmd+V.
    // If the cursor is over YunDesk's own window, skip clicking/pasting so we
    // never paste back into our own stream window (file remains on clipboard).
    pt = CGEventGetLocation(cur);
    CFRelease(cur);
    bool over_self = false;
    const pid_t self_pid = getpid();
    if (CFArrayRef wins = CGWindowListCopyWindowInfo(
            kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
            kCGNullWindowID)) {
      const CFIndex count = CFArrayGetCount(wins);
      for (CFIndex i = 0; i < count; ++i) {
        auto dict = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(wins, i));
        int layer = 0;
        if (auto ln = static_cast<CFNumberRef>(CFDictionaryGetValue(dict, kCGWindowLayer))) {
          CFNumberGetValue(ln, kCFNumberIntType, &layer);
        }
        if (layer != 0) continue;
        CGRect bounds{};
        if (auto bd = static_cast<CFDictionaryRef>(CFDictionaryGetValue(dict, kCGWindowBounds))) {
          if (CGRectMakeWithDictionaryRepresentation(bd, &bounds) &&
              CGRectContainsPoint(bounds, pt)) {
            int owner_pid = 0;
            if (auto pn = static_cast<CFNumberRef>(CFDictionaryGetValue(dict, kCGWindowOwnerPID))) {
              CFNumberGetValue(pn, kCFNumberIntType, &owner_pid);
            }
            over_self = (owner_pid == static_cast<int>(self_pid));
            break;
          }
        }
      }
      CFRelease(wins);
    }
    if (over_self) {
      if (source) CFRelease(source);
      LOG_INFO("SessionChat auto-paste skipped click/Cmd+V (cursor over YunDesk); file ready on clipboard");
      return;
    }
    should_click = true;
  }
  if (should_click) {
    auto click_at = [&] {
      if (CGEventRef move = CGEventCreateMouseEvent(source, kCGEventMouseMoved, pt, kCGMouseButtonLeft)) {
        CGEventPost(kCGHIDEventTap, move);
        CFRelease(move);
      }
      if (CGEventRef down = CGEventCreateMouseEvent(source, kCGEventLeftMouseDown, pt, kCGMouseButtonLeft)) {
        CGEventPost(kCGHIDEventTap, down);
        CFRelease(down);
      }
      if (CGEventRef up = CGEventCreateMouseEvent(source, kCGEventLeftMouseUp, pt, kCGMouseButtonLeft)) {
        CGEventPost(kCGHIDEventTap, up);
        CFRelease(up);
      }
    };
    // First click activates the target window if unfocused; second click focuses the dialog input.
    click_at();
    std::this_thread::sleep_for(std::chrono::milliseconds(160));
    click_at();
    std::this_thread::sleep_for(std::chrono::milliseconds(140));
  }
  // Full Cmd+V sequence (kVK_Command = 0x37, kVK_ANSI_V = 0x09) so Electron/Chrome/WeChat/Feishu all honor it.
  if (CGEventRef cmd_down = CGEventCreateKeyboardEvent(source, 0x37, true)) {
    CGEventSetFlags(cmd_down, kCGEventFlagMaskCommand);
    CGEventPost(kCGHIDEventTap, cmd_down);
    CFRelease(cmd_down);
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(15));
  if (CGEventRef down = CGEventCreateKeyboardEvent(source, 0x09, true)) {
    CGEventSetFlags(down, kCGEventFlagMaskCommand);
    CGEventPost(kCGHIDEventTap, down);
    CFRelease(down);
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(15));
  if (CGEventRef up = CGEventCreateKeyboardEvent(source, 0x09, false)) {
    CGEventSetFlags(up, kCGEventFlagMaskCommand);
    CGEventPost(kCGHIDEventTap, up);
    CFRelease(up);
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(15));
  if (CGEventRef cmd_up = CGEventCreateKeyboardEvent(source, 0x37, false)) {
    CGEventPost(kCGHIDEventTap, cmd_up);
    CFRelease(cmd_up);
  }
  if (source) CFRelease(source);
#elif defined(_WIN32)
  if (has_drop_point) {
    SetCursorPos(drop_x, drop_y);
  } else {
    POINT cur_pt{};
    if (GetCursorPos(&cur_pt)) {
      if (HWND hwnd = WindowFromPoint(cur_pt)) {
        DWORD owner_pid = 0;
        GetWindowThreadProcessId(hwnd, &owner_pid);
        if (owner_pid == GetCurrentProcessId()) {
          LOG_INFO("SessionChat auto-paste skipped click/Ctrl+V (cursor over YunDesk); file ready on clipboard");
          return;
        }
      }
    }
  }
  auto click = [] {
    INPUT ev[2]{};
    ev[0].type = INPUT_MOUSE;
    ev[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    ev[1].type = INPUT_MOUSE;
    ev[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(2, ev, sizeof(INPUT));
  };
  click();
  std::this_thread::sleep_for(std::chrono::milliseconds(140));
  click();
  std::this_thread::sleep_for(std::chrono::milliseconds(120));
  INPUT paste[4]{};
  paste[0].type = INPUT_KEYBOARD;
  paste[0].ki.wVk = VK_CONTROL;
  paste[1].type = INPUT_KEYBOARD;
  paste[1].ki.wVk = 'V';
  paste[2].type = INPUT_KEYBOARD;
  paste[2].ki.wVk = 'V';
  paste[2].ki.dwFlags = KEYEVENTF_KEYUP;
  paste[3].type = INPUT_KEYBOARD;
  paste[3].ki.wVk = VK_CONTROL;
  paste[3].ki.dwFlags = KEYEVENTF_KEYUP;
  SendInput(4, paste, sizeof(INPUT));
#else
  (void)has_drop_point;
  (void)drop_x;
  (void)drop_y;
#endif
}

}  // namespace

SessionChatController::SessionChatController(GuiRuntime& owner) : owner_(owner) {}

std::string SessionChatController::NextMessageId() {
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
  return std::to_string(ms) + "-" + std::to_string(next_id_.fetch_add(1));
}

std::string SessionChatController::CurrentTimeLabel() {
  const std::time_t now = std::time(nullptr);
  std::tm local_tm{};
#if defined(_WIN32)
  localtime_s(&local_tm, &now);
#else
  localtime_r(&now, &local_tm);
#endif
  char buf[16]{};
  std::snprintf(buf, sizeof(buf), "%02d:%02d", local_tm.tm_hour, local_tm.tm_min);
  return std::string(buf);
}

std::string SessionChatController::DetectKind(const std::string& path_or_name) {
  const std::string ext = LowerExt(path_or_name);
  if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp" ||
      ext == ".gif" || ext == ".bmp" || ext == ".heic") {
    return "image";
  }
  if (ext == ".mp4" || ext == ".mov" || ext == ".mkv" || ext == ".webm" ||
      ext == ".avi" || ext == ".m4v") {
    return "video";
  }
  return "file";
}

std::string SessionChatController::FormatSize(uint64_t bytes) {
  char buf[32]{};
  if (bytes < 1024) {
    std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
  } else if (bytes < 1024ull * 1024) {
    std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
  } else if (bytes < 1024ull * 1024 * 1024) {
    std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
  } else {
    std::snprintf(buf, sizeof(buf), "%.2f GB",
                  static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
  }
  return std::string(buf);
}

bool SessionChatController::SendControlAction(const std::string& remote_id,
                                              const RemoteAction& action) {
  const std::string payload = action.to_json();
  if (payload.empty()) return false;
  if (const auto viewer = owner_.FindRemoteSession(remote_id)) {
    std::shared_lock lock(owner_.remote_sessions_mutex_);
    if (viewer->closing_ || !viewer->peer_ ||
        viewer->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
      return false;
    }
    return MiniRtcSendReliableDataFrame(viewer->peer_, payload.data(), payload.size(),
                                        viewer->control_data_label_.c_str()) == 0;
  }
  return owner_.SendControllerData(remote_id, payload.data(), payload.size(),
                                   kControlStream) == 0;
}

bool SessionChatController::SendText(const std::string& remote_id,
                                     const std::string& text, bool auto_paste) {
  if (remote_id.empty() || text.empty()) return false;
  RemoteAction action{};
  action.type = ControlType::session_chat;
  action.chat.id = NextMessageId();
  action.chat.kind = "text";
  action.chat.text = text;
  action.chat.auto_paste = auto_paste;
  if (!SendControlAction(remote_id, action)) return false;

  {
    std::lock_guard lock(mutex_);
    auto& list = history_[remote_id];
    list.push_back(SessionChatItem{
        action.chat.id, remote_id, true, "text", text, "", "", 0,
        CurrentTimeLabel(), true});
    if (list.size() > kMaxHistoryPerPeer) list.erase(list.begin());
  }
  revision_.fetch_add(1, std::memory_order_release);
  return true;
}

bool SessionChatController::SendFile(const std::string& remote_id,
                                     const std::string& local_path,
                                     const std::string& kind_hint,
                                     bool auto_paste, bool has_drop_point,
                                     int drop_x, int drop_y) {
  if (remote_id.empty() || local_path.empty()) return false;
  std::error_code ec;
  const auto fs_path = PathFromUtf8(local_path);
  if (std::filesystem::is_directory(fs_path, ec)) {
    bool any_sent = false;
    size_t count = 0;
    for (std::filesystem::recursive_directory_iterator it(
             fs_path, std::filesystem::directory_options::skip_permission_denied, ec),
         end;
         !ec && it != end && count < 128; it.increment(ec)) {
      std::error_code entry_ec;
      if (it->is_symlink(entry_ec)) {
        it.disable_recursion_pending();
        continue;
      }
      if (!it->is_regular_file(entry_ec)) continue;
      const auto fname = it->path().filename().u8string();
      const std::string fname_str(fname.begin(), fname.end());
      if (fname_str == ".DS_Store" || fname_str == "Thumbs.db") continue;
      const auto u8 = it->path().u8string();
      if (SendFile(remote_id, std::string(u8.begin(), u8.end()), kind_hint,
                   auto_paste, has_drop_point, drop_x, drop_y)) {
        any_sent = true;
        ++count;
      }
    }
    return any_sent;
  }
  ec.clear();
  if (!std::filesystem::is_regular_file(fs_path, ec)) return false;
  const uint64_t size = std::filesystem::file_size(fs_path, ec);
  if (ec) return false;

  const auto viewer = owner_.FindRemoteSession(remote_id);
  const std::string file_label = viewer ? viewer->file_label_ : owner_.file_label_;
  if (!owner_.transfers_.ProcessSelectedFile(local_path, viewer, file_label, remote_id)) {
    return false;
  }

  const std::string file_name = file_transfer::Session::SafeName(BaseNameUtf8(local_path));
  const std::string resolved_kind = kind_hint.empty() ? DetectKind(file_name) : kind_hint;

  RemoteAction action{};
  action.type = ControlType::session_chat;
  action.chat.id = NextMessageId();
  action.chat.kind = resolved_kind;
  action.chat.file_name = file_name;
  action.chat.file_size = size;
  action.chat.auto_paste = auto_paste;
  action.chat.has_drop_point = has_drop_point;
  action.chat.drop_x = drop_x;
  action.chat.drop_y = drop_y;
  SendControlAction(remote_id, action);

  if (resolved_kind != "drop_paste" && resolved_kind != "drag_out_paste") {
    std::lock_guard lock(mutex_);
    auto& list = history_[remote_id];
    list.push_back(SessionChatItem{
        action.chat.id, remote_id, true, resolved_kind, "", file_name,
        local_path, size, CurrentTimeLabel(), true});
    if (list.size() > kMaxHistoryPerPeer) list.erase(list.begin());
    revision_.fetch_add(1, std::memory_order_release);
  }
  return true;
}

bool SessionChatController::SendClipboardImage(const std::string& remote_id,
                                               bool auto_paste) {
  const std::string b64 = Clipboard::GetImagePngBase64(256 * 1024 * 1024);
  if (b64.empty()) return false;
  const std::vector<uint8_t> raw = DecodeBase64Simple(b64);
  if (raw.size() < 4) return false;
  const bool is_png = (raw[0] == 0x89 && raw[1] == 0x50 && raw[2] == 0x4E && raw[3] == 0x47);
  const std::string ext = is_png ? ".png" : ".jpg";

  std::error_code ec;
  const auto temp_dir = std::filesystem::temp_directory_path(ec) / "yundesk_chat_media";
  std::filesystem::create_directories(temp_dir, ec);
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
  const auto out_path = temp_dir / ("clip_" + std::to_string(ms) + ext);
  std::ofstream out(out_path, std::ios::binary);
  if (!out.is_open()) return false;
  out.write(reinterpret_cast<const char*>(raw.data()),
            static_cast<std::streamsize>(raw.size()));
  out.close();
  if (!out) return false;

  const auto u8 = out_path.u8string();
  return SendFile(remote_id, std::string(u8.begin(), u8.end()), "image", auto_paste);
}

bool SessionChatController::SendFromClipboard(const std::string& remote_id,
                                              bool auto_paste) {
  if (auto files = Clipboard::GetFiles(); files && !files->empty()) {
    bool any = false;
    for (const auto& p : *files) {
      if (SendFile(remote_id, p, "", auto_paste)) any = true;
    }
    return any;
  }
  if (SendClipboardImage(remote_id, auto_paste)) return true;
  if (Clipboard::HasText()) {
    const std::string text = Clipboard::GetText();
    if (!text.empty()) return SendText(remote_id, text, auto_paste);
  }
  return false;
}

void SessionChatController::OnRemoteMessage(const std::string& remote_id,
                                            const SessionChatMessage& msg) {
  if (remote_id.empty()) return;
  if (msg.kind == "drag_out_export") {
    TriggerLocalDragOutExport(remote_id);
    return;
  }
  if (msg.kind == "transfer_pause") {
    const bool paused = (msg.text == "1");
    owner_.transfers_.SetPaused(paused);
    owner_.clipboard_.SetFileTransferPaused(paused);
    return;
  }
  if (msg.kind == "transfer_cancel") {
    owner_.transfers_.CancelAllActive();
    owner_.clipboard_.CancelActiveFileTransfers();
    return;
  }
  const std::string id = msg.id.empty() ? NextMessageId() : msg.id;

  if (msg.kind == "text") {
    {
      std::lock_guard lock(mutex_);
      auto& list = history_[remote_id];
      list.push_back(SessionChatItem{
          id, remote_id, false, "text", msg.text, "", "", 0,
          CurrentTimeLabel(), true});
      if (list.size() > kMaxHistoryPerPeer) list.erase(list.begin());
      unread_[remote_id] += 1;
      if (msg.auto_paste && !msg.text.empty()) {
        pending_pastes_.push_back(PendingAutoPaste{
            "text", msg.text, "", msg.has_drop_point, msg.drop_x, msg.drop_y});
      }
    }
    revision_.fetch_add(1, std::memory_order_release);
    return;
  }

  // Image, file, video, or drop_paste
  std::lock_guard lock(mutex_);
  const std::string safe_msg_name =
      msg.file_name.empty() ? std::string{} : file_transfer::Session::SafeName(msg.file_name);
  std::string matched_path;
  auto& recent = recent_received_[remote_id];
  for (auto it = recent.begin(); it != recent.end(); ++it) {
    if (it->file_name == msg.file_name || (!safe_msg_name.empty() && it->file_name == safe_msg_name)) {
      matched_path = it->saved_path;
      recent.erase(it);
      break;
    }
  }

  const bool is_silent_paste = (msg.kind == "drop_paste" || msg.kind == "drag_out_paste");
  if (!is_silent_paste) {
    auto& list = history_[remote_id];
    list.push_back(SessionChatItem{
        id, remote_id, false, msg.kind, msg.text,
        safe_msg_name.empty() ? msg.file_name : safe_msg_name,
        matched_path, msg.file_size, CurrentTimeLabel(), !matched_path.empty()});
    if (list.size() > kMaxHistoryPerPeer) list.erase(list.begin());
    unread_[remote_id] += 1;
    revision_.fetch_add(1, std::memory_order_release);
  }

  if (!matched_path.empty()) {
    if (msg.auto_paste) {
      PendingAutoPaste task{
          msg.kind, "", matched_path, msg.has_drop_point, msg.drop_x, msg.drop_y};
      if (msg.kind == "drag_out_paste" && drag_out_.phase == DragOutState::Phase::WaitingDrop) {
        drag_out_deferred_pastes_.push_back(std::move(task));
      } else {
        if (msg.kind == "drag_out_paste" && drag_out_.phase == DragOutState::Phase::DropReady &&
            std::chrono::steady_clock::now() <= drag_out_.deadline) {
          task.has_drop_point = true;
          task.drop_x = drag_out_.drop_x;
          task.drop_y = drag_out_.drop_y;
        }
        pending_pastes_.push_back(std::move(task));
      }
    }
  } else if (!safe_msg_name.empty()) {
    auto& pending = pending_files_[remote_id];
    pending.push_back(PendingFileExpectation{
        id, msg.kind, safe_msg_name, msg.auto_paste,
        msg.has_drop_point, msg.drop_x, msg.drop_y});
    if (pending.size() > 64) pending.pop_front();
  }
}

void SessionChatController::OnFileReceived(const std::string& remote_id,
                                           const std::string& file_name,
                                           const std::string& saved_path,
                                           uint64_t file_size) {
  if (remote_id.empty() || saved_path.empty()) return;
  bool changed = false;
  {
    std::lock_guard lock(mutex_);
    auto& pending = pending_files_[remote_id];
    bool matched = false;
    const std::string safe_file_name = file_transfer::Session::SafeName(file_name);
    for (auto it = pending.begin(); it != pending.end(); ++it) {
      if (it->file_name == file_name || file_transfer::Session::SafeName(it->file_name) == safe_file_name) {
        matched = true;
        if (it->kind != "drop_paste" && it->kind != "drag_out_paste") {
          auto& list = history_[remote_id];
          for (auto& item : list) {
            if (item.id == it->item_id) {
              item.local_path = saved_path;
              if (file_size > 0) item.file_size = file_size;
              item.ready = true;
              changed = true;
              break;
            }
          }
        }
        if (it->auto_paste) {
          PendingAutoPaste task{
              it->kind, "", saved_path,
              it->has_drop_point, it->drop_x, it->drop_y};
          if (it->kind == "drag_out_paste" && drag_out_.phase == DragOutState::Phase::WaitingDrop) {
            drag_out_deferred_pastes_.push_back(std::move(task));
          } else {
            if (it->kind == "drag_out_paste" && drag_out_.phase == DragOutState::Phase::DropReady &&
                std::chrono::steady_clock::now() <= drag_out_.deadline) {
              task.has_drop_point = true;
              task.drop_x = drag_out_.drop_x;
              task.drop_y = drag_out_.drop_y;
            }
            pending_pastes_.push_back(std::move(task));
          }
        }
        pending.erase(it);
        break;
      }
    }
    if (!matched) {
      auto& recent = recent_received_[remote_id];
      recent.push_back(RecentReceivedFile{file_name, saved_path, file_size});
      if (recent.size() > 32) recent.pop_front();
    }
  }
  if (changed) revision_.fetch_add(1, std::memory_order_release);
}

void SessionChatController::ExecuteAutoPaste(const PendingAutoPaste& task) {
  LOG_INFO("SessionChat auto-paste: kind={}, path={}, has_drop_point={} ({},{})",
           task.kind, task.local_path, task.has_drop_point, task.drop_x, task.drop_y);
  if (task.kind == "text") {
    if (!task.text.empty()) {
      owner_.clipboard_.SetLocalTextWithoutSync(task.text);
      if (task.has_drop_point) {
        InjectLocalClickAndPaste(true, task.drop_x, task.drop_y);
      } else {
        InjectLocalPasteShortcutOnly();
      }
    }
    return;
  }
  if (task.local_path.empty()) return;
  const std::string detected = DetectKind(task.local_path);
  bool wrote = false;
  if (detected == "image") {
    wrote = owner_.clipboard_.SetLocalImageFileWithoutSync(task.local_path);
    if (!wrote) {
      std::string b64;
      if (LoadFileAsBase64(task.local_path, 256 * 1024 * 1024, b64)) {
        wrote = owner_.clipboard_.SetLocalTextWithoutSync("\x01YUNDESK_IMG_PNG:" + b64);
      }
    }
  }
  if (!wrote) {
    wrote = owner_.clipboard_.SetLocalFilesWithoutSync({task.local_path});
  }
  if (wrote) {
    if (task.kind == "drag_out_paste" && task.has_drop_point &&
        IsPointOverSelfProcess(task.drop_x, task.drop_y)) {
      LOG_INFO("Drag-out paste skipped click/paste (dropped over YunDesk); file ready on clipboard");
      return;
    }
    InjectLocalClickAndPaste(task.has_drop_point, task.drop_x, task.drop_y);
  }
}

void SessionChatController::BeginDragOutWatch(const std::string& remote_id,
                                              int left, int top, int width, int height) {
  if (remote_id.empty() || width <= 0 || height <= 0) return;
  std::lock_guard lock(mutex_);
  drag_out_.phase = DragOutState::Phase::Watching;
  drag_out_.remote_id = remote_id;
  drag_out_.win_left = left;
  drag_out_.win_top = top;
  drag_out_.win_right = left + width;
  drag_out_.win_bottom = top + height;
  drag_out_deferred_pastes_.clear();
}

void SessionChatController::CancelDragOutWatch(const std::string& remote_id) {
  std::lock_guard lock(mutex_);
  if (drag_out_.phase == DragOutState::Phase::Watching &&
      (remote_id.empty() || drag_out_.remote_id == remote_id)) {
    drag_out_.phase = DragOutState::Phase::Idle;
  }
}

void SessionChatController::SendTransferPause(const std::string& remote_id, bool paused) {
  if (remote_id.empty()) return;
  RemoteAction action{};
  action.type = ControlType::session_chat;
  action.chat.id = NextMessageId();
  action.chat.kind = "transfer_pause";
  action.chat.text = paused ? "1" : "0";
  SendControlAction(remote_id, action);
}

void SessionChatController::SendTransferCancel(const std::string& remote_id) {
  if (remote_id.empty()) return;
  RemoteAction action{};
  action.type = ControlType::session_chat;
  action.chat.id = NextMessageId();
  action.chat.kind = "transfer_cancel";
  action.chat.text = "1";
  SendControlAction(remote_id, action);
}

void SessionChatController::TriggerLocalDragOutExport(const std::string& remote_id) {
  std::thread([this, remote_id] {
    const uint64_t before = Clipboard::ChangeCount();
    CancelLocalDragOnly();
    // Wait for macOS Finder / Windows Explorer drag-cancel animation to exit its modal loop.
#if defined(__APPLE__)
    std::this_thread::sleep_for(std::chrono::milliseconds(320));
#else
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
#endif
    uint64_t after = before;
    owner_.clipboard_.SuppressLocalSyncFor(std::chrono::milliseconds(1800));
    for (int attempt = 0; attempt < 2 && after == before; ++attempt) {
      if (attempt > 0) std::this_thread::sleep_for(std::chrono::milliseconds(180));
      SendLocalCopyShortcut();
      for (int i = 0; i < 12; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        after = Clipboard::ChangeCount();
        if (after != before) break;
      }
    }
    if (after == before) {
      LOG_INFO("Drag-out export: no selection copied (changeCount={})", after);
      return;
    }
    if (auto files = Clipboard::GetFiles(); files && !files->empty()) {
      LOG_INFO("Drag-out export: sending {} file(s) to {}", files->size(), remote_id);
      for (const auto& p : *files) {
        SendFile(remote_id, p, "drag_out_paste", true);
      }
      return;
    }
    const std::string b64 = Clipboard::GetImagePngBase64(256 * 1024 * 1024);
    if (!b64.empty()) {
      const std::vector<uint8_t> raw = DecodeBase64Simple(b64);
      if (raw.size() >= 4) {
        const bool is_png = (raw[0] == 0x89 && raw[1] == 0x50 && raw[2] == 0x4E && raw[3] == 0x47);
        const std::string ext = is_png ? ".png" : ".jpg";
        std::error_code ec;
        const auto temp_dir = std::filesystem::temp_directory_path(ec) / "yundesk_chat_media";
        std::filesystem::create_directories(temp_dir, ec);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        const auto out_path = temp_dir / ("dragout_" + std::to_string(ms) + ext);
        std::ofstream out(out_path, std::ios::binary);
        if (out.is_open()) {
          out.write(reinterpret_cast<const char*>(raw.data()),
                    static_cast<std::streamsize>(raw.size()));
          out.close();
          if (out) {
            const auto u8 = out_path.u8string();
            LOG_INFO("Drag-out export: sending clipboard image to {}", remote_id);
            SendFile(remote_id, std::string(u8.begin(), u8.end()), "drag_out_paste", true);
          }
        }
      }
    }
  }).detach();
}

void SessionChatController::Poll() {
  std::string trigger_export_remote;
  {
    std::lock_guard lock(mutex_);
    if (drag_out_.phase == DragOutState::Phase::Watching) {
      bool left_down = false;
      int gx = 0, gy = 0;
      if (!GetGlobalPointerState(left_down, gx, gy) || !left_down) {
        drag_out_.phase = DragOutState::Phase::Idle;
      } else {
        constexpr int kMargin = 24;
        const bool outside =
            gx < drag_out_.win_left - kMargin || gx > drag_out_.win_right + kMargin ||
            gy < drag_out_.win_top - kMargin || gy > drag_out_.win_bottom + kMargin;
        if (outside) {
          drag_out_.phase = DragOutState::Phase::WaitingDrop;
          drag_out_.deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
          trigger_export_remote = drag_out_.remote_id;
          LOG_INFO("Drag-out detected at ({},{}) outside [{},{}..{},{}], requesting export from {}",
                   gx, gy, drag_out_.win_left, drag_out_.win_top,
                   drag_out_.win_right, drag_out_.win_bottom, trigger_export_remote);
        }
      }
    } else if (drag_out_.phase == DragOutState::Phase::WaitingDrop) {
      bool left_down = false;
      int gx = 0, gy = 0;
      const auto now = std::chrono::steady_clock::now();
      if (now > drag_out_.deadline) {
        drag_out_.phase = DragOutState::Phase::Idle;
        drag_out_deferred_pastes_.clear();
      } else if (GetGlobalPointerState(left_down, gx, gy) && !left_down) {
        drag_out_.drop_x = gx;
        drag_out_.drop_y = gy;
        drag_out_.phase = DragOutState::Phase::DropReady;
        // Keep drop target alive for up to 10 minutes so large APKs/videos/zips
        // finished over slower links still auto-paste at the drop location.
        drag_out_.deadline = now + std::chrono::minutes(10);
        LOG_INFO("Drag-out released at ({},{}), flushing {} deferred paste(s)",
                 gx, gy, drag_out_deferred_pastes_.size());
        while (!drag_out_deferred_pastes_.empty()) {
          auto task = std::move(drag_out_deferred_pastes_.front());
          drag_out_deferred_pastes_.pop_front();
          task.has_drop_point = true;
          task.drop_x = gx;
          task.drop_y = gy;
          pending_pastes_.push_back(std::move(task));
        }
      }
    } else if (drag_out_.phase == DragOutState::Phase::DropReady &&
               std::chrono::steady_clock::now() > drag_out_.deadline) {
      drag_out_.phase = DragOutState::Phase::Idle;
    }
  }
  if (!trigger_export_remote.empty()) {
    RemoteAction action{};
    action.type = ControlType::session_chat;
    action.chat.id = NextMessageId();
    action.chat.kind = "drag_out_export";
    SendControlAction(trigger_export_remote, action);
  }
  std::deque<CompletedRecording> recordings;
  std::deque<PendingAutoPaste> tasks;
  {
    std::lock_guard lock(mutex_);
    if (!completed_recordings_.empty()) recordings.swap(completed_recordings_);
    if (!pending_pastes_.empty()) tasks.swap(pending_pastes_);
  }
  for (const auto& rec : recordings) {
    SendFile(rec.remote_id, rec.mp4_path, "video", rec.auto_paste);
  }
  for (const auto& task : tasks) {
    ExecuteAutoPaste(task);
  }
}

bool SessionChatController::StartRecording(const std::string& remote_id, bool auto_paste) {
  if (remote_id.empty() || recorder_.IsRecording()) return false;
  std::error_code ec;
  const auto dir = std::filesystem::temp_directory_path(ec) / "yundesk_recordings";
  std::filesystem::create_directories(dir, ec);
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
  const auto out = dir / ("yundesk_rec_" + std::to_string(ms) + ".mp4");
  const auto u8 = out.u8string();
  const std::string mp4_path(u8.begin(), u8.end());
  {
    std::lock_guard lock(mutex_);
    recording_remote_id_ = remote_id;
  }
  const bool started = recorder_.Start(
      mp4_path, [this, remote_id, auto_paste](const std::string& finished_path, bool ok) {
        {
          std::lock_guard lock(mutex_);
          recording_remote_id_.clear();
          if (ok && !finished_path.empty()) {
            completed_recordings_.push_back(
                CompletedRecording{remote_id, finished_path, auto_paste});
          }
        }
        revision_.fetch_add(1, std::memory_order_release);
      });
  if (!started) {
    std::lock_guard lock(mutex_);
    recording_remote_id_.clear();
  } else {
    revision_.fetch_add(1, std::memory_order_release);
  }
  return started;
}

void SessionChatController::StopRecording() {
  recorder_.Stop();
  revision_.fetch_add(1, std::memory_order_release);
}

std::string SessionChatController::RecordingRemoteId() const {
  std::lock_guard lock(mutex_);
  return recording_remote_id_;
}

std::vector<SessionChatItem> SessionChatController::ItemsFor(
    const std::string& remote_id) const {
  std::lock_guard lock(mutex_);
  const auto it = history_.find(remote_id);
  if (it == history_.end()) return {};
  return it->second;
}

int SessionChatController::UnreadCount(const std::string& remote_id) const {
  std::lock_guard lock(mutex_);
  const auto it = unread_.find(remote_id);
  return it == unread_.end() ? 0 : it->second;
}

void SessionChatController::MarkRead(const std::string& remote_id) {
  bool changed = false;
  {
    std::lock_guard lock(mutex_);
    auto it = unread_.find(remote_id);
    if (it != unread_.end() && it->second != 0) {
      it->second = 0;
      changed = true;
    }
  }
  if (changed) revision_.fetch_add(1, std::memory_order_release);
}

void SessionChatController::ClearPeer(const std::string& remote_id) {
  std::lock_guard lock(mutex_);
  history_.erase(remote_id);
  unread_.erase(remote_id);
  pending_files_.erase(remote_id);
  recent_received_.erase(remote_id);
  revision_.fetch_add(1, std::memory_order_release);
}

bool SessionChatController::CopyItemToClipboard(const std::string& remote_id,
                                                const std::string& item_id) {
  SessionChatItem found;
  {
    std::lock_guard lock(mutex_);
    const auto it = history_.find(remote_id);
    if (it == history_.end()) return false;
    auto pos = std::find_if(it->second.begin(), it->second.end(),
                            [&](const SessionChatItem& x) { return x.id == item_id; });
    if (pos == it->second.end()) return false;
    found = *pos;
  }
  if (found.kind == "text") {
    return owner_.clipboard_.SetLocalTextWithoutSync(found.text);
  }
  if (found.local_path.empty()) return false;
  if (found.kind == "image") {
    if (owner_.clipboard_.SetLocalImageFileWithoutSync(found.local_path)) {
      return true;
    }
    std::string b64;
    if (LoadFileAsBase64(found.local_path, 256 * 1024 * 1024, b64)) {
      if (owner_.clipboard_.SetLocalTextWithoutSync("\x01YUNDESK_IMG_PNG:" + b64)) {
        return true;
      }
    }
  }
  return owner_.clipboard_.SetLocalFilesWithoutSync({found.local_path});
}

bool SessionChatController::PasteItemToRemote(const std::string& remote_id,
                                              const std::string& item_id) {
  SessionChatItem found;
  {
    std::lock_guard lock(mutex_);
    const auto it = history_.find(remote_id);
    if (it == history_.end()) return false;
    auto pos = std::find_if(it->second.begin(), it->second.end(),
                            [&](const SessionChatItem& x) { return x.id == item_id; });
    if (pos == it->second.end()) return false;
    found = *pos;
  }
  if (found.kind == "text") {
    return SendText(remote_id, found.text, true);
  }
  if (found.local_path.empty()) return false;
  return SendFile(remote_id, found.local_path, "drop_paste", true);
}

bool SessionChatController::OpenLocalPath(const std::string& path) {
  if (path.empty()) return false;
#if defined(__APPLE__)
  std::string cmd = "open \"" + path + "\" &";
  return std::system(cmd.c_str()) == 0;
#elif defined(_WIN32)
  const auto native = PathFromUtf8(path).native();
  return reinterpret_cast<intptr_t>(
      ShellExecuteW(nullptr, L"open", native.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
#else
  std::string cmd = "xdg-open \"" + path + "\" >/dev/null 2>&1 &";
  return std::system(cmd.c_str()) == 0;
#endif
}

bool SessionChatController::RevealLocalPath(const std::string& path) {
  if (path.empty()) return false;
#if defined(__APPLE__)
  std::string cmd = "open -R \"" + path + "\" &";
  return std::system(cmd.c_str()) == 0;
#elif defined(_WIN32)
  const std::wstring arg = L"/select,\"" + PathFromUtf8(path).native() + L"\"";
  return reinterpret_cast<intptr_t>(
      ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL)) > 32;
#else
  const auto parent = PathFromUtf8(path).parent_path().u8string();
  std::string cmd = "xdg-open \"" + std::string(parent.begin(), parent.end()) + "\" >/dev/null 2>&1 &";
  return std::system(cmd.c_str()) == 0;
#endif
}

}  // namespace crossdesk

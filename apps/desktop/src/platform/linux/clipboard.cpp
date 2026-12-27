#include "clipboard.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/extensions/Xfixes.h>
#include <SDL3/SDL_clipboard.h>

#include <chrono>
#include <climits>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "platform/clipboard_backend.h"
#include "rd_log.h"
#include "clipboard_file_uri.h"

namespace crossdesk {

std::string Clipboard::GetText() {
  Display* display = XOpenDisplay(nullptr);
  if (!display) {
    char* sdl_text = SDL_GetClipboardText();
    if (!sdl_text) return {};
    std::string out(sdl_text);
    SDL_free(sdl_text);
    return out;
  }

  Window owner = XGetSelectionOwner(display, XA_PRIMARY);
  if (owner == None) {
    owner =
        XGetSelectionOwner(display, XInternAtom(display, "CLIPBOARD", False));
    if (owner == None) {
      XCloseDisplay(display);
      return {};
    }
  }

  Atom selection = XA_PRIMARY;
  Atom target = XInternAtom(display, "UTF8_STRING", False);
  if (target == None) target = XA_STRING;
  const Window window = XCreateSimpleWindow(
      display, DefaultRootWindow(display), 0, 0, 1, 1, 0, 0, 0);
  XSelectInput(display, window, PropertyChangeMask);
  XConvertSelection(display, selection, target, XA_PRIMARY, window,
                    CurrentTime);

  std::string result;
  bool done = false;
  while (!done) {
    XEvent event = {};
    XNextEvent(display, &event);
    if (event.type != SelectionNotify) continue;
    if (event.xselection.property == None) {
      if (selection == XA_PRIMARY) {
        selection = XInternAtom(display, "CLIPBOARD", False);
        XConvertSelection(display, selection, target, XA_PRIMARY, window,
                          CurrentTime);
        continue;
      }
      break;
    }

    Atom actual_type = None;
    int actual_format = 0;
    unsigned long item_count = 0;
    unsigned long bytes_after = 0;
    unsigned char* data = nullptr;
    if (XGetWindowProperty(display, window, XA_PRIMARY, 0, LONG_MAX / 4,
                           False, AnyPropertyType, &actual_type,
                           &actual_format, &item_count, &bytes_after,
                           &data) == Success) {
      if (data) {
        result.assign(reinterpret_cast<char*>(data), item_count);
        XFree(data);
      }
      done = true;
    }
  }

  XDestroyWindow(display, window);
  XCloseDisplay(display);
  return result;
}

bool Clipboard::SetText(const std::string& text) {
  Display* display = XOpenDisplay(nullptr);
  if (!display) {
    return SDL_SetClipboardText(text.c_str());
  }

  const Window window = XCreateSimpleWindow(
      display, DefaultRootWindow(display), 0, 0, 1, 1, 0, 0, 0);
  const Atom clipboard = XInternAtom(display, "CLIPBOARD", False);
  const Atom utf8 = XInternAtom(display, "UTF8_STRING", False);
  const Atom targets = XInternAtom(display, "TARGETS", False);
  XSetSelectionOwner(display, clipboard, window, CurrentTime);
  if (XGetSelectionOwner(display, clipboard) != window) {
    XDestroyWindow(display, window);
    XCloseDisplay(display);
    return false;
  }

  XChangeProperty(display, window, XA_PRIMARY, utf8, 8, PropModeReplace,
                  reinterpret_cast<const unsigned char*>(text.data()),
                  static_cast<int>(text.size()));
  while (true) {
    XEvent event = {};
    XNextEvent(display, &event);
    if (event.type == SelectionClear) break;
    if (event.type != SelectionRequest) continue;

    const XSelectionRequestEvent& request = event.xselectionrequest;
    XSelectionEvent response = {};
    response.type = SelectionNotify;
    response.display = request.display;
    response.requestor = request.requestor;
    response.selection = request.selection;
    response.time = request.time;
    response.target = request.target;
    response.property = request.property;
    if (request.target == targets) {
      Atom supported[] = {utf8, XA_STRING, targets};
      XChangeProperty(display, request.requestor, request.property, XA_ATOM,
                      32, PropModeReplace,
                      reinterpret_cast<unsigned char*>(supported), 3);
    } else if (request.target == utf8 || request.target == XA_STRING) {
      XChangeProperty(display, request.requestor, request.property,
                      request.target, 8, PropModeReplace,
                      reinterpret_cast<const unsigned char*>(text.data()),
                      static_cast<int>(text.size()));
    } else {
      response.property = None;
    }
    XSendEvent(display, request.requestor, False, 0,
               reinterpret_cast<XEvent*>(&response));
    XSync(display, False);
  }

  XDestroyWindow(display, window);
  XCloseDisplay(display);
  return true;
}

bool Clipboard::HasText() {
  Display* display = XOpenDisplay(nullptr);
  if (!display) return SDL_HasClipboardText();
  const Atom clipboard = XInternAtom(display, "CLIPBOARD", False);
  Window owner = XGetSelectionOwner(display, clipboard);
  if (owner == None) owner = XGetSelectionOwner(display, XA_PRIMARY);
  XCloseDisplay(display);
  return owner != None;
}

std::optional<std::vector<std::string>> Clipboard::GetFiles(size_t limit) {
  for (const char* type : {"x-special/gnome-copied-files", "text/uri-list"}) {
    if (!SDL_HasClipboardData(type)) continue;
    size_t size = 0;
    void* data = SDL_GetClipboardData(type, &size);
    std::vector<std::string> paths;
    if (data && (limit > 128 || size <= 1024 * 1024))
      paths = clipboard_uri::Decode(std::string_view(static_cast<const char*>(data), size));
    SDL_free(data);
    if (paths.empty()) return std::nullopt;
    return paths;
  }
  return std::vector<std::string>{};
}

uint64_t Clipboard::ChangeCount() { return 0; }

bool Clipboard::SetFiles(const std::vector<std::string>& paths) {
  if (paths.empty()) return false;
  struct Payload { std::string uri, gnome; };
  // SDL can retain userdata even when its backend reports a failed set. Keep
  // ownership here and clear SDL's reference before destroying failed offers.
  static std::unique_ptr<Payload> offered;
  auto payload = std::make_unique<Payload>();
  for (const auto& path : paths) {
    if (path.empty() || path.front() != '/') return false;
    payload->uri += clipboard_uri::Encode(path) + "\r\n";
    payload->gnome += "\n" + clipboard_uri::Encode(path);
  }
  payload->gnome = "copy" + payload->gnome;
  const char* types[] = {"text/uri-list", "x-special/gnome-copied-files"};
  const bool ok = SDL_SetClipboardData(
      [](void* user, const char* type, size_t* size) -> const void* {
        if (!type) return nullptr;
        auto* payload = static_cast<Payload*>(user);
        const auto& value = std::string_view(type) == "text/uri-list" ? payload->uri : payload->gnome;
        *size = value.size(); return value.data();
      }, nullptr, payload.get(), types, 2);
  if (ok) offered = std::move(payload);
  else SDL_ClearClipboardData();
  return ok;
}

namespace platform {

void RunClipboardMonitor(int check_interval_ms) {
  Display* display = XOpenDisplay(nullptr);
  if (!display) {
    LOG_INFO("Pure Wayland clipboard monitoring active (SDL3 fallback)");
    std::string last_observed;
    while (ClipboardMonitoring()) {
      std::this_thread::sleep_for(
          std::chrono::milliseconds(check_interval_ms > 0 ? check_interval_ms : 120));
      if (!ClipboardMonitoring()) break;
      char* cur = SDL_GetClipboardText();
      std::string next = cur ? std::string(cur) : std::string{};
      if (cur) SDL_free(cur);
      if (next != last_observed) {
        last_observed = std::move(next);
        HandleClipboardChange();
      }
    }
    return;
  }

  int event_base = 0;
  int error_base = 0;
  if (!XFixesQueryExtension(display, &event_base, &error_base)) {
    LOG_WARN("XFixes extension not available, falling back to polling");
    XCloseDisplay(display);
    while (ClipboardMonitoring()) {
      std::this_thread::sleep_for(
          std::chrono::milliseconds(check_interval_ms > 0 ? check_interval_ms
                                                           : 100));
      if (ClipboardMonitoring()) HandleClipboardChange();
    }
    return;
  }

  const Atom clipboard = XInternAtom(display, "CLIPBOARD", False);
  const Window event_window = XCreateSimpleWindow(
      display, DefaultRootWindow(display), 0, 0, 1, 1, 0, 0, 0);
  XFixesSelectSelectionInput(display, event_window, clipboard,
                             XFixesSetSelectionOwnerNotifyMask |
                                 XFixesSelectionWindowDestroyNotifyMask |
                                 XFixesSelectionClientCloseNotifyMask);
  LOG_INFO("Clipboard event monitoring started (Linux XFixes)");

  while (ClipboardMonitoring()) {
    while (ClipboardMonitoring() && XPending(display) > 0) {
      XEvent event = {};
      XNextEvent(display, &event);
      if (event.type == event_base + XFixesSelectionNotify) {
        HandleClipboardChange();
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }

  XFixesSelectSelectionInput(display, event_window, clipboard, 0);
  XDestroyWindow(display, event_window);
  XCloseDisplay(display);
}

void WakeClipboardMonitor() {}

}  // namespace platform
namespace {
std::string Base64EncodeLinux(const uint8_t* data, size_t len) {
  static constexpr char kTable[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((len + 2) / 3) * 4);
  for (size_t i = 0; i < len; i += 3) {
    const uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                       (i + 1 < len ? (static_cast<uint32_t>(data[i + 1]) << 8) : 0u) |
                       (i + 2 < len ? static_cast<uint32_t>(data[i + 2]) : 0u);
    out.push_back(kTable[(v >> 18) & 0x3F]);
    out.push_back(kTable[(v >> 12) & 0x3F]);
    out.push_back(i + 1 < len ? kTable[(v >> 6) & 0x3F] : '=');
    out.push_back(i + 2 < len ? kTable[v & 0x3F] : '=');
  }
  return out;
}

std::vector<uint8_t> Base64DecodeLinux(const std::string& in) {
  std::vector<uint8_t> out;
  out.reserve((in.size() * 3) / 4);
  uint32_t buf = 0;
  int bits = 0;
  for (unsigned char c : in) {
    int val = -1;
    if (c >= 'A' && c <= 'Z') val = c - 'A';
    else if (c >= 'a' && c <= 'z') val = c - 'a' + 26;
    else if (c >= '0' && c <= '9') val = c - '0' + 52;
    else if (c == '+') val = 62;
    else if (c == '/') val = 63;
    else if (c == '=') break;
    if (val < 0) continue;
    buf = (buf << 6) | static_cast<uint32_t>(val);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<uint8_t>((buf >> bits) & 0xFFu));
    }
  }
  return out;
}
}  // namespace

std::string Clipboard::GetImagePngBase64(size_t max_raw_bytes) {
  for (const char* mime : {"image/png", "image/jpeg"}) {
    if (!SDL_HasClipboardData(mime)) continue;
    size_t size = 0;
    void* data = SDL_GetClipboardData(mime, &size);
    std::string b64;
    if (data && size >= 4 && size <= max_raw_bytes) {
      b64 = Base64EncodeLinux(static_cast<const uint8_t*>(data), size);
    }
    SDL_free(data);
    if (!b64.empty()) return b64;
  }
  return "";
}

bool Clipboard::SetImageFile(const std::string& path) {
  if (path.empty() || path.front() != '/') return false;
  struct ImagePayload {
    std::string uri, gnome, raw, mime;
  };
  static std::unique_ptr<ImagePayload> offered_img;
  auto payload = std::make_unique<ImagePayload>();
  payload->uri = clipboard_uri::Encode(path) + "\r\n";
  payload->gnome = "copy\n" + clipboard_uri::Encode(path);
  std::ifstream in(path, std::ios::binary);
  if (in.is_open()) {
    payload->raw.assign((std::istreambuf_iterator<char>(in)),
                        std::istreambuf_iterator<char>());
    if (payload->raw.size() >= 4) {
      const auto* b = reinterpret_cast<const uint8_t*>(payload->raw.data());
      payload->mime = (b[0] == 0x89 && b[1] == 0x50 && b[2] == 0x4E && b[3] == 0x47)
          ? "image/png" : "image/jpeg";
    }
  }
  if (payload->mime.empty()) return SetFiles({path});
  const char* types[] = {payload->mime.c_str(), "text/uri-list", "x-special/gnome-copied-files"};
  const bool ok = SDL_SetClipboardData(
      [](void* user, const char* type, size_t* size) -> const void* {
        if (!type) return nullptr;
        auto* p = static_cast<ImagePayload*>(user);
        const std::string_view t(type);
        const std::string& v = (t == "text/uri-list") ? p->uri
                             : (t == "x-special/gnome-copied-files") ? p->gnome
                             : p->raw;
        *size = v.size();
        return v.data();
      }, nullptr, payload.get(), types, 3);
  if (ok) offered_img = std::move(payload);
  else SDL_ClearClipboardData();
  return ok;
}

bool Clipboard::SetImagePngBase64(const std::string& base64) {
  const auto bytes = Base64DecodeLinux(base64);
  if (bytes.size() < 4) return false;
  const bool is_png = (bytes[0] == 0x89 && bytes[1] == 0x50 && bytes[2] == 0x4E && bytes[3] == 0x47);
  std::error_code ec;
  const auto dir = std::filesystem::temp_directory_path(ec) / "yundesk_clipboard";
  if (ec) return false;
  std::filesystem::create_directories(dir, ec);
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
  const auto path = dir / ("screenshot_" + std::to_string(ms) + (is_png ? ".png" : ".jpg"));
  std::ofstream out(path, std::ios::binary);
  if (!out.is_open()) return false;
  out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  out.close();
  return out.good() && SetImageFile(path.string());
}

bool Clipboard::HasImage() {
  return SDL_HasClipboardData("image/png") || SDL_HasClipboardData("image/jpeg") ||
         SDL_HasClipboardData("image/bmp");
}

bool Clipboard::IsRemoteWrite() { return false; }
bool Clipboard::IsRestored() { return false; }
bool Clipboard::IsSensitive() {
  constexpr char kHint[] = "x-kde-passwordManagerHint";
  if (!SDL_HasClipboardData(kHint)) return false;
  size_t size = 0;
  void* data = SDL_GetClipboardData(kHint, &size);
  const bool secret =
      !data || std::string_view(static_cast<const char*>(data), size).substr(0, 6) == "secret";
  SDL_free(data);
  return secret;
}

}  // namespace crossdesk

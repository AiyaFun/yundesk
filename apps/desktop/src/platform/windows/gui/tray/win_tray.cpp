#include "win_tray.h"

#include <SDL3/SDL.h>

#include "localization.h"

#include <string>
#include <utility>

namespace crossdesk {

namespace {

// Menus take "&" as the mark of a keyboard shortcut unless it is doubled.
std::wstring MenuText(const std::string& utf8) {
  const int size = static_cast<int>(utf8.size());
  std::wstring wide(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, utf8.data(), size, nullptr, 0)), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), size, wide.data(), static_cast<int>(wide.size()));
  std::wstring text;
  for (const wchar_t c : wide) text.append(c == L'&' ? 2 : 1, c);
  return text;
}

}  // namespace

WinTray::WinTray(HWND app_hwnd, HICON icon, const std::wstring& tooltip,
                 int language_index)
    : app_hwnd_(app_hwnd),
      language_index_(language_index),
      icon_host_(icon, tooltip, [this](MSG* msg) { HandleTrayMessage(msg); }) {}

WinTray::WinTray(std::function<void()> show_window,
                 std::function<void()> hide_window,
                 std::function<void()> open_settings,
                 std::function<void()> exit_app, HICON icon,
                 const std::wstring& tooltip, int language_index)
    : app_hwnd_(nullptr),
      language_index_(language_index),
      show_window_(std::move(show_window)),
      hide_window_(std::move(hide_window)),
      open_settings_(std::move(open_settings)),
      exit_app_(std::move(exit_app)),
      icon_host_(icon, tooltip, [this](MSG* msg) { HandleTrayMessage(msg); }) {}

WinTray::~WinTray() { RemoveTrayIcon(); }

bool WinTray::IsReady() const { return icon_host_.IsReady(); }

void WinTray::ProcessEvents() { icon_host_.ProcessEvents(); }

bool WinTray::MinimizeToTray() {
  if (!EnsureTrayIcon()) return false;
  if (hide_window_) {
    hide_window_();
  } else if (app_hwnd_) {
    ShowWindow(app_hwnd_, SW_HIDE);
  }
  return true;
}

bool WinTray::EnsureTrayIcon() { return icon_host_.EnsureTrayIcon(); }

void WinTray::RemoveTrayIcon() { icon_host_.RemoveTrayIcon(); }

void WinTray::ShowApplicationWindow() {
  if (show_window_) {
    show_window_();
  } else if (app_hwnd_) {
    ShowWindow(app_hwnd_, SW_SHOW);
    SetForegroundWindow(app_hwnd_);
  }
}

void WinTray::OpenSettings() {
  if (open_settings_) {
    open_settings_();
  } else {
    ShowApplicationWindow();
  }
}

void WinTray::SetCaptureActions(CaptureActions actions) { capture_ = std::move(actions); }

bool WinTray::HandleTrayMessage(MSG* msg) {
  if (!msg || msg->message != WM_TRAY_CALLBACK) return false;

  switch (LOWORD(msg->lParam)) {
    case WM_LBUTTONDBLCLK:
    case WM_LBUTTONUP: {
      ShowApplicationWindow();
      break;
    }

    case WM_RBUTTONUP: {
      POINT pt;
      GetCursorPos(&pt);
      HMENU menu = CreatePopupMenu();
      HBRUSH menu_background = CreateSolidBrush(RGB(255, 255, 255));
      if (menu_background) {
        MENUINFO menu_info{};
        menu_info.cbSize = sizeof(menu_info);
        menu_info.fMask = MIM_BACKGROUND | MIM_APPLYTOSUBMENUS;
        menu_info.hbrBack = menu_background;
        SetMenuInfo(menu, &menu_info);
      }

      const bool recording = capture_.is_recording && capture_.is_recording();
      if (capture_.trigger && (!capture_.enabled || capture_.enabled())) {
        std::wstring label = MenuText(localization::Literal(
            recording ? "停止录制" : "截图 / 录屏 / 翻译", language_index_));
        const std::string shortcut =
            capture_.shortcut_label && !recording ? capture_.shortcut_label(0) : std::string();
        // Shortcuts are plain ASCII; anything else says that there is none.
        if (!shortcut.empty() && static_cast<unsigned char>(shortcut[0]) < 0x80) {
          label += L"\t" + std::wstring(shortcut.begin(), shortcut.end());
        }
        AppendMenuW(menu, MF_STRING, 1010, label.c_str());
        if (capture_.auto_translate) {
          AppendMenuW(menu, MF_STRING | (capture_.auto_translate() ? MF_CHECKED : MF_UNCHECKED), 1011,
                      MenuText(localization::Literal("选中文字后自动翻译", language_index_)).c_str());
        }
        AppendMenuW(menu, MF_STRING, 1012,
                    MenuText(localization::Literal("截图与翻译设置...", language_index_)).c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
      }
      AppendMenuW(menu, MF_STRING, 1002,
                  localization::GetShowMainWindowLabel(language_index_));
      AppendMenuW(menu, MF_STRING, 1003,
                  localization::GetSettingsLabel(language_index_));
      AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
      AppendMenuW(menu, MF_STRING, 1001,
                  localization::GetExitProgramLabel(language_index_));

      SetForegroundWindow(icon_host_.hwnd());
      int cmd =
          TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN,
                         pt.x, pt.y, 0, icon_host_.hwnd(), nullptr);
      DestroyMenu(menu);
      if (menu_background) {
        DeleteObject(menu_background);
      }

      // handle menu command
      if (cmd == 1001) {
        if (exit_app_) {
          exit_app_();
        } else {
          SDL_Event event;
          event.type = SDL_EVENT_QUIT;
          SDL_PushEvent(&event);
        }
      } else if (cmd == 1002) {
        ShowApplicationWindow();
      } else if (cmd == 1003) {
        OpenSettings();
      } else if (cmd == 1010 && capture_.trigger) {
        capture_.trigger(recording ? 1 : 0);  // 1 is ScreenRecord, which also stops
      } else if (cmd == 1011 && capture_.set_auto_translate) {
        capture_.set_auto_translate(!capture_.auto_translate());
      } else if (cmd == 1012 && capture_.open_settings) {
        capture_.open_settings();
      }
      break;
    }
  }
  return true;
}
}  // namespace crossdesk

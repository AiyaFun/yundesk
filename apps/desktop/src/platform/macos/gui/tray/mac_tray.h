/*
 * @Author: DI JUNKUN
 * @Date: 2026-06-23
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _MAC_TRAY_H_
#define _MAC_TRAY_H_

#include <functional>
#include <memory>
#include <string>

struct SDL_Window;

namespace crossdesk {

struct MacTrayImpl;

// Activates the app and focuses the restored Slint window's current NSView.
bool MacActivateWindow(void* appkit_view);

class MacTray {
 public:
  enum class ReopenRequest { None, Dock, MainWindow };

  MacTray(::SDL_Window* app_window, const std::string& tooltip,
          int language_index);
  MacTray(std::function<void()> show_window,
          std::function<void()> hide_window,
          std::function<void()> open_settings,
          std::function<void()> exit_app,
          const std::string& tooltip, int language_index);
  ~MacTray();

  bool MinimizeToTray();
  // Keep the Dock available while another normal window is open or minimized.
  void SyncDockVisibility();
  void RemoveTrayIcon();
  ReopenRequest TakeReopenRequest();

  // Optional screen capture toolkit menu actions (mode index matches CaptureMode).
  void SetCaptureActions(std::function<void(int)> trigger_mode,
                         std::function<bool()> is_recording,
                         std::function<std::string(int)> shortcut_label = {},
                         std::function<void()> open_shortcut_settings = {},
                         std::function<bool()> auto_translate = {},
                         std::function<void(bool)> set_auto_translate = {},
                         // Nothing is shown while the tools are off.
                         std::function<bool()> enabled = {});

 private:
  std::unique_ptr<MacTrayImpl> impl_;
};

}  // namespace crossdesk

#endif  // _MAC_TRAY_H_

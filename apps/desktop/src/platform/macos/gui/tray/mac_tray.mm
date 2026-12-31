#include "mac_tray.h"

#if defined(__APPLE__)

#include <SDL3/SDL.h>

#import <Cocoa/Cocoa.h>
#import <CoreServices/CoreServices.h>

#include "localization.h"

#include <utility>

@interface CrossDeskMacTrayTarget : NSObject
- (instancetype)initWithOwner:(crossdesk::MacTrayImpl *)owner;
- (void)statusItemClicked:(id)sender;
- (void)captureAction:(id)sender;
- (void)openCaptureShortcuts:(id)sender;
- (void)toggleAutoTranslate:(id)sender;
- (void)showMainWindow:(id)sender;
- (void)openSettings:(id)sender;
- (void)exitApplication:(id)sender;
- (void)reopenApplication:(NSAppleEventDescriptor *)event
               withReply:(NSAppleEventDescriptor *)reply;
@end

namespace crossdesk {

namespace {
constexpr unsigned char kDockIcon[] = {
#include "crossdesk.icns.h"
};

constexpr unsigned char kStatusItemSvg[] = {
#include "status_item.svg.h"
};
}  // namespace

struct MacTrayImpl {
  explicit MacTrayImpl(::SDL_Window *window, std::string tray_tooltip,
                       int language_index_value)
      : app_window(window),
        tooltip(std::move(tray_tooltip)),
        language_index(language_index_value),
        target([[CrossDeskMacTrayTarget alloc] initWithOwner:this]) {
    EnsureStatusItem();
    InstallReopenHandler();
  }

  explicit MacTrayImpl(std::function<void()> show_window_callback,
                       std::function<void()> hide_window_callback,
                       std::function<void()> open_settings_callback,
                       std::function<void()> exit_callback,
                       std::string tray_tooltip, int language_index_value)
      : show_window(std::move(show_window_callback)),
        hide_window(std::move(hide_window_callback)),
        open_settings(std::move(open_settings_callback)),
        exit_app(std::move(exit_callback)),
        tooltip(std::move(tray_tooltip)),
        language_index(language_index_value),
        target([[CrossDeskMacTrayTarget alloc] initWithOwner:this]) {
    EnsureStatusItem();
    InstallReopenHandler();
  }

  ~MacTrayImpl() {
    [[NSAppleEventManager sharedAppleEventManager]
        removeEventHandlerForEventClass:kCoreEventClass
                            andEventID:kAEReopenApplication];
    RemoveTrayIcon();
    target = nil;
  }

  bool MinimizeToTray() {
    EnsureStatusItem();
    if (![status_item button]) return false;
    if (hide_window) {
      hide_window();
    } else if (app_window) {
      SDL_HideWindow(app_window);
    }
    SyncDockVisibility();
    return true;
  }

  void SyncDockVisibility() {
    // Cmd-H hides the application as a whole. Keep its Dock entry available
    // so it can be unhidden; only closing individual windows enters tray mode.
    if ([NSApp isHidden]) return;

    bool has_window = false;
    for (NSWindow *window in [NSApp windows]) {
      // A miniaturized NSWindow may no longer be eligible to become main,
      // but it still needs a Dock entry from which the user can restore it.
      if ([window isMiniaturized] ||
          ([window canBecomeMainWindow] && [window isVisible])) {
        has_window = true;
        break;
      }
    }
    const NSApplicationActivationPolicy policy = has_window
        ? NSApplicationActivationPolicyRegular
        : NSApplicationActivationPolicyAccessory;
    if (!policy_synced || has_window != had_dock_window) {
      if ([NSApp activationPolicy] != policy) {
        [NSApp setActivationPolicy:policy];
      }
      policy_synced = true;
    }
    if (has_window && !had_dock_window) {
      NSDockTile *tile = [NSApp dockTile];
      [tile display];
      // The Dock can replace the first drawing with the executable's file icon
      // while registering the tile. Redraw once after that transition.
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC),
                     dispatch_get_main_queue(), ^{
        if ([NSApp activationPolicy] == NSApplicationActivationPolicyRegular) {
          [tile display];
        }
      });
    }
    had_dock_window = has_window;
  }

  void RemoveTrayIcon() {
    if (!status_item) {
      return;
    }

    [[NSStatusBar systemStatusBar] removeStatusItem:status_item];
    status_item = nil;
  }

  void ShowWindow() {
    // Restore normal application behavior before showing or focusing a window.
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    policy_synced = false;
    if (show_window) {
      show_window();
    } else if (app_window) {
      SDL_ShowWindow(app_window);
      SDL_RaiseWindow(app_window);
    }
    [NSApp activateIgnoringOtherApps:YES];
  }

  void ShowMenu() {
    EnsureStatusItem();
    if (!status_item) {
      return;
    }

    NSMenu *menu = [[NSMenu alloc] initWithTitle:@"YunDesk"];
    [menu setAppearance:[NSAppearance appearanceNamed:NSAppearanceNameAqua]];

    if (trigger_capture && (!capture_enabled || capture_enabled())) {
      const auto tr = [this](const char *text) {
        return localization::Literal(text, language_index);
      };
      const bool recording = is_recording && is_recording();
      std::string hk;
      if (shortcut_label) {
        hk = shortcut_label(0);
        if (hk == "未设置") hk.clear();
      }
      std::string main_label = recording
          ? tr("停止录制")
          : tr("截图 / 录屏 / 翻译");
      if (!hk.empty()) main_label += "  " + hk;

      NSMenuItem *capture_item = [[NSMenuItem alloc]
          initWithTitle:NSStringFromUtf8(main_label)
                 action:@selector(captureAction:)
          keyEquivalent:@""];
      [capture_item setTag:recording ? 1 : 0];
      [capture_item setTarget:target];
      [menu addItem:capture_item];

      // 5 = CaptureMode::TranslateSelection
      std::string translate_label = tr("翻译选中的文字");
      if (shortcut_label) {
        const std::string key = shortcut_label(5);
        if (!key.empty() && key != "未设置") translate_label += "  " + key;
      }
      NSMenuItem *translate_item = [[NSMenuItem alloc]
          initWithTitle:NSStringFromUtf8(translate_label)
                 action:@selector(captureAction:)
          keyEquivalent:@""];
      [translate_item setTag:5];
      [translate_item setTarget:target];
      [menu addItem:translate_item];

      if (auto_translate && set_auto_translate) {
        NSMenuItem *auto_item = [[NSMenuItem alloc]
            initWithTitle:NSStringFromUtf8(tr("选中文字后自动翻译"))
                   action:@selector(toggleAutoTranslate:)
            keyEquivalent:@""];
        [auto_item setState:auto_translate() ? NSControlStateValueOn
                                             : NSControlStateValueOff];
        [auto_item setTarget:target];
        [menu addItem:auto_item];
      }

      if (open_shortcut_settings) {
        NSString *sc_title = NSStringFromUtf8(tr("截图与翻译设置..."));
        NSMenuItem *sc_item = [[NSMenuItem alloc] initWithTitle:sc_title
                                                         action:@selector(openCaptureShortcuts:)
                                                  keyEquivalent:@""];
        [sc_item setTarget:target];
        [menu addItem:sc_item];
      }
      [menu addItem:[NSMenuItem separatorItem]];
    }

    NSString *show_main_window_title =
        NSStringFromUtf8(localization::show_main_window
                             [localization::detail::ClampLanguageIndex(
                                 language_index)]);
    NSMenuItem *show_main_window_item =
        [[NSMenuItem alloc] initWithTitle:show_main_window_title
                                  action:@selector(showMainWindow:)
                           keyEquivalent:@""];
    [show_main_window_item setTarget:target];
    [menu addItem:show_main_window_item];

    NSString *settings_title =
        NSStringFromUtf8(localization::settings
                             [localization::detail::ClampLanguageIndex(
                                 language_index)]);
    NSMenuItem *settings_item =
        [[NSMenuItem alloc] initWithTitle:settings_title
                                  action:@selector(openSettings:)
                           keyEquivalent:@""];
    [settings_item setTarget:target];
    [menu addItem:settings_item];
    [menu addItem:[NSMenuItem separatorItem]];

    NSString *exit_title =
        NSStringFromUtf8(localization::exit_program
                             [localization::detail::ClampLanguageIndex(
                                 language_index)]);
    NSMenuItem *exit_item = [[NSMenuItem alloc] initWithTitle:exit_title
                                                       action:@selector(exitApplication:)
                                                keyEquivalent:@""];
    [exit_item setTarget:target];
    [menu addItem:exit_item];

    NSStatusBarButton *button = [status_item button];
    if (!button) {
      return;
    }

    const NSRect bounds = [button bounds];
    [menu popUpMenuPositioningItem:nil
                        atLocation:NSMakePoint(NSMinX(bounds), NSMinY(bounds))
                            inView:button];
  }

  void SetCaptureActions(std::function<void(int)> trigger_mode,
                         std::function<bool()> is_recording_fn,
                         std::function<std::string(int)> shortcut_label_fn,
                         std::function<void()> open_shortcuts_fn,
                         std::function<bool()> auto_translate_fn,
                         std::function<void(bool)> set_auto_translate_fn,
                         std::function<bool()> enabled_fn) {
    trigger_capture = std::move(trigger_mode);
    is_recording = std::move(is_recording_fn);
    shortcut_label = std::move(shortcut_label_fn);
    open_shortcut_settings = std::move(open_shortcuts_fn);
    auto_translate = std::move(auto_translate_fn);
    set_auto_translate = std::move(set_auto_translate_fn);
    capture_enabled = std::move(enabled_fn);
  }

  void ToggleAutoTranslate() {
    if (auto_translate && set_auto_translate) set_auto_translate(!auto_translate());
  }

  void TriggerCapture(int mode) {
    if (trigger_capture) {
      trigger_capture(mode);
    }
  }

  void OpenCaptureShortcuts() {
    if (open_shortcut_settings) {
      open_shortcut_settings();
    }
  }

  void RequestExit() {
    if (exit_app) {
      exit_app();
      return;
    }
    SDL_Event event;
    event.type = SDL_EVENT_QUIT;
    SDL_PushEvent(&event);
  }

  void OpenSettings() {
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    if (open_settings) {
      open_settings();
    } else {
      ShowWindow();
      return;
    }
    [NSApp activateIgnoringOtherApps:YES];
  }

  void RequestReopen(NSAppleEventDescriptor *event) {
    if (reopen_request == MacTray::ReopenRequest::MainWindow) return;
    // Dock and Launch Services both send kAEReopenApplication. Only an icon
    // click from the Dock should switch to a remote session.
    const pid_t pid = [event attributeDescriptorForKeyword:keySenderPIDAttr].int32Value;
    NSRunningApplication *sender = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
    reopen_request = [sender.bundleIdentifier isEqualToString:@"com.apple.dock"]
        ? MacTray::ReopenRequest::Dock : MacTray::ReopenRequest::MainWindow;
  }

  MacTray::ReopenRequest TakeReopenRequest() {
    if (!reopen_handler_ready) {
      // AppKit may replace handlers even after its did-finish-launching
      // notification. The first GUI tick runs after finishLaunching returns.
      InstallReopenHandler();
      reopen_handler_ready = true;
    }
    return std::exchange(reopen_request, MacTray::ReopenRequest::None);
  }

 private:
  void InstallReopenHandler() {
    // Finder/Dock normally sends a reopen Apple event instead of launching a
    // second process. Queue it for the UI tick, just like the IPC notification.
    [[NSAppleEventManager sharedAppleEventManager]
        setEventHandler:target
            andSelector:@selector(reopenApplication:withReply:)
          forEventClass:kCoreEventClass
             andEventID:kAEReopenApplication];
  }

  void EnsureStatusItem() {
    if (status_item) {
      return;
    }

    // Standalone builds need their own icon regardless of the launch directory.
    NSData *dock_data = [NSData dataWithBytes:kDockIcon length:sizeof(kDockIcon)];
    NSImage *dock_icon = [[NSImage alloc] initWithData:dock_data];
    if (dock_icon) {
      [NSApp setApplicationIconImage:dock_icon];
    }

    status_item = [[NSStatusBar systemStatusBar]
        statusItemWithLength:NSSquareStatusItemLength];
    NSStatusBarButton *button = [status_item button];
    if (!button) {
      return;
    }

    [button setToolTip:NSStringFromUtf8(tooltip)];

    NSData *image_data = [NSData dataWithBytes:kStatusItemSvg
                                        length:sizeof(kStatusItemSvg)];
    NSImage *status_icon = [[NSImage alloc] initWithData:image_data];
    if (status_icon) {
      [status_icon setTemplate:YES];
      [button setImage:status_icon];
      [button setImagePosition:NSImageOnly];
    } else {
      [button setTitle:@"CD"];
    }

    [button setTarget:target];
    [button setAction:@selector(statusItemClicked:)];
    [button sendActionOn:NSEventMaskLeftMouseUp | NSEventMaskRightMouseUp];
  }

  NSString *NSStringFromUtf8(const std::string &text) {
    return [NSString stringWithUTF8String:text.c_str()];
  }

  ::SDL_Window *app_window = nullptr;
  std::function<void()> show_window;
  std::function<void()> hide_window;
  std::function<void()> open_settings;
  std::function<void()> exit_app;
  std::function<void(int)> trigger_capture;
  std::function<bool()> is_recording;
  std::function<std::string(int)> shortcut_label;
  std::function<void()> open_shortcut_settings;
  std::function<bool()> auto_translate;
  std::function<void(bool)> set_auto_translate;
  std::function<bool()> capture_enabled;
  std::string tooltip;
  int language_index = 0;
  NSStatusItem *status_item = nil;
  CrossDeskMacTrayTarget *target = nil;
  bool had_dock_window = false;
  bool policy_synced = false;
  MacTray::ReopenRequest reopen_request = MacTray::ReopenRequest::None;
  bool reopen_handler_ready = false;
};

MacTray::MacTray(::SDL_Window *app_window, const std::string &tooltip,
                 int language_index)
    : impl_(
          std::make_unique<MacTrayImpl>(app_window, tooltip, language_index)) {}

MacTray::MacTray(std::function<void()> show_window,
                 std::function<void()> hide_window,
                 std::function<void()> open_settings,
                 std::function<void()> exit_app, const std::string &tooltip,
                 int language_index)
    : impl_(std::make_unique<MacTrayImpl>(
          std::move(show_window), std::move(hide_window),
          std::move(open_settings), std::move(exit_app), tooltip,
          language_index)) {}

MacTray::~MacTray() = default;

bool MacActivateWindow(void *appkit_view) {
  // IPC/Finder activation bypasses the tray's ShowWindow(), including when
  // MinimizeToTray() previously removed the app from the Dock.
  [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
  NSView *view = (__bridge NSView *)appkit_view;
  NSWindow *window = [view window];
  if (!window) return false;
  if ([NSApp isHidden]) [NSApp unhide:nil];
  if ([window isMiniaturized]) [window deminiaturize:nil];
  // A display disconnected while locked may have owned the saved window.
  if (!([window styleMask] & NSWindowStyleMaskFullScreen) && [NSScreen screens].count) {
    bool reachable = false;
    for (NSScreen *screen in [NSScreen screens]) {
      NSRect visible = NSIntersectionRect(window.frame, screen.visibleFrame);
      if (visible.size.width >= 48 && visible.size.height >= 32) {
        reachable = true;
        break;
      }
    }
    if (!reachable) [window center];
  }
  [NSApp activateIgnoringOtherApps:YES];
  [window makeKeyAndOrderFront:nil];
  [window orderFrontRegardless];
  return [window isVisible] && ![window isMiniaturized] && [window isKeyWindow];
}

bool MacTray::MinimizeToTray() { return impl_->MinimizeToTray(); }

void MacTray::SyncDockVisibility() { impl_->SyncDockVisibility(); }

void MacTray::RemoveTrayIcon() { impl_->RemoveTrayIcon(); }

MacTray::ReopenRequest MacTray::TakeReopenRequest() { return impl_->TakeReopenRequest(); }

void MacTray::SetCaptureActions(std::function<void(int)> trigger_mode,
                                std::function<bool()> is_recording,
                                std::function<std::string(int)> shortcut_label,
                                std::function<void()> open_shortcut_settings,
                                std::function<bool()> auto_translate,
                                std::function<void(bool)> set_auto_translate,
                                std::function<bool()> enabled) {
  impl_->SetCaptureActions(std::move(trigger_mode), std::move(is_recording),
                           std::move(shortcut_label),
                           std::move(open_shortcut_settings),
                           std::move(auto_translate),
                           std::move(set_auto_translate), std::move(enabled));
}

}  // namespace crossdesk

@implementation CrossDeskMacTrayTarget {
  crossdesk::MacTrayImpl *owner_;
}

- (instancetype)initWithOwner:(crossdesk::MacTrayImpl *)owner {
  self = [super init];
  if (self) {
    owner_ = owner;
  }
  return self;
}

- (void)statusItemClicked:(id)sender {
  (void)sender;
  if (!owner_) {
    return;
  }
  owner_->ShowMenu();
}

- (void)toggleAutoTranslate:(id)sender {
  (void)sender;
  if (owner_) owner_->ToggleAutoTranslate();
}

- (void)captureAction:(id)sender {
  if (!owner_ || ![sender isKindOfClass:[NSMenuItem class]]) {
    return;
  }
  owner_->TriggerCapture(static_cast<int>([(NSMenuItem *)sender tag]));
}

- (void)openCaptureShortcuts:(id)sender {
  (void)sender;
  if (owner_) {
    owner_->OpenCaptureShortcuts();
  }
}

- (void)reopenApplication:(NSAppleEventDescriptor *)event
               withReply:(NSAppleEventDescriptor *)reply {
  (void)reply;
  if (owner_) owner_->RequestReopen(event);
}

- (void)exitApplication:(id)sender {
  (void)sender;
  if (owner_) {
    owner_->RequestExit();
  }
}

- (void)showMainWindow:(id)sender {
  (void)sender;
  if (owner_) {
    owner_->ShowWindow();
  }
}

- (void)openSettings:(id)sender {
  (void)sender;
  if (owner_) {
    owner_->OpenSettings();
  }
}

@end

#endif  // __APPLE__

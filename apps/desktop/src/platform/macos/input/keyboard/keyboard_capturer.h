/*
 * @Author: DI JUNKUN
 * @Date: 2024-11-22
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _KEYBOARD_CAPTURER_H_
#define _KEYBOARD_CAPTURER_H_

#include <ApplicationServices/ApplicationServices.h>

#include <functional>
#include <optional>
#include <string>
#include <unordered_map>

#include "captured_key_press.h"
#include "device_controller.h"
#include "mac_fullscreen_shortcut.h"
#include "macos_keyboard_modifier_state.h"

namespace crossdesk {

class PlatformKeyboardCapturer final : public KeyboardCapturer {
 public:
  PlatformKeyboardCapturer();
  ~PlatformKeyboardCapturer() override;

 public:
  int Hook(OnKeyAction on_key_action, void* user_ptr) override;
  int Unhook() override;
  bool IsHookActive() const override {
    return event_tap_ && CGEventTapIsEnabled(event_tap_) &&
           (!release_source_ || CGEventTapIsEnabled(release_tap_));
  }
  bool SupportsTextInput() const override { return true; }
  int SendTextCommand(const std::string& text) override;
  int SendKeyboardCommand(int key_code, bool is_down,
                          uint32_t scan_code = 0,
                          bool extended = false) override;
  bool ConsumeLocalFullscreenKey(CGKeyCode key_code, CGEventRef event,
                                 bool is_down);
  void ForwardModifierChange(CGKeyCode key_code, CGEventFlags flags,
                             CGEventTimestamp time);
  void ForwardKey(CGKeyCode native, KeyboardKey key, bool down, CGEventTimestamp time);
  bool HasCapturedKey(CGKeyCode key) const { return presses_.count(key) != 0; }
  bool HasPendingSoloOption() const { return pending_solo_option_.has_value(); }
  bool IsPendingSoloOption(CGKeyCode key) const {
    return pending_solo_option_.has_value() && pending_solo_option_->key_code == key;
  }
  void BeginPendingSoloOption(CGKeyCode key, CGEventTimestamp time) {
    pending_solo_option_ = PendingSoloOption{key, time};
  }
  bool TakePendingSoloOption() {
    if (!pending_solo_option_.has_value()) return false;
    pending_solo_option_.reset();
    return true;
  }
  void MarkLocalPassedOption(CGKeyCode key) {
    local_passed_option_mask_ |=
        (key == kVK_RightOption) ? NX_DEVICERALTKEYMASK : NX_DEVICELALTKEYMASK;
  }
  bool TakeLocalPassedOption(CGKeyCode key) {
    const CGEventFlags mask =
        (key == kVK_RightOption) ? NX_DEVICERALTKEYMASK : NX_DEVICELALTKEYMASK;
    if ((local_passed_option_mask_ & mask) == 0) return false;
    local_passed_option_mask_ &= ~mask;
    return true;
  }
  void FlushPendingSoloOption();
  void ObserveKeyRelease(CGKeyCode native, CGEventTimestamp time);
  void ReleaseCapturedKeys(CGEventFlags flags);
  void ObserveModifierFlags(CGEventFlags flags, CGEventTimestamp time,
                            int changing_key = -1);
  void OnLocalInputSourceChanged();
  void TriggerRemoteImeSwitch();
  bool ResolveInjectedCapsLockState(bool cg_event_locked, int64_t now_ms,
                                    bool* using_pending = nullptr);

 private:
  void LockLocalInputSourceToAscii();
  void RestoreLocalInputSource();

  CFMachPortRef event_tap_ = nullptr;
  CFRunLoopSourceRef run_loop_source_ = nullptr;
  CFMachPortRef release_tap_ = nullptr;
  CFRunLoopSourceRef release_source_ = nullptr;
  std::unordered_map<CGKeyCode, CapturedKeyPress<CGEventTimestamp>> presses_;
  MacFullscreenShortcut fullscreen_shortcut_;
  CGEventFlags captured_modifier_sides_ = 0;
  std::string saved_local_ime_id_;
  std::string ascii_ime_id_;
  int64_t suppress_ime_notify_until_ms_ = 0;
  int64_t last_remote_ime_switch_ms_ = 0;
  bool observing_ime_changes_ = false;
  struct PendingSoloOption {
    CGKeyCode key_code = 0;
    CGEventTimestamp time = 0;
  };
  std::optional<PendingSoloOption> pending_solo_option_;
  CGEventFlags local_passed_option_mask_ = 0;
  std::optional<bool> pending_caps_lock_;
  int64_t pending_caps_lock_until_ms_ = 0;

 public:
  bool caps_lock_flag_ = false;
  int fn_key_code_ = 0x3F;
  MacKeyboardModifierState injected_modifier_state_;
};

std::string SwitchMacHostInputMethod();
bool ExitFullScreenOrShowMacDesktop();
bool IsMacTextInputFocused();
void StartMacPowerSleepObserver(std::function<void(bool sleeping)> on_power_change);
bool IsMacSleepingOrClamshellClosed();
bool IsMacOSLockScreenActive();
void WakeMacDisplayForUnlock();
bool RecentlyWokeMacDisplay(int64_t within_ms = 1800);
void FocusMacLockScreenPasswordField();
bool QueryMacAutoLoginStatus(std::string* username_out);
bool ConfigureMacAutoLogin(bool enable, const std::string& password, std::string* message_out);
}  // namespace crossdesk
#endif

#include <ApplicationServices/ApplicationServices.h>
#include <Carbon/Carbon.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/hidsystem/IOHIDLib.h>
#include <IOKit/hidsystem/IOHIDParameter.h>

#include <iostream>
#include <utility>
#include <vector>

namespace mock_mac {

CGEventFlags cg_flags = 0;
bool hid_caps_locked = false;
int hid_set_calls = 0;
bool last_hid_set_value = false;

struct PostedEvent {
  CGEventType type;
  CGKeyCode key_code;
  CGEventFlags flags;
};
std::vector<PostedEvent> posted_events;

io_service_t MatchingService(mach_port_t, CFDictionaryRef matching) {
  if (matching) CFRelease(matching);
  return 1;
}
kern_return_t ServiceOpen(io_service_t, task_port_t, uint32_t,
                          io_connect_t* connect) {
  if (connect) *connect = 2;
  return KERN_SUCCESS;
}
kern_return_t ServiceClose(io_connect_t) { return KERN_SUCCESS; }
kern_return_t ObjectRelease(io_object_t) { return KERN_SUCCESS; }
kern_return_t GetModifierLock(io_connect_t, int, bool* state) {
  if (state) *state = hid_caps_locked;
  return KERN_SUCCESS;
}
kern_return_t SetModifierLock(io_connect_t, int, bool state) {
  ++hid_set_calls;
  last_hid_set_value = state;
  hid_caps_locked = state;
  return KERN_SUCCESS;
}
CGEventFlags SourceFlags(CGEventSourceStateID) { return cg_flags; }
void PostEvent(CGEventTapLocation, CGEventRef event) {
  if (!event) return;
  posted_events.push_back({
      CGEventGetType(event),
      static_cast<CGKeyCode>(
          CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode)),
      CGEventGetFlags(event),
  });
}

void Reset() {
  cg_flags = 0;
  hid_caps_locked = false;
  hid_set_calls = 0;
  last_hid_set_value = false;
  posted_events.clear();
}

}  // namespace mock_mac

// Exercise the system event callback and host injection without live HID side effects.
#define IOServiceGetMatchingService mock_mac::MatchingService
#define IOServiceOpen mock_mac::ServiceOpen
#define IOServiceClose mock_mac::ServiceClose
#define IOObjectRelease mock_mac::ObjectRelease
#define IOHIDGetModifierLockState mock_mac::GetModifierLock
#define IOHIDSetModifierLockState mock_mac::SetModifierLock
#define CGEventSourceFlagsState mock_mac::SourceFlags
#define CGEventPost mock_mac::PostEvent
#define _RD_LOG_H_
#define LOG_INFO(...) ((void)0)
#define LOG_WARN(...) ((void)0)
#define LOG_ERROR(...) ((void)0)
#include "../src/platform/macos/input/keyboard/keyboard_capturer.cpp"

namespace {

using KeyEvents = std::vector<std::pair<int, bool>>;

void RecordKey(int key, bool down, uint32_t, bool, void* data) {
  static_cast<KeyEvents*>(data)->emplace_back(key, down);
}

bool Expect(bool condition, const char* message) {
  if (!condition) std::cerr << message << '\n';
  return condition;
}

bool ExpectFlagsChanged(const char* name,
                        crossdesk::PlatformKeyboardCapturer& capturer,
                        KeyEvents& forwarded, CGKeyCode key, CGEventFlags flags,
                        const KeyEvents& expected,
                        bool expect_local = false) {
  forwarded.clear();
  CGEventRef event = CGEventCreateKeyboardEvent(nullptr, key, true);
  if (!event) {
    std::cerr << name << ": failed to create keyboard event\n";
    return false;
  }
  CGEventSetType(event, kCGEventFlagsChanged);
  CGEventSetFlags(event, flags);
  const auto result =
      crossdesk::eventCallback(nullptr, CGEventGetType(event), event, &capturer);
  const bool disposition_matches = result == (expect_local ? event : nullptr);
  CFRelease(event);

  if (!disposition_matches) {
    std::cerr << name << ": expected event to be "
              << (expect_local ? "passed through locally" : "consumed") << '\n';
    return false;
  }
  if (forwarded == expected) return true;

  std::cerr << name << ": expected " << expected.size() << " key events, got";
  for (const auto& [code, down] : forwarded) {
    std::cerr << " 0x" << std::hex << code << (down ? " down" : " up");
  }
  std::cerr << '\n';
  return false;
}

bool TestHostCapsLockInjection() {
  mock_mac::Reset();
  crossdesk::PlatformKeyboardCapturer host;
  bool ok = true;

  // Toggle ON: key-down sets HID + posts AlphaShift, immediate key-up must not
  // post a stale FlagsChanged with AlphaShift=0 before WindowServer updates.
  ok &= Expect(host.SendKeyboardCommand(0x14, true) == 0,
               "Caps Lock down injection must succeed");
  ok &= Expect(mock_mac::hid_set_calls == 1 && mock_mac::last_hid_set_value,
               "Caps Lock down must enable HID Caps Lock");
  ok &= Expect(mock_mac::posted_events.size() == 1 &&
                   mock_mac::posted_events[0].key_code == kVK_CapsLock &&
                   (mock_mac::posted_events[0].flags &
                    kCGEventFlagMaskAlphaShift) != 0,
               "Caps Lock down must post AlphaShift flag");

  ok &= Expect(host.SendKeyboardCommand(0x14, false) == 0,
               "Caps Lock up injection must succeed");
  ok &= Expect(mock_mac::posted_events.size() == 1,
               "Caps Lock up must not post a clobbering FlagsChanged event");

  // Immediate letter 'A' before CGEventSourceFlagsState catches up must still
  // carry AlphaShift from the pending toggle state.
  ok &= Expect(host.SendKeyboardCommand(0x41, true) == 0,
               "Letter A down must succeed");
  ok &= Expect(mock_mac::posted_events.size() == 2 &&
                   mock_mac::posted_events[1].key_code == kVK_ANSI_A &&
                   (mock_mac::posted_events[1].flags &
                    kCGEventFlagMaskAlphaShift) != 0,
               "Letter A immediately after Caps Lock ON must carry AlphaShift");

  // Rapid second press before CGEventSourceFlagsState catches up must toggle OFF.
  ok &= Expect(host.SendKeyboardCommand(0x14, true) == 0,
               "Second Caps Lock down must succeed");
  ok &= Expect(mock_mac::hid_set_calls == 2 && !mock_mac::last_hid_set_value,
               "Second Caps Lock down must disable HID Caps Lock");
  ok &= Expect(mock_mac::posted_events.size() == 3 &&
                   mock_mac::posted_events[2].key_code == kVK_CapsLock &&
                   (mock_mac::posted_events[2].flags &
                    kCGEventFlagMaskAlphaShift) == 0,
               "Second Caps Lock down must clear AlphaShift");

  // Immediate letter 'A' after toggling OFF (even if CG state lagged behind as ON)
  // must not carry AlphaShift.
  mock_mac::cg_flags = kCGEventFlagMaskAlphaShift;
  ok &= Expect(host.SendKeyboardCommand(0x41, true) == 0,
               "Letter A after Caps Lock OFF must succeed");
  ok &= Expect(mock_mac::posted_events.size() == 4 &&
                   (mock_mac::posted_events[3].flags &
                    kCGEventFlagMaskAlphaShift) == 0,
               "Letter A immediately after Caps Lock OFF must omit AlphaShift");

  // Once OS state catches up or grace window expires, live CG state governs.
  bool using_pending = false;
  ok &= Expect(!host.ResolveInjectedCapsLockState(false, 0, &using_pending) &&
                   !using_pending,
               "Pending Caps Lock must clear once CG state matches");
  ok &= Expect(host.ResolveInjectedCapsLockState(true, 0, &using_pending) &&
                   !using_pending,
               "After pending clears, live CG AlphaShift=true must be used");
  return ok;
}

bool ExpectKeyWithUnicode(const char* name,
                          crossdesk::PlatformKeyboardCapturer& capturer,
                          KeyEvents& forwarded, CGKeyCode key, bool down,
                          CGEventFlags flags, UniChar unicode_char,
                          const KeyEvents& expected,
                          bool expect_local = false) {
  forwarded.clear();
  CGEventRef event = CGEventCreateKeyboardEvent(nullptr, key, down);
  if (!event) {
    std::cerr << name << ": failed to create key event\n";
    return false;
  }
  CGEventSetFlags(event, flags);
  if (unicode_char != 0) {
    CGEventKeyboardSetUnicodeString(event, 1, &unicode_char);
  }
  const auto result =
      crossdesk::eventCallback(nullptr, CGEventGetType(event), event, &capturer);
  const bool disposition_matches = result == (expect_local ? event : nullptr);
  CFRelease(event);
  if (!disposition_matches) {
    std::cerr << name << ": unexpected event disposition\n";
    return false;
  }
  if (forwarded == expected) return true;
  std::cerr << name << ": expected " << expected.size() << " key events, got";
  for (const auto& [code, is_down] : forwarded) {
    std::cerr << " 0x" << std::hex << code << (is_down ? " down" : " up");
  }
  std::cerr << '\n';
  return false;
}

bool TestOptionAChordAndSoloTap() {
  KeyEvents forwarded;
  std::vector<int> display_shortcuts;
  std::vector<std::string> emitted_text;
  crossdesk::PlatformKeyboardCapturer capturer;
  crossdesk::g_on_key_action = RecordKey;
  crossdesk::g_user_ptr = &forwarded;
  static std::vector<int>* s_shortcuts = nullptr;
  static std::vector<std::string>* s_texts = nullptr;
  s_shortcuts = &display_shortcuts;
  s_texts = &emitted_text;
  capturer.SetDisplayShortcutCallback([](int action, void*) {
    if (s_shortcuts) s_shortcuts->push_back(action);
  });
  capturer.SetTextInputCallback([](const char* utf8, void*) {
    if (s_texts && utf8) s_texts->emplace_back(utf8);
  });

  crossdesk::SetMacVoiceShortcutIndex(0);
  bool ok = true;

  // 1. Left Option + A (produces 'å' U+00E5 on macOS) must forward Option+A
  //    as raw keys, never emit text_input("å") (which triggers Cmd+V on macOS
  //    hosts), and never open the voice panel.
  const CGEventFlags left_opt = kCGEventFlagMaskAlternate | NX_DEVICELALTKEYMASK;
  ok &= ExpectFlagsChanged("Left Option down (pending solo)", capturer, forwarded,
                           kVK_Option, left_opt, {}, true);
  ok &= Expect(display_shortcuts.empty(),
               "Left Option down must not immediately open voice panel");
  ok &= ExpectKeyWithUnicode("Option+A down ('å')", capturer, forwarded,
                             kVK_ANSI_A, true, left_opt, 0x00E5,
                             {{0xA4, true}, {0x41, true}});
  ok &= Expect(emitted_text.empty(),
               "Option+A must not be converted to text_input('å')");
  ok &= ExpectKeyWithUnicode("Option+A up ('å')", capturer, forwarded,
                             kVK_ANSI_A, false, left_opt, 0x00E5,
                             {{0x41, false}});
  ok &= ExpectFlagsChanged("Left Option up after chord", capturer, forwarded,
                           kVK_Option, 0, {{0xA4, false}}, true);
  ok &= Expect(display_shortcuts.empty(),
               "Option+A chord must not open voice panel on Option release");

  // 2. Lone Left Option tap (down -> up with no other key) must trigger voice
  //    panel (-10) without sending stray Alt tap to remote.
  ok &= ExpectFlagsChanged("Lone Option down", capturer, forwarded,
                           kVK_Option, left_opt, {}, true);
  ok &= ExpectFlagsChanged("Lone Option up", capturer, forwarded,
                           kVK_Option, 0, {}, true);
  ok &= Expect(display_shortcuts == std::vector<int>{-10},
               "Lone Option tap must trigger voice panel (-10) on release");

  // 3. With non-Option voice shortcut, Option+A still forwards raw keys and
  //    never emits text_input('å').
  display_shortcuts.clear();
  emitted_text.clear();
  crossdesk::SetMacVoiceShortcutIndex(1);
  ok &= ExpectFlagsChanged("Option down (non-Option voice hotkey)", capturer,
                           forwarded, kVK_Option, left_opt, {{0xA4, true}});
  ok &= ExpectKeyWithUnicode("Option+A down (non-Option voice hotkey)", capturer,
                             forwarded, kVK_ANSI_A, true, left_opt, 0x00E5,
                             {{0x41, true}});
  ok &= ExpectKeyWithUnicode("Option+A up (non-Option voice hotkey)", capturer,
                             forwarded, kVK_ANSI_A, false, left_opt, 0x00E5,
                             {{0x41, false}});
  ok &= ExpectFlagsChanged("Option up (non-Option voice hotkey)", capturer,
                           forwarded, kVK_Option, 0, {{0xA4, false}});
  ok &= Expect(emitted_text.empty() && display_shortcuts.empty(),
               "Option+A must not emit text_input or shortcuts");

  crossdesk::SetMacVoiceShortcutIndex(0);
  return ok;
}

}  // namespace

int main() {
  KeyEvents forwarded;
  crossdesk::PlatformKeyboardCapturer capturer;
  crossdesk::g_on_key_action = RecordKey;
  crossdesk::g_user_ptr = &forwarded;
  capturer.SetDisplayShortcutCallback([](int, void*) {
    std::cerr << "Plain Caps Lock must not trigger display/IME shortcut\n";
    std::exit(1);
  });

  const KeyEvents caps_lock_press{{0x14, true}, {0x14, false}};
  bool ok = true;
  ok &= ExpectFlagsChanged("Fn down", capturer, forwarded, kVK_Function,
                           kCGEventFlagMaskSecondaryFn, {}, true);
  ok &= ExpectFlagsChanged("Fn up", capturer, forwarded, kVK_Function, 0, {},
                           true);
  // Plain Caps Lock toggle (no other modifiers) must forward VK_CAPITAL,
  // not hijack Caps Lock into a remote IME switch.
  ok &= ExpectFlagsChanged("Caps Lock on", capturer, forwarded, kVK_CapsLock,
                           kCGEventFlagMaskAlphaShift, caps_lock_press);
  ok &= ExpectFlagsChanged("Repeated Caps Lock state", capturer, forwarded,
                           kVK_CapsLock, kCGEventFlagMaskAlphaShift, {});
  ok &= ExpectFlagsChanged("Caps Lock off", capturer, forwarded, kVK_CapsLock,
                           0, caps_lock_press);
  ok &= ExpectFlagsChanged("Caps Lock on again", capturer, forwarded,
                           kVK_CapsLock, kCGEventFlagMaskAlphaShift,
                           caps_lock_press);
  ok &= ExpectFlagsChanged("Shift down", capturer, forwarded, kVK_Shift,
                           kCGEventFlagMaskAlphaShift | kCGEventFlagMaskShift,
                           {{0xA0, true}});
  ok &= ExpectFlagsChanged("Caps Lock off with Shift held", capturer, forwarded,
                           kVK_CapsLock, kCGEventFlagMaskShift, caps_lock_press);
  ok &= ExpectFlagsChanged("Shift up", capturer, forwarded, kVK_Shift, 0,
                           {{0xA0, false}});
  ok &= TestHostCapsLockInjection();
  ok &= TestOptionAChordAndSoloTap();
  if (ok) std::cout << "macOS keyboard capture: PASS\n";
  return ok ? 0 : 1;
}

#include "keyboard_capturer.h"

#include <ApplicationServices/ApplicationServices.h>
#include <IOKit/IOMessage.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/hidsystem/IOHIDLib.h>
#include <IOKit/hidsystem/IOHIDParameter.h>
#include <IOKit/pwr_mgt/IOPMLib.h>

#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <pthread.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "keyboard_converter.h"
#include "paste_text_injector.h"
#include "../mac_pasteboard_types.h"
#include "../mac_injected_event.h"
#include "../macos_modifier_keys.h"
#include "../../foreign_accessibility.h"
#include "rd_log.h"

namespace crossdesk {

static OnKeyAction g_on_key_action = nullptr;
static void* g_user_ptr = nullptr;

static int VkCodeFromUnicode(UniChar ch) {
  if (ch >= 'a' && ch <= 'z') {
    return static_cast<int>(ch - 'a' + 'A');
  }
  if (ch >= 'A' && ch <= 'Z') {
    return static_cast<int>(ch);
  }
  if (ch >= '0' && ch <= '9') {
    return static_cast<int>(ch);
  }

  switch (ch) {
    case ' ':
      return 0x20;  // VK_SPACE
    case '-':
    case '_':
      return 0xBD;  // VK_OEM_MINUS
    case '=':
    case '+':
      return 0xBB;  // VK_OEM_PLUS
    case '[':
    case '{':
      return 0xDB;  // VK_OEM_4
    case ']':
    case '}':
      return 0xDD;  // VK_OEM_6
    case '\\':
    case '|':
      return 0xDC;  // VK_OEM_5
    case ';':
    case ':':
      return 0xBA;  // VK_OEM_1
    case '\'':
    case '"':
      return 0xDE;  // VK_OEM_7
    case ',':
    case '<':
      return 0xBC;  // VK_OEM_COMMA
    case '.':
    case '>':
      return 0xBE;  // VK_OEM_PERIOD
    case '/':
    case '?':
      return 0xBF;  // VK_OEM_2
    case '`':
    case '~':
      return 0xC0;  // VK_OEM_3
    default:
      return -1;
  }
}

static std::string Utf16ToUtf8(const UniChar* chars, UniCharCount count) {
  std::string out;
  out.reserve(count * 3);
  for (UniCharCount i = 0; i < count; ++i) {
    uint32_t cp = chars[i];
    if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < count) {
      const uint32_t low = chars[i + 1];
      if (low >= 0xDC00 && low <= 0xDFFF) {
        cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
        ++i;
      }
    }
    // An unpaired surrogate (e.g. an emoji split across event buffers) is not
    // valid UTF-8; nlohmann::json::dump() would throw on it later.
    if (cp >= 0xD800 && cp <= 0xDFFF) cp = 0xFFFD;
    if (cp < 0x80) {
      out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
      out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
      out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  }
  return out;
}

static std::string ReadMacClipboardUtf8() {
  PasteboardRef pb = nullptr;
  if (PasteboardCreate(kPasteboardClipboard, &pb) != noErr || !pb) return "";
  PasteboardSynchronize(pb);
  ItemCount count = 0;
  std::string result;
  if (PasteboardGetItemCount(pb, &count) == noErr && count > 0) {
    PasteboardItemID item_id = nullptr;
    if (PasteboardGetItemIdentifier(pb, 1, &item_id) == noErr && item_id) {
      // Never convert a synthetic Cmd+V into plain-text input when the
      // pasteboard currently holds an image, screenshot, or file URL!
      CFArrayRef flavors = nullptr;
      bool has_non_text_media = false;
      if (PasteboardCopyItemFlavors(pb, item_id, &flavors) == noErr && flavors) {
        const CFIndex n = CFArrayGetCount(flavors);
        for (CFIndex i = 0; i < n; ++i) {
          CFStringRef fl = static_cast<CFStringRef>(CFArrayGetValueAtIndex(flavors, i));
          if (!fl) continue;
          if (CFEqual(fl, CFSTR("public.png")) ||
              CFEqual(fl, CFSTR("public.tiff")) ||
              CFEqual(fl, CFSTR("public.jpeg")) ||
              CFEqual(fl, CFSTR("public.file-url"))) {
            has_non_text_media = true;
            break;
          }
        }
        CFRelease(flavors);
      }
      if (!has_non_text_media) {
        CFDataRef data = nullptr;
        if (PasteboardCopyItemFlavorData(pb, item_id, CFSTR("public.utf8-plain-text"),
                                         &data) == noErr && data) {
          const CFIndex len = CFDataGetLength(data);
          if (len > 0) {
            result.assign(reinterpret_cast<const char*>(CFDataGetBytePtr(data)),
                          static_cast<size_t>(len));
          }
          CFRelease(data);
        }
      }
    }
  }
  CFRelease(pb);
  return result;
}

// Voice input tools on macOS (Doubao / Typeless / Wispr Flow) commit speech by
// writing to the clipboard and posting a synthetic Cmd+V (non-zero source PID).
// Forwarding the clipboard UTF-8 directly via text_input eliminates the
// clipboard-sync race condition and makes voice input real-time on the remote Mac.
static bool TryForwardSyntheticPaste(CGEventRef event, CGKeyCode key_code,
                                     CGEventFlags flags, bool is_key_down,
                                     bool was_captured,
                                     PlatformKeyboardCapturer* capturer) {
  if (key_code != kVK_ANSI_V) return false;
  if (!(flags & kCGEventFlagMaskCommand)) return false;
  if (flags & (kCGEventFlagMaskControl | kCGEventFlagMaskAlternate)) return false;
  const int64_t source_pid =
      CGEventGetIntegerValueField(event, kCGEventSourceUnixProcessID);
  if (source_pid <= 0 || source_pid == getpid()) return false;
  if (is_key_down) {
    const std::string utf8 = ReadMacClipboardUtf8();
    if (!utf8.empty() && utf8.size() <= kMaxTextInputBytes) {
      LOG_INFO("Forwarding synthetic paste ({} bytes, pid={}) as remote text_input",
               utf8.size(), source_pid);
      capturer->EmitTextInput(utf8.c_str(), g_user_ptr);
      return true;
    }
    return false;
  }
  // Swallow the key-up only when its key-down was converted to text. If the
  // key-down went out as a normal V press, the remote needs the release too.
  return !was_captured;
}

static bool TryForwardUnicodeText(CGEventRef event, CGKeyCode key_code,
                                  CGEventFlags flags,
                                  bool is_key_down, bool was_captured,
                                  PlatformKeyboardCapturer* capturer) {
  // Never hijack modifier chords (Cmd/Ctrl/Option + key) into text_input.
  // On macOS, Option+A produces 'å' (U+00E5 >= 0x80) and similar symbols for
  // other letters; routing those through text_input swallows the chord and on
  // a macOS host triggers clipboard Cmd+V injection instead of Option+key.
  if (flags & (kCGEventFlagMaskCommand | kCGEventFlagMaskControl |
               kCGEventFlagMaskAlternate)) return false;
  UniChar chars[64]{};
  UniCharCount count = 0;
  CGEventKeyboardGetUnicodeString(event, 64, &count, chars);
  if (count == 0) return false;
  // Detect both multi-char/non-ASCII Unicode events AND synthetic ASCII text
  // events posted with keyCode 0 (e.g. voice input tools injecting English/digits).
  const bool is_synthetic_ascii =
      (key_code == 0 && count == 1 && chars[0] >= 0x20 &&
       chars[0] != 'a' && chars[0] != 'A');
  const bool is_unicode_text = (count > 1) || (chars[0] >= 0x80) || is_synthetic_ascii;
  if (!is_unicode_text) return false;
  if (is_key_down) {
    const std::string utf8 = Utf16ToUtf8(chars, count);
    if (!utf8.empty()) {
      capturer->EmitTextInput(utf8.c_str(), g_user_ptr);
    }
    return true;
  }
  return !was_captured;
}

static int ResolveVkCodeFromMacEvent(CGEventRef event, CGKeyCode key_code) {
  const auto it = CGKeyCodeToVkCode.find(key_code);
  if (it != CGKeyCodeToVkCode.end()) return it->second;
  UniChar chars[4]{};
  UniCharCount count = 0;
  CGEventKeyboardGetUnicodeString(event, 4, &count, chars);
  return count ? VkCodeFromUnicode(chars[0]) : -1;
}

bool PlatformKeyboardCapturer::ConsumeLocalFullscreenKey(CGKeyCode key_code,
                                                        CGEventRef event,
                                                        bool is_down) {
  return fullscreen_shortcut_.Handle(key_code, event, is_down,
      [this] { return RequestLocalFullscreen(g_user_ptr); });
}

void PlatformKeyboardCapturer::FlushPendingSoloOption() {
  if (!pending_solo_option_.has_value()) return;
  const auto pending = *pending_solo_option_;
  pending_solo_option_.reset();
  const CGEventFlags side_mask = (pending.key_code == kVK_RightOption)
      ? NX_DEVICERALTKEYMASK : NX_DEVICELALTKEYMASK;
  const int vk = (pending.key_code == kVK_RightOption) ? 0xA5 : 0xA4;
  captured_modifier_sides_ |= side_mask;
  ForwardKey(pending.key_code, {vk}, true, pending.time);
}

void PlatformKeyboardCapturer::ForwardKey(CGKeyCode native, KeyboardKey key,
                                         bool down, CGEventTimestamp time) {
  const auto it = presses_.find(native);
  if (it != presses_.end()) key = it->second.key;
  if (key.key_code <= 0) return;
  if (down)
    presses_[native] = {key, time};
  else if (it != presses_.end())
    presses_.erase(it);
  g_on_key_action(key.key_code, down, key.scan_code, key.extended, g_user_ptr);
}

void PlatformKeyboardCapturer::ObserveKeyRelease(CGKeyCode native, CGEventTimestamp time) {
  const auto it = presses_.find(native);
  if (it == presses_.end()) return;
  const auto key = it->second.TakeRelease(time);
  if (!key.key_code) return;
  presses_.erase(it);
  g_on_key_action(key.key_code, false, key.scan_code, key.extended, g_user_ptr);
}

void PlatformKeyboardCapturer::ObserveModifierFlags(CGEventFlags flags,
                                                    CGEventTimestamp time,
                                                    int changing_key) {
  for (const auto& pair : kMacModifierPairs) {
    if (changing_key == pair.sides[0].key || changing_key == pair.sides[1].key)
      continue;  // ForwardModifierChange owns both edges of this family.
    const auto sides = flags & (pair.sides[0].mask | pair.sides[1].mask);
    if (!sides && (flags & pair.aggregate)) continue;  // Side is unknown.
    for (const auto& side : pair.sides) {
      if (!(captured_modifier_sides_ & side.mask) || (sides & side.mask)) continue;
      // A posted event can carry incomplete flags while hardware is held.
      if (CGEventSourceKeyState(kCGEventSourceStateHIDSystemState, side.key)) continue;
      ObserveKeyRelease(side.key, time);
      if (!presses_.count(side.key)) captured_modifier_sides_ &= ~side.mask;
    }
  }
}

void PlatformKeyboardCapturer::ForwardModifierChange(CGKeyCode key_code,
                                                     CGEventFlags flags,
                                                     CGEventTimestamp time) {
  for (const auto& pair : kMacModifierPairs) {
    const auto& [left, right] = pair.sides;
    if (key_code != left.key && key_code != right.key) continue;
    const auto mask = left.mask | right.mask;
    const auto previous = captured_modifier_sides_ & mask;
    auto current = flags & mask;
    if (!current && (flags & pair.aggregate)) {
      // Some virtual keyboards report only the family flag. The event's
      // keycode identifies the edge while the family remains held.
      const auto side = key_code == left.key ? left.mask : right.mask;
      current = previous ^ side;
      if (!current) current = side;  // A repeated event for the sole held key.
    }
    const auto changed = previous ^ current;
    captured_modifier_sides_ ^= changed;
    for (const auto& side : pair.sides) {
      if (changed & side.mask) {
        ForwardKey(side.key, {side.vk}, (current & side.mask) != 0, time);
      } else if (side.key == key_code && (current & side.mask)) {
        // A new press after a missed release can leave the flags unchanged.
        const auto it = presses_.find(side.key);
        if (it != presses_.end()) it->second.last_down = time;
      }
    }
    return;
  }
}

static std::atomic<int> g_voice_shortcut_index{0};
static std::atomic<int> g_custom_voice_keycode{-1};
static std::atomic<uint64_t> g_custom_voice_mods{0};

static int MacKeyCodeFromSpecKey(const std::string& raw) {
  if (raw.empty()) return -1;
  if (raw == "Space" || raw == " ") return kVK_Space;
  if (raw == "Tab" || raw == "\t") return kVK_Tab;
  if (raw == "F1") return kVK_F1;
  if (raw == "F2") return kVK_F2;
  if (raw == "F3") return kVK_F3;
  if (raw == "F4") return kVK_F4;
  if (raw == "F5") return kVK_F5;
  if (raw == "F6") return kVK_F6;
  if (raw == "F7") return kVK_F7;
  if (raw == "F8") return kVK_F8;
  if (raw == "F9") return kVK_F9;
  if (raw == "F10") return kVK_F10;
  if (raw == "F11") return kVK_F11;
  if (raw == "F12") return kVK_F12;
  if (raw.size() == 1) {
    char c = static_cast<char>(std::tolower(static_cast<unsigned char>(raw[0])));
    switch (c) {
      case 'a': return kVK_ANSI_A; case 'b': return kVK_ANSI_B; case 'c': return kVK_ANSI_C;
      case 'd': return kVK_ANSI_D; case 'e': return kVK_ANSI_E; case 'f': return kVK_ANSI_F;
      case 'g': return kVK_ANSI_G; case 'h': return kVK_ANSI_H; case 'i': return kVK_ANSI_I;
      case 'j': return kVK_ANSI_J; case 'k': return kVK_ANSI_K; case 'l': return kVK_ANSI_L;
      case 'm': return kVK_ANSI_M; case 'n': return kVK_ANSI_N; case 'o': return kVK_ANSI_O;
      case 'p': return kVK_ANSI_P; case 'q': return kVK_ANSI_Q; case 'r': return kVK_ANSI_R;
      case 's': return kVK_ANSI_S; case 't': return kVK_ANSI_T; case 'u': return kVK_ANSI_U;
      case 'v': return kVK_ANSI_V; case 'w': return kVK_ANSI_W; case 'x': return kVK_ANSI_X;
      case 'y': return kVK_ANSI_Y; case 'z': return kVK_ANSI_Z;
      case '0': return kVK_ANSI_0; case '1': return kVK_ANSI_1; case '2': return kVK_ANSI_2;
      case '3': return kVK_ANSI_3; case '4': return kVK_ANSI_4; case '5': return kVK_ANSI_5;
      case '6': return kVK_ANSI_6; case '7': return kVK_ANSI_7; case '8': return kVK_ANSI_8;
      case '9': return kVK_ANSI_9;
      case '`': case '~': return kVK_ANSI_Grave;
      case '-': case '_': return kVK_ANSI_Minus;
      case '=': case '+': return kVK_ANSI_Equal;
      case '[': case '{': return kVK_ANSI_LeftBracket;
      case ']': case '}': return kVK_ANSI_RightBracket;
      case '\\': case '|': return kVK_ANSI_Backslash;
      case ';': case ':': return kVK_ANSI_Semicolon;
      case '\'': case '"': return kVK_ANSI_Quote;
      case ',': case '<': return kVK_ANSI_Comma;
      case '.': case '>': return kVK_ANSI_Period;
      case '/': case '?': return kVK_ANSI_Slash;
      default: break;
    }
  }
  return -1;
}

void SetMacVoiceShortcutIndex(int index) {
  g_voice_shortcut_index.store(index >= 0 && index <= 4 ? index : 0, std::memory_order_relaxed);
}

void SetMacVoiceShortcutSpec(const std::string& spec) {
  if (spec.empty()) {
    g_custom_voice_keycode.store(-1, std::memory_order_relaxed);
    g_custom_voice_mods.store(0, std::memory_order_relaxed);
    return;
  }
  int mod_bits = 0;
  int kc = -1;
  if (spec.rfind("kc:", 0) == 0) {
    // Format: kc:<hardware_keycode>:<mod_bits>:<label>
    const auto p1 = spec.find(':', 3);
    if (p1 == std::string::npos) {
      g_custom_voice_keycode.store(-1, std::memory_order_relaxed);
      return;
    }
    const auto p2 = spec.find(':', p1 + 1);
    kc = std::atoi(spec.substr(3, p1 - 3).c_str());
    mod_bits = std::atoi(spec.substr(p1 + 1, p2 == std::string::npos ? std::string::npos : p2 - p1 - 1).c_str());
  } else {
    const auto p1 = spec.find(':');
    if (p1 == std::string::npos) {
      g_custom_voice_keycode.store(-1, std::memory_order_relaxed);
      return;
    }
    const auto p2 = spec.find(':', p1 + 1);
    mod_bits = std::atoi(spec.substr(0, p1).c_str());
    const std::string key = spec.substr(p1 + 1, p2 == std::string::npos ? std::string::npos : p2 - p1 - 1);
    kc = MacKeyCodeFromSpecKey(key);
  }
  if (kc < 0) {
    g_custom_voice_keycode.store(-1, std::memory_order_relaxed);
    return;
  }
  CGEventFlags mask = 0;
  if (mod_bits & 1) mask |= kCGEventFlagMaskCommand;
  if (mod_bits & 2) mask |= kCGEventFlagMaskControl;
  if (mod_bits & 4) mask |= kCGEventFlagMaskAlternate;
  if (mod_bits & 8) mask |= kCGEventFlagMaskShift;
  g_custom_voice_mods.store(static_cast<uint64_t>(mask), std::memory_order_relaxed);
  g_custom_voice_keycode.store(kc, std::memory_order_relaxed);
}

static bool TryConsumeDisplayShortcut(CGKeyCode key_code, CGEventFlags flags,
                                      bool is_key_down,
                                      PlatformKeyboardCapturer* capturer) {
  constexpr CGEventFlags kModMask =
      kCGEventFlagMaskControl | kCGEventFlagMaskAlternate |
      kCGEventFlagMaskCommand | kCGEventFlagMaskShift;
  const CGEventFlags mods = flags & kModMask;
  const int custom_kc = g_custom_voice_keycode.load(std::memory_order_relaxed);
  if (custom_kc >= 0) {
    const CGEventFlags custom_mods = static_cast<CGEventFlags>(
        g_custom_voice_mods.load(std::memory_order_relaxed));
    if (static_cast<int>(key_code) == custom_kc && mods == custom_mods) {
      if (is_key_down) {
        capturer->RequestDisplayShortcut(-11, g_user_ptr);
      }
      return true;
    }
  }
  const int vs = g_voice_shortcut_index.load(std::memory_order_relaxed);
  // Ctrl+Space and Ctrl+Option+Space ALWAYS switch the REMOTE host's input method
  // cleanly without toggling the local Mac's IME (matching macOS & Windows habits).
  if (key_code == kVK_Space &&
      (mods == kCGEventFlagMaskControl ||
       mods == (kCGEventFlagMaskControl | kCGEventFlagMaskAlternate))) {
    if (is_key_down) {
      capturer->TriggerRemoteImeSwitch();
    }
    return true;
  }
  // JIS Eisu/Kana dedicated input-source keys on Mac keyboards
  if (key_code == kVK_JIS_Eisu || key_code == kVK_JIS_Kana) {
    if (is_key_down) {
      capturer->TriggerRemoteImeSwitch();
    }
    return true;
  }
  const bool match_voice_combo =
      (vs == 1 && key_code == kVK_Space && mods == (kCGEventFlagMaskCommand | kCGEventFlagMaskShift)) ||
      (vs == 3 && key_code == kVK_Space && mods == kCGEventFlagMaskAlternate) ||
      (vs == 4 && key_code == kVK_F2 && mods == 0) ||
      (key_code == kVK_Space && mods == (kCGEventFlagMaskCommand | kCGEventFlagMaskShift));
  if (match_voice_combo) {
    if (is_key_down) {
      capturer->RequestDisplayShortcut(-11, g_user_ptr);
    }
    return true;
  }
  if ((flags & kModMask) != (kCGEventFlagMaskControl | kCGEventFlagMaskAlternate)) {
    return false;
  }
  int action = -999;
  switch (key_code) {
    case kVK_ANSI_1: action = 0; break;
    case kVK_ANSI_2: action = 1; break;
    case kVK_ANSI_3: action = 2; break;
    case kVK_ANSI_4: action = 3; break;
    case kVK_LeftArrow: action = -1; break;
    case kVK_RightArrow: action = -2; break;
    case kVK_ANSI_D: action = -3; break;
    default: return false;
  }
  if (is_key_down) {
    capturer->RequestDisplayShortcut(action, g_user_ptr);
  }
  return true;
}

CGEventRef eventCallback(CGEventTapProxy proxy, CGEventType type,
                         CGEventRef event, void* userInfo) {
  (void)proxy;
  // IsHookActive() exposes a disabled tap to the session's key-release path.
  if (!event || type == kCGEventTapDisabledByTimeout ||
      type == kCGEventTapDisabledByUserInput) {
    return event;
  }
  if (CGEventGetIntegerValueField(event, kCGEventSourceUserData) ==
      kCrossDeskInjectedEvent) {
    return event;
  }
  if (!g_on_key_action) {
    return event;
  }

  PlatformKeyboardCapturer* keyboard_capturer = (PlatformKeyboardCapturer*)userInfo;
  if (!keyboard_capturer) {
    LOG_ERROR("keyboard_capturer is nullptr");
    return event;
  }

  const auto time = CGEventGetTimestamp(event);
  const auto flags = CGEventGetFlags(event);
  if (!keyboard_capturer->CaptureAllowed()) {
    keyboard_capturer->ReleaseCapturedKeys(flags);
    return event;
  }
  if (type != kCGEventKeyDown && type != kCGEventKeyUp && type != kCGEventFlagsChanged) {
    if (keyboard_capturer->HasPendingSoloOption()) {
      if (flags & kCGEventFlagMaskAlternate) {
        keyboard_capturer->FlushPendingSoloOption();
      } else {
        keyboard_capturer->TakePendingSoloOption();
      }
    }
    keyboard_capturer->ObserveModifierFlags(flags, time);
    return event;
  }
  const auto key_code = static_cast<CGKeyCode>(
      CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode));
  // A press delivered locally before pointer entry still needs its local up.
  const bool was_captured = keyboard_capturer->HasCapturedKey(key_code);
  keyboard_capturer->ObserveModifierFlags(flags, time,
      type == kCGEventFlagsChanged ? static_cast<int>(key_code) : -1);

  if (type == kCGEventKeyDown || type == kCGEventKeyUp) {
    const bool is_key_down = (type == kCGEventKeyDown);
    if (is_key_down && keyboard_capturer->HasPendingSoloOption()) {
      if (flags & kCGEventFlagMaskAlternate) {
        keyboard_capturer->FlushPendingSoloOption();
      } else {
        keyboard_capturer->TakePendingSoloOption();
      }
    }
    if (keyboard_capturer->ConsumeLocalFullscreenKey(key_code, event, is_key_down)) {
      return nullptr;
    }
    if (TryConsumeDisplayShortcut(key_code, flags, is_key_down, keyboard_capturer)) {
      return nullptr;
    }
    if (is_key_down && !was_captured &&
        CGEventGetIntegerValueField(event, kCGKeyboardEventAutorepeat)) return event;
    if (TryForwardSyntheticPaste(event, key_code, flags, is_key_down, was_captured,
                                 keyboard_capturer)) {
      return nullptr;
    }
    if (TryForwardUnicodeText(event, key_code, flags, is_key_down, was_captured, keyboard_capturer)) {
      return nullptr;
    }
    if (key_code == kVK_ANSI_KeypadEnter) {
      // Keypad Enter shares VK_RETURN; the extended scan code keeps it
      // distinguishable from the main Enter key on the remote side.
      keyboard_capturer->ForwardKey(key_code, {0x0D, 0x1C, true}, is_key_down, time);
    } else {
      const int vk_code = ResolveVkCodeFromMacEvent(event, key_code);
      keyboard_capturer->ForwardKey(key_code, {vk_code}, is_key_down, time);
    }
    if (!is_key_down && !was_captured) return event;
  } else if (type == kCGEventFlagsChanged) {
    if (key_code == kVK_Function) return event;
    if (key_code == kVK_Option || key_code == kVK_RightOption) {
      constexpr CGEventFlags kOtherMods =
          kCGEventFlagMaskControl | kCGEventFlagMaskCommand | kCGEventFlagMaskShift;
      if (g_voice_shortcut_index.load(std::memory_order_relaxed) == 0) {
        const bool option_down = (flags & kCGEventFlagMaskAlternate) != 0;
        const bool any_option_captured =
            keyboard_capturer->HasCapturedKey(kVK_Option) ||
            keyboard_capturer->HasCapturedKey(kVK_RightOption);
        if (option_down && (flags & kOtherMods) == 0 && !any_option_captured) {
          if (!keyboard_capturer->HasPendingSoloOption()) {
            keyboard_capturer->BeginPendingSoloOption(key_code, time);
            keyboard_capturer->MarkLocalPassedOption(key_code);
            return event;
          }
          if (keyboard_capturer->IsPendingSoloOption(key_code)) {
            return event;
          }
        }
        if (!option_down && keyboard_capturer->TakePendingSoloOption()) {
          keyboard_capturer->TakeLocalPassedOption(key_code);
          keyboard_capturer->RequestDisplayShortcut(-10, g_user_ptr);
          return event;
        }
      }
    }
    if (keyboard_capturer->HasPendingSoloOption()) {
      if (flags & kCGEventFlagMaskAlternate) {
        keyboard_capturer->FlushPendingSoloOption();
      } else {
        keyboard_capturer->TakePendingSoloOption();
      }
    }

    if (key_code == kVK_CapsLock) {
      const bool caps_lock_state =
          (flags & kCGEventFlagMaskAlphaShift) != 0;
      if (caps_lock_state != keyboard_capturer->caps_lock_flag_) {
        keyboard_capturer->caps_lock_flag_ = caps_lock_state;
        // A change in AlphaShift means macOS toggled Caps Lock itself (either a
        // normal Caps Lock press or a long-press when "Use Caps Lock to switch
        // to/from ABC" is enabled; short-press IME switches fire
        // OnLocalInputSourceChanged without toggling AlphaShift).
        const int vk_code = CGKeyCodeToVkCode.at(kVK_CapsLock);
        g_on_key_action(vk_code, true, 0, false, g_user_ptr);
        g_on_key_action(vk_code, false, 0, false, g_user_ptr);
      }
      return nullptr;
    }

    keyboard_capturer->ForwardModifierChange(key_code, flags, time);
    if ((key_code == kVK_Option || key_code == kVK_RightOption) &&
        (flags & kCGEventFlagMaskAlternate) == 0 &&
        keyboard_capturer->TakeLocalPassedOption(key_code)) {
      return event;
    }
    if (!was_captured && !keyboard_capturer->HasCapturedKey(key_code)) return event;
  }

  return nullptr;
}

void PlatformKeyboardCapturer::ReleaseCapturedKeys(CGEventFlags flags) {
  pending_solo_option_.reset();
  local_passed_option_mask_ = 0;
  while (!presses_.empty()) {
    const auto key = presses_.begin()->second.key;
    g_on_key_action(key.key_code, false, key.scan_code, key.extended, g_user_ptr);
    presses_.erase(presses_.begin());
  }
  fullscreen_shortcut_ = {};
  captured_modifier_sides_ = 0;
  caps_lock_flag_ = (flags & kCGEventFlagMaskAlphaShift) != 0;
}

// A key-up missed by the session tap may still be delivered to this process.
static CGEventRef ProcessReleaseCallback(CGEventTapProxy, CGEventType type,
                                         CGEventRef event, void* context) {
  if (!g_on_key_action || !event ||
      (type != kCGEventKeyUp && type != kCGEventFlagsChanged) ||
      CGEventGetIntegerValueField(event, kCGEventSourceUserData) ==
          kCrossDeskInjectedEvent) return event;
  auto* capture = static_cast<PlatformKeyboardCapturer*>(context);
  const auto time = CGEventGetTimestamp(event);
  if (type == kCGEventFlagsChanged)
    capture->ObserveModifierFlags(CGEventGetFlags(event), time);
  else
    capture->ObserveKeyRelease(static_cast<CGKeyCode>(
        CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode)), time);
  return event;
}

static int64_t SteadyNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

static std::string CfStringToStdString(CFStringRef str) {
  if (!str) return {};
  const CFIndex len = CFStringGetLength(str);
  if (len <= 0) return {};
  const CFIndex max_size =
      CFStringGetMaximumSizeForEncoding(len, kCFStringEncodingUTF8) + 1;
  std::string buf(static_cast<size_t>(max_size), '\0');
  if (!CFStringGetCString(str, buf.data(), max_size, kCFStringEncodingUTF8)) {
    return {};
  }
  buf.resize(std::strlen(buf.c_str()));
  return buf;
}

static bool SelectMacInputSourceById(const std::string& target_id) {
  if (target_id.empty()) return false;
  CFStringRef cf_id = CFStringCreateWithCString(
      kCFAllocatorDefault, target_id.c_str(), kCFStringEncodingUTF8);
  if (!cf_id) return false;
  const void* keys[] = {kTISPropertyInputSourceID};
  const void* vals[] = {cf_id};
  CFDictionaryRef filter = CFDictionaryCreate(
      kCFAllocatorDefault, keys, vals, 1,
      &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
  CFRelease(cf_id);
  if (!filter) return false;
  CFArrayRef list = TISCreateInputSourceList(filter, false);
  CFRelease(filter);
  if (!list) return false;
  bool ok = false;
  if (CFArrayGetCount(list) > 0) {
    auto src = static_cast<TISInputSourceRef>(
        const_cast<void*>(CFArrayGetValueAtIndex(list, 0)));
    if (src) {
      ok = (TISSelectInputSource(src) == noErr);
    }
  }
  CFRelease(list);
  return ok;
}

std::string SwitchMacHostInputMethod() {
  std::string current_id;
  if (TISInputSourceRef cur = TISCopyCurrentKeyboardInputSource()) {
    current_id = CfStringToStdString(static_cast<CFStringRef>(
        TISGetInputSourceProperty(cur, kTISPropertyInputSourceID)));
    CFRelease(cur);
  }

  const void* keys[] = {
      kTISPropertyInputSourceCategory,
      kTISPropertyInputSourceIsSelectCapable,
      kTISPropertyInputSourceIsEnabled};
  const void* vals[] = {
      kTISCategoryKeyboardInputSource,
      kCFBooleanTrue,
      kCFBooleanTrue};
  CFDictionaryRef filter = CFDictionaryCreate(
      kCFAllocatorDefault, keys, vals, 3,
      &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
  if (!filter) return {};
  CFArrayRef list = TISCreateInputSourceList(filter, false);
  CFRelease(filter);
  if (!list) return {};

  struct Candidate {
    TISInputSourceRef ref;
    std::string id;
    std::string name;
  };
  std::vector<Candidate> candidates;
  const CFIndex count = CFArrayGetCount(list);
  for (CFIndex i = 0; i < count; ++i) {
    auto src = static_cast<TISInputSourceRef>(
        const_cast<void*>(CFArrayGetValueAtIndex(list, i)));
    if (!src) continue;
    CFStringRef type = static_cast<CFStringRef>(
        TISGetInputSourceProperty(src, kTISPropertyInputSourceType));
    if (!type) continue;
    const bool is_kbd =
        CFEqual(type, kTISTypeKeyboardLayout) ||
        CFEqual(type, kTISTypeKeyboardInputMode) ||
        CFEqual(type, kTISTypeKeyboardInputMethodWithoutModes);
    if (!is_kbd) continue;
    std::string id = CfStringToStdString(static_cast<CFStringRef>(
        TISGetInputSourceProperty(src, kTISPropertyInputSourceID)));
    if (id.empty() ||
        id.find("CharacterPalette") != std::string::npos ||
        id.find("KeyboardViewer") != std::string::npos ||
        id.find("PressAndHold") != std::string::npos ||
        id.find("EmojiFunctionRow") != std::string::npos) {
      continue;
    }
    std::string name = CfStringToStdString(static_cast<CFStringRef>(
        TISGetInputSourceProperty(src, kTISPropertyLocalizedName)));
    candidates.push_back({src, std::move(id), std::move(name)});
  }

  std::string chosen_name;
  if (candidates.size() >= 2) {
    size_t cur_idx = 0;
    for (size_t i = 0; i < candidates.size(); ++i) {
      if (candidates[i].id == current_id) {
        cur_idx = i;
        break;
      }
    }
    const auto& next = candidates[(cur_idx + 1) % candidates.size()];
    if (TISSelectInputSource(next.ref) == noErr) {
      chosen_name = next.name.empty() ? next.id : next.name;
    }
  } else if (candidates.size() == 1) {
    chosen_name = candidates[0].name.empty() ? candidates[0].id : candidates[0].name;
  }
  CFRelease(list);
  return chosen_name;
}

static void PostMacKeyTap(CGKeyCode key_code, CGEventFlags flags = 0) {
  CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
  CGEventRef down = CGEventCreateKeyboardEvent(source, key_code, true);
  CGEventRef up = CGEventCreateKeyboardEvent(source, key_code, false);
  if (source) CFRelease(source);
  if (down) {
    CGEventSetFlags(down, flags);
    CGEventSetIntegerValueField(down, kCGEventSourceUserData, kCrossDeskInjectedEvent);
    CGEventPost(kCGHIDEventTap, down);
    CFRelease(down);
  }
  if (up) {
    CGEventSetFlags(up, flags);
    CGEventSetIntegerValueField(up, kCGEventSourceUserData, kCrossDeskInjectedEvent);
    CGEventPost(kCGHIDEventTap, up);
    CFRelease(up);
  }
}

static bool TryExitAxWindowFullScreen(AXUIElementRef win, bool* was_fullscreen) {
  if (!win) return false;
  CFTypeRef fs_val = nullptr;
  if (AXUIElementCopyAttributeValue(win, CFSTR("AXFullScreen"), &fs_val) ==
          kAXErrorSuccess &&
      fs_val) {
    const bool is_fs = (CFGetTypeID(fs_val) == CFBooleanGetTypeID() &&
                        CFBooleanGetValue(static_cast<CFBooleanRef>(fs_val)));
    CFRelease(fs_val);
    if (is_fs) {
      if (was_fullscreen) *was_fullscreen = true;
      if (AXUIElementSetAttributeValue(win, CFSTR("AXFullScreen"),
                                       kCFBooleanFalse) == kAXErrorSuccess) {
        return true;
      }
    }
  }
  return false;
}

static bool ExitAxApplicationFullScreen(AXUIElementRef app,
                                        bool* was_fullscreen) {
  for (CFStringRef attr : {kAXFocusedWindowAttribute, kAXMainWindowAttribute}) {
    CFTypeRef win_ref = nullptr;
    if (AXUIElementCopyAttributeValue(app, attr, &win_ref) == kAXErrorSuccess &&
        win_ref) {
      const bool exited = TryExitAxWindowFullScreen(
          static_cast<AXUIElementRef>(win_ref), was_fullscreen);
      CFRelease(win_ref);
      if (exited) return true;
    }
  }
  bool exited = false;
  CFTypeRef wins_ref = nullptr;
  if (AXUIElementCopyAttributeValue(app, kAXWindowsAttribute, &wins_ref) ==
          kAXErrorSuccess &&
      wins_ref) {
    if (CFGetTypeID(wins_ref) == CFArrayGetTypeID()) {
      auto arr = static_cast<CFArrayRef>(wins_ref);
      const CFIndex n = CFArrayGetCount(arr);
      for (CFIndex i = 0; i < n && !exited; ++i) {
        exited = TryExitAxWindowFullScreen(
            static_cast<AXUIElementRef>(CFArrayGetValueAtIndex(arr, i)),
            was_fullscreen);
      }
    }
    CFRelease(wins_ref);
  }
  return exited;
}

static bool FinishExitFullScreenOrShowDesktop(bool exited_ax_fullscreen,
                                              bool was_ax_fullscreen,
                                              bool front_covers_display) {
  if (exited_ax_fullscreen) {
    LOG_INFO("Exited macOS native FullScreen via AXFullScreen attribute");
    return true;
  }

  if (was_ax_fullscreen || front_covers_display) {
    // Exit HTML5/video/presentation fullscreen via Esc, and also send macOS
    // standard Ctrl+Cmd+F if the window was in native fullscreen.
    PostMacKeyTap(0x35 /* kVK_Escape */);
    if (was_ax_fullscreen) {
      PostMacKeyTap(0x03 /* kVK_ANSI_F */,
                    kCGEventFlagMaskControl | kCGEventFlagMaskCommand);
    }
    LOG_INFO("Sent macOS fullscreen exit key sequence (ax_fs={} covers={})",
             was_ax_fullscreen, front_covers_display);
    return true;
  }

  using CoreDockSendNotificationFn = int (*)(CFStringRef, void*);
  static auto send_dock_notif = reinterpret_cast<CoreDockSendNotificationFn>(
      dlsym(RTLD_DEFAULT, "CoreDockSendNotification"));
  if (send_dock_notif) {
    send_dock_notif(CFSTR("com.apple.showdesktop.awake"), nullptr);
    LOG_INFO("Triggered macOS Show Desktop via CoreDockSendNotification");
  } else {
    PostMacKeyTap(0x67 /* kVK_F11 */, kCGEventFlagMaskSecondaryFn);
  }
  return false;
}

bool ExitFullScreenOrShowMacDesktop() {
  pid_t front_pid = 0;
  bool front_covers_display = false;
  const CGRect main_bounds = CGDisplayBounds(CGMainDisplayID());

  if (CFArrayRef win_list = CGWindowListCopyWindowInfo(
          kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
          kCGNullWindowID)) {
    const CFIndex count = CFArrayGetCount(win_list);
    for (CFIndex i = 0; i < count; ++i) {
      auto dict = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(win_list, i));
      if (!dict) continue;
      int layer = -1;
      if (auto layer_num = static_cast<CFNumberRef>(
              CFDictionaryGetValue(dict, kCGWindowLayer))) {
        CFNumberGetValue(layer_num, kCFNumberIntType, &layer);
      }
      if (layer != 0) continue;
      if (auto pid_num = static_cast<CFNumberRef>(
              CFDictionaryGetValue(dict, kCGWindowOwnerPID))) {
        CFNumberGetValue(pid_num, kCFNumberIntType, &front_pid);
      }
      if (auto bounds_dict = static_cast<CFDictionaryRef>(
              CFDictionaryGetValue(dict, kCGWindowBounds))) {
        CGRect rect = CGRectZero;
        if (CGRectMakeWithDictionaryRepresentation(bounds_dict, &rect)) {
          if (rect.size.width >= main_bounds.size.width - 4.0 &&
              rect.size.height >= main_bounds.size.height - 42.0) {
            front_covers_display = true;
          }
        }
      }
      break;
    }
    CFRelease(win_list);
  }

  bool was_ax_fullscreen = false;
  bool exited_ax_fullscreen = false;
  AXUIElementRef sys = AXUIElementCreateSystemWide();
  AXUIElementRef app = nullptr;
  if (sys) {
    CFTypeRef app_ref = nullptr;
    if (AXUIElementCopyAttributeValue(sys, kAXFocusedApplicationAttribute,
                                      &app_ref) == kAXErrorSuccess &&
        app_ref) {
      app = static_cast<AXUIElementRef>(app_ref);
    }
    CFRelease(sys);
  }
  if (!app && front_pid > 0) {
    app = AXUIElementCreateApplication(front_pid);
  }
  if (app && foreign_accessibility::IsOwn(app) && !pthread_main_np()) {
    // Our own windows belong to the UI thread. Do not wait for it: this worker
    // can hold locks that the UI thread needs.
    CFRelease(app);
    dispatch_async(dispatch_get_main_queue(), ^{
      bool was_fullscreen = false;
      bool exited = false;
      if (AXUIElementRef own = AXUIElementCreateApplication(getpid())) {
        exited = ExitAxApplicationFullScreen(own, &was_fullscreen);
        CFRelease(own);
      }
      FinishExitFullScreenOrShowDesktop(exited, was_fullscreen,
                                        front_covers_display);
    });
    return true;
  }
  if (app) {
    exited_ax_fullscreen = ExitAxApplicationFullScreen(app, &was_ax_fullscreen);
    CFRelease(app);
  }
  return FinishExitFullScreenOrShowDesktop(
      exited_ax_fullscreen, was_ax_fullscreen, front_covers_display);
}

// Bounds each round trip to an application that does not answer.
static constexpr float kFocusQueryTimeoutSeconds = 0.12f;

bool IsMacTextInputFocused() {
  const auto focused =
      foreign_accessibility::CopyFocusedElement(kFocusQueryTimeoutSeconds);
  if (!focused) return false;

  std::string role;
  CFTypeRef role_ref = nullptr;
  if (AXUIElementCopyAttributeValue(focused, kAXRoleAttribute, &role_ref) ==
          kAXErrorSuccess &&
      role_ref) {
    if (CFGetTypeID(role_ref) == CFStringGetTypeID()) {
      role = CfStringToStdString(static_cast<CFStringRef>(role_ref));
    }
    CFRelease(role_ref);
  }

  bool is_text = false;
  if (role == "AXTextField" || role == "AXTextArea" ||
      role == "AXSearchField" || role == "AXComboBox") {
    is_text = true;
  } else if (role != "AXButton" && role != "AXCheckBox" &&
             role != "AXRadioButton" && role != "AXSlider" &&
             role != "AXMenuItem" && role != "AXMenuBarItem" &&
             role != "AXWindow" && role != "AXScrollBar" &&
             role != "AXToolbar") {
    CFTypeRef editable_ref = nullptr;
    if (AXUIElementCopyAttributeValue(focused, CFSTR("AXEditable"),
                                      &editable_ref) == kAXErrorSuccess &&
        editable_ref) {
      if (CFGetTypeID(editable_ref) == CFBooleanGetTypeID() &&
          CFBooleanGetValue(static_cast<CFBooleanRef>(editable_ref))) {
        is_text = true;
      }
      CFRelease(editable_ref);
    }
    if (!is_text) {
      Boolean sel_settable = false;
      if (AXUIElementIsAttributeSettable(
              focused, kAXSelectedTextRangeAttribute, &sel_settable) ==
              kAXErrorSuccess &&
          sel_settable) {
        is_text = true;
      }
    }
  }
  CFRelease(focused);
  return is_text;
}

namespace {
std::atomic<bool> g_mac_kernel_sleeping{false};
std::atomic<int64_t> g_mac_clamshell_cache_ms{0};
std::atomic<bool> g_mac_clamshell_cached_value{false};
std::atomic<bool> g_mac_is_desktop_no_lid{false};
std::mutex g_mac_power_cb_mutex;
std::function<void(bool)> g_mac_power_cb;
io_connect_t g_mac_root_power_port = IO_OBJECT_NULL;
std::atomic<bool> g_mac_power_observer_started{false};

int64_t MacPowerSteadyMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

bool IsMacClamshellSleepState(bool bypass_cache = false) {
  if (!bypass_cache && g_mac_is_desktop_no_lid.load(std::memory_order_relaxed)) {
    return false;
  }
  const int64_t now_ms = MacPowerSteadyMs();
  const int64_t cached_at = g_mac_clamshell_cache_ms.load(std::memory_order_acquire);
  if (!bypass_cache && cached_at != 0 && now_ms - cached_at < 1000) {
    return g_mac_clamshell_cached_value.load(std::memory_order_acquire);
  }
  io_service_t root = IOServiceGetMatchingService(
      kIOMainPortDefault, IOServiceMatching("IOPMrootDomain"));
  if (root == IO_OBJECT_NULL) return false;
  bool has_clamshell_prop = false;
  bool clamshell_closed = false;
  bool causes_sleep = false;
  if (CFTypeRef cs = IORegistryEntryCreateCFProperty(
          root, CFSTR("AppleClamshellState"), kCFAllocatorDefault, 0)) {
    has_clamshell_prop = true;
    if (CFGetTypeID(cs) == CFBooleanGetTypeID()) {
      clamshell_closed = CFBooleanGetValue(static_cast<CFBooleanRef>(cs));
    }
    CFRelease(cs);
  }
  if (!has_clamshell_prop) {
    IOObjectRelease(root);
    g_mac_is_desktop_no_lid.store(true, std::memory_order_relaxed);
    g_mac_clamshell_cached_value.store(false, std::memory_order_release);
    g_mac_clamshell_cache_ms.store(now_ms, std::memory_order_release);
    return false;
  }
  if (CFTypeRef cc = IORegistryEntryCreateCFProperty(
          root, CFSTR("AppleClamshellCausesSleep"), kCFAllocatorDefault, 0)) {
    if (CFGetTypeID(cc) == CFBooleanGetTypeID()) {
      causes_sleep = CFBooleanGetValue(static_cast<CFBooleanRef>(cc));
    }
    CFRelease(cc);
  }
  IOObjectRelease(root);
  const bool result = clamshell_closed && causes_sleep;
  g_mac_clamshell_cached_value.store(result, std::memory_order_release);
  g_mac_clamshell_cache_ms.store(now_ms, std::memory_order_release);
  return result;
}

void MacSystemPowerCallback(void*, io_service_t, natural_t message_type,
                            void* message_arg) {
  switch (message_type) {
    case kIOMessageCanSystemSleep:
      IOAllowPowerChange(g_mac_root_power_port,
                         reinterpret_cast<long>(message_arg));
      break;
    case kIOMessageSystemWillSleep: {
      g_mac_kernel_sleeping.store(true, std::memory_order_release);
      g_mac_clamshell_cache_ms.store(0, std::memory_order_release);
      std::function<void(bool)> cb;
      {
        std::lock_guard<std::mutex> lock(g_mac_power_cb_mutex);
        cb = g_mac_power_cb;
      }
      // Execute synchronous offline report BEFORE IOAllowPowerChange so Wi-Fi
      // stays up long enough to mark the device offline on the cloud server.
      if (cb) cb(true);
      IOAllowPowerChange(g_mac_root_power_port,
                         reinterpret_cast<long>(message_arg));
      break;
    }
    case kIOMessageSystemHasPoweredOn: {
      g_mac_clamshell_cache_ms.store(0, std::memory_order_release);
      // Ignore DarkWake / Power Nap when MacBook lid is still closed or display is asleep!
      if (IsMacClamshellSleepState(true) || CGDisplayIsAsleep(CGMainDisplayID())) {
        break;
      }
      g_mac_kernel_sleeping.store(false, std::memory_order_release);
      std::function<void(bool)> cb;
      {
        std::lock_guard<std::mutex> lock(g_mac_power_cb_mutex);
        cb = g_mac_power_cb;
      }
      if (cb) cb(false);
      break;
    }
    default:
      break;
  }
}
}  // namespace

void StartMacPowerSleepObserver(std::function<void(bool sleeping)> on_power_change) {
  {
    std::lock_guard<std::mutex> lock(g_mac_power_cb_mutex);
    g_mac_power_cb = std::move(on_power_change);
  }
  if (g_mac_power_observer_started.exchange(true)) return;
  std::thread([]() {
    IONotificationPortRef notify_port = nullptr;
    io_object_t notifier = IO_OBJECT_NULL;
    g_mac_root_power_port = IORegisterForSystemPower(
        nullptr, &notify_port, MacSystemPowerCallback, &notifier);
    if (g_mac_root_power_port == IO_OBJECT_NULL || !notify_port) {
      return;
    }
    CFRunLoopAddSource(CFRunLoopGetCurrent(),
                       IONotificationPortGetRunLoopSource(notify_port),
                       kCFRunLoopDefaultMode);
    CFRunLoopRun();
  }).detach();
}

bool IsMacSleepingOrClamshellClosed() {
  if (g_mac_kernel_sleeping.load(std::memory_order_acquire)) {
    // Self-heal if user woke the screen manually and event arrived before observer
    if (!IsMacClamshellSleepState() && !CGDisplayIsAsleep(CGMainDisplayID())) {
      g_mac_kernel_sleeping.store(false, std::memory_order_release);
      return false;
    }
    return true;
  }
  return IsMacClamshellSleepState();
}

static std::atomic<int64_t> g_last_mac_display_wake_ms{0};

static int64_t SteadyClockMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void WakeMacDisplayForUnlock() {
  const bool was_asleep = CGDisplayIsAsleep(CGMainDisplayID());
  IOPMAssertionID assertion_id = 0;
  const IOReturn rc = IOPMAssertionDeclareUserActivity(
      CFSTR("YunDesk Remote Unlock"), kIOPMUserActiveLocal, &assertion_id);
  if (rc == kIOReturnSuccess && assertion_id != kIOPMNullAssertionID) {
    IOPMAssertionRelease(assertion_id);
  }
  if (was_asleep) {
    g_last_mac_display_wake_ms.store(SteadyClockMs(),
                                     std::memory_order_release);
    // Nudge modifier state so macOS wakes the lock/login password field.
    PostMacKeyTap(0x38 /* kVK_Shift */, 0);
  }
}

bool RecentlyWokeMacDisplay(int64_t within_ms) {
  const int64_t last =
      g_last_mac_display_wake_ms.load(std::memory_order_acquire);
  if (last <= 0) return false;
  const int64_t delta = SteadyClockMs() - last;
  return delta >= 0 && delta <= within_ms;
}

void FocusMacLockScreenPasswordField() {
  // On macOS Ventura/Sonoma/Sequoia, a dormant Lock Screen hides/blurs the
  // password SecureTextField until a benign key or click wakes the prompt.
  // Tapping Shift reveals & focuses the password box without inserting text.
  PostMacKeyTap(0x38 /* kVK_Shift */, 0);
}

static std::string CurrentConsoleMacUsername() {
  if (const char* env_u = std::getenv("USER");
      env_u && env_u[0] && std::strcmp(env_u, "root") != 0) {
    return env_u;
  }
  if (struct passwd* pw = getpwuid(getuid());
      pw && pw->pw_name && std::strcmp(pw->pw_name, "root") != 0) {
    return pw->pw_name;
  }
  return {};
}

bool QueryMacAutoLoginStatus(std::string* username_out) {
  std::string current_user = CurrentConsoleMacUsername();
  if (username_out) *username_out = current_user;
  CFPropertyListRef val = CFPreferencesCopyValue(
      CFSTR("autoLoginUser"), CFSTR("com.apple.loginwindow"),
      kCFPreferencesAnyUser, kCFPreferencesCurrentHost);
  if (!val) return false;
  std::string auto_user;
  if (CFGetTypeID(val) == CFStringGetTypeID()) {
    auto_user = CfStringToStdString(static_cast<CFStringRef>(val));
  }
  CFRelease(val);
  if (auto_user.empty()) return false;
  if (username_out && username_out->empty()) *username_out = auto_user;
  struct stat st {};
  if (stat("/etc/kcpassword", &st) != 0) {
    // /etc/kcpassword is 0600 root:wheel; stat() succeeds for non-root even when unreadable!
    return false;
  }
  return current_user.empty() || auto_user == current_user;
}

static std::vector<uint8_t> EncodeMacKcpassword(const std::string& password) {
  static constexpr uint8_t kMagic[11] = {
      0x7D, 0x89, 0x52, 0x23, 0xD2, 0xBC, 0xDD, 0xEA, 0xA3, 0xB9, 0x1F};
  const size_t raw_len = password.size();
  const size_t padded_len = ((raw_len + 12) / 12) * 12;
  std::vector<uint8_t> buf(padded_len, 0);
  if (raw_len > 0) {
    std::memcpy(buf.data(), password.data(), raw_len);
  }
  for (size_t i = 0; i < padded_len; ++i) {
    buf[i] ^= kMagic[i % 11];
  }
  return buf;
}

bool ConfigureMacAutoLogin(bool enable, const std::string& password,
                           std::string* message_out) {
  const std::string user = CurrentConsoleMacUsername();
  if (user.empty()) {
    if (message_out) *message_out = "未检测到当前登录系统账户，请先登录桌面后再设置自动登录";
    return false;
  }
  if (password.empty() || password.size() > 128) {
    if (message_out) *message_out = "请输入当前 Mac 的开机登录密码以授权设置";
    return false;
  }

  std::string tmp_path;
  if (enable) {
    char tmpl[] = "/tmp/yd_kcp_XXXXXX";
    int fd = mkstemp(tmpl);
    if (fd < 0) {
      if (message_out) *message_out = "无法创建临时凭证文件";
      return false;
    }
    fchmod(fd, 0600);
    const auto enc = EncodeMacKcpassword(password);
    const ssize_t wr = write(fd, enc.data(), enc.size());
    close(fd);
    if (wr != static_cast<ssize_t>(enc.size())) {
      unlink(tmpl);
      if (message_out) *message_out = "写入加密登录凭证失败";
      return false;
    }
    tmp_path = tmpl;
  }

  int stdin_pipe[2]{-1, -1};
  if (pipe(stdin_pipe) != 0) {
    if (!tmp_path.empty()) unlink(tmp_path.c_str());
    if (message_out) *message_out = "系统管道创建失败";
    return false;
  }

  pid_t pid = fork();
  if (pid == 0) {
    close(stdin_pipe[1]);
    dup2(stdin_pipe[0], STDIN_FILENO);
    close(stdin_pipe[0]);
    setenv("YD_AUTOLOGIN_USER", user.c_str(), 1);
    if (!tmp_path.empty()) setenv("YD_KCP_TMP", tmp_path.c_str(), 1);
    const char* script = enable
        ? "mv -f \"$YD_KCP_TMP\" /etc/kcpassword && "
          "chown root:wheel /etc/kcpassword && chmod 600 /etc/kcpassword && "
          "/usr/bin/defaults write /Library/Preferences/com.apple.loginwindow autoLoginUser -string \"$YD_AUTOLOGIN_USER\" && "
          "mkdir -p /var/root/.cache/CrossDesk && chmod 700 /var/root/.cache/CrossDesk && "
          "cp -Rf \"$HOME/.cache/CrossDesk/.\" /var/root/.cache/CrossDesk/ 2>/dev/null || true"
        : "/usr/bin/defaults delete /Library/Preferences/com.apple.loginwindow autoLoginUser >/dev/null 2>&1 || true; "
          "rm -f /etc/kcpassword";
    execl("/usr/bin/sudo", "sudo", "-S", "-k", "-p", "", "/bin/sh", "-c",
          script, static_cast<char*>(nullptr));
    _exit(127);
  }
  close(stdin_pipe[0]);
  if (pid > 0) {
    const std::string input = password + "\n";
    (void)write(stdin_pipe[1], input.data(), input.size());
  }
  close(stdin_pipe[1]);

  int status = 0;
  if (pid > 0) {
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
  }
  if (!tmp_path.empty()) unlink(tmp_path.c_str());

  const bool ok = (pid > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0);
  if (!ok) {
    if (message_out) {
      *message_out = "Mac 系统密码验证失败或当前账户非管理员，请核对开机密码";
    }
    return false;
  }

  if (enable) {
    bool filevault_on = false;
    if (FILE* fp = popen("/usr/bin/fdesetup isactive 2>/dev/null", "r")) {
      char buf[64]{};
      if (fgets(buf, sizeof(buf), fp) && std::strstr(buf, "true")) {
        filevault_on = true;
      }
      pclose(fp);
    }
    if (message_out) {
      *message_out = filevault_on
          ? "已配置自动登录（注：当前 Mac 开启了文件保险箱 FileVault，如需断电重启免密直进桌面请在系统设置关闭文件保险箱）"
          : ("已开启重启后自动登录桌面（账户：" + user + "）");
    }
  } else {
    if (message_out) *message_out = "已关闭重启后自动登录桌面";
  }
  return true;
}

static void OnMacDistributedInputSourceChanged(CFNotificationCenterRef,
                                               void* observer,
                                               CFNotificationName,
                                               const void*,
                                               CFDictionaryRef) {
  if (!observer) return;
  static_cast<PlatformKeyboardCapturer*>(observer)->OnLocalInputSourceChanged();
}

void PlatformKeyboardCapturer::LockLocalInputSourceToAscii() {
  saved_local_ime_id_.clear();
  ascii_ime_id_.clear();
  if (TISInputSourceRef cur = TISCopyCurrentKeyboardInputSource()) {
    saved_local_ime_id_ = CfStringToStdString(static_cast<CFStringRef>(
        TISGetInputSourceProperty(cur, kTISPropertyInputSourceID)));
    CFRelease(cur);
  }
  if (TISInputSourceRef ascii = TISCopyCurrentASCIICapableKeyboardInputSource()) {
    ascii_ime_id_ = CfStringToStdString(static_cast<CFStringRef>(
        TISGetInputSourceProperty(ascii, kTISPropertyInputSourceID)));
    if (!ascii_ime_id_.empty() && ascii_ime_id_ != saved_local_ime_id_) {
      suppress_ime_notify_until_ms_ = SteadyNowMs() + 180;
      TISSelectInputSource(ascii);
    }
    CFRelease(ascii);
  }
  if (!observing_ime_changes_) {
    CFNotificationCenterAddObserver(
        CFNotificationCenterGetDistributedCenter(), this,
        OnMacDistributedInputSourceChanged,
        kTISNotifySelectedKeyboardInputSourceChanged, nullptr,
        CFNotificationSuspensionBehaviorDeliverImmediately);
    observing_ime_changes_ = true;
  }
}

void PlatformKeyboardCapturer::RestoreLocalInputSource() {
  if (observing_ime_changes_) {
    CFNotificationCenterRemoveObserver(
        CFNotificationCenterGetDistributedCenter(), this,
        kTISNotifySelectedKeyboardInputSourceChanged, nullptr);
    observing_ime_changes_ = false;
  }
  if (!saved_local_ime_id_.empty()) {
    std::string cur_id;
    if (TISInputSourceRef cur = TISCopyCurrentKeyboardInputSource()) {
      cur_id = CfStringToStdString(static_cast<CFStringRef>(
          TISGetInputSourceProperty(cur, kTISPropertyInputSourceID)));
      CFRelease(cur);
    }
    if (!cur_id.empty() && cur_id != saved_local_ime_id_) {
      suppress_ime_notify_until_ms_ = SteadyNowMs() + 180;
      SelectMacInputSourceById(saved_local_ime_id_);
    }
    saved_local_ime_id_.clear();
  }
}

void PlatformKeyboardCapturer::TriggerRemoteImeSwitch() {
  const int64_t now = SteadyNowMs();
  if (now - last_remote_ime_switch_ms_ < 220) {
    return;
  }
  last_remote_ime_switch_ms_ = now;
  RequestDisplayShortcut(-12, g_user_ptr);
}

void PlatformKeyboardCapturer::OnLocalInputSourceChanged() {
  const int64_t now = SteadyNowMs();
  if (!event_tap_ || now < suppress_ime_notify_until_ms_) {
    return;
  }
  std::string cur_id;
  if (TISInputSourceRef cur = TISCopyCurrentKeyboardInputSource()) {
    cur_id = CfStringToStdString(static_cast<CFStringRef>(
        TISGetInputSourceProperty(cur, kTISPropertyInputSourceID)));
    CFRelease(cur);
  }
  // When the user presses Ctrl+Space, CapsLock (中/英), or Fn/Globe while focused
  // inside the remote desktop window, macOS WindowServer/HID switches the local
  // Mac's IME (and may momentarily flash the system input HUD, briefly dropping
  // CaptureAllowed() for ~50ms). Immediately revert the local Mac to ASCII so
  // local IME never hijacks remote typing, and forward a remote IME switch!
  if (!ascii_ime_id_.empty() && !cur_id.empty() && cur_id != ascii_ime_id_) {
    suppress_ime_notify_until_ms_ = now + 200;
    SelectMacInputSourceById(ascii_ime_id_);
    TriggerRemoteImeSwitch();
  }
}

PlatformKeyboardCapturer::PlatformKeyboardCapturer()
    : event_tap_(nullptr), run_loop_source_(nullptr) {}

PlatformKeyboardCapturer::~PlatformKeyboardCapturer() { Unhook(); }

int PlatformKeyboardCapturer::Hook(OnKeyAction on_key_action, void* user_ptr) {
  if (event_tap_) {
    return 0;
  }

  g_on_key_action = on_key_action;
  g_user_ptr = user_ptr;

  const CGEventMask release_mask = CGEventMaskBit(kCGEventKeyUp) |
                                   CGEventMaskBit(kCGEventFlagsChanged);
  const CGEventMask eventMask = release_mask | CGEventMaskBit(kCGEventKeyDown) |
      CGEventMaskBit(kCGEventLeftMouseDown) | CGEventMaskBit(kCGEventRightMouseDown) |
      CGEventMaskBit(kCGEventOtherMouseDown) | CGEventMaskBit(kCGEventScrollWheel);

  event_tap_ = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap,
                                kCGEventTapOptionDefault, eventMask,
                                eventCallback, this);

  if (!event_tap_) {
    LOG_ERROR("CGEventTapCreate failed");
    return -1;
  }

  run_loop_source_ =
      CFMachPortCreateRunLoopSource(kCFAllocatorDefault, event_tap_, 0);
  if (!run_loop_source_) {
    LOG_ERROR("CFMachPortCreateRunLoopSource failed");
    CFRelease(event_tap_);
    event_tap_ = nullptr;
    return -1;
  }

  CFRunLoopAddSource(CFRunLoopGetCurrent(), run_loop_source_,
                     kCFRunLoopCommonModes);

  const CGEventFlags current_flags =
      CGEventSourceFlagsState(kCGEventSourceStateCombinedSessionState);
  caps_lock_flag_ = (current_flags & kCGEventFlagMaskAlphaShift) != 0;
  captured_modifier_sides_ = 0;
  for (const auto& pair : kMacModifierPairs) {
    auto held = current_flags & (pair.sides[0].mask | pair.sides[1].mask);
    if (!held && (current_flags & pair.aggregate)) {
      for (const auto& side : pair.sides) {
        if (CGEventSourceKeyState(kCGEventSourceStateCombinedSessionState, side.key))
          held |= side.mask;
      }
    }
    captured_modifier_sides_ |= held;
  }

  if (on_key_action) {
    release_tap_ = CGEventTapCreateForPid(getpid(), kCGTailAppendEventTap,
        kCGEventTapOptionListenOnly, release_mask, ProcessReleaseCallback, this);
    if (release_tap_)
      release_source_ = CFMachPortCreateRunLoopSource(nullptr, release_tap_, 0);
    if (release_source_)
      CFRunLoopAddSource(CFRunLoopGetCurrent(), release_source_, kCFRunLoopCommonModes);
  }

  CGEventTapEnable(event_tap_, true);
  LockLocalInputSourceToAscii();
  return 0;
}

int PlatformKeyboardCapturer::Unhook() {
  RestoreLocalInputSource();
  pending_solo_option_.reset();
  local_passed_option_mask_ = 0;
  presses_.clear();
  if (release_source_) {
    CFRunLoopRemoveSource(CFRunLoopGetCurrent(), release_source_, kCFRunLoopCommonModes);
    CFRelease(release_source_);
    release_source_ = nullptr;
  }
  if (release_tap_) {
    CFMachPortInvalidate(release_tap_);
    CFRelease(release_tap_);
    release_tap_ = nullptr;
  }
  fullscreen_shortcut_ = {};
  g_on_key_action = nullptr;
  g_user_ptr = nullptr;

  if (event_tap_) {
    CGEventTapEnable(event_tap_, false);
  }

  if (run_loop_source_) {
    CFRunLoopRemoveSource(CFRunLoopGetCurrent(), run_loop_source_,
                          kCFRunLoopCommonModes);
    CFRelease(run_loop_source_);
    run_loop_source_ = nullptr;
  }

  if (event_tap_) {
    CFRelease(event_tap_);
    event_tap_ = nullptr;
  }

  return 0;
}

inline bool IsFunctionKey(int key_code) {
  switch (key_code) {
    case 0x7A:
    case 0x78:
    case 0x63:
    case 0x76:
    case 0x60:
    case 0x61:
    case 0x62:
    case 0x64:
    case 0x65:
    case 0x6D:
    case 0x67:
    case 0x6F:
      return true;
    default:
      return false;
  }
}

CGEventFlags ToCGEventFlags(uint32_t injected_flags) {
  CGEventFlags flags = 0;
  if ((injected_flags & kMacInjectedModifierShift) != 0) {
    flags |= kCGEventFlagMaskShift;
  }
  if ((injected_flags & kMacInjectedModifierControl) != 0) {
    flags |= kCGEventFlagMaskControl;
  }
  if ((injected_flags & kMacInjectedModifierOption) != 0) {
    flags |= kCGEventFlagMaskAlternate;
  }
  if ((injected_flags & kMacInjectedModifierCommand) != 0) {
    flags |= kCGEventFlagMaskCommand;
  }
  return flags;
}

static bool NextMacCapsLockState(bool cg_event_locked, bool hid_locked) {
  // On headless Macs without a physical HID keyboard, IOHID can keep reporting
  // false after Caps Lock is enabled. The CG event source still reflects the
  // visible state, so include both observations when deciding the next state.
  return !(cg_event_locked || hid_locked);
}

static bool ToggleMacCapsLockState(bool& caps_locked,
                                   bool use_known_state = false) {
  io_service_t service = IOServiceGetMatchingService(
      kIOMainPortDefault, IOServiceMatching(kIOHIDSystemClass));
  if (!service) {
    return false;
  }
  io_connect_t connect = IO_OBJECT_NULL;
  kern_return_t kr = IOServiceOpen(service, mach_task_self(),
                                   kIOHIDParamConnectType, &connect);
  IOObjectRelease(service);
  if (kr != KERN_SUCCESS || connect == IO_OBJECT_NULL) {
    return false;
  }
  bool locked = false;
  kr = IOHIDGetModifierLockState(connect, kIOHIDCapsLockState, &locked);
  if (kr == KERN_SUCCESS) {
    caps_locked = use_known_state
        ? !caps_locked
        : NextMacCapsLockState(caps_locked, locked);
    kr = IOHIDSetModifierLockState(connect, kIOHIDCapsLockState, caps_locked);
  }
  IOServiceClose(connect);
  return kr == KERN_SUCCESS;
}

bool PlatformKeyboardCapturer::ResolveInjectedCapsLockState(
    bool cg_event_locked, int64_t now_ms, bool* using_pending) {
  if (using_pending) *using_pending = false;
  if (pending_caps_lock_.has_value()) {
    if (cg_event_locked == *pending_caps_lock_ ||
        now_ms >= pending_caps_lock_until_ms_) {
      pending_caps_lock_.reset();
      pending_caps_lock_until_ms_ = 0;
    } else {
      if (using_pending) *using_pending = true;
      return *pending_caps_lock_;
    }
  }
  return cg_event_locked;
}

struct SavedFlavor {
  std::string type;
  std::vector<UInt8> bytes;
};
struct SavedPasteboard {
  std::vector<std::vector<SavedFlavor>> items;
  // Contents existed but were too large to keep.
  bool unavailable = false;
};

static SavedPasteboard SnapshotMacPasteboard() {
  SavedPasteboard saved;
  PasteboardRef pb = nullptr;
  if (PasteboardCreate(kPasteboardClipboard, &pb) != noErr || !pb) return saved;
  PasteboardSynchronize(pb);
  ItemCount count = 0;
  const bool counted = PasteboardGetItemCount(pb, &count) == noErr;
  if (counted && count > 0 && count <= 32) {
    for (UInt32 idx = 1; idx <= count; ++idx) {
      PasteboardItemID item_id = nullptr;
      if (PasteboardGetItemIdentifier(pb, idx, &item_id) != noErr) continue;
      CFArrayRef flavors = nullptr;
      if (PasteboardCopyItemFlavors(pb, item_id, &flavors) != noErr || !flavors) continue;
      std::vector<SavedFlavor> item_flavors;
      const CFIndex fcount = CFArrayGetCount(flavors);
      size_t total_item_bytes = 0;
      for (CFIndex fi = 0; fi < fcount && fi < 16; ++fi) {
        CFStringRef flavor = static_cast<CFStringRef>(CFArrayGetValueAtIndex(flavors, fi));
        if (!flavor) continue;
        char type_buf[256]{};
        if (!CFStringGetCString(flavor, type_buf, sizeof(type_buf), kCFStringEncodingUTF8))
          continue;
        if (std::strcmp(type_buf, kMacPasteboardRestoredType) == 0) continue;
        CFDataRef data = nullptr;
        if (PasteboardCopyItemFlavorData(pb, item_id, flavor, &data) == noErr && data) {
          const CFIndex len = CFDataGetLength(data);
          if (len > 0 && len <= 32 * 1024 * 1024 &&
              total_item_bytes + static_cast<size_t>(len) <= 48 * 1024 * 1024) {
            SavedFlavor sf;
            sf.type = type_buf;
            sf.bytes.resize(static_cast<size_t>(len));
            std::memcpy(sf.bytes.data(), CFDataGetBytePtr(data), static_cast<size_t>(len));
            total_item_bytes += sf.bytes.size();
            item_flavors.push_back(std::move(sf));
          }
          CFRelease(data);
        }
      }
      CFRelease(flavors);
      if (!item_flavors.empty()) saved.items.push_back(std::move(item_flavors));
    }
  }
  saved.unavailable = !counted || (count > 0 && saved.items.empty());
  CFRelease(pb);
  return saved;
}

static bool PutMacPasteboardFlavor(PasteboardRef pb, uintptr_t item, const char* type,
                                   const UInt8* bytes, size_t size) {
  CFStringRef flavor =
      CFStringCreateWithCString(kCFAllocatorDefault, type, kCFStringEncodingUTF8);
  CFDataRef data =
      CFDataCreate(kCFAllocatorDefault, bytes, static_cast<CFIndex>(size));
  const bool ok = flavor && data &&
      PasteboardPutItemFlavor(pb, reinterpret_cast<PasteboardItemID>(item), flavor,
                              data, 0) == noErr;
  if (flavor) CFRelease(flavor);
  if (data) CFRelease(data);
  return ok;
}

struct MacPasteBackend {
  using Saved = SavedPasteboard;
  using TimePoint = std::chrono::steady_clock::time_point;

  TimePoint Now() { return std::chrono::steady_clock::now(); }
  void SleepUntil(TimePoint time) { std::this_thread::sleep_until(time); }
  Saved Snapshot() { return SnapshotMacPasteboard(); }

  // The marker disappears as soon as anyone else copies something.
  bool OwnsPasteboard() {
    PasteboardRef pb = nullptr;
    if (PasteboardCreate(kPasteboardClipboard, &pb) != noErr || !pb) return false;
    PasteboardSynchronize(pb);
    bool owned = false;
    ItemCount count = 0;
    PasteboardItemID item = nullptr;
    if (PasteboardGetItemCount(pb, &count) == noErr && count == 1 &&
        PasteboardGetItemIdentifier(pb, 1, &item) == noErr) {
      CFStringRef type = CFStringCreateWithCString(
          kCFAllocatorDefault, kMacPasteboardTypedTextType, kCFStringEncodingUTF8);
      PasteboardFlavorFlags flags = 0;
      owned = type && PasteboardGetItemFlavorFlags(pb, item, type, &flags) == noErr;
      if (type) CFRelease(type);
    }
    CFRelease(pb);
    return owned;
  }

  bool Write(const std::string& utf8) {
    PasteboardRef pb = nullptr;
    if (PasteboardCreate(kPasteboardClipboard, &pb) != noErr || !pb) return false;
    static constexpr UInt8 kOn = '1';
    PasteboardClear(pb);
    PasteboardSynchronize(pb);
    const bool ok =
        PutMacPasteboardFlavor(pb, 1, "public.utf8-plain-text",
                               reinterpret_cast<const UInt8*>(utf8.data()),
                               utf8.size()) &&
        PutMacPasteboardFlavor(pb, 1, kMacPasteboardTypedTextType, &kOn, 1);
    // Keep typed text out of clipboard history tools.
    PutMacPasteboardFlavor(pb, 1, "org.nspasteboard.TransientType", &kOn, 1);
    CFRelease(pb);
    return ok;
  }

  void Restore(const Saved& saved) {
    if (saved.unavailable) return;
    PasteboardRef pb = nullptr;
    if (PasteboardCreate(kPasteboardClipboard, &pb) != noErr || !pb) return;
    static constexpr UInt8 kOn = '1';
    PasteboardClear(pb);
    PasteboardSynchronize(pb);
    uintptr_t id = 1;
    for (const auto& item : saved.items) {
      for (const auto& flavor : item)
        PutMacPasteboardFlavor(pb, id, flavor.type.c_str(), flavor.bytes.data(),
                               flavor.bytes.size());
      ++id;
    }
    if (!saved.items.empty())
      PutMacPasteboardFlavor(pb, 1, kMacPasteboardRestoredType, &kOn, 1);
    CFRelease(pb);
  }

  bool PostPaste() {
    CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    CGEventRef down = CGEventCreateKeyboardEvent(source, kVK_ANSI_V, true);
    CGEventRef up = CGEventCreateKeyboardEvent(source, kVK_ANSI_V, false);
    if (source) CFRelease(source);
    const bool ok = down && up;
    for (CGEventRef event : {down, up}) {
      if (!event) continue;
      if (ok) {
        CGEventSetFlags(event, kCGEventFlagMaskCommand | NX_DEVICELCMDKEYMASK);
        CGEventSetIntegerValueField(event, kCGEventSourceUserData,
                                    kCrossDeskInjectedEvent);
        CGEventPost(kCGHIDEventTap, event);
      }
      CFRelease(event);
    }
    return ok;
  }
};

// Never destroyed: the restore thread may outlive static destruction.
static PasteTextInjector<MacPasteBackend>& TextInjector() {
  static auto* backend = new MacPasteBackend;
  static auto* injector = new PasteTextInjector<MacPasteBackend>(*backend);
  return *injector;
}

int PlatformKeyboardCapturer::SendKeyboardCommand(int key_code, bool is_down,
                                                 uint32_t scan_code,
                                                 bool extended) {
  auto key_it = vkCodeToCGKeyCode.find(key_code);
  if (key_it != vkCodeToCGKeyCode.end()) {
    const bool keypad_enter =
        key_code == 0x0D && extended && (scan_code & 0xFFu) == 0x1C;
    const CGKeyCode cg_key_code = keypad_enter
        ? static_cast<CGKeyCode>(kVK_ANSI_KeypadEnter)
        : static_cast<CGKeyCode>(key_it->second);

    if (cg_key_code == kVK_CapsLock && !is_down) {
      // Caps Lock was already toggled on key-down via IOHIDSetModifierLockState
      // and a single FlagsChanged event. Posting a release FlagsChanged right
      // afterward can read stale CGEventSourceFlagsState and revert AlphaShift.
      return 0;
    }

    CGEventSourceRef source =
        CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    if (!source) {
      LOG_ERROR("CGEventSourceCreate failed");
      return -1;
    }
    CGEventRef event = CGEventCreateKeyboardEvent(source, cg_key_code, is_down);
    CFRelease(source);
    if (!event) {
      LOG_ERROR("CGEventCreateKeyboardEvent failed");
      return -1;
    }

    const int64_t now_ms = SteadyNowMs();
    const bool cg_caps_locked =
        (CGEventSourceFlagsState(kCGEventSourceStateCombinedSessionState) &
         kCGEventFlagMaskAlphaShift) != 0;
    bool using_pending_caps = false;
    bool caps_locked = ResolveInjectedCapsLockState(cg_caps_locked, now_ms,
                                                    &using_pending_caps);
    if (cg_key_code == kVK_CapsLock && is_down) {
      if (!ToggleMacCapsLockState(caps_locked, using_pending_caps)) {
        CFRelease(event);
        LOG_ERROR("ToggleMacCapsLockState failed");
        return -1;
      }
      constexpr int64_t kPendingCapsLockGraceMs = 150;
      pending_caps_lock_ = caps_locked;
      pending_caps_lock_until_ms_ = now_ms + kPendingCapsLockGraceMs;
    }

    CGEventFlags flags =
        ToCGEventFlags(injected_modifier_state_.Update(key_code, is_down));
    if (caps_locked) {
      flags |= kCGEventFlagMaskAlphaShift;
    }
    if (keypad_enter) flags |= kCGEventFlagMaskNumericPad;
    // Physical arrow events carry both flags. macOS uses them to match the
    // user's Mission Control and Spaces shortcuts in the normal event stream.
    if (cg_key_code == kVK_LeftArrow || cg_key_code == kVK_RightArrow ||
        cg_key_code == kVK_DownArrow || cg_key_code == kVK_UpArrow) {
      flags |= kCGEventFlagMaskNumericPad | kCGEventFlagMaskSecondaryFn;
    }
    // On macOS, modifier keys (Option/Command/Shift/Control) emit
    // kCGEventFlagsChanged with device-side masks rather than KeyDown/KeyUp.
    // Sending authentic FlagsChanged ensures remote voice-input tools (e.g.
    // Doubao Option hotkey) and system shortcuts detect modifier taps/holds.
    bool is_modifier_key = false;
    for (const auto& pair : kMacModifierPairs) {
      for (const auto& side : pair.sides) {
        if (cg_key_code == side.key) {
          is_modifier_key = true;
          if (is_down) flags |= side.mask;
          break;
        }
      }
      if (is_modifier_key) break;
    }
    if (is_modifier_key) {
      CGEventSetType(event, kCGEventFlagsChanged);
    }
    CGEventSetFlags(event, flags);
    CGEventSetIntegerValueField(event, kCGEventSourceUserData,
                               kCrossDeskInjectedEvent);
    if (is_down) {
      TextInjector().WaitBeforeKey();
      if (cg_key_code == kVK_ANSI_V && (flags & kCGEventFlagMaskCommand))
        TextInjector().RestoreBeforeUserPaste();
    }
    CGEventPost(kCGHIDEventTap, event);
    CFRelease(event);

    // F1-F12 keys often require the FN key to be pressed on Mac keyboards, so
    // we simulate the FN key release when an F1-F12 key is released.
    if (IsFunctionKey(cg_key_code) && !is_down) {
      CGEventRef fn_release_event =
          CGEventCreateKeyboardEvent(NULL, fn_key_code_, false);
      if (!fn_release_event) {
        LOG_ERROR("CGEventCreateKeyboardEvent failed for fn release");
        return -1;
      }
      CGEventSetIntegerValueField(fn_release_event, kCGEventSourceUserData,
                                 kCrossDeskInjectedEvent);
      CGEventPost(kCGHIDEventTap, fn_release_event);
      CFRelease(fn_release_event);
    }
  }

  return 0;
}
bool IsMacOSLockScreenActive() {
  CFDictionaryRef session = CGSessionCopyCurrentDictionary();
  if (!session) return true;
  CFBooleanRef locked = static_cast<CFBooleanRef>(
      CFDictionaryGetValue(session, CFSTR("CGSSessionScreenIsLocked")));
  CFBooleanRef login_done = static_cast<CFBooleanRef>(
      CFDictionaryGetValue(session, CFSTR("kCGSessionLoginDoneKey")));
  CFBooleanRef on_console = static_cast<CFBooleanRef>(
      CFDictionaryGetValue(session, CFSTR("kCGSessionOnConsoleKey")));
  const bool result = (locked == kCFBooleanTrue) ||
                      (login_done == kCFBooleanFalse) ||
                      (on_console == kCFBooleanFalse);
  CFRelease(session);
  return result;
}

static bool IsMacScreenLockedOrSecureField() {
  if (IsMacOSLockScreenActive()) return true;

  // Also treat any focused AXSecureTextField (macOS password dialog / prompt)
  // as requiring direct HID hardware keystrokes instead of Cmd+V pasteboard,
  // ONLY for SendTextCommand keystroke routing (never for auto-unlock!).
  // Runs on the input thread, so our own window must not be queried.
  const auto focused =
      foreign_accessibility::CopyFocusedElement(kFocusQueryTimeoutSeconds);
  if (!focused) return false;
  bool is_secure = false;
  for (CFStringRef attribute : {kAXRoleAttribute, kAXSubroleAttribute}) {
    CFTypeRef value = nullptr;
    if (AXUIElementCopyAttributeValue(focused, attribute, &value) ==
            kAXErrorSuccess &&
        value) {
      is_secure = CFGetTypeID(value) == CFStringGetTypeID() &&
                  CFEqual(value, CFSTR("AXSecureTextField"));
      CFRelease(value);
    }
    if (is_secure) break;
  }
  CFRelease(focused);
  return is_secure;
}

static bool MapAsciiToMacKey(char c, CGKeyCode& keycode, bool& shift) {
  shift = false;
  if (c >= 'a' && c <= 'z') {
    static constexpr CGKeyCode kLower[26] = {
        kVK_ANSI_A, kVK_ANSI_B, kVK_ANSI_C, kVK_ANSI_D, kVK_ANSI_E, kVK_ANSI_F,
        kVK_ANSI_G, kVK_ANSI_H, kVK_ANSI_I, kVK_ANSI_J, kVK_ANSI_K, kVK_ANSI_L,
        kVK_ANSI_M, kVK_ANSI_N, kVK_ANSI_O, kVK_ANSI_P, kVK_ANSI_Q, kVK_ANSI_R,
        kVK_ANSI_S, kVK_ANSI_T, kVK_ANSI_U, kVK_ANSI_V, kVK_ANSI_W, kVK_ANSI_X,
        kVK_ANSI_Y, kVK_ANSI_Z};
    keycode = kLower[c - 'a'];
    return true;
  }
  if (c >= 'A' && c <= 'Z') {
    shift = true;
    return MapAsciiToMacKey(static_cast<char>(c - 'A' + 'a'), keycode, shift) && (shift = true);
  }
  if (c >= '0' && c <= '9') {
    static constexpr CGKeyCode kDigit[10] = {
        kVK_ANSI_0, kVK_ANSI_1, kVK_ANSI_2, kVK_ANSI_3, kVK_ANSI_4,
        kVK_ANSI_5, kVK_ANSI_6, kVK_ANSI_7, kVK_ANSI_8, kVK_ANSI_9};
    keycode = kDigit[c - '0'];
    return true;
  }
  switch (c) {
    case ' ': keycode = kVK_Space; return true;
    case '-': keycode = kVK_ANSI_Minus; return true;
    case '=': keycode = kVK_ANSI_Equal; return true;
    case '[': keycode = kVK_ANSI_LeftBracket; return true;
    case ']': keycode = kVK_ANSI_RightBracket; return true;
    case '\\': keycode = kVK_ANSI_Backslash; return true;
    case ';': keycode = kVK_ANSI_Semicolon; return true;
    case '\'': keycode = kVK_ANSI_Quote; return true;
    case ',': keycode = kVK_ANSI_Comma; return true;
    case '.': keycode = kVK_ANSI_Period; return true;
    case '/': keycode = kVK_ANSI_Slash; return true;
    case '`': keycode = kVK_ANSI_Grave; return true;
    case '!': keycode = kVK_ANSI_1; shift = true; return true;
    case '@': keycode = kVK_ANSI_2; shift = true; return true;
    case '#': keycode = kVK_ANSI_3; shift = true; return true;
    case '$': keycode = kVK_ANSI_4; shift = true; return true;
    case '%': keycode = kVK_ANSI_5; shift = true; return true;
    case '^': keycode = kVK_ANSI_6; shift = true; return true;
    case '&': keycode = kVK_ANSI_7; shift = true; return true;
    case '*': keycode = kVK_ANSI_8; shift = true; return true;
    case '(': keycode = kVK_ANSI_9; shift = true; return true;
    case ')': keycode = kVK_ANSI_0; shift = true; return true;
    case '_': keycode = kVK_ANSI_Minus; shift = true; return true;
    case '+': keycode = kVK_ANSI_Equal; shift = true; return true;
    case '{': keycode = kVK_ANSI_LeftBracket; shift = true; return true;
    case '}': keycode = kVK_ANSI_RightBracket; shift = true; return true;
    case '|': keycode = kVK_ANSI_Backslash; shift = true; return true;
    case ':': keycode = kVK_ANSI_Semicolon; shift = true; return true;
    case '"': keycode = kVK_ANSI_Quote; shift = true; return true;
    case '<': keycode = kVK_ANSI_Comma; shift = true; return true;
    case '>': keycode = kVK_ANSI_Period; shift = true; return true;
    case '?': keycode = kVK_ANSI_Slash; shift = true; return true;
    case '~': keycode = kVK_ANSI_Grave; shift = true; return true;
    default: return false;
  }
}

static bool TryTypePrintableAscii(const std::string& text) {
  std::vector<std::pair<CGKeyCode, bool>> keys;
  keys.reserve(text.size());
  for (unsigned char uc : text) {
    CGKeyCode kc = 0;
    bool sh = false;
    if (!MapAsciiToMacKey(static_cast<char>(uc), kc, sh)) return false;
    keys.emplace_back(kc, sh);
  }
  TextInjector().WaitBeforeKey();
  const bool pace_for_lock_screen =
      text.size() > 1 && IsMacOSLockScreenActive();
  CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
  for (size_t i = 0; i < keys.size(); ++i) {
    const auto& [kc, sh] = keys[i];
    CGEventRef down = CGEventCreateKeyboardEvent(source, kc, true);
    CGEventRef up = CGEventCreateKeyboardEvent(source, kc, false);
    if (down && up) {
      const CGEventFlags flags = sh ? (kCGEventFlagMaskShift | NX_DEVICELSHIFTKEYMASK) : 0;
      CGEventSetFlags(down, flags);
      CGEventSetFlags(up, flags);
      CGEventSetIntegerValueField(down, kCGEventSourceUserData, kCrossDeskInjectedEvent);
      CGEventSetIntegerValueField(up, kCGEventSourceUserData, kCrossDeskInjectedEvent);
      CGEventPost(kCGHIDEventTap, down);
      if (pace_for_lock_screen) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      CGEventPost(kCGHIDEventTap, up);
      if (pace_for_lock_screen && i + 1 < keys.size()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }
    if (down) CFRelease(down);
    if (up) CFRelease(up);
  }
  if (source) CFRelease(source);
  return true;
}

int PlatformKeyboardCapturer::SendTextCommand(const std::string& text) {
  if (text.empty() || text.size() > kMaxTextInputBytes) return -1;
  if (text == "\n" || text == "\r" || text == "\r\n") {
    SendKeyboardCommand(0x0D, true, 0, false);
    SendKeyboardCommand(0x0D, false, 0, false);
    return 0;
  }
  if (text == "\t") {
    SendKeyboardCommand(0x09, true, 0, false);
    SendKeyboardCommand(0x09, false, 0, false);
    return 0;
  }

  const bool all_printable_ascii = std::all_of(
      text.begin(), text.end(),
      [](unsigned char uc) { return uc >= 0x20 && uc <= 0x7e; });

  // Check pure-CPU printable ASCII first before any WindowServer/Accessibility
  // IPC so CJK/Unicode text input never incurs wasted cross-process queries.
  if (all_printable_ascii &&
      (text.size() == 1 || IsMacScreenLockedOrSecureField()) &&
      TryTypePrintableAscii(text)) {
    return 0;
  }

  // Electron/Chromium/WeChat/Terminal apps on macOS frequently ignore
  // CGEventKeyboardSetUnicodeString with keyCode=0. Writing UTF-8 to the
  // pasteboard and posting a clean Cmd+V works reliably across 100% of apps.
  bool start_restore = false;
  const bool pasted = TextInjector().Inject(text, start_restore);
  if (start_restore)
    std::thread([] { TextInjector().RestoreWhenIdle(); }).detach();
  if (pasted) {
    LOG_INFO("Injected remote text ({} bytes) via macOS pasteboard Cmd+V", text.size());
    return 0;
  }

  CFStringRef string = CFStringCreateWithBytes(
      kCFAllocatorDefault, reinterpret_cast<const UInt8*>(text.data()),
      text.size(), kCFStringEncodingUTF8, false);
  if (!string) return -1;
  const CFIndex length = CFStringGetLength(string);
  std::vector<UniChar> characters(length);
  CFStringGetCharacters(string, CFRangeMake(0, length), characters.data());
  CFRelease(string);
  for (CFIndex index = 0; index < length;) {
    const UniChar character = characters[index];
    if (character == '\n' || character == '\r' || character == '\t') {
      const int key = character == '\t' ? 0x09 : 0x0D;
      SendKeyboardCommand(key, true, 0, false);
      SendKeyboardCommand(key, false, 0, false);
      ++index;
      if (character == '\r' && index < length && characters[index] == '\n') ++index;
      continue;
    }
    // Keep surrogate pairs together. Separate events let apps handle long
    // dictation results without CGEvent's small inline Unicode buffer limit.
    const CFIndex count = CFStringIsSurrogateHighCharacter(character) &&
                                  index + 1 < length ? 2 : 1;
    CGEventRef down = CGEventCreateKeyboardEvent(nullptr, 0, true);
    CGEventRef up = CGEventCreateKeyboardEvent(nullptr, 0, false);
    if (!down || !up) {
      if (down) CFRelease(down);
      if (up) CFRelease(up);
      return -1;
    }
    for (CGEventRef event : {down, up}) {
      CGEventSetFlags(event, 0);
      CGEventKeyboardSetUnicodeString(event, count, characters.data() + index);
      CGEventSetIntegerValueField(event, kCGEventSourceUserData,
                                 kCrossDeskInjectedEvent);
      CGEventPost(kCGHIDEventTap, event);
      CFRelease(event);
    }
    index += count;
  }
  return 0;
}

}  // namespace crossdesk

#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_HOTKEY_SPEC_WIN_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_HOTKEY_SPEC_WIN_H_

#include <string>

namespace crossdesk {
namespace capture {

// A global shortcut as RegisterHotKey takes it. The values are those of MOD_* and
// VK_*, written out so this can be tested on every platform.
struct WinHotkey {
  static constexpr unsigned kAlt = 1;
  static constexpr unsigned kControl = 2;
  static constexpr unsigned kShift = 4;
  static constexpr unsigned kWin = 8;

  unsigned modifiers = 0;
  unsigned key = 0;
  bool Valid() const { return key != 0; }
};

// Reads "Ctrl+Shift+A". Not valid without a key, for an unknown one, or for a
// letter or digit without Ctrl, Alt or Win, which nobody could type any more.
WinHotkey ParseWinHotkey(const std::string& spec);
// The spec of a pressed key, empty if it cannot be a shortcut.
std::string FormatWinHotkey(unsigned modifiers, unsigned key);
// For the user: "Ctrl + Shift + A", or "未设置".
std::string WinHotkeyLabel(const std::string& spec);

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_HOTKEY_SPEC_WIN_H_

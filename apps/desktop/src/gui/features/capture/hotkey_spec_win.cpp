#include "features/capture/hotkey_spec_win.h"

#include <cctype>

namespace crossdesk {
namespace capture {

namespace {

struct NamedKey {
  const char* name;
  unsigned key;
};
constexpr NamedKey kNamedKeys[] = {
    {"Space", 0x20}, {"PageUp", 0x21}, {"PageDown", 0x22}, {"End", 0x23},  {"Home", 0x24},
    {"Left", 0x25},  {"Up", 0x26},     {"Right", 0x27},    {"Down", 0x28}, {"PrintScreen", 0x2C},
    {"Insert", 0x2D}, {";", 0xBA},     {"=", 0xBB},        {",", 0xBC},    {"-", 0xBD},
    {".", 0xBE},     {"/", 0xBF},      {"`", 0xC0},        {"[", 0xDB},    {"\\", 0xDC},
    {"]", 0xDD},     {"'", 0xDE},
};

std::string Lower(std::string text) {
  for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

bool IsLetterOrDigit(unsigned key) { return (key >= '0' && key <= '9') || (key >= 'A' && key <= 'Z'); }
bool IsFunctionKey(unsigned key) { return key >= 0x70 && key <= 0x87; }  // F1 to F24

std::string KeyName(unsigned key) {
  if (IsLetterOrDigit(key)) return std::string(1, static_cast<char>(key));
  if (IsFunctionKey(key)) return "F" + std::to_string(key - 0x70 + 1);
  for (const NamedKey& named : kNamedKeys) {
    if (named.key == key) return named.name;
  }
  return {};
}

unsigned KeyCode(const std::string& name) {
  if (name.size() == 1 && std::isalnum(static_cast<unsigned char>(name[0]))) {
    return static_cast<unsigned>(std::toupper(static_cast<unsigned char>(name[0])));
  }
  const std::string lower = Lower(name);
  for (unsigned key = 0x70; key <= 0x87; ++key) {
    if (lower == Lower(KeyName(key))) return key;
  }
  for (const NamedKey& named : kNamedKeys) {
    if (lower == Lower(named.name)) return named.key;
  }
  return 0;
}

bool Usable(unsigned modifiers, unsigned key) {
  if (KeyName(key).empty()) return false;
  // F12 alone belongs to the debugger and cannot be registered.
  if (key == 0x7B && modifiers == 0) return false;
  return (modifiers & ~WinHotkey::kShift) != 0 || IsFunctionKey(key) || key == 0x2C;
}

}  // namespace

WinHotkey ParseWinHotkey(const std::string& spec) {
  WinHotkey hotkey;
  size_t begin = 0;
  while (begin < spec.size()) {
    size_t end = spec.find('+', begin);
    if (end == std::string::npos) end = spec.size();
    const std::string part = spec.substr(begin, end - begin);
    const std::string lower = Lower(part);
    begin = end + 1;
    if (lower == "ctrl" || lower == "control") {
      hotkey.modifiers |= WinHotkey::kControl;
    } else if (lower == "alt") {
      hotkey.modifiers |= WinHotkey::kAlt;
    } else if (lower == "shift") {
      hotkey.modifiers |= WinHotkey::kShift;
    } else if (lower == "win") {
      hotkey.modifiers |= WinHotkey::kWin;
    } else {
      const unsigned key = KeyCode(part);
      if (key == 0 || hotkey.key != 0) return {};
      hotkey.key = key;
    }
  }
  return Usable(hotkey.modifiers, hotkey.key) ? hotkey : WinHotkey{};
}

std::string FormatWinHotkey(unsigned modifiers, unsigned key) {
  if (!Usable(modifiers, key)) return {};
  std::string spec;
  if (modifiers & WinHotkey::kControl) spec += "Ctrl+";
  if (modifiers & WinHotkey::kAlt) spec += "Alt+";
  if (modifiers & WinHotkey::kShift) spec += "Shift+";
  if (modifiers & WinHotkey::kWin) spec += "Win+";
  return spec + KeyName(key);
}

std::string WinHotkeyLabel(const std::string& spec) {
  const WinHotkey hotkey = ParseWinHotkey(spec);
  if (!hotkey.Valid()) return "未设置";
  std::string label;
  for (const char c : FormatWinHotkey(hotkey.modifiers, hotkey.key)) {
    if (c == '+') label += " + ";
    else label += c;
  }
  return label;
}

}  // namespace capture
}  // namespace crossdesk

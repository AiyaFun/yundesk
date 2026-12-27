#include "features/capture/selection_rules.h"

#include <cmath>
#include <cstddef>

namespace crossdesk {
namespace capture {

namespace {

// A click with a slightly unsteady hand moves less than this.
constexpr double kMinDrag = 5.0;
// Longer selections are rarely meant to be translated and cover the screen with
// the result. The shortcut has a higher limit.
constexpr size_t kMaxAutomaticCharacters = 5000;
// Shorter mixes of letters and digits are mostly names, such as "HTML5".
constexpr size_t kMinSecretLength = 8;

bool IsAsciiLetter(char32_t c) { return (c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z'); }
bool IsDigit(char32_t c) { return c >= U'0' && c <= U'9'; }
bool IsSpace(char32_t c) {
  return c == U' ' || (c >= 0x09 && c <= 0x0D) || c == 0x85 || c == 0xA0 ||
         (c >= 0x2000 && c <= 0x200B) || c == 0x2028 || c == 0x2029 || c == 0x202F ||
         c == 0x3000 || c == 0xFEFF;
}
bool IsHan(char32_t c) {
  return (c >= 0x3400 && c <= 0x4DBF) || (c >= 0x4E00 && c <= 0x9FFF) ||
         (c >= 0xF900 && c <= 0xFAFF) || (c >= 0x20000 && c <= 0x323AF);
}
bool IsKana(char32_t c) {
  return (c >= 0x3041 && c <= 0x3096) || (c >= 0x30A1 && c <= 0x30FA) ||
         (c >= 0xFF66 && c <= 0xFF9D);
}
bool IsHangul(char32_t c) {
  return (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0x1100 && c <= 0x11FF) ||
         (c >= 0x3131 && c <= 0x318E);
}
bool IsThai(char32_t c) { return c >= 0x0E01 && c <= 0x0E4E; }

// Letters of every script. What is left out are signs, punctuation and emoji.
bool IsLetter(char32_t c) {
  if (c < 0xC0) return IsAsciiLetter(c);
  if (c == 0xD7 || c == 0xF7) return false;
  if (c >= 0x2000 && c <= 0x2BFF) return false;  // punctuation, arrows, symbols
  if (c >= 0x2E00 && c <= 0x303F) return false;  // CJK punctuation and radicals
  if (c >= 0x3200 && c <= 0x33FF) return false;  // enclosed CJK signs
  if (c >= 0xE000 && c <= 0xF8FF) return false;  // private use, icon fonts
  if (c >= 0xFE00 && c <= 0xFE6F) return false;  // variation selectors, forms
  if (c >= 0xFF00 && c <= 0xFF65) {              // full-width ASCII
    return (c >= 0xFF21 && c <= 0xFF3A) || (c >= 0xFF41 && c <= 0xFF5A);
  }
  if (c >= 0xFFE0 && c <= 0xFFFF) return false;
  return c < 0x1F000 || c > 0x1FAFF;  // emoji
}

// A single "word" without spaces that is a link, an address, a file or a key.
bool IsMachineText(const std::u32string& token) {
  bool letter = false;
  bool digit = false;
  for (const char32_t c : token) {
    if (c >= 0x80) return false;
    letter = letter || IsAsciiLetter(c);
    digit = digit || IsDigit(c);
  }
  if (token.find(U"://") != std::u32string::npos) return true;
  if (token.find_first_of(U"@\\_") != std::u32string::npos) return true;
  if (token.front() == U'/' || token.front() == U'~') return true;
  for (size_t i = 1; i + 1 < token.size(); ++i) {
    // "example.com", "report.pdf"; the dot that ends a sentence has nothing after it.
    if (token[i] == U'.' && token[i - 1] != U'.' &&
        (IsAsciiLetter(token[i + 1]) || IsDigit(token[i + 1]))) {
      return true;
    }
  }
  return letter && digit && token.size() >= kMinSecretLength;
}

}  // namespace

bool MaySelectText(const MouseGesture& gesture) {
  if (gesture.other_modifiers) return false;
  if (gesture.click_count >= 2 || gesture.shift) return true;
  return std::hypot(gesture.up_x - gesture.down_x, gesture.up_y - gesture.down_y) >= kMinDrag;
}

bool SelectionIsNew(const SelectionEvidence& evidence) {
  if (evidence.text_pointer == Evidence::Yes || evidence.touches_gesture == Evidence::Yes) {
    return true;
  }
  if (evidence.touches_gesture == Evidence::No) return false;
  // The application does not say where its selection is.
  return !evidence.same_as_last;
}

bool MayCopyToReadSelection(Evidence text_pointer, bool secure_input) {
  return text_pointer == Evidence::Yes && !secure_input;
}

ProgramAccess AccessForProgram(const std::string& file_name, const std::string& window_class) {
  const auto lower = [](std::string text) {
    for (char& c : text) {
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
  };
  const std::string file = lower(file_name);
  const std::string name = lower(window_class);
  const auto starts = [&](const char* prefix) { return file.rfind(prefix, 0) == 0; };
  for (const char* prefix :
       {"explorer.exe", "1password", "bitwarden", "keepass", "lastpass", "enpass", "mstsc", "msrdc",
        "vmware", "vmconnect", "virtualbox", "teamviewer", "anydesk", "rustdesk", "todesk", "sunlogin",
        "awesun", "parsec", "vncviewer", "radmin", "lockapp", "logonui"}) {
    if (starts(prefix)) return ProgramAccess::None;
  }
  if (name == "consolewindowclass" || name == "cascadia_hosting_window_class" || name == "mintty" ||
      name == "putty") {
    return ProgramAccess::ReadOnly;
  }
  for (const char* prefix :
       {"windowsterminal", "openconsole", "conhost", "cmd.exe", "powershell", "pwsh", "wsl", "bash",
        "mintty", "putty", "kitty", "alacritty", "wezterm", "tabby", "hyper", "conemu", "cmder", "xshell",
        "securecrt", "mobaxterm", "finalshell", "windterm", "termius", "electerm"}) {
    if (starts(prefix)) return ProgramAccess::ReadOnly;
  }
  return ProgramAccess::ReadOrCopy;
}

ClipboardFormat PlanClipboardFormat(unsigned id, const std::string& name, bool has_unicode_text,
                                    bool has_dib) {
  switch (id) {
    case 1:   // CF_TEXT
    case 7:   // CF_OEMTEXT
    case 16:  // CF_LOCALE
      return has_unicode_text ? ClipboardFormat::Skip : ClipboardFormat::Keep;
    case 2:  // CF_BITMAP, a handle
    case 9:  // CF_PALETTE, a handle
      return has_dib ? ClipboardFormat::Skip : ClipboardFormat::Refuse;
    case 3:   // CF_METAFILEPICT
    case 14:  // CF_ENHMETAFILE
      return ClipboardFormat::Refuse;
    default: break;
  }
  // CF_OWNERDISPLAY and the CF_DSP and CF_GDIOBJ ranges.
  if (id >= 0x80 && id < 0xC000) return ClipboardFormat::Refuse;
  if (name == "DataObject" || name == "Ole Private Data") return ClipboardFormat::Skip;
  // Embedded documents and the contents of files that do not exist yet are read
  // from the program that offers them.
  for (const char* live : {"Embed Source", "Embedded Object", "Link Source", "Object Descriptor",
                           "FileContents", "FileGroupDescriptorW", "FileGroupDescriptor"}) {
    if (name == live) return ClipboardFormat::Refuse;
  }
  return ClipboardFormat::Keep;
}

bool WorthTranslating(const std::u32string& text, const std::string& target_language) {
  size_t begin = 0;
  size_t end = text.size();
  while (begin < end && IsSpace(text[begin])) ++begin;
  while (end > begin && IsSpace(text[end - 1])) --end;
  if (begin == end || end - begin > kMaxAutomaticCharacters) return false;

  size_t letters = 0;
  size_t latin = 0;
  size_t han = 0;
  size_t kana = 0;
  size_t hangul = 0;
  size_t thai = 0;
  bool spaces = false;
  for (size_t i = begin; i < end; ++i) {
    const char32_t c = text[i];
    spaces = spaces || IsSpace(c);
    if (!IsLetter(c)) continue;
    ++letters;
    if (IsAsciiLetter(c)) ++latin;
    if (IsHan(c)) ++han;
    if (IsKana(c)) ++kana;
    if (IsHangul(c)) ++hangul;
    if (IsThai(c)) ++thai;
  }
  if (letters == 0 || (letters == 1 && latin == 1)) return false;
  if (!spaces && IsMachineText(text.substr(begin, end - begin))) return false;

  // A few foreign names inside do not make the text foreign. Latin words are
  // several letters each, so they count for less. Traditional Chinese is left to
  // the service: the script alone does not tell it from simplified.
  const auto mostly = [&](size_t own) { return own > 0 && own * 3 >= letters - own; };
  if (target_language == "zh-CN") return !(kana == 0 && hangul == 0 && mostly(han));
  if (target_language == "ja") return !(kana > 0 && mostly(kana + han));
  if (target_language == "ko") return !mostly(hangul);
  if (target_language == "th") return !mostly(thai);
  return true;
}

}  // namespace capture
}  // namespace crossdesk

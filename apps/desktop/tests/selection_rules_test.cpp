// Release builds define NDEBUG; the checks below must run regardless.
#undef NDEBUG
#include <cassert>
#include <iostream>
#include <string>

#include "features/capture/selection_rules.h"

using namespace crossdesk::capture;

namespace {

void TestGestures() {
  const auto drag = [](double dx, double dy) {
    MouseGesture g;
    g.down_x = 100;
    g.down_y = 100;
    g.up_x = 100 + dx;
    g.up_y = 100 + dy;
    return g;
  };
  assert(!MaySelectText(drag(0, 0)));
  assert(!MaySelectText(drag(2, 2)));
  assert(MaySelectText(drag(40, 0)));
  assert(MaySelectText(drag(-40, -12)));

  MouseGesture g = drag(0, 0);
  g.click_count = 2;
  assert(MaySelectText(g));
  g.click_count = 3;
  assert(MaySelectText(g));
  g.other_modifiers = true;
  assert(!MaySelectText(g));

  g = drag(0, 0);
  g.shift = true;
  assert(MaySelectText(g));
  g = drag(200, 0);
  g.other_modifiers = true;
  assert(!MaySelectText(g));
}

// A dragged window, scroll bar or file leaves the old selection of the
// application in place. It must not be translated again.
void TestOldSelectionIsIgnored() {
  SelectionEvidence e;
  e.text_pointer = Evidence::No;
  e.touches_gesture = Evidence::No;
  assert(!SelectionIsNew(e));
  e.touches_gesture = Evidence::Unknown;
  e.same_as_last = true;
  assert(!SelectionIsNew(e));
  e.same_as_last = false;
  assert(SelectionIsNew(e));

  // Selecting the same words again on purpose counts as new.
  e.same_as_last = true;
  e.text_pointer = Evidence::Yes;
  assert(SelectionIsNew(e));
  e.text_pointer = Evidence::Unknown;
  e.touches_gesture = Evidence::Yes;
  assert(SelectionIsNew(e));
}

void TestCopyNeedsTextPointer() {
  assert(MayCopyToReadSelection(Evidence::Yes, false));
  assert(!MayCopyToReadSelection(Evidence::Yes, true));
  assert(!MayCopyToReadSelection(Evidence::No, false));
  // A macOS version that no longer reports the pointer must not cause copies.
  assert(!MayCopyToReadSelection(Evidence::Unknown, false));
}

void TestTextWorthTranslating() {
  for (const char32_t* text :
       {U"hello", U"The meeting was moved to Friday.", U"  spaced out  ", U"你好", U"会议改到周五",
        U"Привет", U"สวัสดี", U"안녕하세요", U"ありがとう", U"don't", U"well-known", U"HTML5",
        U"end.", U"and/or", U"wait...", U"Version 2.0 is out", U"see https://example.com for more"}) {
    assert(WorthTranslating(text, "auto"));
  }
  for (const char32_t* text :
       {U"", U"   \n", U"12345", U"3.14", U"$1,299.00", U"2026-12-24 18:30", U"→ ✓ •", U"😀🎉",
        U"。，！", U"a", U"X"}) {
    assert(!WorthTranslating(text, "auto"));
  }
  assert(WorthTranslating(std::u32string(5000, U'a'), "auto"));
  assert(!WorthTranslating(std::u32string(5001, U'a'), "auto"));
}

void TestLinksAndSecretsStayHere() {
  for (const char32_t* text :
       {U"https://example.com/a?b=c", U"www.example.com", U"someone@example.com", U"/usr/local/bin",
        U"~/Documents", U"C:\\Windows", U"report.pdf", U"snake_case_name", U"correct4horse",
        U"Tr0ub4dor&3", U"9f86d081884c7d659a2feaa0c55ad015", U"  abcd1234efgh5678\n"}) {
    assert(!WorthTranslating(text, "auto"));
    assert(!WorthTranslating(text, "zh-CN"));
  }
}

void TestTextAlreadyInTargetLanguage() {
  assert(!WorthTranslating(U"会议改到周五", "zh-CN"));
  assert(!WorthTranslating(U"请打开 Settings 页面", "zh-CN"));
  assert(WorthTranslating(U"会议改到周五", "auto"));
  assert(WorthTranslating(U"会议改到周五", "en"));
  assert(WorthTranslating(U"会议改到周五", "zh-TW"));
  // Japanese is full of Chinese characters, and one Chinese name does not make
  // an English sentence Chinese.
  assert(WorthTranslating(U"会議は金曜日に変更されました", "zh-CN"));
  assert(WorthTranslating(U"The dish is called 麻婆豆腐 and it is very spicy", "zh-CN"));
  assert(WorthTranslating(U"회의가 금요일로 변경되었습니다", "zh-CN"));

  assert(!WorthTranslating(U"会議は金曜日に変更されました", "ja"));
  assert(WorthTranslating(U"会议改到周五", "ja"));
  assert(!WorthTranslating(U"회의가 금요일로 변경되었습니다", "ko"));
  assert(!WorthTranslating(U"สวัสดีครับ", "th"));
  assert(WorthTranslating(U"hello", "ko"));
}

// Ctrl+C stops whatever runs in a console, so nothing may be sent there.
void TestWindowsPrograms() {
  for (const char* file : {"cmd.exe", "WindowsTerminal.exe", "powershell.exe", "pwsh.exe", "PuTTY.exe",
                           "mintty.exe", "Xshell.exe", "MobaXterm_Personal_24.exe"}) {
    assert(AccessForProgram(file, "") == ProgramAccess::ReadOnly);
  }
  // Whatever program shows it, a console window is one.
  assert(AccessForProgram("something.exe", "ConsoleWindowClass") == ProgramAccess::ReadOnly);
  assert(AccessForProgram("x.exe", "CASCADIA_HOSTING_WINDOW_CLASS") == ProgramAccess::ReadOnly);
  for (const char* file : {"explorer.exe", "1Password.exe", "Bitwarden.exe", "KeePassXC.exe", "mstsc.exe",
                           "vmware.exe", "AnyDesk.exe", "ToDesk.exe"}) {
    assert(AccessForProgram(file, "") == ProgramAccess::None);
  }
  for (const char* file : {"chrome.exe", "msedge.exe", "WeChat.exe", "Weixin.exe", "WINWORD.EXE",
                           "Code.exe", "notepad.exe", ""}) {
    assert(AccessForProgram(file, "Chrome_WidgetWin_1") == ProgramAccess::ReadOrCopy);
  }
}

void TestClipboardFormats() {
  using F = ClipboardFormat;
  assert(PlanClipboardFormat(13, "", true, false) == F::Keep);   // CF_UNICODETEXT
  assert(PlanClipboardFormat(1, "", true, false) == F::Skip);    // made from it again
  assert(PlanClipboardFormat(1, "", false, false) == F::Keep);   // the only text there is
  assert(PlanClipboardFormat(8, "", false, true) == F::Keep);    // CF_DIB
  assert(PlanClipboardFormat(2, "", false, true) == F::Skip);    // CF_BITMAP beside it
  assert(PlanClipboardFormat(2, "", false, false) == F::Refuse);
  assert(PlanClipboardFormat(15, "", false, false) == F::Keep);  // CF_HDROP: files
  assert(PlanClipboardFormat(14, "", true, true) == F::Refuse);
  assert(PlanClipboardFormat(0x0300, "", true, true) == F::Refuse);
  assert(PlanClipboardFormat(0xC001, "HTML Format", true, false) == F::Keep);
  assert(PlanClipboardFormat(0xC002, "PNG", false, true) == F::Keep);
  assert(PlanClipboardFormat(0xC003, "DataObject", true, false) == F::Skip);
  assert(PlanClipboardFormat(0xC004, "Embed Source", true, false) == F::Refuse);
  // Files offered by another computer are downloaded when they are pasted.
  assert(PlanClipboardFormat(0xC005, "FileContents", false, false) == F::Refuse);
}

}  // namespace

int main() {
  TestGestures();
  TestOldSelectionIsIgnored();
  TestCopyNeedsTextPointer();
  TestTextWorthTranslating();
  TestLinksAndSecretsStayHere();
  TestTextAlreadyInTargetLanguage();
  TestWindowsPrograms();
  TestClipboardFormats();
  std::cout << "selection rules tests passed\n";
  return 0;
}

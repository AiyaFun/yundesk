#include "platform/windows/capture/selection_translate.h"

#include <uiautomation.h>
#include <wrl/client.h>

#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#include "features/capture/selection_rules.h"
#include "features/capture/translate_common.h"
#include "platform/windows/capture/translate_text.h"
#include "platform/windows/input/windows_input_marker.h"
#include "rd_log.h"

namespace crossdesk {
namespace capture {

namespace {

using Microsoft::WRL::ComPtr;

constexpr size_t kMaxCharacters = 20000;
constexpr char kAutoKey[] = "auto_translate_selection";

bool IsBlank(const std::string& text) {
  return text.find_first_not_of(" \t\r\n") == std::string::npos;
}

bool IsDown(int key) { return GetAsyncKeyState(key) < 0; }

// ------------------------------------------------------------- one reader thread

// Reads selections one after the other. Two at a time would each take the other
// one's copy for the clipboard of the user.
void ReleaseAutomation();

class Reader {
 public:
  static Reader& Get() {
    static Reader reader;
    return reader;
  }
  void Post(std::function<void()> task) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!thread_.joinable()) thread_ = std::thread([this] { Run(); });
    tasks_.push_back(std::move(task));
    wake_.notify_one();
  }
  // The thread starts again with the next task.
  void Stop() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stop_ = true;
      tasks_.clear();
    }
    wake_.notify_one();
    if (thread_.joinable()) thread_.join();
    stop_ = false;
  }
  ~Reader() { Stop(); }

 private:
  void Run() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
      std::function<void()> task;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        wake_.wait(lock, [this] { return stop_ || !tasks_.empty(); });
        if (stop_) break;
        task = std::move(tasks_.front());
        tasks_.pop_front();
      }
      task();
    }
    ReleaseAutomation();
    CoUninitialize();
  }

  std::mutex mutex_;
  std::condition_variable wake_;
  std::deque<std::function<void()>> tasks_;
  std::thread thread_;
  bool stop_ = false;
};

// Runs a function on the UI thread and waits for it, but not for ever: at the end
// of the program nobody answers any more.
bool AskUi(std::function<bool()> question) {
  struct Answer {
    std::mutex mutex;
    std::condition_variable ready;
    std::optional<bool> value;
  };
  auto answer = std::make_shared<Answer>();
  RunOnUi([answer, question = std::move(question)] {
    const bool value = question();
    std::lock_guard<std::mutex> lock(answer->mutex);
    answer->value = value;
    answer->ready.notify_one();
  });
  std::unique_lock<std::mutex> lock(answer->mutex);
  return answer->ready.wait_for(lock, std::chrono::seconds(2), [&] { return answer->value.has_value(); }) &&
         *answer->value;
}

// ----------------------------------------------------------------- UI Automation

struct FoundSelection {
  std::string text;
  Evidence touches_gesture = Evidence::Unknown;
  bool secret = false;  // a password field
};

// Of the reader thread. Released before its COM apartment ends.
ComPtr<IUIAutomation>& ReaderAutomation() {
  thread_local ComPtr<IUIAutomation> automation;
  return automation;
}
void ReleaseAutomation() { ReaderAutomation().Reset(); }

ComPtr<IUIAutomation> Automation() {
  ComPtr<IUIAutomation>& automation = ReaderAutomation();
  if (!automation) {
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&automation))) &&
        FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&automation)))) {
      return nullptr;
    }
    ComPtr<IUIAutomation2> timed;
    if (SUCCEEDED(automation.As(&timed))) {
      timed->put_ConnectionTimeout(400);
      timed->put_TransactionTimeout(400);
    }
  }
  return automation;
}

// The text pattern of an element or of one it lies in.
ComPtr<IUIAutomationTextPattern> TextPatternOf(IUIAutomation* automation,
                                               ComPtr<IUIAutomationElement> element) {
  ComPtr<IUIAutomationTreeWalker> walker;
  automation->get_ControlViewWalker(&walker);
  for (int depth = 0; element && depth < 6; ++depth) {
    ComPtr<IUIAutomationTextPattern> pattern;
    if (SUCCEEDED(element->GetCurrentPatternAs(UIA_TextPatternId, IID_PPV_ARGS(&pattern))) && pattern) {
      return pattern;
    }
    ComPtr<IUIAutomationElement> parent;
    if (!walker || FAILED(walker->GetParentElement(element.Get(), &parent))) break;
    element = parent;
  }
  return nullptr;
}

// Reader thread. Empty text when the program does not expose its selection.
FoundSelection ReadWithAutomation(const MouseGesture* gesture) {
  FoundSelection found;
  const ComPtr<IUIAutomation> automation = Automation();
  if (!automation) return found;
  ComPtr<IUIAutomationElement> focused;
  if (FAILED(automation->GetFocusedElement(&focused)) || !focused) return found;
  BOOL password = FALSE;
  if (SUCCEEDED(focused->get_CurrentIsPassword(&password)) && password) {
    found.secret = true;
    return found;
  }
  std::vector<ComPtr<IUIAutomationElement>> places = {focused};
  if (gesture) {
    // Text that cannot have the focus, such as a message above the input box.
    ComPtr<IUIAutomationElement> under;
    const POINT p{static_cast<LONG>(gesture->up_x), static_cast<LONG>(gesture->up_y)};
    if (SUCCEEDED(automation->ElementFromPoint(p, &under)) && under) places.insert(places.begin(), under);
  }
  for (const auto& place : places) {
    const auto pattern = TextPatternOf(automation.Get(), place);
    ComPtr<IUIAutomationTextRangeArray> ranges;
    int count = 0;
    if (!pattern || FAILED(pattern->GetSelection(&ranges)) || !ranges ||
        FAILED(ranges->get_Length(&count))) {
      continue;
    }
    std::wstring text;
    Evidence touches = Evidence::Unknown;
    for (int i = 0; i < count; ++i) {
      ComPtr<IUIAutomationTextRange> range;
      BSTR part = nullptr;
      if (FAILED(ranges->GetElement(i, &range)) || !range) continue;
      if (SUCCEEDED(range->GetText(static_cast<int>(kMaxCharacters) + 1, &part)) && part) {
        if (!text.empty() && SysStringLen(part) > 0) text += L'\n';
        text.append(part, SysStringLen(part));
        SysFreeString(part);
      }
      SAFEARRAY* boxes = nullptr;
      if (!gesture || FAILED(range->GetBoundingRectangles(&boxes)) || !boxes) continue;
      // Four numbers per line: left, top, width, height.
      LONG last = -1;
      double* values = nullptr;
      if (SUCCEEDED(SafeArrayGetUBound(boxes, 1, &last)) && last >= 3 &&
          SUCCEEDED(SafeArrayAccessData(boxes, reinterpret_cast<void**>(&values)))) {
        const double x0 = std::min(gesture->down_x, gesture->up_x) - 20.0;
        const double x1 = std::max(gesture->down_x, gesture->up_x) + 20.0;
        const double y0 = std::min(gesture->down_y, gesture->up_y) - 20.0;
        const double y1 = std::max(gesture->down_y, gesture->up_y) + 20.0;
        if (touches == Evidence::Unknown) touches = Evidence::No;
        for (LONG k = 0; k + 3 <= last; k += 4) {
          if (values[k] < x1 && values[k] + values[k + 2] > x0 && values[k + 1] < y1 &&
              values[k + 1] + values[k + 3] > y0) {
            touches = Evidence::Yes;
          }
        }
        SafeArrayUnaccessData(boxes);
      }
      SafeArrayDestroy(boxes);
    }
    std::string utf8;
    for (const char c : Narrow(text)) {
      if (c != '\r') utf8 += c;
    }
    if (!IsBlank(utf8)) {
      found.text = std::move(utf8);
      found.touches_gesture = touches;
      return found;
    }
  }
  return found;
}

// --------------------------------------------------------------- copy shortcuts

struct SavedFormat {
  UINT format = 0;
  std::vector<uint8_t> data;
};

HWND ReaderClipboardWindow() {
  thread_local const HWND window = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE,
                                                   nullptr, GetModuleHandleW(nullptr), nullptr);
  return window;
}

bool OpenReaderClipboard() {
  const HWND owner = ReaderClipboardWindow();
  for (int i = 0; owner && i < 20; ++i) {
    if (OpenClipboard(owner)) return true;
    Sleep(10);
  }
  return false;
}

std::string FormatName(UINT format) {
  wchar_t name[128];
  const int length = format >= 0xC000 ? GetClipboardFormatNameW(format, name, 128) : 0;
  return Narrow(std::wstring(name, static_cast<size_t>(std::max(0, length))));
}

// Null when something is there that could not be put back.
std::optional<std::vector<SavedFormat>> SaveClipboard() {
  if (!OpenReaderClipboard()) return std::nullopt;
  std::optional<std::vector<SavedFormat>> saved(std::in_place);
  const bool text = IsClipboardFormatAvailable(CF_UNICODETEXT);
  const bool dib = IsClipboardFormatAvailable(CF_DIB) || IsClipboardFormatAvailable(CF_DIBV5);
  size_t total = 0;
  for (UINT format = EnumClipboardFormats(0); format != 0 && saved; format = EnumClipboardFormats(format)) {
    switch (PlanClipboardFormat(format, FormatName(format), text, dib)) {
      case ClipboardFormat::Skip: continue;
      case ClipboardFormat::Refuse: saved.reset(); break;
      case ClipboardFormat::Keep: {
        const HANDLE handle = GetClipboardData(format);
        if (!handle) break;
        const size_t size = GlobalSize(handle);
        total += size;
        if (total > 48u * 1024 * 1024) {
          saved.reset();
          break;
        }
        if (const void* data = GlobalLock(handle)) {
          const auto* bytes = static_cast<const uint8_t*>(data);
          saved->push_back({format, std::vector<uint8_t>(bytes, bytes + size)});
          GlobalUnlock(handle);
        }
        break;
      }
    }
  }
  CloseClipboard();
  return saved;
}

// Returns the sequence number this leaves behind.
DWORD RestoreClipboard(const std::vector<SavedFormat>& saved) {
  if (!OpenReaderClipboard()) return GetClipboardSequenceNumber();
  EmptyClipboard();
  const auto offer = [](UINT format, const void* data, size_t size) {
    const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, std::max<size_t>(1, size));
    if (!memory) return;
    if (void* target = GlobalLock(memory)) {
      std::memcpy(target, data, size);
      GlobalUnlock(memory);
      if (SetClipboardData(format, memory)) return;
    }
    GlobalFree(memory);
  };
  for (const SavedFormat& item : saved) offer(item.format, item.data.data(), item.data.size());
  // Old contents, not a new entry for the clipboard history (Win+V).
  const DWORD none = 0;
  offer(RegisterClipboardFormatW(L"CanIncludeInClipboardHistory"), &none, sizeof(none));
  CloseClipboard();
  return GetClipboardSequenceNumber();
}

std::string ReadClipboardText() {
  std::wstring text;
  if (!OpenReaderClipboard()) return {};
  if (const HANDLE handle = GetClipboardData(CF_UNICODETEXT)) {
    if (const auto* data = static_cast<const wchar_t*>(GlobalLock(handle))) {
      text.assign(data, wcsnlen(data, GlobalSize(handle) / sizeof(wchar_t)));
      GlobalUnlock(handle);
    }
  }
  CloseClipboard();
  std::string utf8;
  for (const char c : Narrow(text)) {
    if (c != '\r') utf8 += c;
  }
  return utf8;
}

void PressWithControl(WORD key, bool extended) {
  INPUT inputs[4] = {};
  const WORD keys[4] = {VK_CONTROL, key, key, VK_CONTROL};
  for (int i = 0; i < 4; ++i) {
    inputs[i].type = INPUT_KEYBOARD;
    inputs[i].ki.wVk = keys[i];
    inputs[i].ki.wScan = static_cast<WORD>(MapVirtualKeyW(keys[i], MAPVK_VK_TO_VSC));
    inputs[i].ki.dwFlags = (i >= 2 ? KEYEVENTF_KEYUP : 0) |
                           (extended && keys[i] == key ? KEYEVENTF_EXTENDEDKEY : 0);
    // Our own keyboard hook lets these pass.
    inputs[i].ki.dwExtraInfo = kInjectedKeyboardInputMarker;
  }
  SendInput(4, inputs, sizeof(INPUT));
}

bool ModifierIsDown(bool ignore_shift) {
  return IsDown(VK_CONTROL) || IsDown(VK_MENU) || IsDown(VK_LWIN) || IsDown(VK_RWIN) ||
         (!ignore_shift && IsDown(VK_SHIFT));
}

bool UserIsCopying() {
  return IsDown(VK_CONTROL) && (IsDown('C') || IsDown('X') || IsDown(VK_INSERT));
}

// Reader thread. With `automatic` the user has only selected text and may go on to
// copy it, which must work as if this had not happened.
std::string ReadWithCopy(const ClipboardBorrowing& borrowing, bool automatic) {
  // The shortcut that started this may still be held, or Shift after extending a
  // selection. When there was no shortcut, any other modifier means that the user
  // is just pressing one.
  const ULONGLONG released_by = GetTickCount64() + 1000;
  while (ModifierIsDown(false)) {
    if ((automatic && ModifierIsDown(true)) || GetTickCount64() > released_by) return {};
    Sleep(15);
  }
  if (!AskUi([borrowing] { return !borrowing.begin || borrowing.begin(); })) return {};
  const DWORD before = GetClipboardSequenceNumber();
  const auto finish = [&](std::string text, DWORD handled_change) {
    RunOnUi([end = borrowing.end, handled_change] {
      if (end) end(handled_change);
    });
    return IsBlank(text) ? std::string() : text;
  };
  const auto saved = SaveClipboard();
  if (!saved || GetClipboardSequenceNumber() != before || (automatic && ModifierIsDown(false))) {
    return finish({}, before);
  }

  bool user_copies = false;
  const auto wait = [&](unsigned milliseconds) {
    const ULONGLONG deadline = GetTickCount64() + milliseconds;
    while (GetClipboardSequenceNumber() == before) {
      if (GetTickCount64() > deadline) return false;
      Sleep(5);
      user_copies = user_copies || UserIsCopying();
    }
    return true;
  };
  // Ctrl+Insert copies everywhere and is harmless without a selection. Ctrl+C is
  // for programs that do not know it, and only when the user has asked.
  PressWithControl(VK_INSERT, true);
  if (!wait(automatic ? 500 : 250)) {
    if (automatic) return finish({}, before);
    PressWithControl('C', false);
    if (!wait(500)) return finish({}, before);
  }
  // Some programs clear the clipboard first and write the text a bit later.
  std::string text;
  DWORD copied = GetClipboardSequenceNumber();
  for (int i = 0; i < 10 && text.empty(); ++i) {
    if (i > 0) Sleep(20);
    copied = GetClipboardSequenceNumber();
    text = ReadClipboardText();
    user_copies = user_copies || UserIsCopying();
  }
  // The user has asked for the same copy, or somebody else has copied something in
  // the meantime: then that stays, and is synced like any other copy.
  if (user_copies || GetClipboardSequenceNumber() != copied) return finish(text, before);
  return finish(text, RestoreClipboard(*saved));
}

// The program in front, by its file name.
std::string ProgramOf(HWND window) {
  DWORD pid = 0;
  GetWindowThreadProcessId(window, &pid);
  const HANDLE process = pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : nullptr;
  if (!process) return {};
  wchar_t path[MAX_PATH * 2];
  DWORD size = MAX_PATH * 2;
  const bool known = QueryFullProcessImageNameW(process, 0, path, &size);
  CloseHandle(process);
  if (!known) return {};
  const std::wstring full(path, size);
  return Narrow(full.substr(full.find_last_of(L'\\') + 1));
}

ProgramAccess AccessOf(HWND window) {
  wchar_t name[128];
  const int length = window ? GetClassNameW(window, name, 128) : 0;
  return AccessForProgram(ProgramOf(window),
                          Narrow(std::wstring(name, static_cast<size_t>(std::max(0, length)))));
}

bool IsOurs(HWND window) {
  DWORD pid = 0;
  GetWindowThreadProcessId(window, &pid);
  return pid == GetCurrentProcessId();
}

// ----------------------------------------------------------------------- bubble

// A bubble has no focus, so it learns by looking what happens elsewhere. It closes
// for a click beside it and for Esc, and `typing_closes` for typing as well.
class FloatingPanel : public PanelWindow {
 protected:
  void WatchOutside(bool typing_closes) {
    typing_closes_ = typing_closes;
    for (int key = 0; key < 256; ++key) (void)GetAsyncKeyState(key);  // forget the past
    SetTimer(hwnd(), 1, 40, nullptr);
  }
  LRESULT OnMessage(UINT message, WPARAM wparam, LPARAM lparam) override {
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (message == WM_TIMER && wparam == 1) {
      if (!menu_open_ && SomethingElse()) Close();
      return 0;
    }
    return PanelWindow::OnMessage(message, wparam, lparam);
  }
  bool menu_open_ = false;

 private:
  bool SomethingElse() const {
    const auto pressed = [](int key) { return (GetAsyncKeyState(key) & 0x8001) != 0; };
    if (pressed(VK_ESCAPE)) return true;
    if (pressed(VK_LBUTTON) || pressed(VK_RBUTTON)) {
      POINT p{};
      RECT r{};
      GetCursorPos(&p);
      GetWindowRect(hwnd(), &r);
      if (!PtInRect(&r, p)) return true;
    }
    if (!typing_closes_ || IsDown(VK_CONTROL)) return false;
    for (int key = 0x20; key <= 0xDF; ++key) {
      const bool modifier = key >= VK_LWIN && key <= VK_APPS;
      const bool shift = key >= VK_LSHIFT && key <= VK_RMENU;
      if (!modifier && !shift && pressed(key)) return true;
    }
    return pressed(VK_RETURN) || pressed(VK_BACK) || pressed(VK_TAB);
  }
  bool typing_closes_ = false;
};

RECT FrameNear(POINT anchor, int width, int height, double scale) {
  const RECT area = MonitorArea(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), true);
  const int gap = static_cast<int>(8.0 * scale);
  int x = anchor.x - static_cast<int>(24.0 * scale);
  int y = anchor.y + static_cast<int>(20.0 * scale);
  if (y + height > area.bottom - gap) y = anchor.y - height - static_cast<int>(28.0 * scale);
  x = std::clamp<int>(x, area.left + gap, std::max<int>(area.left + gap, area.right - width - gap));
  y = std::clamp<int>(y, area.top + gap, std::max<int>(area.top + gap, area.bottom - height - gap));
  return {x, y, x + width, y + height};
}

class Bubble : public FloatingPanel {
 public:
  bool Start(const std::string& text, POINT anchor, bool automatic) {
    source_ = text;
    anchor_ = anchor;
    automatic_ = automatic;
    language_ = TranslateLanguageIndex(CaptureSettings::Get().Text("translate_language", kAutoLanguage));
    const double scale = ScaleOf(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST));
    if (!Open("", kFloatingStyle, kFloatingExStyle,
              FrameNear(anchor, static_cast<int>(420.0 * scale), static_cast<int>(120.0 * scale), scale))) {
      return false;
    }
    Arrange();
    WatchOutside(automatic);
    if (!automatic) {
      ShowWindow(hwnd(), SW_SHOWNOACTIVATE);
    } else {
      // Usually the answer is there before this and the bubble opens with it.
      const std::weak_ptr<Bubble> weak = Self();
      RunLater(250, [weak] {
        const auto bubble = weak.lock();
        if (bubble && bubble->hwnd()) ShowWindow(bubble->hwnd(), SW_SHOWNOACTIVATE);
      });
    }
    Translate();
    return true;
  }

 protected:
  void Layout() override {
    const double w = Client().w;
    buttons_.clear();
    PanelButton language;
    language.label = Tr(TranslateLanguages()[static_cast<size_t>(language_)].name) + "  ▾";
    const double copy_w = Fit(Tr("复制译文"), 82.0);
    language.rect = {U(12.0), U(12.0), std::min(Fit(language.label, 200.0), w - copy_w - U(72.0)), U(26.0)};
    language.click = [this] { ChooseLanguage(); };
    buttons_.push_back(language);
    PanelButton close;
    close.label = "✕";
    close.rect = {w - U(44.0), U(12.0), U(32.0), U(26.0)};
    close.click = [this] { Close(); };
    buttons_.push_back(close);
    if (!result_.empty()) {
      PanelButton copy;
      copy.label = Tr("复制译文");
      copy.look = PanelButton::Look::Primary;
      copy.rect = {w - U(52.0) - copy_w, U(12.0), copy_w, U(26.0)};
      copy.click = [this] {
        if (CopyPlainText(result_)) {
          ShowNotice(Tr("已复制译文"));
          Close();
        } else {
          ShowNotice(Tr("复制失败，请重试"));
        }
      };
      buttons_.push_back(copy);
    }
    if (automatic_) {
      PanelButton stop;
      stop.label = Tr("关闭自动翻译");
      stop.rect = {w - U(12.0) - StopWidth(), Client().h - U(32.0), StopWidth(), U(22.0)};
      stop.click = [this] {
        SetAutoTranslateEnabled(false);
        ShowNotice(Tr("已关闭自动翻译"), Tr("可以从任务栏右下角的 YunDesk 图标重新打开"));
        Close();
      };
      buttons_.push_back(stop);
    }
  }

  void PaintPanel(Canvas& canvas, gp::Graphics& g) override {
    canvas.Fill(Client(), look::kWhite);
    StrokeRound(g, Client().Inset(0.5), U(10.0), look::kLine, 1.0);
    const double w = Client().w - U(28.0);
    std::string preview = source_;
    std::replace(preview.begin(), preview.end(), '\n', ' ');
    PutLine(g, preview, {U(14.0), U(46.0), w, U(20.0)}, U(12.5), look::kSecondaryText);
    if (!result_.empty()) {
      const Rect body{U(14.0), U(72.0), w, body_h_};
      const gp::GraphicsState state = g.Save();
      g.SetClip(ToGdi(body));
      PutParagraph(g, result_, {body.x, body.y - scroll_, body.w, text_h_ + U(20.0)}, U(16.0), look::kText);
      g.Restore(state);
      if (text_h_ > body_h_) {
        const double bar = std::max(U(24.0), body_h_ * body_h_ / text_h_);
        const double y = body.y + (body_h_ - bar) * scroll_ / (text_h_ - body_h_);
        FillRound(g, {Client().w - U(9.0), y, U(4.0), bar}, U(2.0), look::kLine);
      }
    }
    PutLine(g, status_, {U(14.0), Client().h - U(32.0), w - StopWidth() - (automatic_ ? U(6.0) : 0.0), U(22.0)},
            U(12.0), look::kSecondaryText);
  }

  void OnWheel(Point, double notches) override {
    scroll_ = std::clamp(scroll_ - notches * U(48.0), 0.0, std::max(0.0, text_h_ - body_h_));
    Invalidate();
  }

 private:
  std::shared_ptr<Bubble> Self() { return std::static_pointer_cast<Bubble>(shared_from_this()); }

  // Of the button at the bottom, if there is one.
  double StopWidth() const { return automatic_ ? Fit(Tr("关闭自动翻译"), 98.0) : 0.0; }

  // As tall as the text needs, up to a limit, and on the screen.
  void Arrange() {
    const double width = std::clamp(MeasureString(status_, U(12.0), 0.0).w + StopWidth() + U(38.0), U(420.0), U(560.0));
    text_h_ = result_.empty() ? 0.0 : std::ceil(MeasureString(result_, U(16.0), width - U(28.0)).h);
    body_h_ = std::min(text_h_, U(340.0));
    scroll_ = 0.0;
    const int height = static_cast<int>(U(72.0) + (body_h_ > 0.0 ? body_h_ + U(8.0) : 0.0) + U(38.0));
    const RECT r = FrameNear(anchor_, static_cast<int>(width), height, Scale());
    SetWindowPos(hwnd(), nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    RoundCorners(hwnd(), U(10.0));
    Layout();
    Invalidate();
  }

  void Translate() {
    const unsigned request = ++request_;
    result_.clear();
    status_ = Tr("正在翻译…");
    Arrange();
    const std::string target =
        ResolveTargetLanguage(TranslateLanguages()[static_cast<size_t>(language_)].code, source_);
    const std::weak_ptr<Bubble> weak = Self();
    TranslateTextAsync(source_, target, [weak, request, target](const std::string& translated,
                                                                const std::string& error) {
      const auto bubble = weak.lock();
      if (!bubble || !bubble->hwnd() || bubble->request_ != request) return;
      // The first answer of an automatic bubble was not asked for. Text that is in
      // the wanted language already comes back unchanged.
      if (bubble->automatic_ && request == 1 &&
          ((error.empty() && translated == bubble->source_) ||
           (!error.empty() && !IsWindowVisible(bubble->hwnd())))) {
        bubble->Close();
        return;
      }
      bubble->result_ = translated;
      bubble->status_ =
          !error.empty() ? error : TranslatedLabel(target);
      bubble->Arrange();
      ShowWindow(bubble->hwnd(), SW_SHOWNOACTIVATE);
    });
  }

  void ChooseLanguage() {
    const HMENU menu = CreatePopupMenu();
    const auto& languages = TranslateLanguages();
    for (size_t i = 0; i < languages.size(); ++i) {
      AppendMenuW(menu, MF_STRING | (static_cast<int>(i) == language_ ? MF_CHECKED : 0), i + 1,
                  Wide(Tr(languages[i].name)).c_str());
    }
    RECT r{};
    GetWindowRect(hwnd(), &r);
    menu_open_ = true;
    SetForegroundWindow(hwnd());  // or the menu would not close for a click elsewhere
    const int chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, r.left + static_cast<int>(U(12.0)),
                                      r.top + static_cast<int>(U(40.0)), 0, hwnd(), nullptr);
    DestroyMenu(menu);
    WatchOutside(automatic_);
    menu_open_ = false;
    if (chosen <= 0) return;
    language_ = chosen - 1;
    CaptureSettings::Get().Set("translate_language", languages[static_cast<size_t>(language_)].code);
    Translate();
  }

  std::string source_;
  std::string result_;
  std::string status_;
  POINT anchor_{};
  bool automatic_ = false;
  int language_ = 0;
  unsigned request_ = 0;
  double text_h_ = 0.0;
  double body_h_ = 0.0;
  double scroll_ = 0.0;
};

std::weak_ptr<Window> g_bubble;

// The question asked once before selected text is translated by itself.
class Question : public FloatingPanel {
 public:
  bool Start(POINT anchor, std::function<void(bool)> answer) {
    const double scale = ScaleOf(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST));
    const double width = std::max(350.0 * scale, MeasureString(Title(), 15.0 * scale, 0.0, true).w + 32.0 * scale);
    text_h_ = std::max(66.0 * scale, std::ceil(MeasureString(Explanation(), 12.5 * scale, width - 28.0 * scale).h));
    if (!Open("", kFloatingStyle, kFloatingExStyle,
              FrameNear(anchor, static_cast<int>(width), static_cast<int>(text_h_ + 88.0 * scale), scale))) {
      return false;
    }
    PanelButton no;
    no.label = Tr("不用");
    PanelButton yes;
    yes.label = Tr("开启");
    yes.look = PanelButton::Look::Primary;
    no.click = [this, answer] { Close(); answer(false); };
    yes.click = [this, answer] { Close(); answer(true); };
    buttons_ = {no, yes};
    Layout();
    RoundCorners(hwnd(), U(10.0));
    WatchOutside(true);
    ShowWindow(hwnd(), SW_SHOWNOACTIVATE);
    return true;
  }

 protected:
  void Layout() override {
    if (buttons_.size() < 2) return;
    const double no = Fit(buttons_[0].label, 76.0);
    const double yes = Fit(buttons_[1].label, 78.0);
    buttons_[0].rect = {Client().w - U(24.0) - yes - no, Client().h - U(42.0), no, U(28.0)};
    buttons_[1].rect = {Client().w - U(14.0) - yes, Client().h - U(42.0), yes, U(28.0)};
  }
  void PaintPanel(Canvas& canvas, gp::Graphics& g) override {
    canvas.Fill(Client(), look::kWhite);
    StrokeRound(g, Client().Inset(0.5), U(10.0), look::kLine, 1.0);
    const double w = Client().w - U(28.0);
    PutLine(g, Title(), {U(14.0), U(12.0), w, U(24.0)}, U(15.0), look::kText, Align::Left, true);
    PutParagraph(g, Explanation(), {U(14.0), U(42.0), w, text_h_ + U(4.0)}, U(12.5), look::kSecondaryText);
  }

 private:
  static std::string Title() { return Tr("以后选中文字就自动翻译？"); }
  static std::string Explanation() {
    return Tr("在任何软件里选中文字，译文会马上弹出。选中的文字会发送给在线翻译服务（Google、"
              "MyMemory），密码框和链接除外。随时可以从任务栏图标关闭。");
  }
  double text_h_ = 0.0;
};

std::weak_ptr<Window> g_question;

// -------------------------------------------------- watching for selected text

// Counts mouse presses and shortcuts. Work for an older one is dropped.
std::atomic<uint64_t> g_latest_gesture{0};

struct Watcher {
  ClipboardBorrowing borrowing;
  std::function<bool()> paused;
  bool pressed = false;
  POINT down{};
  Evidence pointer_at_down = Evidence::Unknown;
  bool asked = false;  // since the program was started
  int clicks = 0;
  DWORD last_down = 0;
};
std::unique_ptr<Watcher> g_watcher;  // UI thread

void HandleMouse(bool down, POINT point, DWORD time);

// The hook has to return at once: Windows waits for it with every movement of the
// mouse and removes it when it takes too long. So it has a thread of its own and
// only passes the presses of the left button on.
class MouseHook {
 public:
  bool Running() const { return thread_.joinable(); }
  void Start() {
    if (Running()) return;
    std::mutex mutex;
    std::condition_variable ready;
    bool started = false;
    thread_ = std::thread([&, this] {
      MSG message;
      PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);  // creates the queue
      const HHOOK hook = SetWindowsHookExW(WH_MOUSE_LL, &MouseHook::Procedure, GetModuleHandleW(nullptr), 0);
      if (!hook) LOG_WARN("Selection translation: failed to watch the mouse, err={}", GetLastError());
      {
        std::lock_guard<std::mutex> lock(mutex);
        thread_id_ = GetCurrentThreadId();
        started = true;
        ready.notify_one();
      }
      while (GetMessageW(&message, nullptr, 0, 0) > 0) DispatchMessageW(&message);
      if (hook) UnhookWindowsHookEx(hook);
    });
    std::unique_lock<std::mutex> lock(mutex);
    ready.wait(lock, [&] { return started; });
  }
  void Stop() {
    if (!Running()) return;
    PostThreadMessageW(thread_id_, WM_QUIT, 0, 0);
    thread_.join();
  }
  ~MouseHook() { Stop(); }

 private:
  static LRESULT CALLBACK Procedure(int code, WPARAM wparam, LPARAM lparam) {
    if (code == HC_ACTION && (wparam == WM_LBUTTONDOWN || wparam == WM_LBUTTONUP)) {
      const auto& mouse = *reinterpret_cast<const MSLLHOOKSTRUCT*>(lparam);
      RunOnUi([down = wparam == WM_LBUTTONDOWN, point = mouse.pt, time = mouse.time] {
        HandleMouse(down, point, time);
      });
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
  }
  std::thread thread_;
  DWORD thread_id_ = 0;
};
MouseHook& TheHook() {
  static MouseHook hook;
  return hook;
}

Evidence TextPointer() {
  CURSORINFO info{};
  info.cbSize = sizeof(info);
  if (!GetCursorInfo(&info) || !(info.flags & CURSOR_SHOWING)) return Evidence::Unknown;
  if (info.hCursor == LoadCursorW(nullptr, MAKEINTRESOURCEW(32513))) return Evidence::Yes;  // IDC_IBEAM
  for (const int id : {32512, 32514, 32515, 32642, 32643, 32644, 32645, 32646, 32648, 32649, 32650}) {
    if (info.hCursor == LoadCursorW(nullptr, MAKEINTRESOURCEW(id))) return Evidence::No;
  }
  return Evidence::Unknown;  // a pointer of the program's own
}

struct FinishedGesture {
  MouseGesture mouse;
  POINT anchor{};
  Evidence text_pointer = Evidence::Unknown;
  ProgramAccess access = ProgramAccess::None;
};

// Reader thread. Empty when there is nothing new to translate.
std::string ReadNewSelection(const FinishedGesture& gesture, uint64_t id,
                             const ClipboardBorrowing& borrowing) {
  static std::string last;
  const FoundSelection found = ReadWithAutomation(&gesture.mouse);
  if (found.secret) return {};
  std::string text = found.text;
  if (!text.empty()) {
    SelectionEvidence evidence;
    evidence.text_pointer = gesture.text_pointer;
    evidence.touches_gesture = found.touches_gesture;
    evidence.same_as_last = text == last;
    if (!SelectionIsNew(evidence)) return {};
  }
  // Text in some other place is not what the user means.
  if (found.touches_gesture == Evidence::No) text.clear();
  if (text.empty() && g_latest_gesture == id && gesture.access == ProgramAccess::ReadOrCopy &&
      MayCopyToReadSelection(gesture.text_pointer, false)) {
    text = ReadWithCopy(borrowing, true);
  }
  if (!text.empty()) last = text;
  return text;
}

void TranslateGesture(const FinishedGesture& gesture) {
  if (!g_watcher) return;
  const uint64_t id = g_latest_gesture;
  const std::string target = CaptureSettings::Get().Text("translate_language", kAutoLanguage);
  // A double click may turn into a triple click, which selects something else.
  const bool dragged = std::hypot(gesture.mouse.up_x - gesture.mouse.down_x,
                                  gesture.mouse.up_y - gesture.mouse.down_y) >= 5.0;
  RunLater(gesture.mouse.click_count == 2 && !dragged ? 220 : 40, [gesture, id, target] {
    if (g_latest_gesture != id || !g_watcher) return;
    Reader::Get().Post([gesture, id, target, borrowing = g_watcher->borrowing] {
      if (g_latest_gesture != id) return;
      const std::string text = ReadNewSelection(gesture, id, borrowing);
      if (text.empty() || !WorthTranslating(DecodeUtf8(text), ResolveTargetLanguage(target, text))) return;
      RunOnUi([text, id, anchor = gesture.anchor] {
        if (g_latest_gesture == id && g_watcher) ShowTranslationBubble(text, anchor, true);
      });
    });
  });
}

void HandleMouse(bool down, POINT point, DWORD time) {
  if (!g_watcher) return;
  Watcher& watcher = *g_watcher;
  const bool enabled = AutoTranslateEnabled();
  if (!enabled && watcher.asked) return;
  if (down) {
    ++g_latest_gesture;
    const bool again = time - watcher.last_down <= GetDoubleClickTime() &&
                       std::abs(point.x - watcher.down.x) <= GetSystemMetrics(SM_CXDOUBLECLK) &&
                       std::abs(point.y - watcher.down.y) <= GetSystemMetrics(SM_CYDOUBLECLK);
    watcher.clicks = again ? watcher.clicks + 1 : 1;
    watcher.last_down = time;
    watcher.down = point;
    watcher.pressed = true;
    watcher.pointer_at_down = TextPointer();
    // By the time the text is selected, the connection is there.
    if (enabled && watcher.pointer_at_down == Evidence::Yes) PrepareTranslation();
    return;
  }
  if (!watcher.pressed) return;
  watcher.pressed = false;

  FinishedGesture gesture;
  gesture.mouse.down_x = watcher.down.x;
  gesture.mouse.down_y = watcher.down.y;
  gesture.mouse.up_x = point.x;
  gesture.mouse.up_y = point.y;
  gesture.mouse.click_count = watcher.clicks;
  gesture.mouse.shift = IsDown(VK_SHIFT);
  gesture.mouse.other_modifiers = ModifierIsDown(true);
  if (!MaySelectText(gesture.mouse) || (watcher.paused && watcher.paused())) return;
  const HWND front = GetForegroundWindow();
  if (!front || IsOurs(front)) return;
  gesture.access = AccessOf(front);
  if (gesture.access == ProgramAccess::None) return;
  gesture.text_pointer = watcher.pointer_at_down == Evidence::Yes ? Evidence::Yes : TextPointer();
  // Below the selection in whichever direction it was made.
  gesture.anchor = {point.x, std::max(point.y, watcher.down.y)};
  if (enabled) {
    TranslateGesture(gesture);
  } else if (gesture.text_pointer == Evidence::Yes) {
    watcher.asked = true;
    auto question = std::make_shared<Question>();
    if (question->Start(gesture.anchor, [gesture](bool enable) {
          SetAutoTranslateEnabled(enable);
          // The text is still selected: show what the answer was about.
          if (enable) TranslateGesture(gesture);
        })) {
      g_question = question;
    }
  }
}

// Off means that clicks in other programs are not even looked at.
void UpdateHook() {
  const bool declined = CaptureSettings::Get().Has(kAutoKey) && !AutoTranslateEnabled();
  if (g_watcher && !declined) TheHook().Start();
  else TheHook().Stop();
}

}  // namespace

void ShowTranslationBubble(const std::string& text, POINT anchor, bool automatic) {
  if (IsBlank(text)) return;
  if (const auto old = g_bubble.lock()) old->Close();
  std::string shown = text;
  if (DecodeUtf8(shown).size() > kMaxCharacters) {
    size_t end = 0;
    for (size_t i = 0; i < kMaxCharacters && end < shown.size(); ++i) {
      do {
        ++end;
      } while (end < shown.size() && (static_cast<unsigned char>(shown[end]) & 0xC0) == 0x80);
    }
    shown.resize(end);
    ShowNotice(Tr("选中的文字太长"), Tr("只翻译前面 2 万字"));
  }
  auto bubble = std::make_shared<Bubble>();
  if (bubble->Start(shown, anchor, automatic)) g_bubble = bubble;
}

bool AutoTranslateEnabled() { return CaptureSettings::Get().Flag(kAutoKey, false); }

void SetAutoTranslateEnabled(bool enabled) {
  CaptureSettings::Get().Set(kAutoKey, enabled);
  UpdateHook();
}

void StartSelectionWatcher(ClipboardBorrowing borrowing, std::function<bool()> paused) {
  g_watcher = std::make_unique<Watcher>();
  g_watcher->borrowing = std::move(borrowing);
  g_watcher->paused = std::move(paused);
  UpdateHook();
}

void StopSelectionWatcher() {
  ++g_latest_gesture;
  g_watcher.reset();
  TheHook().Stop();
  Reader::Get().Stop();
  if (const auto question = g_question.lock()) question->Close();
  if (const auto bubble = g_bubble.lock()) bubble->Close();
}

void TranslateSelectedText(ClipboardBorrowing borrowing) {
  static bool reading = false;
  if (reading) return;
  const HWND front = GetForegroundWindow();
  if (!front || IsOurs(front)) {
    ShowNotice(Tr("这里没有选中的文字"), Tr("远程画面里的文字，请用截图里的“翻译”"));
    return;
  }
  reading = true;
  ++g_latest_gesture;
  PrepareTranslation();
  POINT anchor{};
  GetCursorPos(&anchor);
  const ProgramAccess access = AccessOf(front);
  Reader::Get().Post([borrowing = std::move(borrowing), access, anchor] {
    const FoundSelection found = ReadWithAutomation(nullptr);
    std::string text = found.text;
    if (text.empty() && !found.secret && access == ProgramAccess::ReadOrCopy) {
      text = ReadWithCopy(borrowing, false);
    }
    RunOnUi([text, anchor] {
      reading = false;
      if (!text.empty()) ShowTranslationBubble(text, anchor, false);
      else ShowNotice(Tr("没有取到选中的文字"), Tr("请先选中文字，再按快捷键"));
    });
  });
}

}  // namespace capture
}  // namespace crossdesk

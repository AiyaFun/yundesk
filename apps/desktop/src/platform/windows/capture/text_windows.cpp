#include "platform/windows/capture/text_windows.h"

#include <commctrl.h>

#include <utility>

#include "features/capture/translate_common.h"
#include "platform/windows/capture/recognize_text.h"
#include "platform/windows/capture/translate_text.h"

namespace crossdesk {
namespace capture {

namespace {

// One text field, or two with the translation in the second.
class TextWindow : public PanelWindow {
 public:
  bool Start(Picture picture, bool translate) {
    translate_ = translate;
    language_ = TranslateLanguageIndex(CaptureSettings::Get().Text("translate_language", kAutoLanguage));
    const HMONITOR monitor = MonitorAtPointer();
    const RECT area = MonitorArea(monitor, true);
    const double scale = ScaleOf(monitor);
    const int w = static_cast<int>((translate ? 720.0 : 540.0) * scale);
    const int h = static_cast<int>((translate ? 560.0 : 430.0) * scale);
    const int x = (area.left + area.right - w) / 2;
    const int y = (area.top + area.bottom - h) / 2;
    if (!Open("YunDesk · " + (translate ? Tr("截图直接翻译") : Tr("截图文字提取 (OCR)")), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
              WS_EX_TOPMOST, {x, y, x + w, y + h})) {
      return false;
    }
    original_ = MakeField();
    if (translate_) result_ = MakeField();
    ApplyFont();
    status_ = Tr("正在识别文字…");
    Layout();
    ShowWindow(hwnd(), SW_SHOW);
    SetForegroundWindow(hwnd());
    SetFocus(original_);

    if (translate_) PrepareTranslation();
    const std::weak_ptr<TextWindow> weak = Self();
    RecognizeText(std::move(picture), [weak](std::vector<OcrBlock>, const std::string& text,
                                             const std::string& error) {
      const auto window = weak.lock();
      if (!window || !window->hwnd()) return;
      SetText(window->original_, text);
      if (!error.empty() || text.empty()) {
        window->status_ = error.empty() ? Tr("没有识别到文字") : error;
      } else if (window->translate_) {
        window->Translate();
      } else {
        window->status_ = Tr("识别完成，可以直接修改");
      }
      window->Invalidate();
    });
    return true;
  }

 protected:
  void Layout() override {
    const Rect client = Client();
    const double pad = U(16.0);
    const double bottom = client.h - U(50.0);
    const double top = U(38.0);
    if (original_) {
      const double height = translate_ ? (bottom - top - U(8.0)) / 2.0 : bottom - top;
      MoveField(original_, {pad, top, client.w - 2.0 * pad, height});
      if (result_) MoveField(result_, {pad, top + height + U(8.0), client.w - 2.0 * pad, height});
    }
    buttons_.clear();
    double right = client.w - pad;
    const auto add = [&](const std::string& label, double units, bool primary, std::function<void()> click) {
      PanelButton b;
      b.label = label;
      b.look = primary ? PanelButton::Look::Primary : PanelButton::Look::Secondary;
      const double width = Fit(label, units);
      right -= width;
      b.rect = {right, client.h - U(40.0), width, U(28.0)};
      right -= U(8.0);
      b.click = std::move(click);
      buttons_.push_back(std::move(b));
    };
    if (translate_) {
      add(Tr("复制译文"), 90.0, true, [this] { Copy(result_, Tr("已复制译文")); });
      add(Tr("复制原文"), 90.0, false, [this] { Copy(original_, Tr("已复制原文")); });
      add(Tr("重新翻译"), 90.0, false, [this] { Translate(); });
      PanelButton language;
      language.label = Tr(TranslateLanguages()[static_cast<size_t>(language_)].name) + "  ▾";
      language.rect = {pad, client.h - U(40.0), Fit(language.label, 190.0), U(28.0)};
      buttons_w_ = client.w - right + pad + language.rect.w;
      language.click = [this] { ChooseLanguage(); };
      buttons_.push_back(language);
    } else {
      add(Tr("复制全文"), 90.0, true, [this] { Copy(original_, Tr("已复制提取的文字")); });
      add(Tr("翻译"), 70.0, false, [this] {
        const std::string text = GetText(original_);
        if (text.empty()) return;
        translate_ = true;
        SetWindowTextW(hwnd(), Wide("YunDesk · " + Tr("截图直接翻译")).c_str());
        result_ = MakeField();
        ApplyFont();
        RECT r{};
        GetWindowRect(hwnd(), &r);
        SetWindowPos(hwnd(), nullptr, 0, 0, r.right - r.left, r.bottom - r.top + static_cast<int>(U(120.0)),
                     SWP_NOMOVE | SWP_NOZORDER);
        Layout();
        Translate();
      });
    }
  }

  void PaintPanel(Canvas& canvas, gp::Graphics& g) override {
    canvas.Fill(Client(), 0xFFF7F8FA);
    PutLine(g, status_, {U(16.0), U(8.0), Client().w - U(32.0), U(24.0)}, U(13.0), look::kSecondaryText);
  }

  LRESULT OnMessage(UINT message, WPARAM wparam, LPARAM lparam) override {
    switch (message) {
      case WM_CTLCOLOREDIT:
      case WM_CTLCOLORSTATIC:
        SetTextColor(reinterpret_cast<HDC>(wparam), RGB(23, 28, 38));
        SetBkColor(reinterpret_cast<HDC>(wparam), RGB(255, 255, 255));
        return reinterpret_cast<LRESULT>(GetStockObject(WHITE_BRUSH));
      case WM_GETMINMAXINFO: {
        auto& info = *reinterpret_cast<MINMAXINFO*>(lparam);
        info.ptMinTrackSize = {static_cast<LONG>(std::max(U(520.0), buttons_w_ + U(24.0))), static_cast<LONG>(U(300.0))};
        return 0;
      }
      default: return PanelWindow::OnMessage(message, wparam, lparam);
    }
  }

  void OnScaleChanged() override {
    ApplyFont();
    Layout();
  }
  void OnClosed() override {
    if (font_) DeleteObject(std::exchange(font_, nullptr));
  }

 private:
  std::shared_ptr<TextWindow> Self() { return std::static_pointer_cast<TextWindow>(shared_from_this()); }

  HWND MakeField() {
    const HWND field = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                       WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | ES_MULTILINE |
                                           ES_AUTOVSCROLL | ES_WANTRETURN | ES_NOHIDESEL,
                                       0, 0, 10, 10, hwnd(), nullptr, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(field, EM_SETLIMITTEXT, 0, 0);
    SetWindowSubclass(field, &TextWindow::FieldProcedure, 1, 0);
    return field;
  }
  static LRESULT CALLBACK FieldProcedure(HWND field, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR,
                                         DWORD_PTR) {
    if (message == WM_KEYDOWN && wparam == VK_ESCAPE) {
      PostMessageW(GetParent(field), WM_CLOSE, 0, 0);
      return 0;
    }
    // Multiline fields do not know Ctrl+A before Windows 10 1809.
    if (message == WM_KEYDOWN && wparam == 'A' && GetKeyState(VK_CONTROL) < 0) {
      SendMessageW(field, EM_SETSEL, 0, -1);
      return 0;
    }
    if (message == WM_NCDESTROY) RemoveWindowSubclass(field, &TextWindow::FieldProcedure, 1);
    return DefSubclassProc(field, message, wparam, lparam);
  }
  static void MoveField(HWND field, const Rect& r) {
    MoveWindow(field, static_cast<int>(r.x), static_cast<int>(r.y), static_cast<int>(r.w),
               static_cast<int>(r.h), TRUE);
  }
  void ApplyFont() {
    const HFONT font = CreateFontW(-static_cast<int>(U(15.0)), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    for (const HWND field : {original_, result_}) {
      if (field) SendMessageW(field, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
    if (font_) DeleteObject(font_);
    font_ = font;
  }

  static void SetText(HWND field, const std::string& text) {
    std::wstring wide;
    for (const wchar_t c : Wide(text)) {
      if (c == L'\n') wide += L'\r';
      wide += c;
    }
    SetWindowTextW(field, wide.c_str());
  }
  static std::string GetText(HWND field) {
    std::wstring wide(static_cast<size_t>(GetWindowTextLengthW(field)) + 1, L'\0');
    wide.resize(static_cast<size_t>(GetWindowTextW(field, wide.data(), static_cast<int>(wide.size()))));
    std::string text;
    for (const char c : Narrow(wide)) {
      if (c != '\r') text += c;
    }
    return text;
  }
  void Copy(HWND field, const std::string& message) {
    const std::string text = GetText(field);
    if (text.empty()) ShowNotice(Tr("这里没有文字"));
    else ShowNotice(CopyPlainText(text) ? message : Tr("复制失败，请重试"));
  }

  // Translates what is in the first field now, corrections of the user included.
  void Translate() {
    const std::string text = GetText(original_);
    if (text.empty()) return;
    const unsigned request = ++request_;
    const std::string target =
        ResolveTargetLanguage(TranslateLanguages()[static_cast<size_t>(language_)].code, text);
    status_ = Tr("正在翻译…");
    Invalidate();
    const std::weak_ptr<TextWindow> weak = Self();
    TranslateTextAsync(text, target, [weak, request, target](const std::string& translated,
                                                             const std::string& error) {
      const auto window = weak.lock();
      if (!window || !window->hwnd() || window->request_ != request) return;
      if (error.empty()) SetText(window->result_, translated);
      window->status_ =
          error.empty() ? TranslatedLabel(target) : error;
      window->Invalidate();
    });
  }

  void ChooseLanguage() {
    const HMENU menu = CreatePopupMenu();
    const auto& languages = TranslateLanguages();
    for (size_t i = 0; i < languages.size(); ++i) {
      AppendMenuW(menu, MF_STRING | (static_cast<int>(i) == language_ ? MF_CHECKED : 0), i + 1,
                  Wide(Tr(languages[i].name)).c_str());
    }
    POINT p{};
    GetCursorPos(&p);
    const int chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_BOTTOMALIGN, p.x, p.y, 0,
                                      hwnd(), nullptr);
    DestroyMenu(menu);
    if (chosen <= 0) return;
    language_ = chosen - 1;
    CaptureSettings::Get().Set("translate_language", languages[static_cast<size_t>(language_)].code);
    Layout();
    Translate();
  }

  bool translate_ = false;
  int language_ = 0;
  unsigned request_ = 0;
  HWND original_ = nullptr;
  HWND result_ = nullptr;
  HFONT font_ = nullptr;
  std::string status_;
  double buttons_w_ = 0.0;  // that all buttons need side by side
};

}  // namespace

void ShowTextWindow(Picture picture) {
  std::make_shared<TextWindow>()->Start(std::move(picture), false);
}

void ShowTranslationWindow(Picture picture) {
  std::make_shared<TextWindow>()->Start(std::move(picture), true);
}

}  // namespace capture
}  // namespace crossdesk

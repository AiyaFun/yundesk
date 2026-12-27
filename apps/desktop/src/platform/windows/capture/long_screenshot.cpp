#include "platform/windows/capture/long_screenshot.h"

#include <cmath>
#include <utility>

#include "features/capture/capture_paths.h"
#include "features/capture/image_text.h"
#include "features/capture/scroll_stitcher.h"
#include "features/capture/trim_range.h"
#include "platform/windows/capture/recognize_text.h"
#include "platform/windows/capture/selection_translate.h"
#include "platform/windows/capture/text_windows.h"

namespace crossdesk {
namespace capture {

namespace {

bool Overlap(const RECT& a, const RECT& b) {
  RECT both{};
  return IntersectRect(&both, &a, &b);
}

// The picture so far. Always shows the end, where new content arrives.
class PreviewPanel : public Window {
 public:
  bool Show(const RECT& area, double scale) {
    const RECT screen = MonitorArea(MonitorFromRect(&area, MONITOR_DEFAULTTONEAREST), true);
    const int margin = static_cast<int>(12.0 * scale);
    const int gap = static_cast<int>(18.0 * scale);
    const int w = static_cast<int>(172.0 * scale);
    const int h = std::clamp<int>(area.bottom - area.top, static_cast<int>(240.0 * scale),
                                  std::max<int>(static_cast<int>(240.0 * scale),
                                                screen.bottom - screen.top - 2 * margin));
    int x = area.right + gap;
    if (x + w > screen.right - margin) x = area.left - w - gap;
    if (x < screen.left + margin) x = screen.right - margin - w;  // no room beside it
    const int y = std::clamp<int>(area.top, screen.top + margin,
                                  std::max<int>(screen.top + margin, screen.bottom - margin - h));
    const RECT frame{x, y, x + w, y + h};
    if (!Open("", kFloatingStyle, kFloatingExStyle | WS_EX_LAYERED | WS_EX_TRANSPARENT, frame)) return false;
    SetLayeredWindowAttributes(hwnd(), 0, 255, LWA_ALPHA);
    RoundCorners(hwnd(), U(10.0));
    if (Overlap(frame, area)) HideFromCapture();
    ShowWindow(hwnd(), SW_SHOWNOACTIVATE);
    return true;
  }
  void Update(const ScrollPreview& preview) {
    picture_.width = preview.Width();
    picture_.height = preview.Height();
    picture_.pixels = preview.RgbaPixels();
    Invalidate();
  }

 protected:
  void Paint(Canvas& canvas, gp::Graphics& g) override {
    canvas.Fill(Client(), look::kWhite);
    const Rect body{U(10.0), U(10.0), Client().w - U(20.0), Client().h - U(38.0)};
    canvas.Fill(body, look::kNeutral);
    if (!picture_.Empty()) {
      Canvas source(picture_.width, picture_.height);
      if (source.Valid()) {
        source.Put(picture_, 0, 0);
        // The part that fits, taken from the end.
        const double shown = std::min<double>(picture_.height, body.h * picture_.width / body.w);
        SetStretchBltMode(canvas.Dc(), HALFTONE);
        StretchBlt(canvas.Dc(), static_cast<int>(body.x), static_cast<int>(body.y), static_cast<int>(body.w),
                   static_cast<int>(shown * body.w / picture_.width), source.Dc(), 0,
                   static_cast<int>(picture_.height - shown), picture_.width, static_cast<int>(shown), SRCCOPY);
      }
    }
    PutLine(g, Tr("长图预览"), {0.0, Client().h - U(26.0), Client().w, U(22.0)}, U(12.0), look::kSecondaryText,
            Align::Center);
    StrokeRound(g, Client().Inset(0.5), U(10.0), look::kLine, 1.0);
  }

 private:
  Picture picture_;
};

class Session : public PanelWindow {
 public:
  bool Start(const RECT& area, const std::string& save_dir) {
    area_ = area;
    save_dir_ = save_dir;
    const HMONITOR monitor = MonitorFromRect(&area, MONITOR_DEFAULTTONEAREST);
    const double scale = ScaleOf(monitor);
    const RECT screen = MonitorArea(monitor, true);
    // Wide enough for the longest text shown while scrolling.
    status_w_ = 206.0 * scale;
    for (const std::string& text : {Tr("请缓慢向下滚动页面"), Tr("已到最大长度，请点“完成”"),
                                    Tr("没接上，请回滚一点再慢慢向下"), Progress(8888, 88888, 888)}) {
      status_w_ = std::max(status_w_, std::ceil(MeasureString(text, 12.5 * scale, 0.0).w));
    }
    double needed = status_w_ + (14.0 + 12.0 + 32.0 + 3.0 * 6.0 + 10.0) * scale;
    needed += FitLabel(Tr("保存"), 48.0, scale) + FitLabel(Tr("复制"), 48.0, scale) +
              FitLabel(Tr("完成"), 64.0, scale);
    const int w = static_cast<int>(std::ceil(needed));
    const int h = static_cast<int>(44.0 * scale);
    const int gap = static_cast<int>(14.0 * scale);
    const int x = std::clamp<int>((area.left + area.right - w) / 2, screen.left + gap,
                                  std::max<int>(screen.left + gap, screen.right - w - gap));
    int y = area.bottom + gap;
    if (y + h > screen.bottom - gap) y = area.top - h - gap;
    if (y < screen.top + gap) y = screen.bottom - h - gap;
    const RECT frame{x, y, x + w, y + h};
    if (!Open("", kFloatingStyle, kFloatingExStyle, frame)) return false;
    status_ = Tr("请缓慢向下滚动页面");
    Layout();
    RoundCorners(hwnd(), U(10.0));
    if (Overlap(frame, area)) HideFromCapture();
    ShowWindow(hwnd(), SW_SHOWNOACTIVATE);
    border_ = ShowAreaFrame(area, look::kGreen, scale);
    preview_window_ = std::make_shared<PreviewPanel>();
    preview_window_->Show(area, scale);
    Sample();
    SetTimer(hwnd(), 1, 120, nullptr);
    return true;
  }

 protected:
  void Layout() override {
    buttons_.clear();
    double x = Client().w - U(10.0);
    const auto add = [&](const std::string& label, double width, const std::string& tip, bool primary,
                         std::function<void()> click) {
      PanelButton b;
      b.label = label;
      b.tip = tip;
      b.look = primary ? PanelButton::Look::Primary : PanelButton::Look::Secondary;
      x -= width;
      b.rect = {x, U(9.0), width, U(26.0)};
      x -= U(6.0);
      b.click = std::move(click);
      buttons_.push_back(std::move(b));
    };
    add("✕", U(32.0), Tr("取消"), false, [this] { Close(); });
    add(Tr("保存"), Fit(Tr("保存"), 48.0), Tr("直接保存长图"), false, [this] { SaveIt(); });
    add(Tr("复制"), Fit(Tr("复制"), 48.0), Tr("直接复制长图"), false, [this] { CopyIt(); });
    add(Tr("完成"), Fit(Tr("完成"), 64.0), Tr("打开长图：查看、裁剪、选文字"), true, [this] { OpenIt(); });
  }
  void PaintPanel(Canvas& canvas, gp::Graphics& g) override {
    canvas.Fill(Client(), look::kWhite);
    StrokeRound(g, Client().Inset(0.5), U(10.0), look::kLine, 1.0);
    PutLine(g, status_, {U(14.0), 0.0, status_w_ + U(8.0), Client().h}, U(12.5), look::kText);
  }
  LRESULT OnMessage(UINT message, WPARAM wparam, LPARAM lparam) override {
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (message == WM_TIMER && wparam == 1) {
      Sample();
      return 0;
    }
    return PanelWindow::OnMessage(message, wparam, lparam);
  }
  void OnClosed() override {
    if (border_) border_->Close();
    if (preview_window_) preview_window_->Close();
  }

 private:
  static std::string Progress(int width, int height, int frames) {
    return Tr("向下滚动中 · {0}×{1} px ({2}帧)",
              {std::to_string(width), std::to_string(height), std::to_string(frames)});
  }
  void Sample() {
    const Picture picture = CaptureScreenArea(area_, Capturing::Repeatedly);
    if (picture.Empty()) return;
    // The stitcher compares brightness and does not care which color comes first.
    if (stitcher_.AppendFrame(picture.pixels.data(), picture.width, picture.height, picture.width * 4)) {
      status_ = stitcher_.Full() ? Tr("已到最大长度，请点“完成”")
                                 : Progress(stitcher_.Width(), stitcher_.Height(), stitcher_.FrameCount());
      if (preview_.Update(stitcher_.RgbaPixels(), stitcher_.Width(), stitcher_.Height(),
                          stitcher_.ChangedFrom()) &&
          preview_window_) {
        preview_window_->Update(preview_);
      }
      Invalidate();
    } else if (stitcher_.Unmatched()) {
      status_ = Tr("没接上，请回滚一点再慢慢向下");
      Invalidate();
    }
  }
  // Ends the session.
  Picture Take() {
    Picture picture;
    if (!stitcher_.Empty()) {
      picture.width = stitcher_.Width();
      picture.height = stitcher_.Height();
      picture.pixels = stitcher_.RgbaPixels();
    } else {
      ShowNotice(Tr("还没有截到画面"));
    }
    Close();
    return picture;
  }
  void OpenIt() {
    const std::string dir = save_dir_;
    Picture picture = Take();
    if (!picture.Empty()) OpenLongPicture(std::move(picture), dir);
  }
  void CopyIt() {
    const Picture picture = Take();
    if (!picture.Empty()) ShowNotice(CopyPicture(picture) ? Tr("长图已复制到剪贴板") : Tr("长图复制失败"));
  }
  void SaveIt() {
    const std::string dir = save_dir_;
    const Picture picture = Take();
    if (picture.Empty()) return;
    const std::string path = MakeCapturePath(dir, "longshot", "png");
    if (SavePicture(picture, path)) ShowNotice(Tr("长图已保存"), path, path);
    else ShowNotice(Tr("保存失败"), Tr("请检查保存目录的权限：{0}", {dir}));
  }

  RECT area_{};
  std::string save_dir_;
  std::string status_;
  double status_w_ = 0.0;
  ScrollStitcher stitcher_;
  ScrollPreview preview_{304};
  std::shared_ptr<Window> border_;
  std::shared_ptr<PreviewPanel> preview_window_;
};

std::weak_ptr<Session> g_session;

// ------------------------------------------------------------------ the viewer

class LongPicture : public PanelWindow {
 public:
  bool Start(Picture picture, const std::string& save_dir) {
    save_dir_ = save_dir;
    rows_ = TrimRange(picture.height, 64.0);
    source_ = std::make_unique<Canvas>(picture.width, picture.height);
    if (!source_->Valid()) return false;
    source_->Put(picture, 0, 0);
    picture_ = std::move(picture);

    const HMONITOR monitor = MonitorAtPointer();
    const RECT area = MonitorArea(monitor, true);
    const double scale = ScaleOf(monitor);
    const int w = std::clamp<int>(picture_.width + static_cast<int>(18.0 * scale),
                                  static_cast<int>(680.0 * scale),
                                  std::max<int>(static_cast<int>(680.0 * scale), area.right - area.left - 120));
    const int h = static_cast<int>((area.bottom - area.top) * 0.86);
    const int x = (area.left + area.right - w) / 2;
    const int y = (area.top + area.bottom - h) / 2;
    if (!Open("YunDesk · " + Tr("长图"), WS_OVERLAPPEDWINDOW | WS_VSCROLL, WS_EX_TOPMOST, {x, y, x + w, y + h})) {
      return false;
    }
    text_state_ = Tr("正在识别文字…");
    Layout();
    ShowWindow(hwnd(), SW_SHOW);
    SetForegroundWindow(hwnd());
    const std::weak_ptr<LongPicture> weak = std::static_pointer_cast<LongPicture>(shared_from_this());
    RecognizeText(picture_, [weak](std::vector<OcrBlock> lines, const std::string&, const std::string& error) {
      const auto window = weak.lock();
      if (!window || !window->hwnd()) return;
      window->text_ = ImageText(std::move(lines));
      window->text_state_ = !error.empty() ? Tr("文字识别失败")
                            : window->text_.Empty() ? Tr("没有识别到文字") : Tr("文字可以直接选中");
      window->Layout();
      window->Invalidate();
    });
    return true;
  }

 protected:
  double BarHeight() const { return U(54.0); }
  Rect View() const { return {0.0, 0.0, Client().w, std::max(1.0, Client().h - BarHeight())}; }
  double Zoom() const { return View().w / picture_.width; }  // window pixels per picture pixel
  double TotalHeight() const { return picture_.height * Zoom(); }

  void Layout() override {
    if (picture_.Empty()) return;
    const double top = scroll_;
    scroll_ = std::clamp(top, 0.0, std::max(0.0, TotalHeight() - View().h));
    SCROLLINFO info{};
    info.cbSize = sizeof(info);
    // Always there: appearing and disappearing it would change the width, and with
    // it whether it is needed.
    info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS | SIF_DISABLENOSCROLL;
    info.nMax = static_cast<int>(TotalHeight());
    info.nPage = static_cast<UINT>(View().h);
    info.nPos = static_cast<int>(scroll_);
    SetScrollInfo(hwnd(), SB_VERT, &info, TRUE);

    buttons_.clear();
    grip_w_ = std::max(U(96.0), MeasureString(GripLabel(), U(11.5), 0.0, true).w + U(20.0));
    double x = Client().w - U(16.0);
    const size_t count = text_.CharacterCount(selection_);
    const auto add = [&](const std::string& label, double width, const std::string& tip, bool primary, bool enabled,
                         std::function<void()> click) {
      PanelButton b;
      b.label = label;
      b.tip = tip;
      b.look = primary ? PanelButton::Look::Primary : PanelButton::Look::Secondary;
      b.enabled = enabled;
      x -= width;
      b.rect = {x, Client().h - U(41.0), width, U(28.0)};
      x -= U(8.0);
      b.click = std::move(click);
      buttons_.push_back(std::move(b));
    };
    add(Tr("复制图片"), Fit(Tr("复制图片"), 90.0), Tr("回车键"), true, true, [this] { CopyIt(); });
    add(Tr("保存"), Fit(Tr("保存"), 64.0), "Ctrl+S", false, true, [this] { SaveIt(); });
    add(Tr("翻译"), Fit(Tr("翻译"), 64.0), Tr("翻译选中的文字，或整张图"), false, true, [this] { TranslateIt(); });
    // Sized for both labels, so nothing moves while text is selected.
    const std::string copy = count > 0 ? Tr("复制 {0} 个字", {std::to_string(count)}) : Tr("复制全部文字");
    add(copy, std::max(Fit(copy, 116.0), Fit(Tr("复制全部文字"), 116.0)), "Ctrl+C",
        false, !text_.Empty(), [this] { CopyText(); });
  }

  void PaintPanel(Canvas& canvas, gp::Graphics& g) override {
    canvas.Fill(Client(), look::kWhite);
    const Rect view = View();
    const double zoom = Zoom();
    // Only the visible part is taken from the picture, which may be very tall.
    const double first = scroll_ / zoom;
    const double rows = std::min(view.h / zoom, picture_.height - first);
    SetStretchBltMode(canvas.Dc(), HALFTONE);
    SetBrushOrgEx(canvas.Dc(), 0, 0, nullptr);
    StretchBlt(canvas.Dc(), 0, 0, static_cast<int>(view.w), static_cast<int>(std::lround(rows * zoom)),
               source_->Dc(), 0, static_cast<int>(first), picture_.width, static_cast<int>(std::lround(rows)),
               SRCCOPY);
    const gp::GraphicsState state = g.Save();
    g.SetClip(ToGdi(view));
    const auto fill = [&](const TextRect& t, double grow, double alpha) {
      const Rect r{t.x * view.w, t.y * TotalHeight() - scroll_, t.w * view.w, t.h * TotalHeight()};
      if (r.Bottom() > 0.0 && r.y < view.h) FillRound(g, r.Inset(-grow), U(3.0), look::kAccent, alpha);
    };
    for (const OcrBlock& line : text_.Lines()) fill({line.x, line.y, line.w, line.h}, 2.0, 0.10);
    for (const TextRect& t : text_.Rects(selection_)) fill(t, 1.0, 0.36);

    // What is cut off, and the two edges to drag.
    const double top = rows_.Start() * zoom - scroll_;
    const double bottom = rows_.End() * zoom - scroll_;
    g.Flush(gp::FlushIntentionSync);
    if (top > 0.0) canvas.Fill({0.0, 0.0, view.w, std::min(top, view.h)}, 0xFF000000, 0.55);
    if (bottom < view.h) canvas.Fill({0.0, std::max(0.0, bottom), view.w, view.h - std::max(0.0, bottom)}, 0xFF000000, 0.55);
    for (const bool at_top : {true, false}) {
      const double y = at_top ? top : bottom - U(3.0);
      canvas.Fill({0.0, y, view.w, U(3.0)}, look::kAccent);
      const Rect grip = Grip(at_top);
      FillRound(g, grip, U(6.0), look::kAccent);
      PutLine(g, GripLabel(), grip, U(11.5), look::kWhite, Align::Center, true);
    }
    g.Restore(state);

    canvas.Fill({0.0, view.h, view.w, BarHeight()}, look::kWhite);
    const std::string status =
        warned_ ? Tr("还没有复制或保存，再关一次就丢弃")
                : std::to_string(picture_.width) + " × " + std::to_string(std::lround(rows_.Kept())) + " · " +
                      (hint_.empty() ? text_state_ : hint_);
    const double end = buttons_.empty() ? view.w : buttons_.back().rect.x;
    PutLine(g, status, {U(16.0), view.h, end - U(24.0), BarHeight()}, U(12.5),
            warned_ ? look::kRed : look::kSecondaryText);
  }

  static std::string GripLabel() { return "↕ " + Tr("拖动裁剪"); }
  Rect Grip(bool at_top) const {
    const double y = (at_top ? rows_.Start() : rows_.End()) * Zoom() - scroll_;
    return {(View().w - grip_w_) / 2.0, at_top ? y : y - U(20.0), grip_w_, U(20.0)};
  }
  // The edges can be taken anywhere along their line.
  int EdgeAt(Point p) const {
    if (p.y >= View().h) return 0;
    for (const bool at_top : {true, false}) {
      const Rect grip = Grip(at_top);
      const double y = at_top ? grip.y : grip.Bottom();
      if (grip.Contains(p) || std::abs(p.y - y) <= U(5.0)) return at_top ? 1 : 2;
    }
    return 0;
  }
  Point OnPicture(Point p) const { return {p.x / View().w, (p.y + scroll_) / std::max(1.0, TotalHeight())}; }

  void OnMouseDown(Point p, int clicks) override {
    if (p.y >= View().h) return;
    drag_ = EdgeAt(p);
    if (drag_ != 0 || text_.Empty()) return;
    const Point t = OnPicture(p);
    const TextPoint place = text_.Nearest(t.x, t.y);
    if (clicks >= 3 && text_.Hits(t.x, t.y)) {
      selection_ = {{place.line, 0}, {place.line, text_.Lines()[place.line].characters.size()}};
    } else if (clicks == 2 && text_.Hits(t.x, t.y)) {
      selection_ = text_.WordAt(t.x, t.y);
    } else {
      if (GetKeyState(VK_SHIFT) < 0 && text_.CharacterCount(selection_) > 0 && !selection_.all) {
        selection_.focus = place;
      } else {
        selection_ = {place, place};
      }
      drag_ = 3;
    }
    Layout();
  }
  void OnMouseMove(Point p, bool pressed) override {
    if (!pressed || drag_ == 0) return;
    // Beyond the edge of the view the picture moves along.
    if (p.y < 0.0) ScrollTo(scroll_ + p.y);
    if (p.y > View().h) ScrollTo(scroll_ + p.y - View().h);
    if (drag_ == 3) {
      const Point t = OnPicture(p);
      selection_.focus = text_.Nearest(t.x, t.y);
    } else {
      const double row = std::round((p.y + scroll_) / Zoom());
      if (drag_ == 1) rows_.MoveStart(row);
      else rows_.MoveEnd(row);
      kept_ = warned_ = false;
    }
    Layout();
    Invalidate();
  }
  void OnMouseUp(Point) override { drag_ = 0; }
  void OnWheel(Point, double notches) override { ScrollTo(scroll_ - notches * U(120.0)); }
  HCURSOR CursorAt(Point p) override {
    if (EdgeAt(p) != 0) return LoadCursorW(nullptr, MAKEINTRESOURCEW(32645));  // IDC_SIZENS
    const Point t = OnPicture(p);
    return p.y < View().h && text_.Hits(t.x, t.y) ? LoadCursorW(nullptr, MAKEINTRESOURCEW(32513)) : nullptr;
  }
  void OnKey(WPARAM key, bool control, bool) override {
    if (key == VK_ESCAPE) PostMessageW(hwnd(), WM_CLOSE, 0, 0);
    else if (key == VK_RETURN) CopyIt();
    else if (control && key == 'S') SaveIt();
    else if (control && key == 'C') {
      // Whatever is selected; without a selection that is the picture.
      if (text_.CharacterCount(selection_) > 0) CopyText();
      else CopyIt();
    } else if (control && key == 'A' && !text_.Empty()) {
      selection_ = {{}, {}, true};
      Layout();
      Invalidate();
    } else if (key == VK_NEXT || key == VK_SPACE) ScrollTo(scroll_ + View().h * 0.9);
    else if (key == VK_PRIOR) ScrollTo(scroll_ - View().h * 0.9);
    else if (key == VK_DOWN) ScrollTo(scroll_ + U(60.0));
    else if (key == VK_UP) ScrollTo(scroll_ - U(60.0));
    else if (key == VK_HOME) ScrollTo(0.0);
    else if (key == VK_END) ScrollTo(TotalHeight());
  }

  LRESULT OnMessage(UINT message, WPARAM wparam, LPARAM lparam) override {
    switch (message) {
      case WM_VSCROLL: {
        SCROLLINFO info{};
        info.cbSize = sizeof(info);
        info.fMask = SIF_TRACKPOS;
        GetScrollInfo(hwnd(), SB_VERT, &info);
        switch (LOWORD(wparam)) {
          case SB_LINEUP: ScrollTo(scroll_ - U(60.0)); break;
          case SB_LINEDOWN: ScrollTo(scroll_ + U(60.0)); break;
          case SB_PAGEUP: ScrollTo(scroll_ - View().h * 0.9); break;
          case SB_PAGEDOWN: ScrollTo(scroll_ + View().h * 0.9); break;
          case SB_THUMBTRACK:
          case SB_THUMBPOSITION: ScrollTo(info.nTrackPos); break;
          default: break;
        }
        return 0;
      }
      case WM_CLOSE:
        // Scrolling through everything again is a lot of work, so the first attempt
        // to close an unsaved picture only warns.
        if (!kept_ && !warned_) {
          warned_ = true;
          Invalidate();
          return 0;
        }
        break;
      case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(lparam)->ptMinTrackSize = {static_cast<LONG>(U(640.0)),
                                                                 static_cast<LONG>(U(320.0))};
        return 0;
      default: break;
    }
    return PanelWindow::OnMessage(message, wparam, lparam);
  }

 private:
  void ScrollTo(double position) {
    scroll_ = position;
    Layout();
    Invalidate();
  }
  Picture Finished() const {
    if (!rows_.Changed()) return picture_;
    return CropPicture(picture_, 0, static_cast<int>(rows_.Start()), picture_.width,
                       static_cast<int>(rows_.Kept()));
  }
  void CopyIt() {
    const bool copied = CopyPicture(Finished());
    kept_ = kept_ || copied;
    ShowNotice(copied ? Tr("长图已复制到剪贴板") : Tr("长图复制失败"));
  }
  void SaveIt() {
    const std::string path = MakeCapturePath(save_dir_, "longshot", "png");
    if (SavePicture(Finished(), path)) {
      kept_ = true;
      ShowNotice(Tr("长图已保存"), path, path);
    } else {
      ShowNotice(Tr("保存失败"), Tr("请检查保存目录的权限：{0}", {save_dir_}));
    }
  }
  // The selection, or everything that is not cut off.
  void CopyText() {
    std::string text = text_.Text(selection_);
    if (text.empty()) {
      std::vector<OcrBlock> kept;
      for (const OcrBlock& line : text_.Lines()) {
        const double row = (line.y + line.h / 2.0) * picture_.height;
        if (row >= rows_.Start() && row < rows_.End()) kept.push_back(line);
      }
      text = ImageText(std::move(kept)).Text({{}, {}, true});
    }
    ShowNotice(text.empty() ? Tr("这里没有文字") : CopyPlainText(text) ? Tr("文字已复制") : Tr("复制失败，请重试"));
  }
  void TranslateIt() {
    const std::string text = text_.Text(selection_);
    if (text.empty()) {
      ShowTranslationWindow(Finished());
      return;
    }
    POINT p{};
    GetCursorPos(&p);
    ShowTranslationBubble(text, p, false);
  }

  Picture picture_;
  std::unique_ptr<Canvas> source_;
  std::string save_dir_;
  TrimRange rows_;
  ImageText text_;
  TextSelection selection_;
  std::string text_state_;
  double scroll_ = 0.0;
  double grip_w_ = 0.0;
  int drag_ = 0;         // 1 top edge, 2 bottom edge, 3 text
  bool kept_ = false;    // copied or saved since the last change
  bool warned_ = false;  // that closing would lose the picture
};

}  // namespace

void StartLongScreenshot(const RECT& area, const std::string& save_dir) {
  CancelLongScreenshot();
  if (area.right - area.left < ScrollStitcher::kMinFrameHeight ||
      area.bottom - area.top < ScrollStitcher::kMinFrameHeight) {
    ShowNotice(Tr("选区太小，无法截长图"), Tr("请框选更大的滚动区域"));
    return;
  }
  auto session = std::make_shared<Session>();
  if (session->Start(area, save_dir)) g_session = session;
}

bool LongScreenshotIsRunning() {
  const auto session = g_session.lock();
  return session && session->hwnd();
}

void CancelLongScreenshot() {
  if (const auto session = g_session.lock()) session->Close();
}

void OpenLongPicture(Picture picture, const std::string& save_dir) {
  if (picture.Empty()) return;
  std::make_shared<LongPicture>()->Start(std::move(picture), save_dir);
}

}  // namespace capture
}  // namespace crossdesk

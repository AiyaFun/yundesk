#include "platform/windows/capture/screenshot_overlay.h"

#include <commctrl.h>
#include <windowsx.h>

#include <cmath>
#include <utility>

#include "features/capture/capture_paths.h"
#include "features/capture/translate_common.h"
#include "platform/windows/capture/recognize_text.h"
#include "platform/windows/capture/selection_translate.h"
#include "platform/windows/capture/translate_text.h"

namespace crossdesk {
namespace capture {

namespace {

gp::PointF F(Point p, Point origin = {}) {
  return {static_cast<gp::REAL>(p.x - origin.x), static_cast<gp::REAL>(p.y - origin.y)};
}

RECT ToRect(const Rect& r) {
  return {static_cast<LONG>(std::lround(r.x)), static_cast<LONG>(std::lround(r.y)),
          static_cast<LONG>(std::lround(r.Right())), static_cast<LONG>(std::lround(r.Bottom()))};
}

}  // namespace

void DrawAnnotation(Canvas& canvas, gp::Graphics& g, const Annotation& item, Point origin,
                    double scale) {
  gp::Pen pen(ToGdi(item.color), static_cast<gp::REAL>(item.width));
  pen.SetStartCap(gp::LineCapRound);
  pen.SetEndCap(gp::LineCapRound);
  pen.SetLineJoin(gp::LineJoinRound);
  const Rect box{std::min(item.start.x, item.end.x) - origin.x,
                 std::min(item.start.y, item.end.y) - origin.y,
                 std::abs(item.end.x - item.start.x), std::abs(item.end.y - item.start.y)};
  switch (item.tool) {
    case Tool::Rectangle: g.DrawRectangle(&pen, ToGdi(box)); break;
    case Tool::Ellipse: g.DrawEllipse(&pen, ToGdi(box)); break;
    case Tool::Line: g.DrawLine(&pen, F(item.start, origin), F(item.end, origin)); break;
    case Tool::Arrow: {
      const double dx = item.end.x - item.start.x;
      const double dy = item.end.y - item.start.y;
      const double length = std::hypot(dx, dy);
      const double head = std::min(std::max(16.0 * scale, item.width * 3.5), length * 0.45);
      const double angle = std::atan2(dy, dx);
      if (length < 6.0) {
        g.DrawLine(&pen, F(item.start, origin), F(item.end, origin));
        break;
      }
      // The shaft ends inside the head, or its round end would blunt the tip.
      const Point neck{item.end.x - std::cos(angle) * head * 0.6,
                       item.end.y - std::sin(angle) * head * 0.6};
      g.DrawLine(&pen, F(item.start, origin), F(neck, origin));
      const gp::PointF tip[3] = {
          F(item.end, origin),
          F({item.end.x - head * std::cos(angle - 0.48), item.end.y - head * std::sin(angle - 0.48)}, origin),
          F({item.end.x - head * std::cos(angle + 0.48), item.end.y - head * std::sin(angle + 0.48)}, origin)};
      const gp::SolidBrush brush(ToGdi(item.color));
      g.FillPolygon(&brush, tip, 3);
      break;
    }
    case Tool::Pen: {
      std::vector<gp::PointF> points;
      points.reserve(item.points.size());
      for (const Point& p : item.points) points.push_back(F(p, origin));
      if (points.size() > 1) g.DrawLines(&pen, points.data(), static_cast<INT>(points.size()));
      break;
    }
    case Tool::Text:
      PutParagraph(g, item.text, {item.start.x - origin.x, item.start.y - origin.y - 11.0 * scale, 1e5, 1e5},
                   18.0 * scale, item.color, true);
      break;
    case Tool::Mosaic: {
      const double block = MosaicBlock(item.mosaic_side, scale);
      g.Flush(gp::FlushIntentionSync);
      for (const auto& [cell, color] : item.cells) {
        canvas.Fill({cell.first * block - origin.x, cell.second * block - origin.y, block, block}, color);
      }
      break;
    }
    case Tool::None: break;
  }
}

namespace {

class Overlay : public Window {
 public:
  bool Show(HMONITOR monitor, CaptureMode mode, std::function<void(OverlayResult)> finish) {
    const RECT area = MonitorArea(monitor, false);
    screen_ = CaptureScreenArea(area, Capturing::Once);
    if (screen_.Empty()) return false;
    origin_ = {area.left, area.top};
    finish_ = std::move(finish);

    CaptureSettings& settings = CaptureSettings::Get();
    OverlayModel::Config config;
    config.width = screen_.width;
    config.height = screen_.height;
    config.scale = ScaleOf(monitor);
    config.mode = mode;
    config.mosaic_side = settings.Number("mosaic_side", 48.0);
    config.line_width = settings.Number("line_width", 3.5);
    config.language = TranslateLanguageIndex(settings.Text("translate_language", kAutoLanguage));
    for (const TranslateLanguage& language : TranslateLanguages()) {
      config.languages.push_back(Tr(language.short_name));
      config.language_tips.push_back(Tr(language.name));
    }
    config.measure = [scale = config.scale](const std::string& text, double units, bool bold) {
      return MeasureString(text, units * scale, 0.0, bold).w / scale;
    };
    config.sample = [this](const Rect& r) { return AverageColor(screen_, r); };
    model_ = std::make_unique<OverlayModel>(std::move(config));

    // Prepared once; painting them again for every mouse move would be slow.
    bright_ = std::make_unique<Canvas>(screen_.width, screen_.height);
    dim_ = std::make_unique<Canvas>(screen_.width, screen_.height);
    if (!bright_->Valid() || !dim_->Valid()) return false;
    bright_->Put(screen_, 0, 0);
    dim_->Put(screen_, 0, 0);
    dim_->Fill({0, 0, 1e6, 1e6}, 0xFF000000, 0.26);

    previous_ = GetForegroundWindow();
    if (!Open("YunDesk", WS_POPUP, WS_EX_TOPMOST | WS_EX_TOOLWINDOW, area)) return false;
    ShowWindow(hwnd(), SW_SHOW);
    SetForegroundWindow(hwnd());
    SetFocus(hwnd());
    return true;
  }

 protected:
  void Paint(Canvas& canvas, gp::Graphics& g) override;
  LRESULT OnMessage(UINT message, WPARAM wparam, LPARAM lparam) override;
  void OnClosed() override {
    CloseInput(false);
    // Back to the program the user was in. Windows would pick one of ours.
    if (previous_ && IsWindow(previous_)) SetForegroundWindow(previous_);
  }

 private:
  void Apply(const OverlayModel::Effects& effects);
  void Finish(Effect effect);
  Picture Render(bool translated, const std::vector<Annotation>& items);
  void Recognize(bool translate);
  void Translate();
  void OpenInput();
  void CloseInput(bool keep);
  static LRESULT CALLBACK InputProcedure(HWND edit, UINT message, WPARAM wparam, LPARAM lparam,
                                         UINT_PTR id, DWORD_PTR data);

  void PaintSelection(gp::Graphics& g);
  void PaintText(gp::Graphics& g);
  void PaintBars(gp::Graphics& g);
  void PaintIcon(gp::Graphics& g, const BarItem& item, const Rect& r, Color color);
  void PaintMagnifier(Canvas& canvas, gp::Graphics& g);
  void PaintTip(gp::Graphics& g);

  Picture screen_;
  POINT origin_{};
  HWND previous_ = nullptr;  // was in front before
  std::unique_ptr<OverlayModel> model_;
  std::unique_ptr<Canvas> bright_;
  std::unique_ptr<Canvas> dim_;
  std::unique_ptr<Canvas> translated_;
  std::vector<OcrBlock> paragraphs_;
  std::string recognized_;
  std::function<void(OverlayResult)> finish_;
  HWND input_ = nullptr;
  HFONT input_font_ = nullptr;
  int clicks_ = 0;
  DWORD last_click_ = 0;
  POINT last_point_{};
  unsigned wheel_turn_ = 0;
};

std::weak_ptr<Overlay>& CurrentOverlay() {
  static std::weak_ptr<Overlay> overlay;
  return overlay;
}

// -------------------------------------------------------------------- painting

void Overlay::Paint(Canvas& canvas, gp::Graphics& g) {
  const HDC dc = canvas.Dc();
  BitBlt(dc, 0, 0, canvas.Width(), canvas.Height(), dim_->Dc(), 0, 0, SRCCOPY);
  if (model_->HasSelection() && model_->Selection().w >= 1.0 && model_->Selection().h >= 1.0) {
    const RECT r = ToRect(model_->Selection());
    if (model_->ShowsTranslation() && translated_) {
      BitBlt(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, translated_->Dc(), 0, 0, SRCCOPY);
    } else {
      BitBlt(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, bright_->Dc(), r.left, r.top, SRCCOPY);
    }
    // A layer of its own keeps the drawings, the mosaics too, inside the selection.
    if (!model_->Annotations().empty() || model_->Draft()) {
      Canvas layer(r.right - r.left, r.bottom - r.top);
      if (layer.Valid()) {
        BitBlt(layer.Dc(), 0, 0, layer.Width(), layer.Height(), dc, r.left, r.top, SRCCOPY);
        {
          gp::Graphics on_layer(layer.Dc());
          Prepare(on_layer);
          const Point origin{static_cast<double>(r.left), static_cast<double>(r.top)};
          for (const Annotation& item : model_->Annotations()) {
            DrawAnnotation(layer, on_layer, item, origin, model_->Scale());
          }
          if (model_->Draft()) DrawAnnotation(layer, on_layer, *model_->Draft(), origin, model_->Scale());
          on_layer.Flush(gp::FlushIntentionSync);
        }
        BitBlt(dc, r.left, r.top, layer.Width(), layer.Height(), layer.Dc(), 0, 0, SRCCOPY);
      }
    }
    PaintText(g);
    PaintSelection(g);
  }
  if (model_->ShowsMagnifier()) PaintMagnifier(canvas, g);
  PaintBars(g);
  PaintTip(g);
}

void Overlay::PaintSelection(gp::Graphics& g) {
  const Rect& r = model_->Selection();
  const double s = model_->Scale();
  StrokeRound(g, r.Inset(-1.5 * s), 0.0, look::kWhite, 3.0 * s, 0.9);
  StrokeRound(g, r.Inset(-1.0 * s), 0.0, look::kAccent, 2.0 * s);
  const auto handle = [&](double x, double y, double w, double h) {
    const Rect box{x - w * s / 2.0, y - h * s / 2.0, w * s, h * s};
    const double radius = std::min(box.w, box.h) / 2.0;
    FillRound(g, box, radius, look::kAccent);
    FillRound(g, box.Inset(2.0 * s), radius - 2.0 * s, look::kWhite);
  };
  const Point c = r.Center();
  if (r.w >= 64.0 * s) {
    handle(c.x, r.y, 26, 9);
    handle(c.x, r.Bottom(), 26, 9);
  }
  if (r.h >= 64.0 * s) {
    handle(r.x, c.y, 9, 26);
    handle(r.Right(), c.y, 9, 26);
  }
  handle(r.x, r.y, 12, 12);
  handle(r.Right(), r.y, 12, 12);
  handle(r.x, r.Bottom(), 12, 12);
  handle(r.Right(), r.Bottom(), 12, 12);

  if (model_->ShowsSizeSample() || model_->ShowsBrush()) {
    const Point at = model_->ShowsBrush() ? model_->Cursor() : c;
    if (model_->ActiveTool() == Tool::Mosaic) {
      const double side = model_->MosaicSide() * s;
      const Rect brush{at.x - side / 2.0, at.y - side / 2.0, side, side};
      StrokeRound(g, brush, 3.0 * s, look::kWhite, 3.0 * s, 0.9);
      StrokeRound(g, brush, 3.0 * s, look::kAccent, 1.5 * s);
    } else {
      const double w = model_->LineWidth() * s;
      const Rect line{at.x - 40.0 * s, at.y - w / 2.0, 80.0 * s, w};
      FillRound(g, line.Inset(-1.5 * s), w / 2.0 + 1.5 * s, look::kWhite, 0.9);
      FillRound(g, line, w / 2.0, model_->ActiveColor());
    }
  }

  const std::string size = std::to_string(std::lround(r.w)) + " × " + std::to_string(std::lround(r.h));
  const double w = MeasureString(size, 12.0 * s, 0.0).w + 18.0 * s;
  Rect badge{r.x, r.y - 32.0 * s, w, 24.0 * s};
  if (badge.y < 4.0) badge.y = r.y + 8.0 * s;
  FillRound(g, badge, 5.0 * s, 0xFFFAFAFA, 0.95);
  PutLine(g, size, badge, 12.0 * s, look::kText, Align::Center);
}

void Overlay::PaintText(gp::Graphics& g) {
  if (!model_->HasText()) return;
  const Rect& r = model_->Selection();
  const double s = model_->Scale();
  const auto fill = [&](const TextRect& t, double grow, double alpha) {
    const Rect box{r.x + t.x * r.w, r.y + t.y * r.h, t.w * r.w, t.h * r.h};
    FillRound(g, box.Inset(-grow * s), 3.0 * s, look::kAccent, alpha);
  };
  // A faint tint shows what can be selected at all.
  for (const OcrBlock& line : model_->Text().Lines()) fill({line.x, line.y, line.w, line.h}, 2.0, 0.12);
  for (const TextRect& t : model_->Text().Rects(model_->SelectedText())) fill(t, 1.0, 0.36);
}

void Overlay::PaintIcon(gp::Graphics& g, const BarItem& item, const Rect& box, Color color) {
  const double s = model_->Scale();
  const Point c = box.Center();
  gp::Pen pen(ToGdi(color), static_cast<gp::REAL>(1.8 * s));
  pen.SetStartCap(gp::LineCapRound);
  pen.SetEndCap(gp::LineCapRound);
  pen.SetLineJoin(gp::LineJoinRound);
  const gp::SolidBrush brush(ToGdi(color));
  // Coordinates in a square of 16 units around the middle.
  const auto at = [&](double x, double y) { return F({c.x + (x - 8.0) * s, c.y + (y - 8.0) * s}); };
  const auto line = [&](double x0, double y0, double x1, double y1) {
    g.DrawLine(&pen, at(x0, y0), at(x1, y1));
  };
  const auto square = [&](double x, double y, double w, double h) {
    return Rect{c.x + (x - 8.0) * s, c.y + (y - 8.0) * s, w * s, h * s};
  };
  const auto glyph = [&](const char* text) { PutLine(g, text, box, 15.0 * s, color, Align::Center, true); };
  if (item.control == Control::ToolButton) {
    switch (static_cast<Tool>(item.value)) {
      case Tool::Rectangle: StrokeRound(g, square(2, 3, 12, 10), 1.0 * s, color, 1.8 * s); break;
      case Tool::Ellipse: g.DrawEllipse(&pen, ToGdi(square(2, 2, 12, 12))); break;
      case Tool::Line: line(3, 13, 13, 3); break;
      case Tool::Arrow: line(3, 13, 13, 3); line(6.5, 3, 13, 3); line(13, 3, 13, 9.5); break;
      case Tool::Pen: {
        const gp::PointF wave[] = {at(2, 11), at(5, 3), at(7, 13), at(10, 4), at(11, 12), at(14, 7)};
        g.DrawCurve(&pen, wave, 6);
        break;
      }
      case Tool::Text: glyph("T"); break;
      case Tool::Mosaic:
        for (int x = 0; x < 3; ++x) {
          for (int y = 0; y < 3; ++y) {
            if ((x + y) % 2 == 0) g.FillRectangle(&brush, ToGdi(square(2 + x * 4, 2 + y * 4, 4, 4)));
          }
        }
        StrokeRound(g, square(2, 2, 12, 12), 1.0 * s, color, 1.2 * s);
        break;
      case Tool::None: break;
    }
    return;
  }
  switch (item.control) {
    case Control::Pin: line(5, 2, 11, 2); line(6, 2, 6, 7); line(10, 2, 10, 7); line(3.5, 9, 12.5, 9);
      line(6, 7, 3.5, 9); line(10, 7, 12.5, 9); line(8, 9, 8, 14.5); break;
    case Control::Translate: glyph("译"); break;
    case Control::Extract: glyph("文"); break;
    case Control::LongScreenshot: line(8, 1.5, 8, 14.5); line(5, 4.5, 8, 1.5); line(11, 4.5, 8, 1.5);
      line(5, 11.5, 8, 14.5); line(11, 11.5, 8, 14.5); break;
    case Control::Record: StrokeRound(g, square(1, 4, 9.5, 8), 1.5 * s, color, 1.8 * s);
      line(11.5, 7, 15, 4.8); line(15, 4.8, 15, 11.2); line(15, 11.2, 11.5, 9); break;
    case Control::Undo: line(3, 6, 10, 6); line(3, 6, 6, 3); line(3, 6, 6, 9);
      g.DrawArc(&pen, ToGdi(square(6, 6, 7.5, 7)), -90, 180); break;
    case Control::Save: line(8, 2, 8, 10); line(4.5, 6.8, 8, 10); line(11.5, 6.8, 8, 10);
      line(3, 13.5, 13, 13.5); break;
    case Control::Cancel: line(3.5, 3.5, 12.5, 12.5); line(12.5, 3.5, 3.5, 12.5); break;
    case Control::Done: line(2.5, 8.5, 6.5, 12.5); line(6.5, 12.5, 13.5, 4); break;
    default: break;
  }
}

void Overlay::PaintBars(gp::Graphics& g) {
  const double s = model_->Scale();
  const BarItem* hovered = model_->Hovered();
  for (const Bar& bar : model_->Bars()) {
    FillRound(g, bar.rect.Inset(-1.0 * s), 11.0 * s, 0xFF000000, 0.16);
    FillRound(g, bar.rect, 10.0 * s, look::kWhite);
    for (const BarItem& item : bar.items) {
      const bool over = hovered && hovered->control == item.control && hovered->value == item.value;
      switch (item.control) {
        case Control::Status:
          PutLine(g, item.label, item.rect, 12.0 * s, look::kText);
          break;
        case Control::ModeTab:
          if (item.selected) FillRound(g, item.rect, 7.0 * s, look::kAccent);
          else if (over) FillRound(g, item.rect, 7.0 * s, look::kNeutral);
          PutLine(g, item.label, item.rect, 14.0 * s, item.selected ? look::kWhite : look::kText,
                  Align::Center, item.selected);
          break;
        case Control::Slider: {
          const Rect track = model_->SliderTrack(item);
          const double y = track.Center().y;
          const double x = track.x + track.w * model_->SliderPosition();
          FillRound(g, {item.rect.x + 6.0 * s, y - 2.5 * s, 5.0 * s, 5.0 * s}, 2.5 * s, look::kSecondaryText);
          FillRound(g, {track.Right() + 11.0 * s, y - 6.5 * s, 13.0 * s, 13.0 * s}, 6.5 * s, look::kSecondaryText);
          FillRound(g, track, 2.0 * s, look::kLine);
          FillRound(g, {track.x, track.y, x - track.x, track.h}, 2.0 * s, look::kAccent);
          FillRound(g, {x - 8.0 * s, y - 8.0 * s, 16.0 * s, 16.0 * s}, 8.0 * s, look::kAccent);
          FillRound(g, {x - 5.0 * s, y - 5.0 * s, 10.0 * s, 10.0 * s}, 5.0 * s, look::kWhite);
          break;
        }
        case Control::ColorDot:
          FillRound(g, item.rect, 10.0 * s, OverlayModel::kPalette[item.value]);
          StrokeRound(g, item.rect.Inset(0.5), 10.0 * s, item.selected ? look::kAccent : 0xFF9A9A9A,
                      item.selected ? 2.5 * s : 1.0);
          break;
        case Control::Language:
        case Control::TranslateWindow:
        case Control::CopyText:
        case Control::TranslateText:
        case Control::TextWindow: {
          const double alpha = item.enabled ? 1.0 : 0.45;
          FillRound(g, item.rect, 6.0 * s, item.selected ? look::kAccent : look::kNeutral, alpha);
          if (over && item.enabled) FillRound(g, item.rect, 6.0 * s, 0xFF000000, 0.06);
          PutLine(g, item.label, item.rect, 12.5 * s, item.selected ? look::kWhite : look::kText,
                  Align::Center, item.selected);
          break;
        }
        default: {
          if (item.selected) FillRound(g, item.rect, 6.0 * s, look::kAccent, 0.2);
          else if (over) FillRound(g, item.rect, 6.0 * s, look::kNeutral);
          const Color color = item.control == Control::Cancel ? look::kRed
                              : item.control == Control::Done ? look::kGreen
                              : item.selected                 ? look::kAccent
                                                              : look::kText;
          PaintIcon(g, item, item.rect, color);
        }
      }
    }
  }
}

void Overlay::PaintTip(gp::Graphics& g) {
  const BarItem* item = model_->Hovered();
  if (!item || item->tip.empty()) return;
  const double s = model_->Scale();
  const double w = MeasureString(item->tip, 12.0 * s, 0.0).w + 16.0 * s;
  Rect r{item->rect.Center().x - w / 2.0, item->rect.y - 34.0 * s, w, 24.0 * s};
  r.x = std::clamp(r.x, 4.0, std::max(4.0, screen_.width - w - 4.0));
  if (r.y < 4.0) r.y = item->rect.Bottom() + 10.0 * s;
  FillRound(g, r, 5.0 * s, 0xFF22262E, 0.94);
  PutLine(g, item->tip, r, 12.0 * s, look::kWhite, Align::Center);
}

void Overlay::PaintMagnifier(Canvas& canvas, gp::Graphics& g) {
  const double s = model_->Scale();
  const Point at = model_->Cursor();
  const int side = static_cast<int>(112.0 * s);
  const int zoom = std::max(2, static_cast<int>(std::lround(4.0 * s)));
  const int pixels = side / zoom | 1;  // odd, so one pixel is in the middle
  Rect r{at.x + 22.0 * s, at.y + 22.0 * s, static_cast<double>(pixels * zoom),
         static_cast<double>(pixels * zoom)};
  if (r.Right() > screen_.width - 8.0) r.x = at.x - 22.0 * s - r.w;
  if (r.Bottom() > screen_.height - 8.0) r.y = at.y - 22.0 * s - r.h;
  r.x = std::round(r.x);
  r.y = std::round(r.y);
  g.Flush(gp::FlushIntentionSync);
  // Pixel by pixel: beyond the edge of the screen there is nothing to stretch.
  const int left = static_cast<int>(std::floor(at.x)) - pixels / 2;
  const int top = static_cast<int>(std::floor(at.y)) - pixels / 2;
  for (int y = 0; y < pixels; ++y) {
    for (int x = 0; x < pixels; ++x) {
      Color color = 0xFF000000;
      if (left + x >= 0 && left + x < screen_.width && top + y >= 0 && top + y < screen_.height) {
        const uint8_t* p =
            screen_.pixels.data() + (static_cast<size_t>(top + y) * screen_.width + left + x) * 4;
        color = 0xFF000000u | static_cast<Color>(p[2]) << 16 | static_cast<Color>(p[1]) << 8 | p[0];
      }
      canvas.Fill({r.x + x * zoom, r.y + y * zoom, static_cast<double>(zoom), static_cast<double>(zoom)}, color);
    }
  }
  const double mid = pixels / 2 * zoom;
  canvas.Fill({r.x + mid, r.y, static_cast<double>(zoom), r.h}, look::kAccent, 0.45);
  canvas.Fill({r.x, r.y + mid, r.w, static_cast<double>(zoom)}, look::kAccent, 0.45);
  StrokeRound(g, r, 0.0, look::kWhite, 2.0 * s);
}

// ---------------------------------------------------------------------- effects

Picture Overlay::Render(bool translated, const std::vector<Annotation>& items) {
  const RECT r = ToRect(model_->Selection());
  Canvas canvas(r.right - r.left, r.bottom - r.top);
  if (!canvas.Valid()) return {};
  const Canvas& base = translated && model_->ShowsTranslation() && translated_ ? *translated_ : *bright_;
  const bool whole = &base == bright_.get();
  BitBlt(canvas.Dc(), 0, 0, canvas.Width(), canvas.Height(), base.Dc(), whole ? r.left : 0,
         whole ? r.top : 0, SRCCOPY);
  {
    gp::Graphics g(canvas.Dc());
    Prepare(g);
    for (const Annotation& item : items) {
      DrawAnnotation(canvas, g, item, {static_cast<double>(r.left), static_cast<double>(r.top)},
                     model_->Scale());
    }
    g.Flush(gp::FlushIntentionSync);
  }
  return canvas.Take();
}

void Overlay::Apply(const OverlayModel::Effects& effects) {
  for (const Effect effect : effects) {
    if (!hwnd()) return;
    switch (effect) {
      case Effect::Close:
      case Effect::Copy:
      case Effect::Save:
      case Effect::Pin:
      case Effect::LongScreenshot:
      case Effect::Record:
      case Effect::OpenTextWindow:
      case Effect::OpenTranslateWindow: Finish(effect); return;
      case Effect::RecognizeForExtract: Recognize(false); break;
      case Effect::RecognizeForTranslate: Recognize(true); break;
      case Effect::TranslateParagraphs: Translate(); break;
      case Effect::CopyText: {
        const std::string text = model_->TextToCopy();
        if (CopyPlainText(text)) {
          ShowNotice(Tr("文字已复制"), text.substr(0, text.find('\n')));
          Close();
        } else {
          ShowNotice(Tr("复制失败，请重试"));
        }
        return;
      }
      case Effect::TranslateText: {
        const std::string text = model_->TextToCopy();
        Close();
        POINT p{};
        GetCursorPos(&p);
        ShowTranslationBubble(text, p, false);
        return;
      }
      case Effect::BeginText: OpenInput(); break;
      case Effect::EndText: CloseInput(true); break;
      case Effect::SizesChanged:
        CaptureSettings::Get().Set("mosaic_side", model_->MosaicSide());
        CaptureSettings::Get().Set("line_width", model_->LineWidth());
        break;
      case Effect::Beep: MessageBeep(MB_OK); break;
    }
  }
  Invalidate();
}

void Overlay::Finish(Effect effect) {
  OverlayResult result;
  result.effect = effect;
  if (model_->HasSelection()) {
    const RECT r = ToRect(model_->Selection());
    result.area = {origin_.x + r.left, origin_.y + r.top, origin_.x + r.right, origin_.y + r.bottom};
    // Text is read from the original picture, not from its translation.
    if (effect == Effect::Copy || effect == Effect::Save || effect == Effect::Pin) {
      result.picture = Render(true, model_->Annotations());
    } else if (effect == Effect::OpenTextWindow || effect == Effect::OpenTranslateWindow) {
      result.picture = Render(false, model_->Annotations());
    }
  }
  const auto finish = std::move(finish_);
  Close();
  if (finish) finish(std::move(result));
}

void Overlay::Recognize(bool translate) {
  const uint64_t request = model_->Request();
  Picture picture = Render(false, model_->Covers());
  if (picture.Empty()) {
    if (translate) model_->SetTranslateStatus(request, Tr("截图失败，请重新框选"));
    else model_->SetText(request, {}, Tr("截图失败，请重新框选"));
    return;
  }
  if (translate) PrepareTranslation();
  const double aspect = static_cast<double>(picture.width) / std::max(1, picture.height);
  const std::weak_ptr<Overlay> weak = std::static_pointer_cast<Overlay>(shared_from_this());
  RecognizeText(std::move(picture), [weak, request, translate, aspect](std::vector<OcrBlock> blocks,
                                                                       const std::string& text,
                                                                       const std::string& error) {
    const auto overlay = weak.lock();
    if (!overlay || !overlay->hwnd()) return;
    if (!translate) {
      overlay->model_->SetText(request, std::move(blocks), error);
    } else {
      const std::string problem = !error.empty() ? error : blocks.empty() ? Tr("没有识别到文字") : std::string();
      if (request == overlay->model_->Request() && problem.empty()) {
        overlay->paragraphs_ = MergeParagraphs(blocks, aspect);
        overlay->recognized_ = text;
      }
      overlay->Apply(overlay->model_->SetParagraphs(request, problem));
    }
    overlay->Invalidate();
  });
}

void Overlay::Translate() {
  const uint64_t request = model_->Request();
  const size_t language = std::min(static_cast<size_t>(std::max(0, model_->Language())),
                                   TranslateLanguages().size() - 1);
  const std::string preferred = TranslateLanguages()[language].code;
  CaptureSettings::Get().Set("translate_language", preferred);
  const std::string target = ResolveTargetLanguage(preferred, recognized_);
  std::string text;
  for (const OcrBlock& block : paragraphs_) {
    if (!text.empty()) text += '\n';
    text += block.text;
  }
  const std::weak_ptr<Overlay> weak = std::static_pointer_cast<Overlay>(shared_from_this());
  TranslateTextAsync(text, target, [weak, request, target](const std::string& translated,
                                                           const std::string& error) {
    const auto overlay = weak.lock();
    if (!overlay || !overlay->hwnd() || request != overlay->model_->Request()) return;
    if (!error.empty()) {
      overlay->model_->SetTranslateStatus(request, error);
    } else {
      const Picture picture = ReplaceText(overlay->Render(false, {}), overlay->paragraphs_,
                                          SplitTranslatedLines(translated, overlay->paragraphs_.size()));
      overlay->translated_ = std::make_unique<Canvas>(picture.width, picture.height);
      overlay->translated_->Put(picture, 0, 0);
      overlay->model_->SetTranslated(request, Tr("已译为 {0}", {TranslateLanguageName(target)}));
    }
    overlay->Invalidate();
  });
}

// -------------------------------------------------------------------- text input

void Overlay::OpenInput() {
  CloseInput(true);
  const double s = model_->Scale();
  const Point p = model_->TextOrigin();
  input_ = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                           static_cast<int>(p.x), static_cast<int>(p.y - 15.0 * s),
                           static_cast<int>(260.0 * s), static_cast<int>(30.0 * s), hwnd(), nullptr,
                           GetModuleHandleW(nullptr), nullptr);
  if (!input_) return;
  input_font_ = CreateFontW(-static_cast<int>(18.0 * s), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                            DEFAULT_PITCH, L"Microsoft YaHei UI");
  SendMessageW(input_, WM_SETFONT, reinterpret_cast<WPARAM>(input_font_), FALSE);
  SetWindowSubclass(input_, &Overlay::InputProcedure, 1, reinterpret_cast<DWORD_PTR>(this));
  SetFocus(input_);
}

void Overlay::CloseInput(bool keep) {
  const HWND input = std::exchange(input_, nullptr);
  if (input) {
    if (keep && model_) {
      std::wstring text(static_cast<size_t>(GetWindowTextLengthW(input)) + 1, L'\0');
      text.resize(static_cast<size_t>(GetWindowTextW(input, text.data(), static_cast<int>(text.size()))));
      model_->AddText(Narrow(text));
    }
    RemoveWindowSubclass(input, &Overlay::InputProcedure, 1);
    DestroyWindow(input);
    if (hwnd()) SetFocus(hwnd());
  }
  if (input_font_) DeleteObject(std::exchange(input_font_, nullptr));
}

LRESULT CALLBACK Overlay::InputProcedure(HWND edit, UINT message, WPARAM wparam, LPARAM lparam,
                                         UINT_PTR, DWORD_PTR data) {
  auto* overlay = reinterpret_cast<Overlay*>(data);
  if (message == WM_KEYDOWN && (wparam == VK_RETURN || wparam == VK_ESCAPE)) {
    const bool keep = wparam == VK_RETURN;
    const std::weak_ptr<Overlay> weak = std::static_pointer_cast<Overlay>(overlay->shared_from_this());
    // Not now: this would destroy the control in its own message.
    RunOnUi([weak, keep] {
      if (const auto alive = weak.lock()) {
        alive->CloseInput(keep);
        alive->Invalidate();
      }
    });
    return 0;
  }
  if (message == WM_CHAR && (wparam == L'\r' || wparam == 27)) return 0;  // no beep
  return DefSubclassProc(edit, message, wparam, lparam);
}

// ---------------------------------------------------------------------- input

LRESULT Overlay::OnMessage(UINT message, WPARAM wparam, LPARAM lparam) {
  const Point p{static_cast<double>(GET_X_LPARAM(lparam)), static_cast<double>(GET_Y_LPARAM(lparam))};
  switch (message) {
    case WM_LBUTTONDOWN: {
      const DWORD now = GetTickCount();
      const bool again = now - last_click_ <= GetDoubleClickTime() &&
                         std::abs(last_point_.x - p.x) <= GetSystemMetrics(SM_CXDOUBLECLK) &&
                         std::abs(last_point_.y - p.y) <= GetSystemMetrics(SM_CYDOUBLECLK);
      clicks_ = again ? clicks_ + 1 : 1;
      last_click_ = now;
      last_point_ = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      SetCapture(hwnd());
      Apply(model_->MouseDown(p, clicks_, GetKeyState(VK_SHIFT) < 0));
      return 0;
    }
    case WM_MOUSEMOVE:
      Apply(model_->MouseMove(p));
      return 0;
    case WM_LBUTTONUP:
      if (GetCapture() == hwnd()) ReleaseCapture();
      Apply(model_->MouseUp(p));
      return 0;
    case WM_RBUTTONUP:
      Apply(model_->RightClick());
      return 0;
    case WM_MOUSEWHEEL: {
      if (!model_->Wheel(GET_WHEEL_DELTA_WPARAM(wparam) / static_cast<double>(WHEEL_DELTA))) return 0;
      const unsigned turn = ++wheel_turn_;
      const std::weak_ptr<Overlay> weak = std::static_pointer_cast<Overlay>(shared_from_this());
      RunLater(600, [weak, turn] {
        const auto overlay = weak.lock();
        if (overlay && overlay->hwnd() && overlay->wheel_turn_ == turn) {
          overlay->Apply(overlay->model_->SizeChosen());
        }
      });
      Invalidate();
      return 0;
    }
    case WM_SETCURSOR: {
      if (LOWORD(lparam) != HTCLIENT || reinterpret_cast<HWND>(wparam) != hwnd()) break;
      int id = 32515;  // IDC_CROSS
      switch (model_->PointerAt(model_->Cursor())) {
        case OverlayModel::Pointer::Cross: id = 32515; break;
        case OverlayModel::Pointer::Arrow: id = 32512; break;
        case OverlayModel::Pointer::Hand: id = 32649; break;
        case OverlayModel::Pointer::Text: id = 32513; break;
        case OverlayModel::Pointer::Move: id = 32646; break;
        case OverlayModel::Pointer::SizeNS: id = 32645; break;
        case OverlayModel::Pointer::SizeWE: id = 32644; break;
        case OverlayModel::Pointer::SizeNWSE: id = 32642; break;
        case OverlayModel::Pointer::SizeNESW: id = 32643; break;
      }
      SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(id)));
      return TRUE;
    }
    case WM_CTLCOLOREDIT: {
      const Color c = model_->ActiveColor();
      // White text would be invisible in the white input.
      SetTextColor(reinterpret_cast<HDC>(wparam),
                   c == 0xFFFFFFFF ? RGB(90, 90, 90) : RGB(c >> 16 & 255, c >> 8 & 255, c & 255));
      SetBkColor(reinterpret_cast<HDC>(wparam), RGB(255, 255, 255));
      return reinterpret_cast<LRESULT>(GetStockObject(WHITE_BRUSH));
    }
    case WM_KEYDOWN: {
      const bool control = GetKeyState(VK_CONTROL) < 0;
      if (wparam == VK_ESCAPE) Apply(model_->Escape());
      else if (wparam == VK_RETURN || (control && wparam == 'C')) Apply(model_->Enter());
      else if (control && wparam == 'S') Apply(model_->SaveKey());
      else if (control && wparam == 'Z') Apply(model_->Undo());
      else if (control && wparam == 'A') model_->SelectAllText();
      else if (wparam == VK_SPACE && !model_->Editing()) Apply(model_->SelectScreen());
      Invalidate();
      return 0;
    }
    case WM_DISPLAYCHANGE:
      Close();  // the picture no longer fits the screen
      return 0;
    default: break;
  }
  return Window::OnMessage(message, wparam, lparam);
}

// ------------------------------------------------------------- pinned pictures

class PinnedPicture : public Window {
 public:
  bool Show(Picture picture, const RECT& area, const std::string& save_dir) {
    picture_ = std::move(picture);
    save_dir_ = save_dir;
    canvas_ = std::make_unique<Canvas>(picture_.width, picture_.height);
    if (!canvas_->Valid()) return false;
    canvas_->Put(picture_, 0, 0);
    base_ = {area.right - area.left, area.bottom - area.top};
    if (!Open("YunDesk", WS_POPUP, WS_EX_TOPMOST | WS_EX_TOOLWINDOW, area)) return false;
    ShowWindow(hwnd(), SW_SHOW);
    return true;
  }

 protected:
  void Paint(Canvas& canvas, gp::Graphics& g) override {
    SetStretchBltMode(canvas.Dc(), HALFTONE);
    StretchBlt(canvas.Dc(), 0, 0, canvas.Width(), canvas.Height(), canvas_->Dc(), 0, 0,
               canvas_->Width(), canvas_->Height(), SRCCOPY);
    StrokeRound(g, Client().Inset(U(0.75)), 0.0, look::kAccent, U(1.5), 0.85);
  }
  LRESULT OnMessage(UINT message, WPARAM wparam, LPARAM lparam) override {
    switch (message) {
      case WM_NCHITTEST: return HTCAPTION;  // the system moves it
      case WM_NCLBUTTONDBLCLK: Close(); return 0;
      case WM_NCRBUTTONUP: Menu(); return 0;
      case WM_MOUSEWHEEL: {
        zoom_ = std::clamp(zoom_ + GET_WHEEL_DELTA_WPARAM(wparam) / 1200.0, 0.25, 3.0);
        RECT r{};
        GetWindowRect(hwnd(), &r);
        const int w = std::max(16, static_cast<int>(base_.cx * zoom_));
        const int h = std::max(16, static_cast<int>(base_.cy * zoom_));
        SetWindowPos(hwnd(), nullptr, (r.left + r.right - w) / 2, (r.top + r.bottom - h) / 2, w, h,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        Invalidate();
        return 0;
      }
      case WM_KEYDOWN: {
        const bool control = GetKeyState(VK_CONTROL) < 0;
        if (wparam == VK_ESCAPE) Close();
        else if (control && wparam == 'C') Copy();
        else if (control && wparam == 'S') Save();
        return 0;
      }
      default: return Window::OnMessage(message, wparam, lparam);
    }
  }
  void OnScaleChanged() override {}

 private:
  void Copy() { ShowNotice(CopyPicture(picture_) ? Tr("贴图已复制到剪贴板") : Tr("复制失败，请重试")); }
  void Save() {
    const std::string path = MakeCapturePath(save_dir_, "pinned", "png");
    if (SavePicture(picture_, path)) ShowNotice(Tr("贴图已保存"), path, path);
    else ShowNotice(Tr("保存失败"), Tr("请检查保存目录的权限：{0}", {save_dir_}));
  }
  void Menu() {
    const HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, 1, Wide(Tr("复制图片") + "\tCtrl+C").c_str());
    AppendMenuW(menu, MF_STRING, 2, Wide(Tr("保存为 PNG") + "\tCtrl+S").c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 3, Wide(Tr("关闭贴图 (Esc)")).c_str());
    POINT p{};
    GetCursorPos(&p);
    SetForegroundWindow(hwnd());
    const int chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, p.x, p.y, 0, hwnd(), nullptr);
    DestroyMenu(menu);
    if (chosen == 1) Copy();
    if (chosen == 2) Save();
    if (chosen == 3) Close();
  }

  Picture picture_;
  std::unique_ptr<Canvas> canvas_;
  std::string save_dir_;
  SIZE base_{};
  double zoom_ = 1.0;
};

}  // namespace

bool ShowScreenshotOverlay(HMONITOR monitor, CaptureMode mode,
                           std::function<void(OverlayResult)> finish) {
  CloseScreenshotOverlay();
  auto overlay = std::make_shared<Overlay>();
  if (!overlay->Show(monitor, mode, std::move(finish))) return false;
  CurrentOverlay() = overlay;
  return true;
}

bool ScreenshotOverlayIsOpen() {
  const auto overlay = CurrentOverlay().lock();
  return overlay && overlay->hwnd();
}

void CloseScreenshotOverlay() {
  if (const auto overlay = CurrentOverlay().lock()) overlay->Close();
}

void PinPicture(Picture picture, const RECT& area, const std::string& save_dir) {
  auto pinned = std::make_shared<PinnedPicture>();
  if (pinned->Show(std::move(picture), area, save_dir)) {
    ShowNotice(Tr("已贴图置顶（双击或按 Esc 关闭，滚轮缩放）"));
  }
}

}  // namespace capture
}  // namespace crossdesk

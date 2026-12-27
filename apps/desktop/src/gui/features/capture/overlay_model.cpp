#include "features/capture/overlay_model.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "localization.h"

namespace crossdesk {
namespace capture {

namespace {

using localization::Tr;

constexpr double kMinMosaicSide = 24.0;
constexpr double kMaxMosaicSide = 160.0;
constexpr double kMinLineWidth = 1.0;
constexpr double kMaxLineWidth = 16.0;
constexpr double kMinSelection = 10.0;

Rect Between(Point a, Point b) {
  return {std::min(a.x, b.x), std::min(a.y, b.y), std::abs(a.x - b.x), std::abs(a.y - b.y)};
}

Rect Intersection(const Rect& a, const Rect& b) {
  const double x = std::max(a.x, b.x);
  const double y = std::max(a.y, b.y);
  return {x, y, std::max(0.0, std::min(a.Right(), b.Right()) - x),
          std::max(0.0, std::min(a.Bottom(), b.Bottom()) - y)};
}

}  // namespace

int MosaicRadius(double side, double scale) {
  return std::max(1, static_cast<int>(std::lround((side / (20.0 * scale) - 1.0) / 2.0)));
}

double MosaicBlock(double side, double scale) {
  return side / (2 * MosaicRadius(side, scale) + 1);
}

OverlayModel::OverlayModel(Config config) : config_(std::move(config)), mode_(config_.mode) {
  if (config_.scale <= 0.0) config_.scale = 1.0;
  config_.mosaic_side = std::clamp(config_.mosaic_side, kMinMosaicSide, kMaxMosaicSide);
  config_.line_width = std::clamp(config_.line_width, kMinLineWidth, kMaxLineWidth);
  cursor_ = Screen().Center();
}

// ---------------------------------------------------------------- selection

OverlayModel::Drag OverlayModel::HitSelection(Point p) const {
  if (!has_selection_) return Drag::New;
  const Rect& r = selection_;
  const double corner = U(14.0);
  const double edge = U(7.0);
  const auto close_to = [&](double x, double y) {
    return std::abs(p.x - x) <= corner && std::abs(p.y - y) <= corner;
  };
  if (close_to(r.x, r.y)) return Drag::NW;
  if (close_to(r.Right(), r.y)) return Drag::NE;
  if (close_to(r.x, r.Bottom())) return Drag::SW;
  if (close_to(r.Right(), r.Bottom())) return Drag::SE;
  const bool along_x = p.x >= r.x - corner && p.x <= r.Right() + corner;
  const bool along_y = p.y >= r.y - corner && p.y <= r.Bottom() + corner;
  if (std::abs(p.y - r.y) <= edge && along_x) return Drag::N;
  if (std::abs(p.y - r.Bottom()) <= edge && along_x) return Drag::S;
  if (std::abs(p.x - r.x) <= edge && along_y) return Drag::W;
  if (std::abs(p.x - r.Right()) <= edge && along_y) return Drag::E;
  return r.Contains(p) ? Drag::Move : Drag::New;
}

OverlayModel::Effects OverlayModel::MouseDown(Point p, int clicks, bool shift) {
  cursor_ = p;
  const std::vector<Bar> bars = Bars();
  if (const BarItem* item = HitBars(p, bars)) return Press(*item, p);
  for (const Bar& bar : bars) {
    if (bar.rect.Contains(p)) return {};  // between the buttons
  }

  Effects effects = {Effect::EndText};
  const Drag hit = HitSelection(p);
  const bool resizes = hit != Drag::New && hit != Drag::Move;
  if (HasText() && selection_.Contains(p) &&
      (TextUnder(p) || selection_.Inset(U(7.0)).Contains(p))) {
    SelectText(p, clicks, shift);
    return effects;
  }
  if (!resizes && hit == Drag::Move && tool_ != Tool::None) {
    if (tool_ == Tool::Text) {
      text_origin_ = p;
      effects.push_back(Effect::BeginText);
      return effects;
    }
    drag_ = Drag::Draw;
    shows_sample_ = false;
    draft_ = Annotation{};
    draft_.tool = tool_;
    draft_.color = kPalette[color_];
    draft_.width = U(config_.line_width);
    draft_.mosaic_side = U(config_.mosaic_side);
    draft_.start = draft_.end = p;
    has_draft_ = true;
    if (tool_ == Tool::Pen) draft_.points.push_back(p);
    if (tool_ == Tool::Mosaic) Stroke(p, p);
    return effects;
  }

  drag_ = hit;
  drag_start_ = p;
  drag_rect_ = selection_;
  text_ = ImageText();
  text_selection_ = {};
  if (hit == Drag::New) {
    replaces_ = has_selection_ && has_bars_;
    if (replaces_) {
      replaced_rect_ = selection_;
      replaced_annotations_ = std::move(annotations_);
      replaced_tool_ = tool_;
    }
    has_bars_ = false;
    annotations_.clear();
    tool_ = Tool::None;
    has_selection_ = true;
    selection_ = {p.x, p.y, 0.0, 0.0};
  }
  return effects;
}

OverlayModel::Effects OverlayModel::MouseMove(Point p) {
  cursor_ = p;
  hovered_ = false;
  if (drag_ == Drag::None) {
    const std::vector<Bar> bars = Bars();
    if (const BarItem* item = HitBars(p, bars)) {
      hovered_ = true;
      hover_item_ = *item;
    }
    return {};
  }
  const double dx = p.x - drag_start_.x;
  const double dy = p.y - drag_start_.y;
  double x0 = drag_rect_.x;
  double y0 = drag_rect_.y;
  double x1 = drag_rect_.Right();
  double y1 = drag_rect_.Bottom();
  switch (drag_) {
    case Drag::Draw:
      if (draft_.tool == Tool::Mosaic) Stroke(draft_.end, p);
      if (draft_.tool == Tool::Pen) draft_.points.push_back(p);
      draft_.end = p;
      return {};
    case Drag::Slider:
      for (const Bar& bar : Bars()) {
        for (const BarItem& item : bar.items) {
          if (item.control != Control::Slider) continue;
          const Rect track = SliderTrack(item);
          SetSlider((p.x - track.x) / track.w);
        }
      }
      return {};
    case Drag::Text: {
      const Point t = OnText(p);
      text_selection_.focus = text_.Nearest(t.x, t.y);
      return {};
    }
    case Drag::New:
      selection_ = Intersection(Screen(), Between(drag_start_, p));
      return {};
    case Drag::Move:
      selection_.x = std::clamp(drag_rect_.x + dx, 0.0, std::max(0.0, config_.width - selection_.w));
      selection_.y = std::clamp(drag_rect_.y + dy, 0.0, std::max(0.0, config_.height - selection_.h));
      return {};
    case Drag::NW: x0 = p.x; y0 = p.y; break;
    case Drag::N: y0 = p.y; break;
    case Drag::NE: x1 = p.x; y0 = p.y; break;
    case Drag::W: x0 = p.x; break;
    case Drag::E: x1 = p.x; break;
    case Drag::SW: x0 = p.x; y1 = p.y; break;
    case Drag::S: y1 = p.y; break;
    case Drag::SE: x1 = p.x; y1 = p.y; break;
    case Drag::None: return {};
  }
  Rect resized = Between({x0, y0}, {x1, y1});
  resized.w = std::max(resized.w, U(12.0));
  resized.h = std::max(resized.h, U(12.0));
  selection_ = Intersection(Screen(), resized);
  return {};
}

OverlayModel::Effects OverlayModel::MouseUp(Point p) {
  cursor_ = p;
  const Drag finished = drag_;
  drag_ = Drag::None;
  if (finished == Drag::None || finished == Drag::Text) return {};
  if (finished == Drag::Slider) return SizeChosen();
  if (finished == Drag::Draw) {
    has_draft_ = false;
    // A click without a drag draws nothing; keeping it would make the next undo
    // appear to do nothing.
    if (draft_.tool == Tool::Mosaic || draft_.points.size() > 2 ||
        std::hypot(draft_.end.x - draft_.start.x, draft_.end.y - draft_.start.y) >= U(2.0)) {
      annotations_.push_back(std::move(draft_));
    }
    return {};
  }

  if (selection_.w < U(kMinSelection) || selection_.h < U(kMinSelection)) {
    if (finished != Drag::New) {
      selection_ = drag_rect_;  // squeezed against the edge of the screen
    } else if (replaces_) {
      // A stray click next to the selection must not throw the work away.
      selection_ = replaced_rect_;
      annotations_ = std::move(replaced_annotations_);
      tool_ = replaced_tool_;
      has_bars_ = true;
    } else {
      has_selection_ = false;
      selection_ = {};
    }
    replaces_ = false;
    replaced_annotations_.clear();
    return extracting_ && has_selection_ ? Recognize() : Effects{};
  }
  replaces_ = false;
  replaced_annotations_.clear();
  if (finished == Drag::New || !(selection_ == drag_rect_)) translated_ = has_paragraphs_ = false;
  if (finished == Drag::New) return StartMode();
  return extracting_ || (translating_ && !has_paragraphs_) ? Recognize() : Effects{};
}

OverlayModel::Effects OverlayModel::RightClick() { return {Effect::Close}; }

// A new selection, or another tab for the one there is.
OverlayModel::Effects OverlayModel::StartMode() {
  switch (mode_) {
    case CaptureMode::LongScreenshot: return {Effect::LongScreenshot};
    case CaptureMode::ScreenRecord: return {Effect::Record};
    case CaptureMode::OcrExtract:
      has_bars_ = true;
      return SetExtracting(true);
    case CaptureMode::Translate:
      has_bars_ = true;
      return SetTranslating(true);
    case CaptureMode::Screenshot:
    case CaptureMode::TranslateSelection: break;
  }
  has_bars_ = true;
  SetTranslating(false);
  SetExtracting(false);
  return {};
}

OverlayModel::Effects OverlayModel::SelectScreen() {
  selection_ = Screen();
  has_selection_ = true;
  has_paragraphs_ = translated_ = false;
  annotations_.clear();
  return StartMode();
}

// --------------------------------------------------------------- annotations

// Covers the path between two mouse positions, which can be far apart on a fast
// stroke. Stamping only at the positions would leave readable gaps.
void OverlayModel::Stroke(Point from, Point to) {
  const double block = MosaicBlock(draft_.mosaic_side, config_.scale);
  const int radius = MosaicRadius(draft_.mosaic_side, config_.scale);
  const int steps = std::max(
      1, static_cast<int>(std::ceil(std::hypot(to.x - from.x, to.y - from.y) / block)));
  for (int i = 0; i <= steps; ++i) {
    const double t = static_cast<double>(i) / steps;
    const int cx = static_cast<int>(std::floor((from.x + (to.x - from.x) * t) / block));
    const int cy = static_cast<int>(std::floor((from.y + (to.y - from.y) * t) / block));
    for (int gx = cx - radius; gx <= cx + radius; ++gx) {
      for (int gy = cy - radius; gy <= cy + radius; ++gy) {
        auto [cell, inserted] = draft_.cells.try_emplace({gx, gy}, 0xFFB3B3B3);
        if (inserted && config_.sample) {
          cell->second = config_.sample({gx * block, gy * block, block, block});
        }
      }
    }
  }
}

std::vector<Annotation> OverlayModel::Covers() const {
  std::vector<Annotation> covers;
  for (const Annotation& item : annotations_) {
    if (item.tool == Tool::Mosaic) covers.push_back(item);
  }
  return covers;
}

void OverlayModel::AddText(const std::string& text) {
  if (text.empty()) return;
  Annotation item;
  item.tool = Tool::Text;
  item.color = kPalette[color_];
  item.start = item.end = text_origin_;
  item.text = text;
  annotations_.push_back(std::move(item));
}

OverlayModel::Effects OverlayModel::Undo() {
  if (!annotations_.empty()) annotations_.pop_back();
  return {};
}

bool OverlayModel::ShowsBrush() const {
  return tool_ == Tool::Mosaic && has_bars_ && !shows_sample_ && selection_.Contains(cursor_);
}

// Small sizes get more of the way, where a little makes a visible difference.
double OverlayModel::SliderPosition() const {
  const bool mosaic = tool_ == Tool::Mosaic;
  const double least = mosaic ? kMinMosaicSide : kMinLineWidth;
  const double most = mosaic ? kMaxMosaicSide : kMaxLineWidth;
  return std::log((mosaic ? config_.mosaic_side : config_.line_width) / least) /
         std::log(most / least);
}

void OverlayModel::SetSlider(double position) {
  slider_ = std::clamp(position, 0.0, 1.0);
  if (tool_ == Tool::Mosaic) {
    config_.mosaic_side =
        std::round(kMinMosaicSide * std::pow(kMaxMosaicSide / kMinMosaicSide, slider_));
  } else {
    config_.line_width =
        std::round(2.0 * kMinLineWidth * std::pow(kMaxLineWidth / kMinLineWidth, slider_)) / 2.0;
  }
  shows_sample_ = true;
}

bool OverlayModel::Wheel(double notches) {
  if (!has_bars_ || !HasSize() || drag_ != Drag::None || notches == 0.0) return false;
  // Continue from the exact position: small steps get lost in the rounded size.
  const double shown = SliderPosition();
  if (std::abs(shown - slider_) > 0.03) slider_ = shown;
  SetSlider(slider_ + notches * 0.06);
  if (tool_ == Tool::Mosaic && selection_.Contains(cursor_)) shows_sample_ = false;
  return true;
}

OverlayModel::Effects OverlayModel::SizeChosen() {
  shows_sample_ = false;
  return {Effect::SizesChanged};
}

// ---------------------------------------------------------- text and translation

OverlayModel::Effects OverlayModel::Recognize() {
  ++request_;
  text_ = ImageText();
  text_selection_ = {};
  status_ = Tr("正在识别文字…");
  translate_pending_ = translating_;
  return {translating_ ? Effect::RecognizeForTranslate : Effect::RecognizeForExtract};
}

OverlayModel::Effects OverlayModel::SetTranslating(bool on) {
  if (!on && !translating_) return {};
  if (on) SetExtracting(false);
  translating_ = on;
  ++request_;
  translate_pending_ = false;
  status_.clear();
  if (!on) return {};
  if (has_paragraphs_) {
    if (translated_) return SetLanguage(config_.language);
    translate_pending_ = true;
    status_ = Tr("正在翻译…");
    return {Effect::TranslateParagraphs};
  }
  return Recognize();
}

OverlayModel::Effects OverlayModel::SetExtracting(bool on) {
  if (!on && !extracting_) return {};
  if (on) {
    SetTranslating(false);
    tool_ = Tool::None;
  }
  extracting_ = on;
  ++request_;
  text_ = ImageText();
  text_selection_ = {};
  status_.clear();
  return on ? Recognize() : Effects{};
}

void OverlayModel::SetText(uint64_t request, std::vector<OcrBlock> lines, const std::string& error) {
  if (request != request_ || !extracting_ || drag_ != Drag::None) return;
  text_ = ImageText(std::move(lines));
  text_selection_ = {};
  status_ = !error.empty() ? error : text_.Empty() ? Tr("没有识别到文字") : Tr("拖动选择文字");
}

OverlayModel::Effects OverlayModel::SetParagraphs(uint64_t request, const std::string& error) {
  if (request != request_ || !translating_) return {};
  if (!error.empty()) {
    status_ = error;
    translate_pending_ = false;
    return {};
  }
  has_paragraphs_ = true;
  status_ = Tr("正在翻译…");
  return {Effect::TranslateParagraphs};
}

void OverlayModel::SetTranslated(uint64_t request, const std::string& status) {
  if (request != request_ || !translating_) return;
  translated_ = true;
  translate_pending_ = false;
  status_ = status;
}

void OverlayModel::SetTranslateStatus(uint64_t request, const std::string& status) {
  if (request != request_ || !translating_) return;
  translate_pending_ = false;
  status_ = status;
}

OverlayModel::Effects OverlayModel::SetLanguage(int index) {
  config_.language = index;
  if (!translating_) return {};
  if (!has_paragraphs_) return Recognize();
  ++request_;
  translate_pending_ = true;
  status_ = Tr("正在翻译…");
  return {Effect::TranslateParagraphs};
}

// Position inside the selection, 0 to 1, as the recognized text has it.
Point OverlayModel::OnText(Point p) const {
  return {(p.x - selection_.x) / std::max(1.0, selection_.w),
          (p.y - selection_.y) / std::max(1.0, selection_.h)};
}

bool OverlayModel::TextUnder(Point p) const {
  if (!HasText()) return false;
  const Point t = OnText(p);
  return text_.Hits(t.x, t.y);
}

void OverlayModel::SelectText(Point p, int clicks, bool shift) {
  const Point t = OnText(p);
  const TextPoint place = text_.Nearest(t.x, t.y);
  if (clicks >= 3 && TextUnder(p)) {
    text_selection_ = {{place.line, 0}, {place.line, text_.Lines()[place.line].characters.size()}};
  } else if (clicks == 2 && TextUnder(p)) {
    text_selection_ = text_.WordAt(t.x, t.y);
  } else {
    if (shift && !text_selection_.all && text_.CharacterCount(text_selection_) > 0) {
      text_selection_.focus = place;
    } else {
      text_selection_ = {place, place};
    }
    drag_ = Drag::Text;
  }
}

void OverlayModel::SelectAllText() {
  if (HasText()) text_selection_ = {{}, {}, true};
}

std::string OverlayModel::TextToCopy() const {
  const std::string selected = text_.Text(text_selection_);
  return selected.empty() ? text_.Text({{}, {}, true}) : selected;
}

// ----------------------------------------------------------------- finishing

OverlayModel::Effects OverlayModel::Finish(Effect effect) {
  if (translating_ && translate_pending_ &&
      (effect == Effect::Copy || effect == Effect::Save || effect == Effect::Pin)) {
    return {Effect::Beep};  // the picture is not translated yet
  }
  return {Effect::EndText, effect};
}

OverlayModel::Effects OverlayModel::Enter() {
  if (!has_selection_ || !has_bars_) return {};
  if (extracting_) return {HasText() ? Effect::CopyText : Effect::Beep};
  return Finish(Effect::Copy);
}

OverlayModel::Effects OverlayModel::SaveKey() {
  return has_selection_ && has_bars_ ? Finish(Effect::Save) : Effects{};
}

OverlayModel::Effects OverlayModel::Press(const BarItem& item, Point p) {
  if (!item.enabled) return {};
  switch (item.control) {
    case Control::ModeTab: {
      mode_ = static_cast<CaptureMode>(item.value);
      return has_selection_ && has_bars_ ? StartMode() : Effects{};
    }
    case Control::ToolButton: {
      const Tool tool = static_cast<Tool>(item.value);
      tool_ = tool_ == tool ? Tool::None : tool;
      SetExtracting(false);  // the mouse draws now
      slider_ = HasSize() ? SliderPosition() : 0.0;
      return {Effect::EndText};
    }
    case Control::Slider: {
      drag_ = Drag::Slider;
      const Rect track = SliderTrack(item);
      SetSlider((p.x - track.x) / track.w);
      return {};
    }
    case Control::ColorDot: color_ = std::clamp(item.value, 0, 5); return {};
    case Control::Pin: return Finish(Effect::Pin);
    case Control::Translate: return SetTranslating(!translating_);
    case Control::Extract: return SetExtracting(!extracting_);
    case Control::LongScreenshot: return Finish(Effect::LongScreenshot);
    case Control::Record: return Finish(Effect::Record);
    case Control::Undo: return Undo();
    case Control::Save: return Finish(Effect::Save);
    case Control::Cancel: return {Effect::Close};
    case Control::Done: return Enter();
    case Control::Language: return SetLanguage(item.value);
    case Control::TranslateWindow: return Finish(Effect::OpenTranslateWindow);
    case Control::CopyText: return Enter();
    case Control::TranslateText:
      if (text_.CharacterCount(text_selection_) > 0) return {Effect::TranslateText};
      return SetTranslating(true);
    case Control::TextWindow: return Finish(Effect::OpenTextWindow);
    case Control::Status: return {};
  }
  return {};
}

// --------------------------------------------------------------------- bars

const BarItem* OverlayModel::HitBars(Point p, const std::vector<Bar>& bars) const {
  for (const Bar& bar : bars) {
    for (const BarItem& item : bar.items) {
      if (item.control != Control::Status && item.rect.Contains(p)) return &item;
    }
  }
  return nullptr;
}

Rect OverlayModel::SliderTrack(const BarItem& slider) const {
  const Rect& r = slider.rect;
  return {r.x + U(20.0), r.y + r.h / 2.0 - U(2.0), r.w - U(46.0), U(4.0)};
}

double OverlayModel::TextWidth(const std::string& text, double font, bool bold, double units) const {
  if (!config_.measure || text.empty()) return units;
  const auto [known, added] = widths_.try_emplace(std::to_string(font) + (bold ? "b" : "n") + text, 0.0);
  if (added) {
    // Texts with numbers keep coming.
    if (widths_.size() > 500) {
      widths_.clear();
      return std::max(units, std::ceil(config_.measure(text, font, bold)));
    }
    known->second = std::ceil(config_.measure(text, font, bold));
  }
  return std::max(units, known->second);
}

std::vector<Bar> OverlayModel::Bars() const {
  std::vector<Bar> bars;
  const double margin = U(12.0);

  // The tabs at the top, out of the way while a selection is being drawn.
  if (drag_ != Drag::New) {
    struct Tab { std::string title; CaptureMode mode; double width; };
    Tab tabs[] = {{Tr("截图"), CaptureMode::Screenshot, 64},
                        {Tr("滚动截图"), CaptureMode::LongScreenshot, 84},
                        {Tr("录屏"), CaptureMode::ScreenRecord, 64},
                        {Tr("提取文字"), CaptureMode::OcrExtract, 84},
                        {Tr("翻译"), CaptureMode::Translate, 64}};
    Bar bar;
    double total = 16.0 - 4.0;
    for (Tab& tab : tabs) {
      tab.width = TextWidth(tab.title, 14.0, true, tab.width - 20.0) + 20.0;
      total += tab.width + 4.0;
    }
    bar.rect = {std::round((config_.width - U(total)) / 2.0), U(22.0), U(total), U(40.0)};
    double x = bar.rect.x + U(8.0);
    for (const Tab& tab : tabs) {
      BarItem item;
      item.control = Control::ModeTab;
      item.value = static_cast<int>(tab.mode);
      item.rect = {x, bar.rect.y + U(5.0), U(tab.width), U(30.0)};
      item.label = tab.title;
      item.selected = mode_ == tab.mode;
      bar.items.push_back(item);
      x += U(tab.width + 4.0);
    }
    bars.push_back(bar);
  }
  if (!has_bars_) return bars;

  // Tools, below the selection where there is room.
  Bar tools;
  const double button = U(32.0);
  const double gap = U(3.0);
  const double separator = U(11.0);
  const double tools_w = U(20.0) + 16.0 * button + 15.0 * gap + 2.0 * separator;
  const double tools_h = U(42.0);
  const double top = U(74.0);  // below the tabs
  double y = std::max(selection_.Bottom() + U(10.0), top);
  if (y + tools_h > config_.height - margin) y = selection_.y - tools_h - U(10.0);
  if (y < top) {
    y = std::clamp(selection_.Bottom() - tools_h - margin, top,
                   std::max(top, config_.height - tools_h - margin));
  }
  tools.rect = {std::clamp(selection_.Right() - tools_w, margin,
                           std::max(margin, config_.width - tools_w - margin)),
                y, tools_w, tools_h};
  double x = tools.rect.x + U(10.0);
  const auto add = [&](Control control, int value, const std::string& tip, bool selected = false) {
    BarItem item;
    item.control = control;
    item.value = value;
    item.rect = {x, tools.rect.y + U(6.0), button, U(30.0)};
    item.tip = tip;
    item.selected = selected;
    tools.items.push_back(item);
    x += button + gap;
  };
  const std::pair<Tool, std::string> all_tools[] = {
      {Tool::Rectangle, Tr("矩形标注")}, {Tool::Ellipse, Tr("圆形标注")}, {Tool::Line, Tr("直线标注")},
      {Tool::Arrow, Tr("箭头标注")},     {Tool::Pen, Tr("画笔涂鸦")},     {Tool::Text, Tr("添加文字")},
      {Tool::Mosaic, Tr("马赛克")}};
  for (const auto& [tool, tip] : all_tools) {
    add(Control::ToolButton, static_cast<int>(tool), tip, tool_ == tool);
  }
  x += separator;
  add(Control::Pin, 0, Tr("贴图置顶"));
  add(Control::Translate, 0, Tr("在截图上直接翻译"), translating_);
  add(Control::Extract, 0, Tr("提取文字：直接在图上选"), extracting_);
  add(Control::LongScreenshot, 0, Tr("滚动截长图"));
  add(Control::Record, 0, Tr("录制此区域"));
  x += separator;
  add(Control::Undo, 0, Tr("撤销 (Ctrl+Z)"));
  add(Control::Save, 0, Tr("保存 PNG (Ctrl+S)"));
  add(Control::Cancel, 0, Tr("取消 (Esc)"));
  add(Control::Done, 0, Tr("完成并复制 (Enter)"));
  bars.push_back(tools);

  // Bars that belong to the tools, stacked on the side with room.
  double below = tools.rect.Bottom() + U(6.0);
  double above = tools.rect.y - U(6.0);
  const auto place = [&](double left, double width, double height) {
    Rect r{std::clamp(left, margin, std::max(margin, config_.width - width - margin)), below, width,
           height};
    if (r.Bottom() > config_.height - U(8.0)) {
      r.y = above - height;
      above = r.y - U(6.0);
    } else {
      below = r.Bottom() + U(6.0);
    }
    return r;
  };

  if (tool_ != Tool::None) {
    Bar bar;
    const bool colors = tool_ != Tool::Mosaic;
    const double width = (HasSize() ? 212.0 : 20.0) + (colors ? 164.0 : 0.0);
    bar.rect = place(tools.rect.x, U(width), U(34.0));
    double left = bar.rect.x + U(10.0);
    if (HasSize()) {
      BarItem slider;
      slider.control = Control::Slider;
      slider.rect = {left, bar.rect.y + U(3.0), U(192.0), U(28.0)};
      slider.tip = tool_ == Tool::Mosaic ? Tr("拖动调整马赛克大小，也可以在图上滚动滚轮")
                                         : Tr("拖动调整粗细，也可以在图上滚动滚轮");
      bar.items.push_back(slider);
      left += U(202.0);
    }
    if (colors) {
      for (int i = 0; i < 6; ++i) {
        BarItem dot;
        dot.control = Control::ColorDot;
        dot.value = i;
        dot.rect = {left + i * U(26.0), bar.rect.y + U(7.0), U(20.0), U(20.0)};
        dot.selected = i == color_;
        bar.items.push_back(dot);
      }
    }
    bars.push_back(bar);
  }

  if (translating_ || extracting_) {
    Bar bar;
    const auto text_item = [&](Control control, int value, const std::string& label, double left,
                               double width) {
      BarItem item;
      item.control = control;
      item.value = value;
      item.label = label;
      item.rect = {U(left), U(control == Control::Status ? 0.0 : 5.0), U(width),
                   U(control == Control::Status ? 34.0 : 24.0)};
      bar.items.push_back(item);
      return &bar.items.back();
    };
    // A button with some room beside its label.
    const auto fit = [&](const std::string& label, double units) {
      return TextWidth(label, 12.5, true, units - 16.0) + 16.0;
    };
    double width = 0.0;
    if (translating_) {
      const double status_w = std::min(360.0, TextWidth(status_, 12.0, false, 146.0));  // a reason may be long
      text_item(Control::Status, 0, status_, 12.0, status_w);
      double left = 16.0 + status_w;
      for (size_t i = 0; i < config_.languages.size(); ++i) {
        // One Chinese character is three bytes.
        const double w = TextWidth(config_.languages[i], 12.5, true,
                                   (config_.languages[i].size() > 3 ? 38.0 : 27.0) - 10.0) + 10.0;
        BarItem* item = text_item(Control::Language, static_cast<int>(i), config_.languages[i], left, w);
        item->selected = static_cast<int>(i) == config_.language;
        if (i < config_.language_tips.size()) item->tip = config_.language_tips[i];
        left += w + 4.0;
      }
      const double window_w = fit(Tr("看文字"), 52.0);
      text_item(Control::TranslateWindow, 0, Tr("看文字"), left + 6.0, window_w)->tip = Tr("在窗口里对照原文和译文");
      width = left + 16.0 + window_w;
    } else {
      const size_t count = text_.CharacterCount(text_selection_);
      const double status_w = TextWidth(status_, 12.0, false, 130.0);
      text_item(Control::Status, 0, status_, 12.0, status_w);
      // Sized for both labels, so the buttons stay put while text is selected.
      const std::string label = count > 0 ? Tr("复制 {0} 个字", {std::to_string(count)}) : Tr("复制全部文字");
      const double copy_w = std::max(fit(label, 108.0), fit(Tr("复制全部文字"), 108.0));
      double left = 16.0 + status_w;
      BarItem* copy = text_item(Control::CopyText, 0, label, left, copy_w);
      copy->tip = Tr("回车或 Ctrl+C");
      copy->selected = true;
      left += copy_w + 6.0;
      const double translate_w = fit(Tr("翻译"), 52.0);
      text_item(Control::TranslateText, 0, Tr("翻译"), left, translate_w);
      left += translate_w + 6.0;
      const double window_w = fit(Tr("在窗口编辑"), 84.0);
      text_item(Control::TextWindow, 0, Tr("在窗口编辑"), left, window_w);
      for (BarItem& item : bar.items) item.enabled = item.control == Control::Status || HasText();
      width = left + window_w + 10.0;
    }
    bar.rect = place(tools.rect.Right() - U(width), U(width), U(34.0));
    for (BarItem& item : bar.items) {
      item.rect.x += bar.rect.x;
      item.rect.y += bar.rect.y;
    }
    bars.push_back(bar);
  }
  return bars;
}

OverlayModel::Pointer OverlayModel::PointerAt(Point p) const {
  if (!has_bars_ && drag_ != Drag::None) return Pointer::Cross;
  if (drag_ == Drag::Slider) return Pointer::Hand;
  const std::vector<Bar> bars = Bars();
  if (const BarItem* item = HitBars(p, bars)) {
    return item->control == Control::Slider ? Pointer::Hand : Pointer::Arrow;
  }
  for (const Bar& bar : bars) {
    if (bar.rect.Contains(p)) return Pointer::Arrow;
  }
  if (!has_bars_) return Pointer::Cross;
  if (drag_ == Drag::Text || TextUnder(p)) return Pointer::Text;
  switch (HitSelection(p)) {
    case Drag::N:
    case Drag::S: return Pointer::SizeNS;
    case Drag::W:
    case Drag::E: return Pointer::SizeWE;
    case Drag::NW:
    case Drag::SE: return Pointer::SizeNWSE;
    case Drag::NE:
    case Drag::SW: return Pointer::SizeNESW;
    case Drag::Move:
      if (extracting_) return Pointer::Arrow;
      return tool_ == Tool::None ? Pointer::Move : Pointer::Cross;
    default: return Pointer::Cross;
  }
}

}  // namespace capture
}  // namespace crossdesk

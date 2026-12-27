#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_OVERLAY_MODEL_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_OVERLAY_MODEL_H_

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "features/capture/capture_geometry.h"
#include "features/capture/capture_toolkit.h"
#include "features/capture/image_text.h"

namespace crossdesk {
namespace capture {

enum class Tool { None, Rectangle, Ellipse, Line, Arrow, Pen, Text, Mosaic };

struct Annotation {
  Tool tool = Tool::None;
  Color color = 0;
  double width = 0.0;
  double mosaic_side = 0.0;
  Point start;
  Point end;
  std::vector<Point> points;                       // Pen
  std::map<std::pair<int, int>, Color> cells;      // Mosaic: covered grid cells
  std::string text;
};

// The mosaic brush is a square of whole cells: three across while it is small,
// more as it grows. `scale` is pixels per 96-dpi unit, as everywhere below.
int MosaicRadius(double side, double scale);
double MosaicBlock(double side, double scale);

enum class Control {
  ModeTab,    // value: CaptureMode
  ToolButton, // value: Tool
  Pin,
  Translate,
  Extract,
  LongScreenshot,
  Record,
  Undo,
  Save,
  Cancel,
  Done,
  Slider,
  ColorDot,   // value: index
  Language,   // value: index
  TranslateWindow,
  CopyText,
  TranslateText,
  TextWindow,
  Status,     // a text, not a button
};

struct BarItem {
  Control control = Control::Status;
  int value = 0;
  Rect rect;
  std::string label;
  std::string tip;
  bool selected = false;
  bool enabled = true;
};

struct Bar {
  Rect rect;
  std::vector<BarItem> items;
};

// What the window has to do after an input. Everything else is only drawing.
enum class Effect {
  Close,
  Copy,
  Save,
  Pin,
  LongScreenshot,
  Record,
  RecognizeForExtract,    // answer with SetText
  RecognizeForTranslate,  // answer with SetParagraphs or SetTranslateStatus
  TranslateParagraphs,    // answer with SetTranslated or SetTranslateStatus
  OpenTextWindow,
  OpenTranslateWindow,
  CopyText,               // TextToCopy()
  TranslateText,          // TextToCopy(), after closing
  BeginText,              // show an input at TextOrigin(), answer with AddText
  EndText,                // take over what was typed, if an input is open
  SizesChanged,           // remember MosaicSide() and LineWidth()
  Beep,
};

// The screenshot overlay without its window: selection, tools, annotations, bars
// and the two modes that work on the text of the picture. Coordinates are pixels
// of the captured screen from its top left corner.
class OverlayModel {
 public:
  struct Config {
    double width = 0.0;
    double height = 0.0;
    double scale = 1.0;
    CaptureMode mode = CaptureMode::Screenshot;
    double mosaic_side = 48.0;  // 96-dpi units, as is line_width
    double line_width = 3.5;
    std::vector<std::string> languages;       // short names
    std::vector<std::string> language_tips;   // full names
    int language = 0;
    // Width of a text in 96-dpi units, for a font of so many units. Translations
    // are often longer than the Chinese texts the bars were laid out for.
    std::function<double(const std::string& text, double font, bool bold)> measure;
    // Average color of a part of the picture.
    std::function<Color(const Rect&)> sample;
  };
  explicit OverlayModel(Config config);

  using Effects = std::vector<Effect>;
  Effects MouseDown(Point p, int clicks = 1, bool shift = false);
  Effects MouseMove(Point p);
  Effects MouseUp(Point p);
  Effects RightClick();
  // Notches away from the user are positive. True if the size changed; call
  // SizeChosen a moment after the last one.
  bool Wheel(double notches);
  Effects SizeChosen();
  Effects Escape() { return {Effect::Close}; }
  Effects Enter();        // also Ctrl+C
  Effects SelectScreen();  // Space
  Effects Undo();
  Effects SaveKey();
  void SelectAllText();

  // Answers. `request` is what Request() was when the effect was reported; late
  // ones are ignored.
  uint64_t Request() const { return request_; }
  void SetText(uint64_t request, std::vector<OcrBlock> lines, const std::string& error);
  Effects SetParagraphs(uint64_t request, const std::string& error);
  void SetTranslated(uint64_t request, const std::string& status);
  void SetTranslateStatus(uint64_t request, const std::string& status);
  Effects SetLanguage(int index);
  void AddText(const std::string& text);

  // State for drawing.
  bool HasSelection() const { return has_selection_; }
  const Rect& Selection() const { return selection_; }
  bool Editing() const { return has_bars_; }
  Point Cursor() const { return cursor_; }
  Tool ActiveTool() const { return tool_; }
  Color ActiveColor() const { return kPalette[color_]; }
  double Scale() const { return config_.scale; }
  double MosaicSide() const { return config_.mosaic_side; }
  double LineWidth() const { return config_.line_width; }
  double SliderPosition() const;
  int Language() const { return config_.language; }
  bool ShowsSizeSample() const { return shows_sample_; }
  bool ShowsBrush() const;
  bool ShowsMagnifier() const { return !has_bars_ && drag_ != Drag::Draw; }
  const std::vector<Annotation>& Annotations() const { return annotations_; }
  const Annotation* Draft() const { return has_draft_ ? &draft_ : nullptr; }
  // Only the mosaics, for reading the text: what is covered must not be read.
  std::vector<Annotation> Covers() const;
  bool Translating() const { return translating_; }
  // Not while the selection is being changed: the result belongs to the old one.
  bool ShowsTranslation() const { return translating_ && translated_ && !Reshaping(); }
  bool Extracting() const { return extracting_; }
  const ImageText& Text() const { return text_; }
  const TextSelection& SelectedText() const { return text_selection_; }
  bool HasText() const { return extracting_ && !text_.Empty(); }
  std::string TextToCopy() const;
  Point TextOrigin() const { return text_origin_; }
  std::vector<Bar> Bars() const;
  const BarItem* Hovered() const { return hovered_ ? &hover_item_ : nullptr; }
  Rect SliderTrack(const BarItem& slider) const;

  enum class Pointer { Cross, Arrow, Hand, Text, Move, SizeNS, SizeWE, SizeNWSE, SizeNESW };
  Pointer PointerAt(Point p) const;

  static constexpr Color kPalette[6] = {0xFFF04545, 0xFFF59E0B, 0xFF268FFA,
                                        0xFF22C55E, 0xFF1F1F1F, 0xFFFFFFFF};

 private:
  enum class Drag {
    None, New, Move, NW, N, NE, W, E, SW, S, SE, Draw, Slider, Text,
  };

  double U(double units) const { return units * config_.scale; }
  // Units a text needs, at least `units`.
  double TextWidth(const std::string& text, double font, bool bold, double units) const;
  Rect Screen() const { return {0.0, 0.0, config_.width, config_.height}; }
  Drag HitSelection(Point p) const;
  const BarItem* HitBars(Point p, const std::vector<Bar>& bars) const;
  Effects Press(const BarItem& item, Point p);
  Effects Finish(Effect effect);
  Effects StartMode();
  bool Reshaping() const { return drag_ >= Drag::New && drag_ <= Drag::SE; }
  Effects SetTranslating(bool on);
  Effects SetExtracting(bool on);
  Effects Recognize();
  void SetSlider(double position);
  void SelectText(Point p, int clicks, bool shift);
  Point OnText(Point p) const;
  void Stroke(Point from, Point to);
  bool TextUnder(Point p) const;
  bool HasSize() const { return tool_ != Tool::None && tool_ != Tool::Text; }

  Config config_;
  CaptureMode mode_;
  bool has_selection_ = false;
  bool has_bars_ = false;
  Rect selection_;
  Point cursor_;
  Drag drag_ = Drag::None;
  Point drag_start_;
  Rect drag_rect_;

  Tool tool_ = Tool::None;
  int color_ = 0;
  bool shows_sample_ = false;
  double slider_ = 0.0;  // exact position; the sizes are rounded
  std::vector<Annotation> annotations_;
  Annotation draft_;
  bool has_draft_ = false;
  Point text_origin_;

  // What a new selection replaces; a click without a drag brings it back.
  bool replaces_ = false;
  Rect replaced_rect_;
  std::vector<Annotation> replaced_annotations_;
  Tool replaced_tool_ = Tool::None;

  uint64_t request_ = 0;
  bool translating_ = false;
  bool translated_ = false;
  bool translate_pending_ = false;
  bool has_paragraphs_ = false;
  bool extracting_ = false;
  std::string status_;
  ImageText text_;
  TextSelection text_selection_;

  bool hovered_ = false;
  BarItem hover_item_;
  mutable std::map<std::string, double> widths_;  // measured; the bars are asked for all the time
};

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_OVERLAY_MODEL_H_

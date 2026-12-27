#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_TEXT_REPLACE_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_TEXT_REPLACE_H_

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "features/capture/capture_geometry.h"
#include "features/capture/ocr_layout.h"

namespace crossdesk {
namespace capture {

// Four bytes per pixel without gaps between the rows, the top row first.
struct PixelView {
  const uint8_t* pixels = nullptr;
  int width = 0;
  int height = 0;
  bool blue_first = false;
};

struct TextSize {
  double w = 0.0;
  double h = 0.0;
};
// Size of a text in a font. Wraps at `max_width` unless that is 0.
using MeasureText =
    std::function<TextSize(const std::string& text, double font_size, double max_width)>;

// A translation to draw over the original: fill `box` with the background, then
// draw the text wrapped and centered vertically, `pad` away from the left and
// right edge.
struct TextPlacement {
  Rect box;
  double pad = 0.0;
  std::string text;
  double text_h = 0.0;
  double font_size = 0.0;
  Color background = 0;
  Color color = 0;
};

// Finds place, size and colors for each translation, using the colors around and
// inside the original text. Fill all backgrounds before drawing any text, so no
// box covers the text of its neighbour.
std::vector<TextPlacement> PlaceTranslations(const PixelView& picture,
                                             const std::vector<OcrBlock>& blocks,
                                             const std::vector<std::string>& translated,
                                             const MeasureText& measure);

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_TEXT_REPLACE_H_

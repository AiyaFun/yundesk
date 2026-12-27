#include "features/capture/text_replace.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>

namespace crossdesk {
namespace capture {

namespace {

struct Rgb {
  int r = 255, g = 255, b = 255;
  int Distance(const Rgb& o) const {
    return std::abs(r - o.r) + std::abs(g - o.g) + std::abs(b - o.b);
  }
  double Luma() const { return 0.299 * r + 0.587 * g + 0.114 * b; }
  Color Packed() const { return 0xFF000000u | static_cast<Color>(r << 16 | g << 8 | b); }
};

Rgb At(const PixelView& image, int x, int y) {
  const uint8_t* p = image.pixels + (static_cast<size_t>(y) * image.width + x) * 4;
  return image.blue_first ? Rgb{p[2], p[1], p[0]} : Rgb{p[0], p[1], p[2]};
}

struct TextColors {
  Rgb background;
  Rgb text;
};

// Background: the most common color on the rim of the box, where there is no
// text. Text: the average of the pixels inside that differ most from it.
TextColors SampleTextColors(const PixelView& image, int x0, int y0, int x1, int y1) {
  x0 = std::clamp(x0, 0, image.width - 1);
  x1 = std::clamp(x1, x0, image.width - 1);
  y0 = std::clamp(y0, 0, image.height - 1);
  y1 = std::clamp(y1, y0, image.height - 1);
  const auto at = [&](int x, int y) { return At(image, x, y); };
  struct Bin { int n = 0, r = 0, g = 0, b = 0; };
  std::map<int, Bin> bins;
  const auto add = [&](const Rgb& c) {
    Bin& bin = bins[(c.r >> 4) << 8 | (c.g >> 4) << 4 | (c.b >> 4)];
    ++bin.n; bin.r += c.r; bin.g += c.g; bin.b += c.b;
  };
  for (int x = x0; x <= x1; ++x) { add(at(x, y0)); add(at(x, y1)); }
  for (int y = y0; y <= y1; ++y) { add(at(x0, y)); add(at(x1, y)); }
  const Bin* common = nullptr;
  for (const auto& [key, bin] : bins) {
    (void)key;
    if (!common || bin.n > common->n) common = &bin;
  }
  TextColors colors;
  colors.background = {common->r / common->n, common->g / common->n, common->b / common->n};

  const int step = std::max(1, (y1 - y0) / 60);
  int farthest = 0;
  for (int y = y0; y <= y1; y += step)
    for (int x = x0; x <= x1; x += step)
      farthest = std::max(farthest, at(x, y).Distance(colors.background));
  long n = 0, r = 0, g = 0, b = 0;
  for (int y = y0; y <= y1; y += step) {
    for (int x = x0; x <= x1; x += step) {
      const Rgb c = at(x, y);
      if (c.Distance(colors.background) < farthest * 0.75) continue;
      ++n; r += c.r; g += c.g; b += c.b;
    }
  }
  if (n > 0) colors.text = {int(r / n), int(g / n), int(b / n)};
  // Anti-aliased thin text comes out too pale; never paint something unreadable.
  if (std::abs(colors.text.Luma() - colors.background.Luma()) < 70.0) {
    colors.text = colors.background.Luma() > 140.0 ? Rgb{25, 28, 35} : Rgb{255, 255, 255};
  }
  return colors;
}

// First column right of `x` whose pixels are not plain background any more: the
// edge of a button, an icon, other text.
int FreeSpaceEnd(const PixelView& image, int x, int y0, int y1, const Rgb& background) {
  y0 = std::clamp(y0, 0, image.height - 1);
  y1 = std::clamp(y1, y0, image.height - 1);
  for (x = std::max(x, 0); x < image.width; ++x) {
    for (int y = y0; y <= y1; ++y) {
      if (At(image, x, y).Distance(background) > 40) return x;
    }
  }
  return image.width;
}

}  // namespace

std::vector<TextPlacement> PlaceTranslations(const PixelView& picture,
                                             const std::vector<OcrBlock>& blocks,
                                             const std::vector<std::string>& translated,
                                             const MeasureText& measure) {
  std::vector<TextPlacement> items;
  if (!picture.pixels || picture.width <= 0 || picture.height <= 0) return items;
  const double w = picture.width;
  const double h = picture.height;
  const size_t count = std::min(blocks.size(), translated.size());
  for (size_t i = 0; i < count; ++i) {
    const OcrBlock& b = blocks[i];
    if (translated[i].empty() || b.w <= 0.0 || b.h <= 0.0) continue;
    const int lines = std::max(1, b.lines);
    const double line_h = b.h * h / lines;
    const double pad = std::max(2.0, std::round(line_h * 0.12));
    const double left = std::max(0.0, b.x * w - pad);
    const double top = std::max(0.0, b.y * h - pad);
    const double right = std::min(w, (b.x + b.w) * w + pad);
    const double bottom = std::min(h, (b.y + b.h) * h + pad);
    if (right <= left || bottom <= top) continue;

    const TextColors colors =
        SampleTextColors(picture, static_cast<int>(left), static_cast<int>(top),
                         static_cast<int>(right) - 1, static_cast<int>(bottom) - 1);
    // A longer translation may use the empty space on the right.
    const double free_end = FreeSpaceEnd(picture, static_cast<int>(right), static_cast<int>(top),
                                         static_cast<int>(bottom) - 1, colors.background);
    const double limit =
        std::max(right, std::min(free_end - 2.0 * pad, left + (right - left) * 2.5)) - left;

    // Start at the original size and shrink until it fits. One line stays one line
    // as long as it is readable; only then may it wrap.
    const double height = bottom - top;
    const double smallest = std::max(8.0, line_h * 0.45);
    TextPlacement item;
    double width = right - left;
    for (item.font_size = std::max(smallest, line_h * 0.88);; item.font_size *= 0.94) {
      const double natural =
          std::ceil(measure(translated[i], item.font_size, 0.0).w) + 2.0 * pad + 1.0;
      width = std::min(std::max(natural, right - left), limit);
      item.text_h = measure(translated[i], item.font_size, width - 2.0 * pad).h;
      const bool fits = lines == 1 ? natural <= limit : item.text_h <= height;
      if (fits || item.font_size * 0.94 < smallest) break;
    }
    // Still too tall at the smallest size: grow downwards rather than cut it off.
    // A single line only needs its glyphs covered, not the font's full leading.
    const bool one_line = lines == 1 && item.text_h < line_h * 1.7;
    const double box_h =
        one_line ? height : std::min(std::max(height, std::ceil(item.text_h)), h - top);
    item.box = {left, top, width, box_h};
    item.pad = pad;
    item.text = translated[i];
    item.background = colors.background.Packed();
    item.color = colors.text.Packed();
    items.push_back(std::move(item));
  }
  return items;
}

}  // namespace capture
}  // namespace crossdesk

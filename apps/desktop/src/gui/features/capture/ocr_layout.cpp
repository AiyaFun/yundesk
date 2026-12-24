#include "features/capture/ocr_layout.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace crossdesk {
namespace capture {

std::string ArrangeOcrBlocks(std::vector<OcrBlock>& blocks) {
  auto center = [](const OcrBlock& b) { return b.y + b.h / 2.0; };
  std::stable_sort(blocks.begin(), blocks.end(),
                   [&](const OcrBlock& a, const OcrBlock& b) {
                     return center(a) < center(b);
                   });

  // Rows are split first and ordered by x afterwards. A single comparator with
  // a "same line" tolerance is not a strict weak ordering, which std::sort
  // requires.
  std::string text;
  for (size_t begin = 0; begin < blocks.size();) {
    const double row_center = center(blocks[begin]);
    const double row_height = blocks[begin].h;
    size_t end = begin + 1;
    while (end < blocks.size() &&
           center(blocks[end]) - row_center <
               0.5 * std::min(row_height, blocks[end].h)) {
      ++end;
    }
    std::stable_sort(blocks.begin() + begin, blocks.begin() + end,
                     [](const OcrBlock& a, const OcrBlock& b) { return a.x < b.x; });
    if (begin > 0) text += "\n";
    for (size_t i = begin; i < end; ++i) {
      if (i > begin) text += " ";
      text += blocks[i].text;
    }
    begin = end;
  }
  return text;
}

}  // namespace capture
}  // namespace crossdesk

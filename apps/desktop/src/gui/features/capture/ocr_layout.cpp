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

namespace {

bool IsAsciiLetter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

// Appends the next line of a paragraph. Words need a space, Chinese and Japanese
// do not, and a word split with a hyphen is put back together.
void AppendLine(std::string& text, const std::string& line) {
  if (text.empty() || line.empty()) {
    text += line;
    return;
  }
  const bool hyphenated = text.size() >= 2 && text.back() == '-' &&
                          IsAsciiLetter(text[text.size() - 2]) && line[0] >= 'a' &&
                          line[0] <= 'z';
  if (hyphenated) {
    text.pop_back();
  } else if (static_cast<unsigned char>(text.back()) < 0x80 ||
             static_cast<unsigned char>(line[0]) < 0x80) {
    text += ' ';
  }
  text += line;
}

}  // namespace

std::vector<OcrBlock> MergeParagraphs(const std::vector<OcrBlock>& blocks, double aspect) {
  std::vector<OcrBlock> result;
  if (aspect <= 0.0) aspect = 1.0;
  // Last line of each paragraph in `result`; widths below are in line heights.
  std::vector<OcrBlock> last;
  for (const auto& block : blocks) {
    size_t target = result.size();
    for (size_t i = result.size(); i-- > 0;) {
      const OcrBlock& prev = last[i];
      const double height = std::min(prev.h, block.h);
      if (height <= 0.0) continue;
      const auto in_lines = [&](double x) { return x * aspect / height; };
      const double gap = (block.y - (prev.y + prev.h)) / height;
      const bool same_size = std::max(prev.h, block.h) <= height * 1.35;
      const bool next_line = gap > -0.4 && gap < 0.9;
      const bool aligned = std::abs(in_lines(block.x - result[i].x)) < 1.0;
      // Running text wraps at the right edge: the line above is long and reaches
      // about as far as this one.
      const bool wrapped = in_lines(prev.w) >= 10.0 &&
                           in_lines((block.x + block.w) - (prev.x + prev.w)) < 3.0;
      if (same_size && next_line && aligned && wrapped) {
        target = i;
        break;
      }
    }
    if (target == result.size()) {
      result.push_back(block);
      last.push_back(block);
      continue;
    }
    OcrBlock& merged = result[target];
    const double right = std::max(merged.x + merged.w, block.x + block.w);
    const double bottom = std::max(merged.y + merged.h, block.y + block.h);
    merged.x = std::min(merged.x, block.x);
    merged.w = right - merged.x;
    merged.h = bottom - merged.y;
    merged.lines += block.lines;
    AppendLine(merged.text, block.text);
    last[target] = block;
  }
  return result;
}

}  // namespace capture
}  // namespace crossdesk

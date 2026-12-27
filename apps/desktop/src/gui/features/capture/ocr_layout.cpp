#include "features/capture/ocr_layout.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace crossdesk {
namespace capture {

namespace {

// Usual width of a character, relative to a Chinese one.
double CharacterWeight(const std::string& c) {
  if (c.empty()) return 0.0;
  if (static_cast<unsigned char>(c[0]) >= 0xE0) return 1.0;  // CJK and other wide scripts
  if (c.size() > 1) return 0.55;                             // accented Latin, Cyrillic, ...
  if (std::string(" .,:;'|!iIljft()[]`").find(c[0]) != std::string::npos) return 0.3;
  if (std::string("mwMW@%").find(c[0]) != std::string::npos) return 0.85;
  if (c[0] >= 'A' && c[0] <= 'Z') return 0.66;
  return 0.54;
}

}  // namespace

void SpreadCharacters(std::vector<OcrCharacter>& characters, double x, double w) {
  const auto known = [&](size_t i) { return characters[i].w > 0.0; };
  double left = x;
  for (size_t begin = 0; begin < characters.size();) {
    size_t end = begin + 1;
    double right = 0.0;
    if (known(begin)) {
      const double box_x = characters[begin].x;
      const double box_w = characters[begin].w;
      while (end < characters.size() && known(end) &&
             std::abs(characters[end].x - box_x) < 1e-6 &&
             std::abs(characters[end].w - box_w) < 1e-6) {
        ++end;
      }
      left = std::max(left, box_x);
      right = box_x + box_w;
    } else {
      while (end < characters.size() && !known(end)) ++end;
      right = end < characters.size() ? characters[end].x : x + w;
    }
    right = std::max(left, std::min(right, x + w));
    double total = 0.0;
    for (size_t i = begin; i < end; ++i) total += CharacterWeight(characters[i].text);
    const double width = right - left;
    for (size_t i = begin; i < end; ++i) {
      const double share =
          total > 0.0 ? CharacterWeight(characters[i].text) / total : 1.0 / (end - begin);
      characters[i].x = left;
      characters[i].w = width * share;
      left += characters[i].w;
    }
    left = right;
    begin = end;
  }
}

namespace {

// Chinese and Japanese characters and their punctuation, but not Hangul: Korean
// separates words with spaces.
bool WrittenWithoutSpaces(const std::string& text, bool last) {
  size_t i = 0;
  if (last) {
    i = text.size() - 1;
    while (i > 0 && (static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) --i;
  }
  if (i + 2 >= text.size()) return false;
  const unsigned char a = static_cast<unsigned char>(text[i]);
  const unsigned char b = static_cast<unsigned char>(text[i + 1]);
  if (a >= 0xF0) return true;                                   // rare Chinese characters
  if (a == 0xE3) return true;                                   // punctuation, kana
  if (a >= 0xE4 && a <= 0xE9) return true;                      // Chinese characters
  if (a == 0xEF) return b >= 0xBC;                              // full-width forms
  return false;
}

}  // namespace

OcrBlock JoinWords(const std::vector<OcrBlock>& words) {
  OcrBlock line;
  double right = 0.0;
  double bottom = 0.0;
  for (const OcrBlock& word : words) {
    if (word.text.empty()) continue;
    const bool first = line.text.empty();
    if (!first && !WrittenWithoutSpaces(line.text, true) && !WrittenWithoutSpaces(word.text, false)) {
      line.text += ' ';
      line.characters.push_back({" ", 0.0, 0.0});
    }
    line.text += word.text;
    for (size_t i = 0; i < word.text.size();) {
      size_t end = i + 1;
      while (end < word.text.size() && (static_cast<unsigned char>(word.text[end]) & 0xC0) == 0x80) ++end;
      line.characters.push_back({word.text.substr(i, end - i), word.x, word.w});
      i = end;
    }
    line.x = first ? word.x : std::min(line.x, word.x);
    line.y = first ? word.y : std::min(line.y, word.y);
    right = first ? word.x + word.w : std::max(right, word.x + word.w);
    bottom = first ? word.y + word.h : std::max(bottom, word.y + word.h);
  }
  line.w = right - line.x;
  line.h = bottom - line.y;
  SpreadCharacters(line.characters, line.x, line.w);
  return line;
}

static constexpr int kOverlap = 160;  // taller than any line of running text

std::vector<OcrTile> SplitForOcr(int width, int height) {
  if (width <= 0 || height <= 0) return {};
  if (height <= 2400 || height <= width * 2) return {{0, height, 0, height}};
  const int own = std::clamp(width * 6 / 5, 1000, 2400);
  const int count = std::max(1, (height + own / 2) / own);
  std::vector<OcrTile> tiles;
  for (int i = 0; i < count; ++i) {
    OcrTile tile;
    tile.own_top = static_cast<int>(static_cast<long long>(height) * i / count);
    tile.own_bottom = static_cast<int>(static_cast<long long>(height) * (i + 1) / count);
    tile.top = std::max(0, tile.own_top - kOverlap);
    tile.height = std::min(height, tile.own_bottom + kOverlap) - tile.top;
    tiles.push_back(tile);
  }
  return tiles;
}

std::vector<PixelArea> FindUnreadText(const uint8_t* rgba, int width, int height,
                                      const std::vector<OcrBlock>& found, size_t limit, int edge) {
  // Letters are made of upright edges close together. Counted in small squares.
  constexpr int kCell = 8;
  constexpr int kEdges = 5;      // in a square with text
  constexpr int kGap = 3;        // squares between words
  constexpr int kShortest = 5;   // squares in a row
  constexpr int kTallest = 600;  // pixels of an area
  constexpr int kMargin = 14;
  const int columns = width / kCell;
  const int rows = height / kCell;
  if (!rgba || columns < kShortest || rows < 1) return {};

  std::vector<uint8_t> text(static_cast<size_t>(columns) * rows, 0);
  size_t all = 0;
  for (int row = 0; row < rows; ++row) {
    std::vector<int> edges(static_cast<size_t>(columns), 0);
    for (int y = row * kCell; y < (row + 1) * kCell; ++y) {
      const uint8_t* px = rgba + static_cast<size_t>(y) * width * 4;
      int before = (px[0] + 2 * px[1] + px[2]) / 4;
      for (int x = 1; x < columns * kCell; ++x) {
        const uint8_t* p = px + static_cast<size_t>(x) * 4;
        const int light = (p[0] + 2 * p[1] + p[2]) / 4;
        if (std::abs(light - before) > edge) ++edges[static_cast<size_t>(x / kCell)];
        before = light;
      }
    }
    for (int column = 0; column < columns; ++column) {
      if (edges[static_cast<size_t>(column)] < kEdges) continue;
      text[static_cast<size_t>(row) * columns + column] = 1;
      ++all;
    }
  }
  for (const OcrBlock& line : found) {
    const double grow = line.h * height * 0.25;
    const int top = std::max(0, static_cast<int>((line.y * height - grow) / kCell));
    const int bottom = std::min(rows - 1, static_cast<int>(((line.y + line.h) * height + grow) / kCell));
    const int left = std::max(0, static_cast<int>(line.x * width / kCell) - 1);
    const int right = std::min(columns - 1, static_cast<int>((line.x + line.w) * width / kCell) + 1);
    for (int row = top; row <= bottom; ++row) {
      for (int column = left; column <= right; ++column) text[static_cast<size_t>(row) * columns + column] = 0;
    }
  }

  // Runs of such squares are pieces of lines; pieces below each other belong together.
  struct Area {
    int left, top, right, bottom;  // squares, inclusive
    size_t cells;
  };
  std::vector<Area> areas;
  for (int row = 0; row < rows; ++row) {
    for (int column = 0; column < columns;) {
      if (!text[static_cast<size_t>(row) * columns + column]) {
        ++column;
        continue;
      }
      const int begin = column;
      int end = column;
      size_t cells = 0;
      for (; column < columns && column - end <= kGap; ++column) {
        if (!text[static_cast<size_t>(row) * columns + column]) continue;
        end = column;
        ++cells;
      }
      if (end - begin + 1 < kShortest) continue;
      Area* home = nullptr;
      for (Area& area : areas) {
        // Up to about one line of distance, so that a paragraph becomes one area.
        const int shared = std::min(end, area.right) - std::max(begin, area.left) + 1;
        const bool close = row - area.bottom <= 5 && (row - area.top + 1) * kCell <= kTallest;
        if (close && shared * 3 >= std::min(end - begin, area.right - area.left) + 1) {
          home = &area;
          break;
        }
      }
      if (!home) {
        areas.push_back({begin, row, end, row, 0});
        home = &areas.back();
      }
      home->left = std::min(home->left, begin);
      home->right = std::max(home->right, end);
      home->bottom = row;
      home->cells += cells;
    }
  }
  // Icons and the edges of pictures leave a little everywhere.
  const size_t worth = std::max<size_t>(8, found.empty() ? 0 : all / 100);
  areas.erase(std::remove_if(areas.begin(), areas.end(), [&](const Area& area) { return area.cells < worth; }),
              areas.end());
  std::stable_sort(areas.begin(), areas.end(), [](const Area& a, const Area& b) { return a.cells > b.cells; });
  if (areas.size() > limit) areas.erase(areas.begin() + static_cast<long>(limit), areas.end());

  std::vector<PixelArea> result;
  for (const Area& area : areas) {
    const int left = std::max(0, area.left * kCell - kMargin);
    const int top = std::max(0, area.top * kCell - kMargin);
    const int right = std::min(width, (area.right + 1) * kCell + kMargin);
    const int bottom = std::min(height, (area.bottom + 1) * kCell + kMargin);
    result.push_back({left, top, right - left, bottom - top});
  }
  return result;
}

double LetterHeight(const uint8_t* rgba, int width, int height) {
  // In a narrow strip the rows of a line have upright edges and those between two lines
  // have none. Strips, because columns beside each other have their lines elsewhere.
  constexpr int kStrip = 96;
  constexpr int kEdges = 4;     // in a row that belongs to letters
  constexpr int kLowest = 5;    // a line under a word, or a border
  constexpr int kHighest = 90;  // a picture
  if (!rgba || width < 16 || height < kLowest) return 0.0;
  const int strips = std::max(1, width / kStrip);
  std::vector<int> begin(static_cast<size_t>(strips), -1);
  std::vector<size_t> heights(kHighest + 1, 0);
  size_t lines = 0;
  for (int y = 0; y <= height; ++y) {
    const uint8_t* px = y < height ? rgba + static_cast<size_t>(y) * width * 4 : nullptr;
    for (int strip = 0; strip < strips; ++strip) {
      const int left = static_cast<int>(static_cast<long long>(width) * strip / strips);
      const int right = static_cast<int>(static_cast<long long>(width) * (strip + 1) / strips);
      int edges = 0;
      for (int x = left + 1; px && x < right && edges < kEdges; ++x) {
        const uint8_t* p = px + static_cast<size_t>(x) * 4;
        edges += std::abs((p[0] + 2 * p[1] + p[2]) - (p[-4] + 2 * p[-3] + p[-2])) > kClearEdge * 4;
      }
      int& from = begin[static_cast<size_t>(strip)];
      if (edges >= kEdges) {
        if (from < 0) from = y;
        continue;
      }
      const int run = from < 0 ? 0 : y - from;
      from = -1;
      if (run < kLowest || run > kHighest) continue;
      ++heights[static_cast<size_t>(run)];
      ++lines;
    }
  }
  if (lines < 4) return 0.0;
  size_t seen = 0;
  for (size_t run = 0; run < heights.size(); ++run) {
    seen += heights[run];
    if (seen * 2 >= lines) return static_cast<double>(run);
  }
  return 0.0;
}

void AddNewLines(std::vector<OcrBlock>& found, std::vector<OcrBlock> more) {
  const size_t known = found.size();
  for (OcrBlock& line : more) {
    bool is_new = true;
    for (size_t i = 0; i < known && is_new; ++i) {
      const OcrBlock& old = found[i];
      const double height = std::min(line.y + line.h, old.y + old.h) - std::max(line.y, old.y);
      const double width = std::min(line.x + line.w, old.x + old.w) - std::max(line.x, old.x);
      is_new = height * 2.0 < std::min(line.h, old.h) || width * 3.0 < std::min(line.w, old.w);
    }
    if (is_new) found.push_back(std::move(line));
  }
}

void ReplaceLines(std::vector<OcrBlock>& found, std::vector<OcrBlock> better) {
  const auto replaced = [&](const OcrBlock& old) {
    return std::any_of(better.begin(), better.end(), [&](const OcrBlock& line) {
      const double height = std::min(line.y + line.h, old.y + old.h) - std::max(line.y, old.y);
      const double width = std::min(line.x + line.w, old.x + old.w) - std::max(line.x, old.x);
      return height * 2.5 >= std::min(line.h, old.h) && width * 2.0 >= std::min(line.w, old.w);
    });
  };
  found.erase(std::remove_if(found.begin(), found.end(), replaced), found.end());
  for (OcrBlock& line : better) found.push_back(std::move(line));
}

bool TooSmallToTrust(const std::vector<OcrBlock>& found, int height, int side) {
  if (found.empty() || side <= 0) return false;
  std::vector<double> heights;
  for (const OcrBlock& line : found) heights.push_back(line.h * height);
  const auto middle = heights.begin() + static_cast<long>(heights.size() / 2);
  std::nth_element(heights.begin(), middle, heights.end());
  // Measured: 0.0087 and less were bad, 0.0117 and more were good.
  return *middle < 0.0100 * side;
}

bool TooSmallToTry(double letter_height, int side) {
  // Measured on the same pages as above: 0.0070 and less were bad, 0.0086 and more were
  // good and take longer in pieces. Lower than there, as this is the height of the letters
  // and not of the line.
  return letter_height > 0.0 && letter_height < 0.0078 * side;
}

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

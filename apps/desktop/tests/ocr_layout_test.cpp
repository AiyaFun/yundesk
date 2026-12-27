// Release builds define NDEBUG; the checks below must run regardless.
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <iostream>
#include <string>
#include <vector>

#include "features/capture/ocr_layout.h"

using crossdesk::capture::ArrangeOcrBlocks;
using crossdesk::capture::MergeParagraphs;
using crossdesk::capture::AddNewLines;
using crossdesk::capture::FindUnreadText;
using crossdesk::capture::OcrBlock;
using crossdesk::capture::PixelArea;
using crossdesk::capture::ReplaceLines;
using crossdesk::capture::LetterHeight;
using crossdesk::capture::TooSmallToTrust;
using crossdesk::capture::TooSmallToTry;

namespace {

// A tall capture: lines are 1% of the height apart. A fixed 1.5% tolerance
// merged neighbouring lines and ordered them by x.
void TestDenseLinesStaySeparate() {
  std::vector<OcrBlock> blocks;
  for (int i = 59; i >= 0; --i) {
    blocks.push_back({"L" + std::to_string(i), 0.5 - 0.005 * i, 0.01 * i, 0.3, 0.008});
  }
  const std::string text = ArrangeOcrBlocks(blocks);
  std::string expected;
  for (int i = 0; i < 60; ++i) {
    assert(blocks[i].text == "L" + std::to_string(i));
    expected += (i ? "\nL" : "L") + std::to_string(i);
  }
  assert(text == expected);
}

// A short capture: two pieces of one line whose boxes differ by a few pixels.
void TestSameLineIsJoined() {
  std::vector<OcrBlock> blocks = {
      {"World", 0.5, 0.10, 0.3, 0.30}, {"Hello", 0.1, 0.13, 0.3, 0.28},
      {"Next", 0.1, 0.60, 0.3, 0.30}};
  assert(ArrangeOcrBlocks(blocks) == "Hello World\nNext");
}

void TestEdgeCases() {
  std::vector<OcrBlock> none;
  assert(ArrangeOcrBlocks(none).empty());
  std::vector<OcrBlock> flat = {{"b", 0.5, 0.2, 0.1, 0.0}, {"a", 0.1, 0.2, 0.1, 0.0}};
  ArrangeOcrBlocks(flat);  // zero-height boxes must terminate
  assert(flat.size() == 2);
}

// Two columns of running text next to each other, 1000 x 500 pixels.
void TestParagraphsAreMergedPerColumn() {
  std::vector<OcrBlock> blocks = {
      {"The quick brown fox jumps", 0.05, 0.10, 0.40, 0.04},
      {"Right column starts here and", 0.55, 0.10, 0.40, 0.04},
      {"over the lazy dog and exam-", 0.05, 0.16, 0.41, 0.04},
      {"ends here.", 0.55, 0.16, 0.15, 0.04},
      {"ple text.", 0.05, 0.22, 0.12, 0.04},
      {"A new paragraph after a gap", 0.05, 0.36, 0.40, 0.04}};
  const auto merged = MergeParagraphs(blocks, 2.0);
  assert(merged.size() == 3);
  assert(merged[0].text ==
         "The quick brown fox jumps over the lazy dog and example text.");
  assert(merged[0].lines == 3);
  assert(merged[0].h > 0.15 && merged[0].h < 0.17);
  assert(merged[1].text == "Right column starts here and ends here.");
  assert(merged[2].lines == 1);
}

void TestChineseLinesJoinWithoutSpace() {
  std::vector<OcrBlock> blocks = {{"今天天气很好我们一起去公园散步", 0.05, 0.10, 0.60, 0.04},
                                  {"然后回家吃饭", 0.05, 0.16, 0.24, 0.04}};
  const auto merged = MergeParagraphs(blocks, 1.0);
  assert(merged.size() == 1);
  assert(merged[0].text == "今天天气很好我们一起去公园散步然后回家吃饭");
}

// Menu entries, a heading above body text and table cells are not paragraphs.
void TestInterfaceTextStaysSeparate() {
  std::vector<OcrBlock> menu = {{"New File", 0.05, 0.10, 0.10, 0.04},
                                {"Open", 0.05, 0.16, 0.06, 0.04},
                                {"Save As", 0.05, 0.22, 0.09, 0.04}};
  assert(MergeParagraphs(menu, 1.0).size() == 3);
  std::vector<OcrBlock> heading = {{"A Large Heading Over Text", 0.05, 0.10, 0.60, 0.08},
                                   {"body text below the heading", 0.05, 0.20, 0.50, 0.04}};
  assert(MergeParagraphs(heading, 1.0).size() == 2);
  std::vector<OcrBlock> short_then_long = {
      {"Settings", 0.05, 0.10, 0.12, 0.04},
      {"Choose how the application behaves", 0.05, 0.16, 0.60, 0.04}};
  assert(MergeParagraphs(short_then_long, 1.0).size() == 2);
  assert(MergeParagraphs({}, 1.0).empty());
}

// A picture with bars that have the upright edges of letters.
struct Drawing {
  int w, h;
  std::vector<uint8_t> rgba;
  Drawing(int width, int height) : w(width), h(height), rgba(static_cast<size_t>(width) * height * 4, 255) {}
  void Line(int x, int y, int length, int size) {
    for (int row = y; row < y + size; ++row) {
      for (int column = x; column < x + length; ++column) {
        const bool space = (column - x) / size % 7 == 6;
        if (space || (column - x) % 5 > 1) continue;
        for (int c = 0; c < 3; ++c) rgba[(static_cast<size_t>(row) * w + column) * 4 + c] = 20;
      }
    }
  }
  OcrBlock Block(int x, int y, int length, int size) const {
    return {"line", x / double(w), y / double(h), length / double(w), size / double(h)};
  }
};

void TestFindsOverlookedText() {
  Drawing page(1000, 1400);
  std::vector<OcrBlock> all;
  for (int y = 40; y < 1300; y += 22) {
    page.Line(60, y, 420, 14);
    all.push_back(page.Block(60, y, 420, 14));
  }
  assert(FindUnreadText(page.rgba.data(), page.w, page.h, all).empty());

  // Nothing read: everything is covered by areas that are not too tall.
  const auto covers = [&](const std::vector<PixelArea>& areas, const OcrBlock& line) {
    return std::any_of(areas.begin(), areas.end(), [&](const PixelArea& a) {
      return a.x <= line.x * page.w && a.y <= line.y * page.h && a.x + a.w >= (line.x + line.w) * page.w &&
             a.y + a.h >= (line.y + line.h) * page.h && a.h <= 640 && a.w <= 480;
    });
  };
  auto areas = FindUnreadText(page.rgba.data(), page.w, page.h, {});
  for (const OcrBlock& line : all) assert(covers(areas, line));
  assert(areas.size() <= 4);

  // Some lines are missing.
  std::vector<OcrBlock> some;
  for (size_t i = 0; i < all.size(); ++i) if (i < 20 || i > 25) some.push_back(all[i]);
  areas = FindUnreadText(page.rgba.data(), page.w, page.h, some);
  assert(areas.size() == 1);
  for (size_t i = 20; i <= 25; ++i) assert(covers(areas, all[i]));

  // Two columns stay apart, and something small is no text.
  Drawing wide(2400, 600);
  for (int y = 40; y < 500; y += 24) { wide.Line(60, y, 500, 14); wide.Line(1500, y, 600, 14); }
  areas = FindUnreadText(wide.rgba.data(), wide.w, wide.h, {});
  assert(areas.size() == 2 && areas[0].w < 700 && areas[1].w < 700);
  Drawing icon(400, 400);
  icon.Line(100, 100, 24, 24);
  assert(FindUnreadText(icon.rgba.data(), icon.w, icon.h, {}).empty());
  assert(FindUnreadText(icon.rgba.data(), 20, 5, {}).empty() && FindUnreadText(nullptr, 100, 100, {}).empty());

  // Lines that are known already are not added twice.
  std::vector<OcrBlock> found = {all[0], all[2]};
  OcrBlock again = all[0];
  again.x += 0.004;
  AddNewLines(found, {again, all[1]});
  assert(found.size() == 3 && found[2].y == all[1].y);
}

void TestSmallTextIsReplaced() {
  // Half as high as it should be, and read wrongly; the enlarged piece knows better.
  std::vector<OcrBlock> found = {{"wrong", 0.02, 0.105, 0.30, 0.005}, {"kept", 0.60, 0.100, 0.20, 0.010},
                                 {"other line", 0.02, 0.130, 0.30, 0.010}};
  ReplaceLines(found, {{"right", 0.02, 0.100, 0.31, 0.010}});
  assert(found.size() == 3 && found[0].text == "kept" && found[1].text == "other line" && found[2].text == "right");
  ReplaceLines(found, {});
  assert(found.size() == 3);

  assert(TooSmallToTrust({{"a", 0, 0, 1, 11.4 / 1440}}, 1440, 2560));
  assert(TooSmallToTrust({{"a", 0, 0, 1, 22.3 / 1440}}, 1440, 2560));
  assert(!TooSmallToTrust({{"a", 0, 0, 1, 14.0 / 900}}, 900, 1200));
  assert(!TooSmallToTrust({}, 900, 1200));
}

void TestLetterHeight() {
  // Letters as upright strokes of two pixels, 12 high, every 20 pixels.
  const int width = 400;
  const int height = 300;
  std::vector<uint8_t> page(static_cast<size_t>(width) * height * 4, 255);
  const auto ink = [&](int x, int y, uint8_t light) {
    for (int c = 0; c < 3; ++c) page[(static_cast<size_t>(y) * width + x) * 4 + c] = light;
  };
  assert(LetterHeight(page.data(), width, height) == 0.0);
  for (int top = 20; top + 12 < height; top += 20)
    for (int y = top; y < top + 12; ++y)
      for (int x = 20; x < 380; ++x) if (x % 6 < 2) ink(x, y, 30);
  assert(LetterHeight(page.data(), width, height) == 12.0);
  // A picture beside the text does not count, whatever is in it.
  for (int y = 0; y < height; ++y)
    for (int x = 300; x < 400; ++x) ink(x, y, x % 4 < 2 ? 0 : 255);
  assert(LetterHeight(page.data(), width, height) == 12.0);
  assert(LetterHeight(nullptr, width, height) == 0.0);
  assert(LetterHeight(page.data(), 3, 3) == 0.0);

  assert(TooSmallToTry(12.0, 2560) && TooSmallToTry(18.0, 2560));
  assert(!TooSmallToTry(12.0, 1400) && !TooSmallToTry(21.0, 2400) && !TooSmallToTry(11.0, 1200) && !TooSmallToTry(0.0, 2560));
}

}  // namespace

int main() {
  TestFindsOverlookedText();
  TestSmallTextIsReplaced();
  TestLetterHeight();
  TestParagraphsAreMergedPerColumn();
  TestChineseLinesJoinWithoutSpace();
  TestInterfaceTextStaysSeparate();
  TestDenseLinesStaySeparate();
  TestSameLineIsJoined();
  TestEdgeCases();
  std::cout << "OCR layout test PASSED!\n";
  return 0;
}

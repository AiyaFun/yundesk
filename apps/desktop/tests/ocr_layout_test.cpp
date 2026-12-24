// Release builds define NDEBUG; the checks below must run regardless.
#undef NDEBUG
#include <cassert>
#include <iostream>
#include <string>
#include <vector>

#include "features/capture/ocr_layout.h"

using crossdesk::capture::ArrangeOcrBlocks;
using crossdesk::capture::MergeParagraphs;
using crossdesk::capture::OcrBlock;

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

}  // namespace

int main() {
  TestParagraphsAreMergedPerColumn();
  TestChineseLinesJoinWithoutSpace();
  TestInterfaceTextStaysSeparate();
  TestDenseLinesStaySeparate();
  TestSameLineIsJoined();
  TestEdgeCases();
  std::cout << "OCR layout test PASSED!\n";
  return 0;
}

// Release builds define NDEBUG; the checks below must run regardless.
#undef NDEBUG
#include <cassert>
#include <iostream>
#include <string>
#include <vector>

#include "features/capture/ocr_layout.h"

using crossdesk::capture::ArrangeOcrBlocks;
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

}  // namespace

int main() {
  TestDenseLinesStaySeparate();
  TestSameLineIsJoined();
  TestEdgeCases();
  std::cout << "OCR layout test PASSED!\n";
  return 0;
}

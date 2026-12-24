#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_OCR_LAYOUT_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_OCR_LAYOUT_H_

#include <string>
#include <vector>

namespace crossdesk {
namespace capture {

struct OcrBlock {
  std::string text;
  // Normalized [0, 1] coordinates in top-left origin space.
  double x = 0.0;
  double y = 0.0;
  double w = 0.0;
  double h = 0.0;
  // More than one after MergeParagraphs; h then covers all of them.
  int lines = 1;
};

// Puts blocks into reading order (rows top to bottom, each row left to right)
// and returns the joined text. Blocks share a row when their vertical centers
// are closer than half a line, so the result does not depend on image height.
std::string ArrangeOcrBlocks(std::vector<OcrBlock>& blocks);

// Joins the lines of running text into one block per paragraph, so sentences are
// translated whole instead of line by line. Menus, buttons and table cells stay
// separate. `aspect` is image width / height. Expects reading order.
std::vector<OcrBlock> MergeParagraphs(const std::vector<OcrBlock>& blocks, double aspect);

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_OCR_LAYOUT_H_

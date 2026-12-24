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
};

// Puts blocks into reading order (rows top to bottom, each row left to right)
// and returns the joined text. Blocks share a row when their vertical centers
// are closer than half a line, so the result does not depend on image height.
std::string ArrangeOcrBlocks(std::vector<OcrBlock>& blocks);

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_OCR_LAYOUT_H_

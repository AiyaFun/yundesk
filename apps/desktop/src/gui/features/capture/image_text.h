#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_IMAGE_TEXT_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_IMAGE_TEXT_H_

#include <cstddef>
#include <string>
#include <vector>

#include "features/capture/ocr_layout.h"

namespace crossdesk {
namespace capture {

// A place between two characters of a recognized line.
struct TextPoint {
  size_t line = 0;
  size_t index = 0;
};
inline bool operator==(const TextPoint& a, const TextPoint& b) {
  return a.line == b.line && a.index == b.index;
}

struct TextSelection {
  TextPoint anchor;
  TextPoint focus;
  bool all = false;
};

struct TextRect {
  double x = 0.0;
  double y = 0.0;
  double w = 0.0;
  double h = 0.0;
};

// The recognized text of a picture as something that can be selected with the
// mouse. Coordinates are those of OcrBlock: 0 to 1 from the top left corner.
class ImageText {
 public:
  ImageText() = default;
  // Lines in reading order, as ArrangeOcrBlocks leaves them.
  explicit ImageText(std::vector<OcrBlock> lines);

  bool Empty() const { return lines_.empty(); }
  const std::vector<OcrBlock>& Lines() const { return lines_; }

  // Whether there is text at this point, with some tolerance around it.
  bool Hits(double x, double y) const;
  // The place closest to a point anywhere on the picture.
  TextPoint Nearest(double x, double y) const;

  // The word at a point: letters and digits, or a run of other writing up to the
  // next space or punctuation. Empty beside the text.
  TextSelection WordAt(double x, double y) const;

  // From one place to the other in reading order. Text in columns beside the two
  // ends is left out, so a column can be selected without its neighbours.
  std::string Text(const TextSelection& selection) const;
  std::vector<TextRect> Rects(const TextSelection& selection) const;
  size_t CharacterCount(const TextSelection& selection) const;

 private:
  struct Piece {
    size_t line;
    size_t begin;
    size_t end;
  };
  std::vector<Piece> Pieces(const TextSelection& selection) const;

  std::vector<OcrBlock> lines_;
};

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_IMAGE_TEXT_H_

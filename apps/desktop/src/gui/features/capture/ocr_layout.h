#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_OCR_LAYOUT_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_OCR_LAYOUT_H_

#include <cstdint>
#include <string>
#include <vector>

namespace crossdesk {
namespace capture {

struct OcrCharacter {
  std::string text;
  // Same coordinates as the block it belongs to.
  double x = 0.0;
  double w = 0.0;
};

struct OcrBlock {
  std::string text;
  // Normalized [0, 1] coordinates in top-left origin space.
  double x = 0.0;
  double y = 0.0;
  double w = 0.0;
  double h = 0.0;
  // More than one after MergeParagraphs; h then covers all of them.
  int lines = 1;
  // Where each character is, for selecting text on the picture. Empty when
  // unknown, and meaningless after MergeParagraphs.
  std::vector<OcrCharacter> characters = {};
};

// Gives every character its own place. The recognizer often reports one box for
// a whole word, or none; such a box is divided by how wide the letters usually
// are. Characters without a box have w <= 0. `x` and `w` are those of the line.
void SpreadCharacters(std::vector<OcrCharacter>& characters, double x, double w);

// Builds a line from words with their boxes, for recognizers that report every
// Chinese character as a word of its own. Spaces are put only where one of the
// neighbours is written with spaces. Empty text for no words.
OcrBlock JoinWords(const std::vector<OcrBlock>& words);

// A part of a tall picture that is recognized on its own, in pixels from the
// top. A line belongs to the part whose [own_top, own_bottom) holds its center;
// the parts overlap so that this one contains all of it.
struct OcrTile {
  int top = 0;
  int height = 0;
  int own_top = 0;
  int own_bottom = 0;
};
// The recognizer scales a picture down to a fixed size, which makes the text of
// a long screenshot unreadable. One tile when the picture is not that tall.
std::vector<OcrTile> SplitForOcr(int width, int height);

// Pixels of a picture.
struct PixelArea {
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;
};
// Where the picture looks like text but nothing was recognized. The recognizer
// overlooks lines, sometimes all of them, on pages with many close lines, and finds
// them in a part of the page. `rgba` has four bytes per pixel without gaps; the order
// of the colors does not matter. At most `limit` areas, the ones with most text first.
// `edge` is how much the letters stand out at least, 0 to 255.
constexpr int kClearEdge = 48;
constexpr int kFaintEdge = 20;
std::vector<PixelArea> FindUnreadText(const uint8_t* rgba, int width, int height,
                                      const std::vector<OcrBlock>& found, size_t limit = 8,
                                      int edge = kClearEdge);
// Usual height of the letters in pixels, without reading them. 0 when nothing in the
// picture looks like lines of text. `rgba` as above.
double LetterHeight(const uint8_t* rgba, int width, int height);
// Adds the lines that are not among `found` already.
void AddNewLines(std::vector<OcrBlock>& found, std::vector<OcrBlock> more);
// Takes over `better` and drops the lines of `found` in the same places.
void ReplaceLines(std::vector<OcrBlock>& found, std::vector<OcrBlock> better);
// Whether the lines are so low, compared with the picture, that the recognizer has seen
// them blurred. It scales large pictures down, then cuts off half of the letters and
// reads something else. `side` is the longer side of what it was given, in pixels.
bool TooSmallToTrust(const std::vector<OcrBlock>& found, int height, int side);
// The same before anything has been recognized, from LetterHeight. Leaves doubtful cases
// to the function above.
bool TooSmallToTry(double letter_height, int side);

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

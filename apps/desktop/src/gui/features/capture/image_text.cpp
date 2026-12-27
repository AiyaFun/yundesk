#include "features/capture/image_text.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace crossdesk {
namespace capture {

namespace {

std::vector<OcrCharacter> SplitUtf8(const std::string& text) {
  std::vector<OcrCharacter> characters;
  for (size_t i = 0; i < text.size();) {
    size_t end = i + 1;
    while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) ++end;
    characters.push_back({text.substr(i, end - i), 0.0, 0.0});
    i = end;
  }
  return characters;
}

bool SameRow(const OcrBlock& a, const OcrBlock& b) {
  return std::abs((a.y + a.h / 2.0) - (b.y + b.h / 2.0)) < 0.5 * std::min(a.h, b.h);
}

}  // namespace

ImageText::ImageText(std::vector<OcrBlock> lines) : lines_(std::move(lines)) {
  lines_.erase(std::remove_if(lines_.begin(), lines_.end(),
                              [](const OcrBlock& line) { return line.text.empty(); }),
               lines_.end());
  for (OcrBlock& line : lines_) {
    if (!line.characters.empty()) continue;
    line.characters = SplitUtf8(line.text);
    SpreadCharacters(line.characters, line.x, line.w);
  }
}

bool ImageText::Hits(double x, double y) const {
  return std::any_of(lines_.begin(), lines_.end(), [&](const OcrBlock& line) {
    const double margin = line.h * 0.25;
    return y >= line.y - margin && y <= line.y + line.h + margin && x >= line.x - margin &&
           x <= line.x + line.w + margin;
  });
}

TextPoint ImageText::Nearest(double x, double y) const {
  TextPoint result;
  double best = 1e9;
  for (size_t i = 0; i < lines_.size(); ++i) {
    const OcrBlock& line = lines_[i];
    const double dx = std::max({0.0, line.x - x, x - (line.x + line.w)});
    const double dy = std::max({0.0, line.y - y, y - (line.y + line.h)});
    // Beside a line means that line, however short it is.
    const double distance = dy > 0.0 ? 10.0 + dy + dx * 0.1 : dx;
    if (distance < best) {
      best = distance;
      result.line = i;
    }
  }
  if (lines_.empty()) return result;
  for (const OcrCharacter& c : lines_[result.line].characters) {
    if (c.x + c.w / 2.0 >= x) break;
    ++result.index;
  }
  return result;
}

namespace {

enum class Kind { Space, Mark, Latin, Other };

Kind KindOf(const std::string& c) {
  if (c.empty() || c == " " || c == "\t" || c == "\xC2\xA0" || c == "\xE3\x80\x80") return Kind::Space;
  const unsigned char b = static_cast<unsigned char>(c[0]);
  if (b < 0x80) {
    const bool word = (b >= '0' && b <= '9') || (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') ||
                      b == '_' || b == '\'';
    return word ? Kind::Latin : Kind::Mark;
  }
  if (b < 0xE0) return Kind::Latin;  // accented Latin, Greek, Cyrillic, ...
  // U+2000-206F and U+3000-303F, and the full-width forms of ASCII punctuation.
  if (c.compare(0, 2, "\xE2\x80") == 0 || c.compare(0, 2, "\xE2\x81") == 0 ||
      c.compare(0, 2, "\xE3\x80") == 0 || c.compare(0, 2, "\xEF\xBC") == 0) {
    return Kind::Mark;
  }
  return Kind::Other;
}

}  // namespace

TextSelection ImageText::WordAt(double x, double y) const {
  if (!Hits(x, y)) return {};
  const size_t line = Nearest(x, y).line;
  const std::vector<OcrCharacter>& characters = lines_[line].characters;
  size_t index = 0;
  while (index + 1 < characters.size() && characters[index + 1].x <= x) ++index;
  const Kind kind = KindOf(characters[index].text);
  size_t begin = index;
  size_t end = index + 1;
  if (kind == Kind::Latin || kind == Kind::Other) {
    while (begin > 0 && KindOf(characters[begin - 1].text) == kind) --begin;
    while (end < characters.size() && KindOf(characters[end].text) == kind) ++end;
  }
  return {{line, begin}, {line, end}};
}

std::vector<ImageText::Piece> ImageText::Pieces(const TextSelection& selection) const {
  std::vector<Piece> pieces;
  if (lines_.empty()) return pieces;
  if (selection.all) {
    for (size_t i = 0; i < lines_.size(); ++i) pieces.push_back({i, 0, lines_[i].characters.size()});
    return pieces;
  }
  TextPoint from = selection.anchor;
  TextPoint to = selection.focus;
  if (to.line < from.line || (to.line == from.line && to.index < from.index)) std::swap(from, to);
  if (to.line >= lines_.size()) return pieces;
  const OcrBlock& first = lines_[from.line];
  const OcrBlock& last = lines_[to.line];
  const double left = std::min(first.x, last.x);
  const double right = std::max(first.x + first.w, last.x + last.w);
  for (size_t i = from.line; i <= to.line; ++i) {
    const OcrBlock& line = lines_[i];
    if (i != from.line && i != to.line && (line.x >= right || line.x + line.w <= left)) continue;
    const size_t begin = i == from.line ? from.index : 0;
    const size_t end = std::min(i == to.line ? to.index : line.characters.size(),
                                line.characters.size());
    if (begin < end) pieces.push_back({i, begin, end});
  }
  return pieces;
}

std::string ImageText::Text(const TextSelection& selection) const {
  std::string text;
  const std::vector<Piece> pieces = Pieces(selection);
  for (size_t i = 0; i < pieces.size(); ++i) {
    const OcrBlock& line = lines_[pieces[i].line];
    if (i > 0) text += SameRow(lines_[pieces[i - 1].line], line) ? " " : "\n";
    for (size_t c = pieces[i].begin; c < pieces[i].end; ++c) text += line.characters[c].text;
  }
  return text;
}

std::vector<TextRect> ImageText::Rects(const TextSelection& selection) const {
  std::vector<TextRect> rects;
  for (const Piece& piece : Pieces(selection)) {
    const OcrBlock& line = lines_[piece.line];
    const OcrCharacter& first = line.characters[piece.begin];
    const OcrCharacter& last = line.characters[piece.end - 1];
    rects.push_back({first.x, line.y, last.x + last.w - first.x, line.h});
  }
  return rects;
}

size_t ImageText::CharacterCount(const TextSelection& selection) const {
  size_t count = 0;
  for (const Piece& piece : Pieces(selection)) count += piece.end - piece.begin;
  return count;
}

}  // namespace capture
}  // namespace crossdesk

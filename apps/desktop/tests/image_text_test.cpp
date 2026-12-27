// Release builds define NDEBUG; the checks below must run regardless.
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

#include "features/capture/image_text.h"
#include "features/capture/trim_range.h"
#include "features/capture/video_plan.h"

using namespace crossdesk::capture;

namespace {

bool Near(double a, double b) { return std::abs(a - b) < 1e-6; }

double Right(const OcrCharacter& c) { return c.x + c.w; }

void TestCharactersFillTheirLine() {
  // No boxes at all: the line is shared out, narrow letters get less.
  std::vector<OcrCharacter> c = {{"W", 0, 0}, {"i", 0, 0}, {"你", 0, 0}};
  SpreadCharacters(c, 0.2, 0.6);
  assert(Near(c[0].x, 0.2) && Near(Right(c[2]), 0.8));
  assert(Near(Right(c[0]), c[1].x) && Near(Right(c[1]), c[2].x));
  assert(c[1].w < c[0].w && c[0].w < c[2].w);

  // One box per word, none for the space between.
  c = {{"a", .1, .2}, {"b", .1, .2}, {" ", 0, 0}, {"c", .4, .1}, {"d", .4, .1}};
  SpreadCharacters(c, 0.1, 0.4);
  assert(Near(c[0].x, .1) && Near(c[1].x, .2) && Near(Right(c[1]), .3));
  assert(Near(c[2].x, .3) && Near(Right(c[2]), .4));
  assert(Near(c[3].x, .4) && Near(Right(c[4]), .5));

  // Separate boxes are kept, and overlapping ones do not run backwards.
  c = {{"a", .1, .12}, {"b", .2, .1}, {"c", .28, .5}};
  SpreadCharacters(c, 0.1, 0.4);
  assert(Near(c[0].w, .12) && c[1].x >= Right(c[0]) - 1e-9 && Right(c[2]) <= 0.5 + 1e-9);
  for (const auto& one : c) assert(one.w >= 0.0);
  std::vector<OcrCharacter> none;
  SpreadCharacters(none, 0, 1);
}

ImageText TwoColumns() {
  std::vector<OcrBlock> lines = {
      {"left one", .05, .10, .30, .04},  {"right one", .55, .10, .30, .04},
      {"left two", .05, .20, .30, .04},  {"right two", .55, .20, .30, .04},
      {"left three", .05, .30, .30, .04}, {"right three", .55, .30, .30, .04}};
  return ImageText(lines);
}

void TestSelectingInOneLine() {
  ImageText text({{"你好世界", .2, .4, .4, .1}});
  const TextPoint a = text.Nearest(.31, .45);  // between the 1st and 2nd character
  const TextPoint b = text.Nearest(.51, .45);
  assert(a.index == 1 && b.index == 3);
  assert(text.Text({a, b}) == "好世");
  assert(text.Text({b, a}) == "好世");  // dragged the other way
  const auto rects = text.Rects({a, b});
  assert(rects.size() == 1 && Near(rects[0].x, .3) && Near(rects[0].w, .2));
  assert(Near(rects[0].y, .4) && Near(rects[0].h, .1));
  assert(text.CharacterCount({a, b}) == 2);
  assert(text.Text({a, a}).empty() && text.Rects({a, a}).empty());
  // Far outside still selects up to the end of the line.
  assert(text.Nearest(.99, .45).index == 4 && text.Nearest(0, .45).index == 0);
  assert(text.Nearest(.99, .99).index == 4 && text.Nearest(0, 0).index == 0);
  assert(text.Hits(.3, .45) && !text.Hits(.8, .45) && !text.Hits(.3, .8));
}

void TestColumnsStayApart() {
  const ImageText text = TwoColumns();
  const TextPoint top = text.Nearest(.05, .12);
  const TextPoint bottom = text.Nearest(.40, .32);
  assert(text.Text({top, bottom}) == "left one\nleft two\nleft three");
  const TextPoint across = text.Nearest(.90, .22);
  assert(text.Text({top, across}) == "left one right one\nleft two right two");
  assert(text.Text({{}, {}, true}) ==
         "left one right one\nleft two right two\nleft three right three");
  assert(text.CharacterCount({{}, {}, true}) == 8 + 9 + 8 + 9 + 10 + 11);
}

// Next to the end of a short line means that line, not the longer one below.
void TestShortLineBesideThePointer() {
  const ImageText text({{"Hi", .05, .10, .04, .04}, {"a much longer line of text", .05, .15, .8, .04}});
  const TextPoint point = text.Nearest(.6, .12);
  assert(point.line == 0 && point.index == 2);
}

void TestEmptyAndOddInput() {
  const ImageText none;
  assert(none.Empty() && !none.Hits(.5, .5));
  assert(none.Text({none.Nearest(.5, .5), none.Nearest(1, 1)}).empty());
  assert(none.Text({{}, {}, true}).empty());
  const ImageText blank({{"", 0, 0, 1, 1}});
  assert(blank.Empty());
  // Characters given by the recognizer are used as they are.
  OcrBlock line{"ab", .1, .1, .2, .05};
  line.characters = {{"a", .1, .15}, {"b", .25, .05}};
  const ImageText given({line});
  assert(given.Nearest(.2, .12).index == 1);
}

// Windows reports Chinese character by character, each as a word.
void TestWordsBecomeLines() {
  const OcrBlock chinese = JoinWords({{"会", .1, .1, .05, .04}, {"议", .15, .09, .05, .05}, {"改", .2, .1, .05, .04}});
  assert(chinese.text == "会议改" && chinese.characters.size() == 3);
  assert(Near(chinese.x, .1) && Near(chinese.w, .15) && Near(chinese.y, .09) && Near(chinese.h, .05));
  assert(Near(chinese.characters[1].x, .15) && Near(chinese.characters[1].w, .05));
  const OcrBlock mixed = JoinWords({{"打开", .1, .1, .1, .04}, {"Settings", .22, .1, .2, .04},
                                    {"page", .45, .1, .1, .04}, {"。", .56, .1, .02, .04}});
  assert(mixed.text == "打开Settings page。");
  const ImageText text({mixed});
  assert(text.Text({text.Nearest(.21, .12), text.Nearest(.43, .12)}) == "Settings");
  assert(JoinWords({{"회의가", .1, .1, .1, .04}, {"금요일로", .3, .1, .1, .04}}).text == "회의가 금요일로");
  assert(JoinWords({{"こんにちは", .1, .1, .1, .04}, {"世界", .3, .1, .1, .04}}).text == "こんにちは世界");
  assert(JoinWords({}).text.empty() && JoinWords({{"", 0, 0, 0, 0}}).text.empty());
}

void TestTallPicturesAreSplit() {
  assert(SplitForOcr(1000, 1500).size() == 1);
  assert(SplitForOcr(3000, 5000).size() == 1);
  assert(SplitForOcr(0, 100).empty());
  for (const auto [w, h] : {std::pair{800, 28000}, {2400, 28000}, {600, 2500}, {1200, 3601}}) {
    const auto tiles = SplitForOcr(w, h);
    assert(!tiles.empty());
    assert(tiles.front().own_top == 0 && tiles.back().own_bottom == h);
    for (size_t i = 0; i < tiles.size(); ++i) {
      const OcrTile& t = tiles[i];
      if (i > 0) assert(t.own_top == tiles[i - 1].own_bottom);
      assert(t.top >= 0 && t.top + t.height <= h);
      assert(t.top <= std::max(0, t.own_top - 100));
      assert(t.top + t.height >= std::min(h, t.own_bottom + 100));
      assert(t.height <= 4000);
    }
  }
}

void TestTrimming() {
  TrimRange range(10.0, 0.5);
  assert(!range.Changed() && range.Kept() == 10.0);
  range.MoveStart(3.0);
  range.MoveEnd(7.0);
  assert(range.Changed() && range.Start() == 3.0 && range.Kept() == 4.0);
  range.MoveStart(9.0);  // cannot pass the end
  assert(range.Start() == 6.5 && range.End() == 7.0);
  range.MoveEnd(-1.0);
  assert(range.End() == 7.0);
  range.MoveEnd(99.0);
  range.MoveStart(-5.0);
  assert(!range.Changed());
  range.MoveEnd(4.0);
  range.Reset();
  assert(!range.Changed());
  TrimRange tiny(0.2, 0.5);  // shorter than the shortest cut
  tiny.MoveStart(0.1);
  tiny.MoveEnd(0.1);
  assert(!tiny.Changed() && tiny.Kept() == 0.2);
}

void TestVideoGetsSmaller() {
  // A small region: not scaled, but half and a quarter of the data.
  const double rate = 4e6;
  const VideoPlan half = PlanVideo(641, 401, rate, VideoQuality::Smaller);
  assert(half.width == 640 && half.height == 400 && half.bits_per_second == 2e6);
  assert(PlanVideo(641, 401, rate, VideoQuality::Smallest).bits_per_second == 1e6);
  // A whole Retina screen fits into 1080p and 720p, upright too.
  const VideoPlan full = PlanVideo(3840, 2160, 4e7, VideoQuality::Smaller);
  assert(full.width == 1920 && full.height == 1080);
  const VideoPlan tall = PlanVideo(1600, 3200, 4e7, VideoQuality::Smallest);
  assert(tall.width == 640 && tall.height == 1280);
  const VideoPlan same = PlanVideo(3024, 1964, 2e7, VideoQuality::Original);
  assert(same.width == 3024 && same.height == 1964 && same.bits_per_second > 2e7);
  // Never too little to be readable, and never an empty size.
  assert(PlanVideo(300, 200, 1e5, VideoQuality::Smallest).bits_per_second == 2e5);
  assert(PlanVideo(20, 4000, 1e6, VideoQuality::Smallest).width >= 16);
  assert(PlanVideo(0, 0, 1e6, VideoQuality::Original).width == 0);
}

}  // namespace

int main() {
  TestCharactersFillTheirLine();
  TestSelectingInOneLine();
  TestColumnsStayApart();
  TestShortLineBesideThePointer();
  TestEmptyAndOddInput();
  TestWordsBecomeLines();
  TestTallPicturesAreSplit();
  TestTrimming();
  TestVideoGetsSmaller();
  std::cout << "image text test PASSED!\n";
  return 0;
}

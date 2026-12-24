// Release builds define NDEBUG; the checks below must run regardless.
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

#include "features/capture/scroll_stitcher.h"

namespace {

// Generates a textured synthetic page (width x page_h) with distinct horizontal
// stripes, patterns, and a fixed scrollbar on the right edge.
std::vector<uint8_t> MakeSyntheticPage(int w, int page_h) {
  std::vector<uint8_t> img(static_cast<size_t>(w) * page_h * 4, 255);
  for (int y = 0; y < page_h; ++y) {
    for (int x = 0; x < w; ++x) {
      size_t idx = (static_cast<size_t>(y) * w + x) * 4;
      // Distinct non-repeating pattern per row so overlap matching is unique.
      int band = y / 19;
      int sub = y % 19;
      uint8_t r = static_cast<uint8_t>((band * 37 + x * 3 + sub * 11) & 0xFF);
      uint8_t g = static_cast<uint8_t>((band * 73 + (x / 2) * 5 + sub * 7) & 0xFF);
      uint8_t b = static_cast<uint8_t>((band * 113 + x * 2 + sub * 13) & 0xFF);
      img[idx + 0] = r;
      img[idx + 1] = g;
      img[idx + 2] = b;
      img[idx + 3] = 255;
    }
  }
  return img;
}

std::vector<uint8_t> SliceViewport(const std::vector<uint8_t>& page, int w,
                                   int view_h, int scroll_y) {
  std::vector<uint8_t> frame(static_cast<size_t>(w) * view_h * 4);
  for (int y = 0; y < view_h; ++y) {
    const uint8_t* src = page.data() + static_cast<size_t>(scroll_y + y) * w * 4;
    uint8_t* dst = frame.data() + static_cast<size_t>(y) * w * 4;
    std::copy(src, src + static_cast<size_t>(w) * 4, dst);
    // Paint a moving scrollbar thumb on the rightmost 16px to verify scrollbar tolerance.
    for (int x = w - 16; x < w; ++x) {
      size_t p = static_cast<size_t>(x) * 4;
      bool thumb = (y >= (scroll_y / 4) % (view_h - 40)) &&
                   (y < (scroll_y / 4) % (view_h - 40) + 40);
      dst[p + 0] = thumb ? 90 : 230;
      dst[p + 1] = thumb ? 90 : 230;
      dst[p + 2] = thumb ? 90 : 230;
      dst[p + 3] = 255;
    }
  }
  return frame;
}

void FillRow(std::vector<uint8_t>& img, int w, int y, int x0, int x1, uint8_t v) {
  for (int x = x0; x < x1; ++x) {
    const size_t p = (static_cast<size_t>(y) * w + x) * 4;
    img[p] = img[p + 1] = img[p + 2] = v;
  }
}

// The height limit must cut the bottom of the page, not a strip in the middle.
void TestHeightLimitKeepsRowsContiguous() {
  const int w = 400, view_h = 300;
  const auto page = MakeSyntheticPage(w, 700);
  crossdesk::ScrollStitcher::Config config;
  config.max_height = view_h + 50;
  crossdesk::ScrollStitcher stitcher(config);
  const auto f0 = SliceViewport(page, w, view_h, 0);
  const auto f1 = SliceViewport(page, w, view_h, 120);
  assert(stitcher.AppendFrame(f0.data(), w, view_h, w * 4));
  assert(stitcher.AppendFrame(f1.data(), w, view_h, w * 4));
  assert(stitcher.Height() == config.max_height);
  assert(stitcher.Full());
  for (int y = 0; y < stitcher.Height(); ++y) {
    const size_t p = (static_cast<size_t>(y) * w + 50) * 4;
    assert(stitcher.RgbaPixels()[p] == page[p]);
  }
}

// A page whose lower part is blank, or only has vertical rules, looks the same
// at every offset there. The offset has to come from the text above it.
void TestBlankLowerPart(bool vertical_rules) {
  const int w = 400, view_h = 300, page_h = 700;
  std::vector<uint8_t> page(static_cast<size_t>(w) * page_h * 4, 255);
  if (vertical_rules) {
    for (int y = 0; y < page_h; ++y) {
      for (int x = 40; x < w; x += 60) FillRow(page, w, y, x, x + 4, 0);
    }
  }
  const auto text = MakeSyntheticPage(w, 95);
  std::copy(text.begin(), text.end(), page.begin());
  crossdesk::ScrollStitcher stitcher;
  const auto f0 = SliceViewport(page, w, view_h, 0);
  const auto f1 = SliceViewport(page, w, view_h, 30);
  assert(stitcher.AppendFrame(f0.data(), w, view_h, w * 4));
  assert(stitcher.AppendFrame(f1.data(), w, view_h, w * 4));
  std::cout << "Blank lower part: " << stitcher.Height() << " (expected "
            << view_h + 30 << ")\n";
  assert(stitcher.Height() == view_h + 30);
}

// Nothing to align on: refuse instead of inventing an offset.
void TestNothingToAlign() {
  const int w = 400, view_h = 300;
  std::vector<uint8_t> white(static_cast<size_t>(w) * view_h * 4, 255);
  std::vector<uint8_t> grey(static_cast<size_t>(w) * view_h * 4, 200);
  crossdesk::ScrollStitcher stitcher;
  assert(stitcher.AppendFrame(white.data(), w, view_h, w * 4));
  assert(!stitcher.AppendFrame(grey.data(), w, view_h, w * 4));
  assert(stitcher.Unmatched());
  assert(stitcher.Height() == view_h);
}

// Every size a user can select must be handled without touching memory outside
// the frame; run under ASan to make this meaningful.
void TestSmallFrames() {
  const int w = 60;
  const auto page = MakeSyntheticPage(w, 400);
  for (int h = 2; h < 130; ++h) {
    crossdesk::ScrollStitcher stitcher;
    std::vector<uint8_t> f0(page.begin(), page.begin() + static_cast<size_t>(w) * h * 4);
    std::vector<uint8_t> f1(page.begin() + static_cast<size_t>(w) * 10 * 4,
                            page.begin() + static_cast<size_t>(w) * (10 + h) * 4);
    const bool usable = h >= crossdesk::ScrollStitcher::kMinFrameHeight;
    assert(stitcher.AppendFrame(f0.data(), w, h, w * 4) == usable);
    stitcher.AppendFrame(f1.data(), w, h, w * 4);
  }
}

}  // namespace

int main() {
  const int w = 400;
  const int view_h = 300;
  const int page_h = 950;
  const auto page = MakeSyntheticPage(w, page_h);

  crossdesk::ScrollStitcher stitcher;

  // 1. Initial frame at scroll_y = 0
  auto f0 = SliceViewport(page, w, view_h, 0);
  assert(stitcher.AppendFrame(f0.data(), w, view_h, w * 4));
  assert(stitcher.Width() == w);
  assert(stitcher.Height() == view_h);

  // 2. Identical frame should be ignored
  assert(!stitcher.AppendFrame(f0.data(), w, view_h, w * 4));
  assert(stitcher.Height() == view_h);

  // 3. Scroll down in varied increments: +85, +120, +60, +140, +115 => total +520
  const int offsets[] = {85, 205, 265, 405, 520};
  for (int sy : offsets) {
    auto frame = SliceViewport(page, w, view_h, sy);
    bool appended = stitcher.AppendFrame(frame.data(), w, view_h, w * 4);
    assert(appended);
  }

  // Expected total height: view_h + 520 = 820 (within +/- 1px)
  std::cout << "Stitched height: " << stitcher.Height()
            << " (expected " << (view_h + 520) << "), frames: "
            << stitcher.FrameCount() << "\n";
  assert(stitcher.Height() == view_h + 520);
  assert(stitcher.FrameCount() == 6);

  // Verify pixel accuracy in the interior (excluding scrollbar)
  const auto& canvas = stitcher.RgbaPixels();
  for (int y = 0; y < stitcher.Height(); ++y) {
    for (int x = 0; x < w - 20; ++x) {
      size_t idx = (static_cast<size_t>(y) * w + x) * 4;
      assert(canvas[idx + 0] == page[idx + 0]);
      assert(canvas[idx + 1] == page[idx + 1]);
      assert(canvas[idx + 2] == page[idx + 2]);
    }
  }

  TestHeightLimitKeepsRowsContiguous();
  TestBlankLowerPart(false);
  TestBlankLowerPart(true);
  TestNothingToAlign();
  TestSmallFrames();

  std::cout << "ScrollStitcher test PASSED!\n";
  return 0;
}

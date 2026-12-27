// Release builds define NDEBUG; the checks below must run regardless.
#undef NDEBUG
#include <algorithm>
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

// Growing the preview step by step gives the same picture as scaling it at once.
// A title bar that stays at the top, a round button and a shadow above the lower edge.
void PaintFixedParts(std::vector<uint8_t>& frame, int w, int view_h) {
  for (int y = 0; y < view_h / 9; ++y) FillRow(frame, w, y, 0, w, 40);
  FillRow(frame, w, view_h / 9 - 3, 20, w / 2, 220);
  const int cx = w / 2, cy = view_h * 84 / 100, radius = 14;
  for (int y = view_h * 80 / 100; y < view_h; ++y) {
    const int keep = 256 * (view_h - y) / (view_h / 5);
    for (int x = 0; x < w; ++x) {
      uint8_t* px = frame.data() + (static_cast<size_t>(y) * w + x) * 4;
      for (int c = 0; c < 3; ++c) px[c] = static_cast<uint8_t>(px[c] * keep / 256);
    }
  }
  for (int y = cy - radius; y <= cy + radius; ++y) {
    for (int x = cx - radius; x <= cx + radius; ++x) {
      if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= radius * radius) FillRow(frame, w, y, x, x + 1, 128);
    }
  }
}

// What stays in place while the page scrolls must not be repeated at every seam.
void TestFixedPartsAppearOnce(int step) {
  const int w = 400, view_h = 500, page_h = 3500;
  const auto page = MakeSyntheticPage(w, page_h);
  crossdesk::ScrollStitcher stitcher;
  int last = 0;
  for (int y = 0; y + view_h <= page_h; y += step) {
    auto frame = SliceViewport(page, w, view_h, y);
    PaintFixedParts(frame, w, view_h);
    assert(stitcher.AppendFrame(frame.data(), w, view_h, w * 4));
    assert(stitcher.Height() == y + view_h && stitcher.ChangedFrom() <= y + view_h);
    last = y;
  }
  // Only the title bar at the very top and the lower end of the last view are left.
  int wrong = 0;
  for (int y = view_h / 9; y < last + view_h * 80 / 100; ++y) {
    for (int x = 0; x < w - 20; ++x) {
      const size_t i = (static_cast<size_t>(y) * w + x) * 4;
      if (!std::equal(page.begin() + static_cast<long>(i), page.begin() + static_cast<long>(i) + 3,
                      stitcher.RgbaPixels().begin() + static_cast<long>(i))) {
        ++wrong;
        break;
      }
    }
  }
  std::cout << "step " << step << ": rows with fixed parts " << wrong << "\n";
  assert(wrong == 0);
}

void TestPreviewGrowsWithThePicture() {
  const int w = 700, h = 5003;
  std::vector<uint8_t> page(static_cast<size_t>(w) * h * 4);
  for (size_t i = 0; i < page.size(); ++i) page[i] = static_cast<uint8_t>((i * 31 + i / 977) & 0xFF);
  crossdesk::ScrollPreview steps(304), once(304);
  assert(once.Update(page, w, h, 0));
  int grown = 0;
  int before = 0;
  for (const int part : {300, 301, 302, 900, 2500, 2500, 5003}) {
    grown += steps.Update(page, w, part, before);
    before = part;
  }
  assert(steps.Width() == 304 && steps.Height() == h * 304 / w);
  assert(steps.Height() == once.Height() && steps.RgbaPixels() == once.RgbaPixels());
  assert(grown >= 4 && grown <= 6);
  assert(!steps.Update(page, w, 5003, 5003));
  // Rows that were shown already are replaced.
  for (size_t i = static_cast<size_t>(4000) * w * 4; i < page.size(); ++i) page[i] = static_cast<uint8_t>(page[i] ^ 0x55);
  assert(steps.Update(page, w, h, 4000) && once.Update(page, w, h, 0));
  assert(steps.Height() == h * 304 / w && steps.RgbaPixels() == once.RgbaPixels());
  // Narrower than the preview: not enlarged.
  crossdesk::ScrollPreview small(304);
  assert(small.Update(page, 100, 200, 0) && small.Width() == 100 && small.Height() == 200);
  assert(std::equal(small.RgbaPixels().begin(), small.RgbaPixels().end(), page.begin()));
  small.Reset();
  assert(small.Height() == 0 && !small.Update({}, 100, 200, 0));
}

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
  for (const int step : {20, 75, 150, 200, 250}) TestFixedPartsAppearOnce(step);
  TestPreviewGrowsWithThePicture();

  std::cout << "ScrollStitcher test PASSED!\n";
  return 0;
}

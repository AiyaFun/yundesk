#include "features/capture/scroll_stitcher.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace crossdesk {

namespace {

inline uint8_t RgbToLuma(uint8_t r, uint8_t g, uint8_t b) {
  return static_cast<uint8_t>((77 * r + 150 * g + 29 * b) >> 8);
}

// Compute mean absolute difference between a horizontal band of two luma images.
double BandMad(const std::vector<uint8_t>& a, int aw, int a_y,
               const std::vector<uint8_t>& b, int bw, int b_y,
               int band_h, int x_start, int x_end) {
  if (aw != bw || band_h <= 0 || x_end <= x_start) {
    return 255.0;
  }
  uint64_t sum = 0;
  const int cols = x_end - x_start;
  for (int row = 0; row < band_h; ++row) {
    const uint8_t* pa = a.data() + static_cast<size_t>(a_y + row) * aw + x_start;
    const uint8_t* pb = b.data() + static_cast<size_t>(b_y + row) * bw + x_start;
    for (int col = 0; col < cols; ++col) {
      int d = static_cast<int>(pa[col]) - static_cast<int>(pb[col]);
      sum += static_cast<uint64_t>(d < 0 ? -d : d);
    }
  }
  return static_cast<double>(sum) / static_cast<double>(static_cast<uint64_t>(band_h) * cols);
}

// Check if a band has enough visual variance (not a solid blank rectangle)
// so we don't falsely lock onto uniform white/black backgrounds.
double BandVariance(const std::vector<uint8_t>& img, int w, int y, int band_h,
                    int x_start, int x_end) {
  if (band_h <= 0 || x_end <= x_start) return 0.0;
  uint64_t sum = 0;
  uint64_t sq_sum = 0;
  const int cols = x_end - x_start;
  const uint64_t n = static_cast<uint64_t>(band_h) * cols;
  for (int row = 0; row < band_h; ++row) {
    const uint8_t* p = img.data() + static_cast<size_t>(y + row) * w + x_start;
    for (int col = 0; col < cols; ++col) {
      uint64_t v = p[col];
      sum += v;
      sq_sum += v * v;
    }
  }
  const double mean = static_cast<double>(sum) / static_cast<double>(n);
  return std::max(0.0, static_cast<double>(sq_sum) / static_cast<double>(n) - mean * mean);
}

}  // namespace

ScrollStitcher::ScrollStitcher() : ScrollStitcher(Config{}) {}

ScrollStitcher::ScrollStitcher(Config config) : config_(config) {}

void ScrollStitcher::Reset() {
  width_ = 0;
  height_ = 0;
  frame_count_ = 0;
  canvas_.clear();
  prev_height_ = 0;
  prev_rgba_.clear();
  prev_luma_w_ = 0;
  prev_luma_h_ = 0;
  prev_luma_.clear();
}

std::vector<uint8_t> ScrollStitcher::ExtractLumaDownsampled(
    const uint8_t* rgba, int width, int height, int bytes_per_row,
    int& out_w, int& out_h) const {
  // Downsample horizontally by 2x (or 4x for wide Retina frames) while keeping
  // full vertical resolution for pixel-exact row alignment.
  const int x_step = (width >= 1200) ? 4 : 2;
  out_w = std::max(1, width / x_step);
  out_h = height;
  std::vector<uint8_t> luma(static_cast<size_t>(out_w) * out_h);
  for (int y = 0; y < height; ++y) {
    const uint8_t* row = rgba + static_cast<size_t>(y) * bytes_per_row;
    uint8_t* dst = luma.data() + static_cast<size_t>(y) * out_w;
    for (int x = 0; x < out_w; ++x) {
      const uint8_t* px = row + static_cast<size_t>(x * x_step) * 4;
      dst[x] = RgbToLuma(px[0], px[1], px[2]);
    }
  }
  return luma;
}

bool ScrollStitcher::AppendFrame(const uint8_t* rgba, int width, int height,
                                 int bytes_per_row) {
  if (!rgba || width <= 16 || height <= 32 || bytes_per_row < width * 4) {
    return false;
  }

  // First frame initializes the canvas.
  if (canvas_.empty()) {
    width_ = width;
    height_ = height;
    frame_count_ = 1;
    canvas_.resize(static_cast<size_t>(width) * height * 4);
    for (int y = 0; y < height; ++y) {
      std::memcpy(canvas_.data() + static_cast<size_t>(y) * width * 4,
                  rgba + static_cast<size_t>(y) * bytes_per_row,
                  static_cast<size_t>(width) * 4);
    }
    prev_height_ = height;
    prev_rgba_ = canvas_;
    prev_luma_ = ExtractLumaDownsampled(rgba, width, height, bytes_per_row,
                                        prev_luma_w_, prev_luma_h_);
    return true;
  }

  if (width != width_ || height != prev_height_) {
    return false;
  }
  if (height_ >= config_.max_height) {
    return false;
  }

  int cur_luma_w = 0;
  int cur_luma_h = 0;
  std::vector<uint8_t> cur_luma =
      ExtractLumaDownsampled(rgba, width, height, bytes_per_row,
                             cur_luma_w, cur_luma_h);
  if (cur_luma_w != prev_luma_w_ || cur_luma_h != prev_luma_h_) {
    return false;
  }

  const int x_step = (width >= 1200) ? 4 : 2;
  int x_start = std::min(cur_luma_w / 4, config_.left_ignore_px / x_step);
  int x_end = std::max(x_start + 8, cur_luma_w - (config_.right_ignore_px / x_step));
  if (x_end > cur_luma_w) x_end = cur_luma_w;

  // Quick check: if middle 60% of frame is nearly identical, user hasn't scrolled.
  const int mid_y = height / 5;
  const int mid_h = (height * 3) / 5;
  const double static_mad =
      BandMad(prev_luma_, prev_luma_w_, mid_y, cur_luma, cur_luma_w, mid_y,
              mid_h, x_start, x_end);
  if (static_mad < 1.2) {
    return false;
  }

  // Pick a distinctive template band from the lower half of the previous frame
  // (avoiding both a potential sticky header in top 15% and sticky footer in bottom 12%).
  const int band_h = std::clamp(height / 8, 24, 96);
  int best_template_y = std::clamp((height * 65) / 100, height / 4,
                                   height - band_h - std::max(8, height / 10));
  double best_var = BandVariance(prev_luma_, prev_luma_w_, best_template_y,
                                 band_h, x_start, x_end);
  // Probe a few candidate positions if the default band is low-texture.
  if (best_var < 80.0) {
    const int min_cand = height / 3;
    const int max_cand = height - band_h - std::max(8, height / 12);
    for (int cand = max_cand; cand >= min_cand; cand -= std::max(8, band_h / 2)) {
      double v = BandVariance(prev_luma_, prev_luma_w_, cand, band_h, x_start, x_end);
      if (v > best_var) {
        best_var = v;
        best_template_y = cand;
      }
    }
  }

  // Search for downward scroll: the template band that was at best_template_y
  // in prev_frame should appear HIGHER (smaller y) in cur_frame.
  const int max_shift = std::min(best_template_y, (height * 85) / 100);
  if (max_shift < config_.min_scroll_px) {
    return false;
  }

  // Scan every integer shift `dy` (step 1) using subsampled rows inside the
  // band so sharp 1px text edges are never skipped, then verify the best
  // candidates at full row density.
  int best_dy = -1;
  double best_mad = std::numeric_limits<double>::max();
  for (int dy = config_.min_scroll_px; dy <= max_shift; ++dy) {
    const int cur_y = best_template_y - dy;
    const double mad = BandMad(prev_luma_, prev_luma_w_, best_template_y,
                               cur_luma, cur_luma_w, cur_y, band_h, x_start, x_end);
    if (mad < best_mad) {
      best_mad = mad;
      best_dy = dy;
    }
  }

  if (best_dy < 0) {
    return false;
  }

  if (best_mad > config_.max_match_mad) {
    return false;
  }

  // Secondary verification on an adjacent band to reject coincidental horizontal stripes.
  const int verify_y = std::max(best_dy, best_template_y - band_h);
  const int verify_h = std::min(band_h, height - verify_y);
  if (verify_h >= 16 && verify_y != best_template_y) {
    const double verify_mad =
        BandMad(prev_luma_, prev_luma_w_, verify_y, cur_luma, cur_luma_w,
                verify_y - best_dy, verify_h, x_start, x_end);
    if (verify_mad > config_.max_match_mad * 1.45) {
      return false;
    }
  }

  // Append the newly revealed bottom `best_dy` rows from the current frame.
  const int clamped_dy = std::min(best_dy, config_.max_height - height_);
  if (clamped_dy <= 0) {
    return false;
  }

  const int old_height = height_;
  const int src_start_y = height - clamped_dy;
  height_ = old_height + clamped_dy;
  canvas_.resize(static_cast<size_t>(width_) * height_ * 4);
  for (int row = 0; row < clamped_dy; ++row) {
    std::memcpy(
        canvas_.data() + static_cast<size_t>(old_height + row) * width_ * 4,
        rgba + static_cast<size_t>(src_start_y + row) * bytes_per_row,
        static_cast<size_t>(width_) * 4);
  }

  // Update previous frame cache.
  for (int y = 0; y < height; ++y) {
    std::memcpy(prev_rgba_.data() + static_cast<size_t>(y) * width * 4,
                rgba + static_cast<size_t>(y) * bytes_per_row,
                static_cast<size_t>(width) * 4);
  }
  prev_luma_ = std::move(cur_luma);
  ++frame_count_;
  return true;
}

}  // namespace crossdesk

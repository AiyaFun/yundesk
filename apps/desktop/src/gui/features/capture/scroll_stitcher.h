#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_SCROLL_STITCHER_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_SCROLL_STITCHER_H_

#include <cstdint>
#include <vector>

namespace crossdesk {

// Incremental vertical image stitcher for scrolling long screenshots.
// Accepts tightly packed or strided 32-bit RGBA frames of identical width
// and appends newly revealed downward scroll regions seamlessly.
class ScrollStitcher {
 public:
  struct Config {
    int max_height = 28000;
    // Margin on right side to ignore (e.g. macOS/web scrollbars).
    int right_ignore_px = 28;
    // Margin on left side to ignore (window borders).
    int left_ignore_px = 8;
    // Maximum mean absolute luma difference (0..255) for a valid match.
    double max_match_mad = 11.0;
    // Minimum vertical scroll step (pixels) to commit an append.
    int min_scroll_px = 4;
  };

  ScrollStitcher();
  explicit ScrollStitcher(Config config);

  void Reset();

  // Appends a newly captured RGBA frame. Returns true if new content was
  // stitched onto the canvas, false if unchanged or rejected.
  bool AppendFrame(const uint8_t* rgba, int width, int height, int bytes_per_row);

  bool Empty() const { return canvas_.empty(); }
  int Width() const { return width_; }
  int Height() const { return height_; }
  int FrameCount() const { return frame_count_; }
  const std::vector<uint8_t>& RgbaPixels() const { return canvas_; }

 private:
  std::vector<uint8_t> ExtractLumaDownsampled(const uint8_t* rgba, int width,
                                              int height, int bytes_per_row,
                                              int& out_w, int& out_h) const;

  Config config_;
  int width_ = 0;
  int height_ = 0;
  int frame_count_ = 0;
  std::vector<uint8_t> canvas_;

  // Previous raw frame (full resolution RGBA) and downsampled luma for fast
  // overlap estimation.
  int prev_height_ = 0;
  std::vector<uint8_t> prev_rgba_;
  int prev_luma_w_ = 0;
  int prev_luma_h_ = 0;
  std::vector<uint8_t> prev_luma_;
};

}  // namespace crossdesk

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_SCROLL_STITCHER_H_

#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_SCROLL_STITCHER_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_SCROLL_STITCHER_H_

#include <cstdint>
#include <vector>

namespace crossdesk {

// Incremental vertical image stitcher for scrolling long screenshots.
// Accepts tightly packed or strided 32-bit RGBA frames of identical width
// and appends newly revealed downward scroll regions seamlessly.
//
// Pages often have something that stays where it is while they scroll: a title bar at
// the top, a round button or a shadow at the bottom. Every row of the result therefore
// comes from the frame in which it was closest to the middle, where nothing covers it.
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
    // Minimum mean row-to-row luma change of the matched band. Blank areas and
    // vertical rules look the same at every offset and cannot be aligned.
    double min_row_detail = 0.25;
  };

  ScrollStitcher();
  explicit ScrollStitcher(Config config);

  void Reset();

  // Appends a newly captured RGBA frame. Returns true if new content was
  // stitched onto the canvas, false if unchanged or rejected.
  bool AppendFrame(const uint8_t* rgba, int width, int height, int bytes_per_row);

  // Smallest frame height that leaves room for a match band.
  static constexpr int kMinFrameHeight = 64;

  bool Empty() const { return canvas_.empty(); }
  bool Full() const { return height_ >= config_.max_height; }
  // True when the last frame had moved but could not be joined to the canvas
  // (scrolled too far, scrolled up, or nothing to align on).
  bool Unmatched() const { return unmatched_; }
  int Width() const { return width_; }
  int Height() const { return height_; }
  int FrameCount() const { return frame_count_; }
  const std::vector<uint8_t>& RgbaPixels() const { return canvas_; }
  // The first row that the last stitched frame has added or replaced.
  int ChangedFrom() const { return changed_from_; }

 private:
  std::vector<uint8_t> ExtractLumaDownsampled(const uint8_t* rgba, int width,
                                              int height, int bytes_per_row,
                                              int& out_w, int& out_h) const;

  Config config_;
  int width_ = 0;
  int height_ = 0;
  int frame_count_ = 0;
  int changed_from_ = 0;
  bool unmatched_ = false;
  std::vector<uint8_t> canvas_;

  // Downsampled luma of the last stitched frame, for overlap estimation.
  int prev_height_ = 0;
  int prev_luma_w_ = 0;
  int prev_luma_h_ = 0;
  std::vector<uint8_t> prev_luma_;
};

// A small copy of a picture that grows at the bottom, for showing it while it is
// being captured. Only the new rows are scaled, whatever the total height.
class ScrollPreview {
 public:
  explicit ScrollPreview(int width) : width_(width) {}

  void Reset();
  // `rgba` is the whole picture so far, tightly packed. The rows seen by earlier
  // calls must not have changed above `changed_from`. Returns true if the preview is
  // different now.
  bool Update(const std::vector<uint8_t>& rgba, int width, int height, int changed_from);

  int Width() const { return used_width_; }
  int Height() const { return height_; }
  const std::vector<uint8_t>& RgbaPixels() const { return pixels_; }

 private:
  int width_;
  int used_width_ = 0;
  int height_ = 0;
  std::vector<uint8_t> pixels_;
};

}  // namespace crossdesk

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_SCROLL_STITCHER_H_

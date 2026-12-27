#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_VIDEO_PLAN_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_VIDEO_PLAN_H_

#include <algorithm>
#include <cmath>

namespace crossdesk {
namespace capture {

enum class VideoQuality { Original = 0, Smaller = 1, Smallest = 2 };

struct VideoPlan {
  int width = 0;
  int height = 0;
  double bits_per_second = 0.0;
};

// Size and data rate to encode a recording with. "Smaller" is about half of the
// recording and "smallest" about a quarter, whatever it was: most recordings show
// a part of the screen, for which fixed rates would be more than they have now.
inline VideoPlan PlanVideo(int width, int height, double source_bits_per_second,
                           VideoQuality quality) {
  VideoPlan plan;
  if (width <= 0 || height <= 0) return plan;
  double share = 1.2;  // encoding again loses a little, make up for it
  double long_edge = 1e9;
  double short_edge = 1e9;
  double least = 1.5e6;
  if (quality == VideoQuality::Smaller) {
    share = 0.5;
    long_edge = 1920;
    short_edge = 1080;
    least = 4e5;
  } else if (quality == VideoQuality::Smallest) {
    share = 0.25;
    long_edge = 1280;
    short_edge = 720;
    least = 2e5;
  }
  const double scale = std::min({1.0, long_edge / std::max(width, height),
                                 short_edge / std::min(width, height)});
  // The encoder takes even numbers only.
  const auto even = [&](int edge) {
    return std::max(16, static_cast<int>(std::lround(edge * scale)) / 2 * 2);
  };
  plan.width = even(width);
  plan.height = even(height);
  plan.bits_per_second = std::max(source_bits_per_second * share, least);
  return plan;
}

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_VIDEO_PLAN_H_

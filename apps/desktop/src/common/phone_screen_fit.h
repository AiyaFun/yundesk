#ifndef CROSSDESK_PHONE_SCREEN_FIT_H_
#define CROSSDESK_PHONE_SCREEN_FIT_H_

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace crossdesk {

// Sizes of the virtual display shown on a phone or tablet. Every size keeps the
// aspect ratio of the controller's picture area, so the picture fills it at any
// step. The thresholds were measured by Snug (MIT, ScreenFit.swift).
struct PhoneScreenFit {
  struct Size {
    int width = 0;
    int height = 0;
    bool operator==(const Size& other) const {
      return width == other.width && height == other.height;
    }
  };

  static constexpr int kMinReported = 200;
  static constexpr int kMaxReported = 4000;
  // macOS offers a 2x mode for the desktop only from this size up.
  static constexpr int kMinShortSide = 525;
  static constexpr int kMinLongSide = 800;
  static constexpr int kPhonePortraitWidth = 540;
  static constexpr int kStep = 10;
  static constexpr double kMaxAspect = 3.0;
  // One Mac point reads like 1.24 tablet points.
  static constexpr double kTabletScale = 1.24;

  bool portrait = true;
  // Widest first. WindowServer decides from the first mode whether the display
  // comes online, and rejects one far below the descriptor's pixel limit.
  std::vector<Size> sizes;

  static Size MaxPixels(bool portrait) {
    return portrait ? Size{2160, 4320} : Size{6144, 3840};
  }

  static std::optional<PhoneScreenFit> Make(int width, int height, bool tablet) {
    if (width < kMinReported || width > kMaxReported || height < kMinReported ||
        height > kMaxReported)
      return std::nullopt;
    PhoneScreenFit fit;
    fit.portrait = height >= width;
    const double aspect = double(std::max(width, height)) / std::min(width, height);
    if (aspect > kMaxAspect) return std::nullopt;
    // The short side carries the text size, whichever way the device is held.
    double short_side = tablet ? std::min(width, height) / kTabletScale
                               : fit.portrait ? kPhonePortraitWidth : kMinShortSide;
    short_side = std::max({short_side, double(kMinShortSide), kMinLongSide / aspect});
    const Size limit = MaxPixels(fit.portrait);
    const int limit_short = std::min(limit.width, limit.height) / 2;
    const int limit_long = std::max(limit.width, limit.height) / 2;
    const auto fits = [&](double side) {
      return Even(side) <= limit_short && Even(side * aspect) <= limit_long;
    };
    while (!fits(short_side)) {
      short_side -= 2;
      if (short_side < kMinShortSide) return std::nullopt;
    }
    const double base = short_side;
    for (double side = base; side <= base * 2 && fits(side); side += kStep) {
      const int short_px = Even(side), long_px = Even(side * aspect);
      fit.sizes.push_back(fit.portrait ? Size{short_px, long_px} : Size{long_px, short_px});
    }
    std::reverse(fit.sizes.begin(), fit.sizes.end());
    return fit;
  }

  Size Base() const { return sizes.back(); }

  // The smallest step whose usable area holds a window that refuses to shrink.
  // The menu bar takes a fixed number of points at every step.
  Size Holding(int width, int height, int reserved_width, int reserved_height) const {
    for (auto it = sizes.rbegin(); it != sizes.rend(); ++it)
      if (it->width - reserved_width >= width && it->height - reserved_height >= height)
        return *it;
    return sizes.front();
  }

  bool operator==(const PhoneScreenFit& other) const {
    return portrait == other.portrait && sizes == other.sizes;
  }
  bool operator!=(const PhoneScreenFit& other) const { return !(*this == other); }

 private:
  static int Even(double value) { return int(std::ceil(value / 2 - 1e-6)) * 2; }
};

}  // namespace crossdesk

#endif  // CROSSDESK_PHONE_SCREEN_FIT_H_

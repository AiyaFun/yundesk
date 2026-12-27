#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_CAPTURE_GEOMETRY_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_CAPTURE_GEOMETRY_H_

#include <cstdint>

namespace crossdesk {
namespace capture {

struct Point {
  double x = 0.0;
  double y = 0.0;
};

struct Rect {
  double x = 0.0;
  double y = 0.0;
  double w = 0.0;
  double h = 0.0;

  double Right() const { return x + w; }
  double Bottom() const { return y + h; }
  Point Center() const { return {x + w / 2.0, y + h / 2.0}; }
  bool Contains(Point p) const { return p.x >= x && p.x < Right() && p.y >= y && p.y < Bottom(); }
  Rect Inset(double d) const { return {x + d, y + d, w - 2.0 * d, h - 2.0 * d}; }
};
inline bool operator==(const Rect& a, const Rect& b) {
  return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

using Color = uint32_t;  // 0xAARRGGBB

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_CAPTURE_GEOMETRY_H_

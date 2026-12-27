#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_TRIM_RANGE_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_TRIM_RANGE_H_

#include <algorithm>

namespace crossdesk {
namespace capture {

// The part of something that is kept: seconds of a recording or rows of a long
// picture. The ends cannot pass each other or leave less than `shortest`.
class TrimRange {
 public:
  TrimRange() = default;
  TrimRange(double length, double shortest)
      : length_(std::max(0.0, length)), shortest_(std::min(shortest, length_)), end_(length_) {}

  double Length() const { return length_; }
  double Start() const { return start_; }
  double End() const { return end_; }
  double Kept() const { return end_ - start_; }
  bool Changed() const { return start_ > 0.0 || end_ < length_; }

  void MoveStart(double value) { start_ = std::clamp(value, 0.0, end_ - shortest_); }
  void MoveEnd(double value) { end_ = std::clamp(value, start_ + shortest_, length_); }
  void Reset() {
    start_ = 0.0;
    end_ = length_;
  }

 private:
  double length_ = 0.0;
  double shortest_ = 0.0;
  double start_ = 0.0;
  double end_ = 0.0;
};

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_TRIM_RANGE_H_

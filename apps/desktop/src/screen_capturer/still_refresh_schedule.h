#ifndef CROSSDESK_STILL_REFRESH_SCHEDULE_H_
#define CROSSDESK_STILL_REFRESH_SCHEDULE_H_

#include <chrono>

namespace crossdesk {

// When to repeat the last image after the screen stopped changing: quickly at
// first, then for long enough that a bitrate lowered by a network spike has
// recovered, and finally once a second for joining viewers. The encoder
// sharpens a still picture only when it is given frames to do so.
class StillRefreshSchedule {
 public:
  static constexpr int kFastRefreshes = 3;
  static constexpr int kSlowRefreshes = 8;
  // A 15 fps viewer samples the last change at least once.
  static constexpr std::chrono::milliseconds kFastInterval{67};
  static constexpr std::chrono::milliseconds kSlowInterval{250};
  static constexpr std::chrono::milliseconds kIdleInterval{1000};

  void OnChange() { remaining_ = kFastRefreshes + kSlowRefreshes; }
  void OnRefresh() { if (remaining_ > 0) --remaining_; }
  bool Settling() const { return remaining_ > 0; }
  std::chrono::milliseconds Interval() const {
    return remaining_ > kSlowRefreshes ? kFastInterval
           : remaining_ > 0            ? kSlowInterval
                                       : kIdleInterval;
  }

 private:
  int remaining_ = 0;
};

}  // namespace crossdesk

#endif  // CROSSDESK_STILL_REFRESH_SCHEDULE_H_

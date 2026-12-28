#ifndef CROSSDESK_PHONE_DISPLAY_H_
#define CROSSDESK_PHONE_DISPLAY_H_

#include <CoreGraphics/CGDirectDisplay.h>
#include <sys/types.h>

#include <chrono>
#include <optional>

#include "phone_screen_fit.h"

namespace crossdesk {

// A virtual display with the proportions of the controlling phone or tablet.
// All operations run on the UI thread; Update() advances the slow steps.
class MacPhoneDisplay {
 public:
  enum class State { off, starting, on, failed };

  MacPhoneDisplay() = default;
  ~MacPhoneDisplay();
  MacPhoneDisplay(const MacPhoneDisplay&) = delete;
  MacPhoneDisplay& operator=(const MacPhoneDisplay&) = delete;

  static bool Supported();
  // Identifies our phone displays, including one that is still retiring.
  static bool Is(CGDirectDisplayID id);

  void Show(const PhoneScreenFit& fit);
  void Hide();
  // Selects a registered size. The aspect ratio and the display ID stay.
  void SwitchTo(PhoneScreenFit::Size size);
  State Update();

  State state() const { return state_; }
  CGDirectDisplayID id() const;
  const std::optional<PhoneScreenFit>& fit() const { return fit_; }
  PhoneScreenFit::Size size() const { return target_; }
  // False while a size change is in progress.
  bool Settled() const { return settled_; }

 private:
  using Clock = std::chrono::steady_clock;
  bool Create();
  void Retire();
  void ReapHelper(bool force);
  bool AtTarget() const;

  CFTypeRef display_ = nullptr;
  State state_ = State::off;
  std::optional<PhoneScreenFit> fit_;
  PhoneScreenFit::Size target_;
  int identity_ = 0;
  bool online_ = false;
  bool settled_ = false;
  bool helper_tried_ = false;
  pid_t helper_ = 0;
  Clock::time_point deadline_{};
  Clock::time_point settled_at_{};
  Clock::time_point release_after_{};
};

// Entry point of the helper process: argv is <program> <flag> <id> <width> <height>.
// Switching modes in the process that owns a virtual display delays its removal
// by tens of seconds, so a short-lived child does it.
inline constexpr char kMacPhoneDisplayModeArgument[] = "--mac-phone-display-mode";
int RunMacPhoneDisplayMode(int argc, char* argv[]);

}  // namespace crossdesk

#endif  // CROSSDESK_PHONE_DISPLAY_H_

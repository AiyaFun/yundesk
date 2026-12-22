#ifndef _WIN_HOST_POWER_H_
#define _WIN_HOST_POWER_H_

#include <functional>
#include <memory>

namespace crossdesk {

// Keeps the Windows host online while YunDesk is open, in the system tray, or
// running as the unattended service/host:
// - Asserts PowerRequestSystemRequired + PowerRequestExecutionRequired +
//   PowerRequestAwayModeRequired (and thread ES_CONTINUOUS | ES_SYSTEM_REQUIRED)
//   so Windows neither enters S3 Sleep / Idle Hibernate nor freezes Win32
//   execution & networking under Windows 10/11 Modern Standby (S0 Low Power Idle).
// - Allows the physical monitor to turn off normally on AC power or when
//   minimized to tray; on DC battery while a UI window is actively open,
//   also holds DisplayRequired so Modern Standby's 5-minute DC kill-switch
//   does not drop Wi-Fi while the user left YunDesk open on screen.
// - Observes suspend/resume notifications and unbiased-clock gaps to re-arm
//   kernel-revoked power requests immediately upon wake and trigger fast
//   signaling reconnection.
class WinHostPowerGuard {
 public:
  WinHostPowerGuard();
  ~WinHostPowerGuard();

  WinHostPowerGuard(const WinHostPowerGuard&) = delete;
  WinHostPowerGuard& operator=(const WinHostPowerGuard&) = delete;

  void SetPowerChangeCallback(std::function<void(bool sleeping)> callback);

  // Periodically refreshes thread execution state, adapts DC display policy,
  // and heals kernel-revoked power requests after manual sleep/wake cycles.
  void Refresh(bool ui_window_visible = false);

  // Explicitly releases power requests and unregisters notifications.
  void Stop();

  // Returns true once after Windows wakes from a manual/forced system sleep.
  bool TakeWakeEvent();

  bool IsSleeping() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace crossdesk

#endif  // _WIN_HOST_POWER_H_

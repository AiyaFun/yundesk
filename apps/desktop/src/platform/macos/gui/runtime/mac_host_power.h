#ifndef _MAC_HOST_POWER_H_
#define _MAC_HOST_POWER_H_

#include <memory>

namespace crossdesk {

// Keeps the macOS host online when the display turns off (screen sleep / lock)
// by disabling App Nap and idle system sleep while still allowing display sleep.
// Also observes system wake notifications so signaling can reconnect promptly.
class MacHostPowerGuard {
 public:
  MacHostPowerGuard();
  ~MacHostPowerGuard();

  MacHostPowerGuard(const MacHostPowerGuard&) = delete;
  MacHostPowerGuard& operator=(const MacHostPowerGuard&) = delete;

  // Returns true once after macOS wakes from system sleep.
  bool TakeWakeEvent();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace crossdesk

#endif  // _MAC_HOST_POWER_H_

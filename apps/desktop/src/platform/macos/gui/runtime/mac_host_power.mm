#include "platform/macos/gui/runtime/mac_host_power.h"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>

#include <atomic>
#include <memory>

#include "rd_log.h"

namespace crossdesk {

struct MacHostPowerGuard::Impl {
  id<NSObject> activity = nil;
  NSNotificationCenter* workspace_center = nil;
  id<NSObject> wake_observer = nil;
  std::shared_ptr<std::atomic<bool>> wake_pending =
      std::make_shared<std::atomic<bool>>(false);

  void Start() {
    @autoreleasepool {
      // Disable App Nap and prevent idle system sleep so the signaling
      // connection and remote host stay reachable while the display is off.
      // Deliberately omit NSActivityIdleDisplaySleepDisabled so the display
      // can still turn off normally.
      const NSActivityOptions options =
          NSActivityUserInitiated |
          NSActivityIdleSystemSleepDisabled |
          NSActivitySuddenTerminationDisabled |
          NSActivityAutomaticTerminationDisabled;
      activity = [[NSProcessInfo processInfo]
          beginActivityWithOptions:options
                            reason:@"Keep YunDesk host online while display is off"];
#if !__has_feature(objc_arc)
      [activity retain];
#endif
      if (!activity) {
        LOG_WARN("Failed to begin macOS background activity assertion");
      }

      workspace_center = [[NSWorkspace sharedWorkspace] notificationCenter];
      auto flag = wake_pending;
      wake_observer = [workspace_center
          addObserverForName:NSWorkspaceDidWakeNotification
                      object:nil
                       queue:nil
                  usingBlock:^(NSNotification*) {
                    flag->store(true, std::memory_order_release);
                  }];
#if !__has_feature(objc_arc)
      [wake_observer retain];
#endif
    }
  }

  void Stop() {
    @autoreleasepool {
      if (wake_observer && workspace_center) {
        [workspace_center removeObserver:wake_observer];
#if !__has_feature(objc_arc)
        [wake_observer release];
#endif
        wake_observer = nil;
        workspace_center = nil;
      }
      if (activity) {
        [[NSProcessInfo processInfo] endActivity:activity];
#if !__has_feature(objc_arc)
        [activity release];
#endif
        activity = nil;
      }
    }
  }

  ~Impl() { Stop(); }
};

MacHostPowerGuard::MacHostPowerGuard() : impl_(std::make_unique<Impl>()) {
  impl_->Start();
}

MacHostPowerGuard::~MacHostPowerGuard() = default;

bool MacHostPowerGuard::TakeWakeEvent() {
  return impl_ && impl_->wake_pending->exchange(false, std::memory_order_acq_rel);
}

}  // namespace crossdesk

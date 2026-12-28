// The display lifecycle and its measured limits are adapted from Snug (MIT),
// VirtualDisplayService.swift. See apps/desktop/resources/macos/Snug-LICENSE.txt.
#include "phone_display.h"

#import <AppKit/AppKit.h>
#include <crt_externs.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

#include "rd_log.h"
#include "virtual_display_api.h"

namespace crossdesk {
namespace {

using namespace std::chrono_literals;

// Serials 1 and 2 belong to the headless and privacy displays. The spare
// identity is used when macOS refuses to bring the first one online.
constexpr uint32_t kFirstSerial = 3;
constexpr int kIdentities = 2;
constexpr uint32_t kLastSerial = kFirstSerial + 2 * kIdentities - 1;

uint32_t Serial(bool portrait, int identity) {
  return kFirstSerial + uint32_t(identity) * 2 + (portrait ? 0 : 1);
}

CDVirtualDisplaySettings* Settings(const PhoneScreenFit& fit) {
  CDVirtualDisplaySettings* settings =
      [[NSClassFromString(@"CGVirtualDisplaySettings") alloc] init];
  settings.hiDPI = YES;
  NSMutableArray* modes = [NSMutableArray array];
  Class mode_class = NSClassFromString(@"CGVirtualDisplayMode");
  for (const auto& size : fit.sizes) {
    id mode = [(CDVirtualDisplayMode*)[mode_class alloc]
        initWithWidth:NSUInteger(size.width) height:NSUInteger(size.height) refreshRate:60];
    if (mode) [modes addObject:mode];
  }
  settings.modes = modes;
  return settings;
}

bool Matches(CGDisplayModeRef mode, PhoneScreenFit::Size size) {
  return mode && CGDisplayModeGetWidth(mode) == size_t(size.width) &&
         CGDisplayModeGetHeight(mode) == size_t(size.height) &&
         CGDisplayModeGetPixelWidth(mode) == size_t(size.width) * 2;
}

}  // namespace

bool MacPhoneDisplay::Supported() {
  return NSClassFromString(@"CGVirtualDisplayDescriptor") &&
         NSClassFromString(@"CGVirtualDisplayMode") &&
         NSClassFromString(@"CGVirtualDisplaySettings") &&
         NSClassFromString(@"CGVirtualDisplay");
}

bool MacPhoneDisplay::Is(CGDirectDisplayID id) {
  if (!id || CGDisplayVendorNumber(id) != kMacVirtualDisplayVendor ||
      CGDisplayModelNumber(id) != kMacVirtualDisplayProduct)
    return false;
  const auto serial = CGDisplaySerialNumber(id);
  return serial >= kFirstSerial && serial <= kLastSerial;
}

MacPhoneDisplay::~MacPhoneDisplay() { Hide(); }

CGDirectDisplayID MacPhoneDisplay::id() const {
  return display_ ? ((__bridge CDVirtualDisplay*)display_).displayID : kCGNullDirectDisplay;
}

void MacPhoneDisplay::Show(const PhoneScreenFit& fit) {
  if (display_ && fit_ == fit) return;
  const bool reshape = display_ && fit_ && fit_->portrait == fit.portrait;
  fit_ = fit;
  target_ = fit.Base();
  if (reshape) {
    @autoreleasepool {
      @try {
        if ([(__bridge CDVirtualDisplay*)display_ applySettings:Settings(fit)]) {
          state_ = State::starting;
          helper_tried_ = settled_ = false;
          settled_at_ = Clock::now() + 800ms;
          deadline_ = Clock::now() + 6s;
          return;
        }
      } @catch (NSException* exception) {
        LOG_WARN("Phone display reshape failed: {}", exception.name.UTF8String);
      }
    }
  }
  Retire();
  identity_ = 0;
  state_ = Create() ? State::starting : State::failed;
}

bool MacPhoneDisplay::Create() {
  if (!Supported()) return false;
  @autoreleasepool {
    @try {
      const auto limit = PhoneScreenFit::MaxPixels(fit_->portrait);
      const auto base = fit_->Base();
      CDVirtualDisplayDescriptor* descriptor =
          [[NSClassFromString(@"CGVirtualDisplayDescriptor") alloc] init];
      descriptor.name = @"YunDesk Phone";
      descriptor.maxPixelsWide = uint32_t(limit.width);
      descriptor.maxPixelsHigh = uint32_t(limit.height);
      // About 160 points per inch, so macOS treats it as a Retina panel.
      descriptor.sizeInMillimeters =
          CGSizeMake(base.width * 25.4 / 160, base.height * 25.4 / 160);
      descriptor.vendorID = kMacVirtualDisplayVendor;
      descriptor.productID = kMacVirtualDisplayProduct;
      descriptor.serialNum = Serial(fit_->portrait, identity_);
      CDVirtualDisplay* screen =
          [(CDVirtualDisplay*)[NSClassFromString(@"CGVirtualDisplay") alloc]
              initWithDescriptor:descriptor];
      if (!screen || ![screen applySettings:Settings(*fit_)]) return false;
      display_ = CFBridgingRetain(screen);
    } @catch (NSException* exception) {
      LOG_WARN("Phone display API failed: {}", exception.name.UTF8String);
      return false;
    }
  }
  online_ = helper_tried_ = settled_ = false;
  deadline_ = Clock::now() + 6s;
  release_after_ = Clock::now() + 2500ms;
  LOG_INFO("Created phone display: id={}, base={}x{}, identity={}", id(), target_.width,
           target_.height, identity_);
  return true;
}

void MacPhoneDisplay::Retire() {
  ReapHelper(true);
  if (!display_) return;
  CFTypeRef retiring = display_;
  display_ = nullptr;
  online_ = false;
  // Tearing a display down while WindowServer still registers it can wedge it.
  const auto delay =
      std::chrono::duration_cast<std::chrono::nanoseconds>(release_after_ - Clock::now());
  if (delay.count() > 0) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, delay.count()),
                   dispatch_get_main_queue(), ^{ CFRelease(retiring); });
  } else {
    CFRelease(retiring);
  }
  LOG_INFO("Retiring phone display");
}

void MacPhoneDisplay::Hide() {
  Retire();
  fit_.reset();
  target_ = {};
  state_ = State::off;
}

void MacPhoneDisplay::SwitchTo(PhoneScreenFit::Size size) {
  if (!display_ || !fit_ || size == target_ ||
      std::find(fit_->sizes.begin(), fit_->sizes.end(), size) == fit_->sizes.end())
    return;
  ReapHelper(true);
  target_ = size;
  helper_tried_ = settled_ = false;
  settled_at_ = Clock::now();
  deadline_ = Clock::now() + 6s;
}

bool MacPhoneDisplay::AtTarget() const {
  CGDisplayModeRef mode = CGDisplayCopyDisplayMode(id());
  const bool matches = Matches(mode, target_);
  if (mode) CGDisplayModeRelease(mode);
  return matches;
}

void MacPhoneDisplay::ReapHelper(bool force) {
  if (!helper_) return;
  int status = 0;
  pid_t result = waitpid(helper_, &status, WNOHANG);
  if (result == 0 && force) {
    kill(helper_, SIGKILL);
    result = waitpid(helper_, &status, 0);
  }
  if (result == 0) return;
  if (!force && !(result == helper_ && WIFEXITED(status) && WEXITSTATUS(status) == 0))
    LOG_WARN("Phone display mode helper did not finish cleanly");
  helper_ = 0;
}

MacPhoneDisplay::State MacPhoneDisplay::Update() {
  if (!display_ || state_ == State::failed) return state_;
  const auto now = Clock::now();
  if (!online_) {
    if (CGDisplayIsOnline(id()) == 1) {
      online_ = true;
      // macOS still applies its remembered mode for a moment.
      settled_at_ = now + 800ms;
      deadline_ = now + 6s;
    } else if (now >= deadline_) {
      LOG_WARN("Phone display did not come online: identity={}", identity_);
      Retire();
      if (++identity_ >= kIdentities || !Create()) state_ = State::failed;
    }
    return state_;
  }
  if (CGDisplayIsOnline(id()) != 1) {
    LOG_WARN("Phone display went offline");
    Retire();
    return state_ = State::failed;
  }
  ReapHelper(false);
  if (settled_ || now < settled_at_) return state_;
  if (AtTarget()) {
    settled_ = true;
    return state_ = State::on;
  }
  if (!helper_ && !helper_tried_) {
    helper_tried_ = true;
    char path[4096];
    uint32_t size = sizeof(path);
    if (_NSGetExecutablePath(path, &size) == 0) {
      const std::string display = std::to_string(id()), width = std::to_string(target_.width),
                        height = std::to_string(target_.height);
      char* arguments[] = {path, const_cast<char*>(kMacPhoneDisplayModeArgument),
                           const_cast<char*>(display.c_str()), const_cast<char*>(width.c_str()),
                           const_cast<char*>(height.c_str()), nullptr};
      // Do not leak sockets into the helper; keep only standard streams.
      posix_spawnattr_t attributes;
      posix_spawnattr_init(&attributes);
      posix_spawnattr_setflags(&attributes, POSIX_SPAWN_CLOEXEC_DEFAULT);
      if (posix_spawn(&helper_, path, nullptr, &attributes, arguments, *_NSGetEnviron()) != 0) {
        helper_ = 0;
        LOG_WARN("Could not start the phone display mode helper");
      }
      posix_spawnattr_destroy(&attributes);
    }
  }
  if (now >= deadline_) {
    ReapHelper(true);
    // Every registered size has the right proportions, so any of them is usable.
    CGDisplayModeRef mode = CGDisplayCopyDisplayMode(id());
    if (mode) {
      target_ = {int(CGDisplayModeGetWidth(mode)), int(CGDisplayModeGetHeight(mode))};
      CGDisplayModeRelease(mode);
    }
    LOG_WARN("Phone display kept {}x{}", target_.width, target_.height);
    settled_ = true;
    return state_ = State::on;
  }
  return state_;
}

int RunMacPhoneDisplayMode(int argc, char* argv[]) {
  if (argc != 5) return 2;
  const auto id = CGDirectDisplayID(std::strtoul(argv[2], nullptr, 10));
  const PhoneScreenFit::Size size{std::atoi(argv[3]), std::atoi(argv[4])};
  if (!MacPhoneDisplay::Is(id)) return 2;
  const void* key = kCGDisplayShowDuplicateLowResolutionModes;
  const void* value = kCFBooleanTrue;
  // A new mode table takes a moment to be listed.
  for (int attempt = 0; attempt < 30; ++attempt) {
    CFDictionaryRef options = CFDictionaryCreate(nullptr, &key, &value, 1,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFArrayRef modes = CGDisplayCopyAllDisplayModes(id, options);
    if (options) CFRelease(options);
    CGError result = kCGErrorNoneAvailable;
    for (CFIndex index = 0; modes && index < CFArrayGetCount(modes); ++index) {
      auto mode = static_cast<CGDisplayModeRef>(
          const_cast<void*>(CFArrayGetValueAtIndex(modes, index)));
      if (!Matches(mode, size)) continue;
      CGDisplayConfigRef config = nullptr;
      if (CGBeginDisplayConfiguration(&config) != kCGErrorSuccess) break;
      if (CGConfigureDisplayWithDisplayMode(config, id, mode, nullptr) != kCGErrorSuccess) {
        CGCancelDisplayConfiguration(config);
        break;
      }
      // An app-only change would be undone as soon as this helper exits.
      result = CGCompleteDisplayConfiguration(config, kCGConfigureForSession);
      break;
    }
    if (modes) CFRelease(modes);
    if (result == kCGErrorSuccess) return 0;
    usleep(100 * 1000);
  }
  return 1;
}

}  // namespace crossdesk

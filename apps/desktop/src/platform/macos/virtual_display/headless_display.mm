// Display creation adapted from Snug 2.8.0 (MIT), VirtualDisplayService.swift.
// The private CoreGraphics declarations originate from FreeDisplay via Snug.
// See apps/desktop/resources/macos/Snug-LICENSE.txt.
#import <AppKit/AppKit.h>

#include "headless_display.h"
#include "display_info.h"
#include "display_resolution_mac.h"
#include "rd_log.h"

#include <algorithm>
#include <vector>

// Look up the classes at runtime so a macOS change cannot prevent app launch.
@interface CDVirtualDisplayDescriptor : NSObject
@property(copy) NSString* name;
@property CGSize sizeInMillimeters;
@property uint32_t maxPixelsWide, maxPixelsHigh, vendorID, productID, serialNum;
@end

@interface CDVirtualDisplayMode : NSObject
- (instancetype)initWithWidth:(NSUInteger)width height:(NSUInteger)height
                  refreshRate:(double)rate;
@end

@interface CDVirtualDisplaySettings : NSObject
@property BOOL hiDPI;
@property(copy) NSArray* modes;
@end

@interface CDVirtualDisplay : NSObject
- (instancetype)initWithDescriptor:(CDVirtualDisplayDescriptor*)descriptor;
- (BOOL)applySettings:(CDVirtualDisplaySettings*)settings;
@property(readonly) CGDirectDisplayID displayID;
@end

namespace crossdesk {
namespace {

constexpr uint32_t kVendor = 0x4352;
constexpr uint32_t kProduct = 1;
constexpr uint32_t kHeadlessSerial = 1;
constexpr uint32_t kPrivacySerial = 2;
constexpr uint32_t kMaxDisplayDimension = 3840;

CDVirtualDisplay* CreateDisplay(uint32_t serial = kHeadlessSerial) {
  Class descriptor_class = NSClassFromString(@"CGVirtualDisplayDescriptor");
  Class mode_class = NSClassFromString(@"CGVirtualDisplayMode");
  Class settings_class = NSClassFromString(@"CGVirtualDisplaySettings");
  Class display_class = NSClassFromString(@"CGVirtualDisplay");
  if (!descriptor_class || !mode_class || !settings_class || !display_class)
    return nil;

  // The privacy display has its own identity and keeps its landscape mode list.
  const bool supports_portrait = serial == kHeadlessSerial;
  @try {
    CDVirtualDisplayDescriptor* descriptor = [[descriptor_class alloc] init];
    descriptor.name = @(kCrossDeskVirtualDisplayName);
    descriptor.maxPixelsWide = kMaxDisplayDimension;
    descriptor.maxPixelsHigh = supports_portrait ? kMaxDisplayDimension
                                                : kMaxDisplayDimension * 9 / 16;
    descriptor.sizeInMillimeters = CGSizeMake(509, 286);
    // Stable identity, distinct from standalone Snug screens.
    descriptor.vendorID = kVendor;
    descriptor.productID = kProduct;
    descriptor.serialNum = serial;

    CDVirtualDisplay* screen = [(CDVirtualDisplay*)[display_class alloc]
        initWithDescriptor:descriptor];
    if (!screen) return nil;
    CDVirtualDisplaySettings* settings = [[settings_class alloc] init];
    settings.hiDPI = NO;
    NSMutableArray* landscape_modes = [NSMutableArray array];
    NSMutableArray* standard_landscape_modes = [NSMutableArray array];
    const auto add_modes = [&](NSMutableArray* modes, NSMutableArray* standard_modes,
                               bool portrait) {
      for (NSUInteger width : {1920u, kMaxDisplayDimension, 2560u, 1600u, 1280u}) {
        const NSUInteger height = width * 9 / 16;
        for (int refresh : {60, 120, 144}) {
          CDVirtualDisplayMode* mode = [(CDVirtualDisplayMode*)[mode_class alloc]
              initWithWidth:portrait ? height : width height:portrait ? width : height
              refreshRate:refresh];
          if (mode) {
            [modes addObject:mode];
            if (refresh == 60) [standard_modes addObject:mode];
          }
        }
      }
    };
    // Keep 1080p60 first as the preferred mode. Register both orientations on
    // the same display so ScreenCaptureKit can keep its selected display ID.
    // Prefer HiDPI (Retina 2x backing) for sharp text, falling back to 1x if rejected.
    add_modes(landscape_modes, standard_landscape_modes, false);
    NSMutableArray* portrait_modes = [NSMutableArray array];
    NSMutableArray* standard_portrait_modes = [NSMutableArray array];
    if (supports_portrait) {
      add_modes(portrait_modes, standard_portrait_modes, true);
    }
    // For privacy display-off isolation (kPrivacySerial), prefer 1:1 native
    // 1080p60 first so collapsing multi-monitor onto a single virtual screen
    // avoids a 3840x2160 (4x pixel) Retina backing buffer overload by default.
    const std::initializer_list<BOOL> hidpi_order =
        (serial == kPrivacySerial) ? std::initializer_list<BOOL>{NO, YES}
                                   : std::initializer_list<BOOL>{YES, NO};
    for (BOOL hidpi : hidpi_order) {
      settings.hiDPI = hidpi;
      if (supports_portrait) {
        @try {
          settings.modes = [landscape_modes arrayByAddingObjectsFromArray:portrait_modes];
          if ([screen applySettings:settings]) return screen;
          settings.modes = [standard_landscape_modes
              arrayByAddingObjectsFromArray:standard_portrait_modes];
          if ([screen applySettings:settings]) return screen;
        } @catch (NSException* exception) {
          LOG_WARN("macOS virtual display portrait modes (hiDPI={}) failed: {}",
                   hidpi ? "YES" : "NO", exception.name.UTF8String);
        }
      }
      settings.modes = landscape_modes;
      if ([screen applySettings:settings]) return screen;
      settings.modes = standard_landscape_modes;
      if ([screen applySettings:settings]) return screen;
    }
    return nil;
  } @catch (NSException* exception) {
    LOG_WARN("macOS virtual display API failed: {}", exception.name.UTF8String);
    return nil;
  }
}

// A monitorless Mac can report a 1080p synthetic output instead of an empty
// list. Leave all other outputs (including sleeping panels and Snug) alone.
bool IsSystemPlaceholder(CGDirectDisplayID id) {
  return !CGDisplayIsBuiltin(id) && CGDisplayVendorNumber(id) == 0x756e6b6e &&
         CGDisplayModelNumber(id) == 0x76697274;  // 'unkn' / 'virt'
}

}  // namespace

CFTypeRef CreateMacPrivacyVirtualDisplay(CGDirectDisplayID& id) {
  auto* screen = CreateDisplay(kPrivacySerial);
  if (!screen) return nullptr;
  id = screen.displayID;
  return CFBridgingRetain(screen);
}

MacHeadlessDisplay::~MacHeadlessDisplay() { Release(); }

const char* MacHeadlessDisplay::NameFor(CGDirectDisplayID id) {
  return CGDisplayVendorNumber(id) == kVendor && CGDisplayModelNumber(id) == kProduct &&
         CGDisplaySerialNumber(id) == kHeadlessSerial ? kCrossDeskVirtualDisplayName : nullptr;
}

void MacHeadlessDisplay::Release() {
  if (display_) {
    // Snug waits at least 2.5 s before retiring a newly created screen. A
    // rapid settings toggle must not tear it down mid-registration in WindowServer.
    CFTypeRef retiring = display_;
    display_ = nullptr;
    const auto delay = std::chrono::duration_cast<std::chrono::nanoseconds>(
        release_after_ - std::chrono::steady_clock::now());
    if (delay.count() > 0) {
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, delay.count()),
                     dispatch_get_main_queue(), ^{ CFRelease(retiring); });
    } else {
      CFRelease(retiring);
    }
    LOG_INFO("Retiring macOS headless virtual display");
  }
  next_check_ = {};
}

void MacHeadlessDisplay::Update(bool enabled, bool capturing, int frame_rate) {
  if (!enabled) {
    if (!capturing) Release();
    return;
  }
  const auto now = std::chrono::steady_clock::now();
  if (now < next_check_) return;
  next_check_ = now + std::chrono::seconds(2);

  uint32_t count = 0;
  if (CGGetOnlineDisplayList(0, nullptr, &count) != kCGErrorSuccess) return;
  std::vector<CGDirectDisplayID> ids(count);
  if (count && CGGetOnlineDisplayList(count, ids.data(), &count) != kCGErrorSuccess) return;
  ids.resize(count);
  CDVirtualDisplay* owned = (__bridge CDVirtualDisplay*)display_;
  const CGDirectDisplayID owned_id = owned ? owned.displayID : kCGNullDirectDisplay;
  bool owned_online = false;
  for (auto id : ids) {
    if (id == owned_id) {
      owned_online = true;
    } else if (!IsSystemPlaceholder(id)) {
      // Retain the negotiated stream until the final controller disconnects.
      if (owned && !capturing) Release();
      return;
    }
  }
  if (owned_online) {
    const int refresh = std::max(60, frame_rate);
    CGDisplayModeRef current = CGDisplayCopyDisplayMode(owned_id);
    if (current) {
      const bool needs_change = std::abs(CGDisplayModeGetRefreshRate(current) - refresh) >= 0.5;
      CGDisplayModeRelease(current);
      if (!needs_change) return;
      MacResolutionModes modes(owned_id);
      if (const auto mode = modes.AtRefreshRate(refresh))
        CGDisplaySetDisplayMode(owned_id, mode, nullptr);
    }
    return;
  }
  if (owned) Release();
  @autoreleasepool {
    CDVirtualDisplay* screen = CreateDisplay();
    if (screen) {
      display_ = CFBridgingRetain(screen);
      release_after_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(2500);
      LOG_INFO("Created macOS headless virtual display: id={}", screen.displayID);
    } else {
      LOG_WARN("Could not create macOS headless virtual display; keeping system output");
    }
  }
  // Allow WindowServer to publish the new screen; rate-limit failed attempts.
  next_check_ = now + std::chrono::seconds(8);
}

}  // namespace crossdesk

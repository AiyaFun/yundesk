/*
 * @Author: DI JUNKUN
 * @Date: 2026-11-11
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _DISPLAY_RESOLUTION_MAC_H_
#define _DISPLAY_RESOLUTION_MAC_H_

#include <ColorSync/ColorSync.h>
#include <CoreGraphics/CoreGraphics.h>
#include <IOKit/graphics/IOGraphicsTypes.h>
#include <dlfcn.h>
#include <objc/message.h>
#include <objc/runtime.h>

#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <tuple>

#include "../virtual_display/headless_display.h"
#include "display_info.h"
#include <display_resolution.h>

namespace crossdesk {

inline DisplayResolution MacDisplayResolution(CGDisplayModeRef mode) {
  if (!mode)
    return {};
  // Desktop dimensions shown in the resolution picker.
  const auto width = CGDisplayModeGetWidth(mode);
  const auto height = CGDisplayModeGetHeight(mode);
  if (width > 32768 || height > 32768)
    return {};
  return {int(width), int(height)};
}

inline std::optional<DisplayResolution> MacDisplayPixelSize(CGDisplayModeRef mode) {
  if (!mode) return std::nullopt;
  const auto width = CGDisplayModeGetPixelWidth(mode);
  const auto height = CGDisplayModeGetPixelHeight(mode);
  if (!width || !height || width > 32768 || height > 32768) return std::nullopt;
  return DisplayResolution{int(width), int(height)};
}

inline int MacVirtualDisplayOrientation(CGDisplayModeRef mode) {
  const auto size = MacDisplayResolution(mode);
  return size.height > size.width ? 90 : 0;
}

inline bool ResolveMacResolutionDisplay(const DisplayInfo &display,
                                        CGDirectDisplayID &id,
                                        std::string &key) {
  id = static_cast<CGDirectDisplayID>(
      reinterpret_cast<uintptr_t>(display.handle));
  if (!id || !CGDisplayIsOnline(id) || !CGDisplayIsActive(id))
    return false;
  CFUUIDRef uuid = CGDisplayCreateUUIDFromDisplayID(id);
  if (!uuid)
    return false;
  CFStringRef uuid_string = CFUUIDCreateString(nullptr, uuid);
  CFRelease(uuid);
  if (!uuid_string)
    return false;
  char value[128]{};
  const bool valid = CFStringGetCString(uuid_string, value, sizeof(value),
                                        kCFStringEncodingUTF8);
  CFRelease(uuid_string);
  if (!valid)
    return false;
  key = std::to_string(id) + "|" + value;
  return true;
}

// Choices() borrows its mode references from this object.
class MacResolutionModes {
public:
  explicit MacResolutionModes(CGDirectDisplayID display)
      : current(CGDisplayCopyDisplayMode(display)) {
    // The default enumeration can omit the active Retina scaling modes.
    const void *key = kCGDisplayShowDuplicateLowResolutionModes;
    const void *value = kCFBooleanTrue;
    CFDictionaryRef options = CFDictionaryCreate(
        nullptr, &key, &value, 1, &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks);
    modes_ = CGDisplayCopyAllDisplayModes(display, options);
    if (options)
      CFRelease(options);
  }
  ~MacResolutionModes() {
    if (modes_)
      CFRelease(modes_);
    if (current)
      CGDisplayModeRelease(current);
  }
  MacResolutionModes(const MacResolutionModes &) = delete;
  MacResolutionModes &operator=(const MacResolutionModes &) = delete;

  std::vector<CGDisplayModeRef> Choices(
      std::optional<DisplayResolution> pixel_size = std::nullopt) const {
    std::vector<CGDisplayModeRef> result;
    const auto current_size = MacDisplayResolution(current);
    if (!modes_ || !ValidDisplayResolution(current_size))
      return result;
    const double scale = double(CGDisplayModeGetPixelWidth(current)) /
                         CGDisplayModeGetWidth(current);
    const double refresh = CGDisplayModeGetRefreshRate(current);
    const auto rank = [&](CGDisplayModeRef mode) {
      return std::make_tuple(
          std::abs(double(CGDisplayModeGetPixelWidth(mode)) /
                       CGDisplayModeGetWidth(mode) -
                   scale),
          std::abs(CGDisplayModeGetRefreshRate(mode) - refresh),
          CGDisplayModeGetIODisplayModeID(mode) !=
              CGDisplayModeGetIODisplayModeID(current));
    };
    std::map<std::pair<int, int>, CGDisplayModeRef> unique;
    const auto current_key = std::make_pair(current_size.width, current_size.height);
    const bool include_current = !pixel_size || MacDisplayPixelSize(current) == pixel_size;
    if (include_current) unique.emplace(current_key, current);
    for (CFIndex index = 0; index < CFArrayGetCount(modes_); ++index) {
      auto mode = static_cast<CGDisplayModeRef>(
          const_cast<void *>(CFArrayGetValueAtIndex(modes_, index)));
      const auto size = MacDisplayResolution(mode);
      const auto flags = CGDisplayModeGetIOFlags(mode);
      if ((pixel_size && !(MacDisplayPixelSize(mode) == pixel_size)) ||
          !ValidDisplayResolution(size) ||
          !CGDisplayModeIsUsableForDesktopGUI(mode) ||
          (flags & (kDisplayModeInterlacedFlag | kDisplayModeStretchedFlag)))
        continue;
      const auto key = std::make_pair(size.width, size.height);
      auto found = unique.find(key);
      // Prefer the current Retina density and then the closest refresh rate.
      if (found == unique.end() || rank(mode) < rank(found->second))
        unique[key] = mode;
    }
    for (auto it = unique.rbegin(); it != unique.rend(); ++it) {
      result.push_back(it->second);
      if (result.size() == kMaxDisplayResolutionModes) {
        // Keep the active mode selectable even when the wire limit truncates the list.
        if (include_current && it->first > current_key)
          result.back() = current;
        break;
      }
    }
    return result;
  }

  // Change only refresh rate on CrossDesk's own headless display.
  CGDisplayModeRef AtRefreshRate(int hz) const {
    if (!current || !modes_) return nullptr;
    const auto size = MacDisplayResolution(current);
    const auto pixels = MacDisplayPixelSize(current);
    for (CFIndex i = 0; i < CFArrayGetCount(modes_); ++i) {
      auto mode = static_cast<CGDisplayModeRef>(
          const_cast<void *>(CFArrayGetValueAtIndex(modes_, i)));
      if (MacDisplayResolution(mode) == size && MacDisplayPixelSize(mode) == pixels &&
          std::abs(CGDisplayModeGetRefreshRate(mode) - hz) < 0.5)
        return mode;
    }
    return nullptr;
  }

  // WindowServer may omit some registered modes. Prefer the swapped size,
  // then the nearest available size in that orientation at the same density
  // and refresh rate when possible.
  CGDisplayModeRef OppositeOrientation(CGDisplayModeRef source) const {
    const auto size = MacDisplayResolution(source);
    const auto pixels = MacDisplayPixelSize(source);
    if (!modes_ || !ValidDisplayResolution(size) || !pixels) return nullptr;
    const bool portrait = size.height <= size.width;
    const double density = double(pixels->width) / size.width;
    const double refresh = CGDisplayModeGetRefreshRate(source);
    CGDisplayModeRef closest = nullptr;
    std::tuple<int, double, double> closest_rank;
    for (CFIndex index = 0; index < CFArrayGetCount(modes_); ++index) {
      auto mode = static_cast<CGDisplayModeRef>(
          const_cast<void *>(CFArrayGetValueAtIndex(modes_, index)));
      const auto mode_size = MacDisplayResolution(mode);
      const auto mode_pixels = MacDisplayPixelSize(mode);
      if (!ValidDisplayResolution(mode_size) || !mode_pixels ||
          mode_size.width == mode_size.height ||
          portrait != (mode_size.height > mode_size.width) ||
          !CGDisplayModeIsUsableForDesktopGUI(mode) ||
          (CGDisplayModeGetIOFlags(mode) &
              (kDisplayModeInterlacedFlag | kDisplayModeStretchedFlag)))
        continue;
      const auto rank = std::make_tuple(
          std::abs(mode_size.width - size.height) + std::abs(mode_size.height - size.width),
          std::abs(double(mode_pixels->width) / mode_size.width - density),
          std::abs(CGDisplayModeGetRefreshRate(mode) - refresh));
      if (!closest || rank < closest_rank) {
        closest = mode;
        closest_rank = rank;
      }
    }
    return closest;
  }

  CGDisplayModeRef current;

private:
  CFArrayRef modes_;
};

inline std::vector<DisplayResolutionInfo>
QueryMacDisplayResolutions(const std::vector<DisplayInfo> &displays) {
  std::vector<DisplayResolutionInfo> result;
  for (int index = 0;
       index < int(displays.size()) && index < kMaxResolutionDisplays;
       ++index) {
    DisplayResolutionInfo info;
    info.display_id = index;
    CGDirectDisplayID id = 0;
    if (!ResolveMacResolutionDisplay(displays[index], id, info.display_key))
      continue;
    MacResolutionModes modes(id);
    info.current = MacDisplayResolution(modes.current);
    info.pixel_size = MacDisplayPixelSize(modes.current);
    if (!ValidDisplayResolution(info.current))
      continue;
    for (auto mode : modes.Choices())
      info.modes.push_back(MacDisplayResolution(mode));
    result.push_back(std::move(info));
  }
  return result;
}

inline bool ApplyMacDisplayResolution(const std::vector<DisplayInfo> &displays,
                                      const DisplayResolutionChange &change,
                                      std::optional<DisplayResolution> pixel_size = std::nullopt) {
  if (change.display_id < 0 || change.display_id >= int(displays.size()) ||
      !ValidDisplayResolution(change.resolution))
    return false;
  CGDirectDisplayID id = 0;
  std::string key;
  if (!ResolveMacResolutionDisplay(displays[change.display_id], id, key) ||
      key != change.display_key)
    return false;
  MacResolutionModes modes(id);
  const auto matches = [&](CGDisplayModeRef mode) {
    return MacDisplayResolution(mode) == change.resolution &&
           (!pixel_size || MacDisplayPixelSize(mode) == pixel_size);
  };
  if (matches(modes.current)) return true;
  for (auto mode : modes.Choices(pixel_size)) {
    if (!(MacDisplayResolution(mode) == change.resolution))
      continue;
    // A synchronous, application-lifetime change; never persist remote choices
    // in the user's permanent display configuration.
    if (CGDisplaySetDisplayMode(id, mode, nullptr) != kCGErrorSuccess)
      return false;
    CGDisplayModeRef applied = CGDisplayCopyDisplayMode(id);
    const bool accepted = matches(applied);
    if (applied)
      CGDisplayModeRelease(applied);
    if (!accepted)
      CGDisplaySetDisplayMode(id, modes.current, nullptr);
    return accepted;
  }
  return false;
}

inline bool SameMacResolutionMode(CGDisplayModeRef mode,
                                  CGDisplayModeRef original) {
  return mode && original &&
         MacDisplayResolution(mode) == MacDisplayResolution(original) &&
         CGDisplayModeGetPixelWidth(mode) ==
             CGDisplayModeGetPixelWidth(original) &&
         CGDisplayModeGetPixelHeight(mode) ==
             CGDisplayModeGetPixelHeight(original) &&
         CGDisplayModeGetRefreshRate(mode) ==
             CGDisplayModeGetRefreshRate(original);
}

inline std::function<bool()>
CaptureMacDisplayResolution(const std::vector<DisplayInfo> &displays,
                            const DisplayResolutionChange &change) {
  if (change.display_id < 0 || change.display_id >= int(displays.size()))
    return {};
  const auto display = displays[change.display_id];
  CGDirectDisplayID id = 0;
  std::string key;
  if (!ResolveMacResolutionDisplay(display, id, key) ||
      key != change.display_key)
    return {};
  // Retain the exact mode, including Retina pixel density and refresh rate.
  std::shared_ptr<CGDisplayMode> original(CGDisplayCopyDisplayMode(id),
                                          [](CGDisplayModeRef mode) {
                                            if (mode)
                                              CGDisplayModeRelease(mode);
                                          });
  if (!original)
    return {};
  return [display, key, original] {
    CGDirectDisplayID id = 0;
    std::string current_key;
    if (!ResolveMacResolutionDisplay(display, id, current_key) ||
        current_key != key)
      return false;
    MacResolutionModes modes(id);
    auto target = original.get();
    // Headless orientation is encoded in the mode. Restore the original size
    // in the current orientation, matching the physical-display policy.
    if (modes.current && MacHeadlessDisplay::NameFor(id) &&
        MacVirtualDisplayOrientation(modes.current) != MacVirtualDisplayOrientation(target)) {
      target = modes.OppositeOrientation(target);
      if (!target) return false;
    }
    if (SameMacResolutionMode(modes.current, target)) return true;
    if (CGDisplaySetDisplayMode(id, target, nullptr) != kCGErrorSuccess) return false;
    CGDisplayModeRef current = CGDisplayCopyDisplayMode(id);
    const bool restored = SameMacResolutionMode(current, target);
    if (current) CGDisplayModeRelease(current);
    return restored;
  };
}

struct MacDisplayOrientationInfo {
  int orientation = 0;
  bool can_change = false;
  bool valid = false;
};

inline bool EnsureMonitorPanelLoaded() {
  static bool loaded = [] {
    return dlopen("/System/Library/PrivateFrameworks/MonitorPanel.framework/MonitorPanel",
                  RTLD_LAZY) != nullptr;
  }();
  return loaded;
}

inline MacDisplayOrientationInfo QueryMacDisplayOrientation(CGDirectDisplayID target_id) {
  MacDisplayOrientationInfo info{};
  if (!target_id) return info;
  if (MacHeadlessDisplay::NameFor(target_id)) {
    MacResolutionModes modes(target_id);
    if (ValidDisplayResolution(MacDisplayResolution(modes.current))) {
      info.orientation = MacVirtualDisplayOrientation(modes.current);
      info.can_change = modes.OppositeOrientation(modes.current) != nullptr;
      info.valid = true;
    }
    return info;
  }
  if (!EnsureMonitorPanelLoaded()) return info;
  Class mgr_cls = objc_getClass("MPDisplayMgr");
  if (!mgr_cls) return info;
  using AllocInitFn = id (*)(id, SEL);
  using IdFn = id (*)(id, SEL);
  using CountFn = unsigned long (*)(id, SEL);
  using AtIndexFn = id (*)(id, SEL, unsigned long);
  using UIntFn = uint32_t (*)(id, SEL);
  using IntFn = int (*)(id, SEL);
  using BoolFn = bool (*)(id, SEL);
  using VoidFn = void (*)(id, SEL);

  id mgr = reinterpret_cast<AllocInitFn>(objc_msgSend)(
      reinterpret_cast<id>(mgr_cls), sel_registerName("alloc"));
  if (!mgr) return info;
  mgr = reinterpret_cast<IdFn>(objc_msgSend)(mgr, sel_registerName("init"));
  if (!mgr) return info;

  id displays = reinterpret_cast<IdFn>(objc_msgSend)(mgr, sel_registerName("displays"));
  if (displays) {
    const unsigned long count =
        reinterpret_cast<CountFn>(objc_msgSend)(displays, sel_registerName("count"));
    for (unsigned long i = 0; i < count; ++i) {
      id d = reinterpret_cast<AtIndexFn>(objc_msgSend)(
          displays, sel_registerName("objectAtIndex:"), i);
      if (!d) continue;
      const uint32_t did =
          reinterpret_cast<UIntFn>(objc_msgSend)(d, sel_registerName("displayID"));
      if (did == target_id) {
        info.orientation =
            reinterpret_cast<IntFn>(objc_msgSend)(d, sel_registerName("orientation"));
        info.can_change =
            reinterpret_cast<BoolFn>(objc_msgSend)(d, sel_registerName("canChangeOrientation"));
        info.valid = true;
        break;
      }
    }
  }
  reinterpret_cast<VoidFn>(objc_msgSend)(mgr, sel_registerName("release"));
  return info;
}

inline bool SetMacDisplayOrientation(CGDirectDisplayID target_id, int degrees) {
  if (!target_id || (degrees != 0 && degrees != 90 && degrees != 180 && degrees != 270))
    return false;
  if (MacHeadlessDisplay::NameFor(target_id)) {
    if (degrees != 0 && degrees != 90) return false;
    MacResolutionModes modes(target_id);
    if (!ValidDisplayResolution(MacDisplayResolution(modes.current))) return false;
    if (MacVirtualDisplayOrientation(modes.current) == degrees) return true;
    const auto target = modes.OppositeOrientation(modes.current);
    if (!target || CGDisplaySetDisplayMode(target_id, target, nullptr) != kCGErrorSuccess)
      return false;
    CGDisplayModeRef applied = CGDisplayCopyDisplayMode(target_id);
    const bool accepted = SameMacResolutionMode(applied, target);
    if (applied) CGDisplayModeRelease(applied);
    if (!accepted) CGDisplaySetDisplayMode(target_id, modes.current, nullptr);
    return accepted;
  }
  if (!EnsureMonitorPanelLoaded()) return false;
  Class mgr_cls = objc_getClass("MPDisplayMgr");
  if (!mgr_cls) return false;
  using AllocInitFn = id (*)(id, SEL);
  using IdFn = id (*)(id, SEL);
  using CountFn = unsigned long (*)(id, SEL);
  using AtIndexFn = id (*)(id, SEL, unsigned long);
  using UIntFn = uint32_t (*)(id, SEL);
  using IntFn = int (*)(id, SEL);
  using BoolFn = bool (*)(id, SEL);
  using SetIntFn = void (*)(id, SEL, int);
  using VoidFn = void (*)(id, SEL);

  id mgr = reinterpret_cast<AllocInitFn>(objc_msgSend)(
      reinterpret_cast<id>(mgr_cls), sel_registerName("alloc"));
  if (!mgr) return false;
  mgr = reinterpret_cast<IdFn>(objc_msgSend)(mgr, sel_registerName("init"));
  if (!mgr) return false;

  bool applied = false;
  id displays = reinterpret_cast<IdFn>(objc_msgSend)(mgr, sel_registerName("displays"));
  if (displays) {
    const unsigned long count =
        reinterpret_cast<CountFn>(objc_msgSend)(displays, sel_registerName("count"));
    for (unsigned long i = 0; i < count; ++i) {
      id d = reinterpret_cast<AtIndexFn>(objc_msgSend)(
          displays, sel_registerName("objectAtIndex:"), i);
      if (!d) continue;
      const uint32_t did =
          reinterpret_cast<UIntFn>(objc_msgSend)(d, sel_registerName("displayID"));
      if (did != target_id) continue;
      const bool can_change =
          reinterpret_cast<BoolFn>(objc_msgSend)(d, sel_registerName("canChangeOrientation"));
      const int current =
          reinterpret_cast<IntFn>(objc_msgSend)(d, sel_registerName("orientation"));
      if (current == degrees) {
        applied = true;
        break;
      }
      if (!can_change) break;
      reinterpret_cast<SetIntFn>(objc_msgSend)(
          d, sel_registerName("setOrientation:"), degrees);
      applied = true;
      break;
    }
  }
  reinterpret_cast<VoidFn>(objc_msgSend)(mgr, sel_registerName("release"));
  return applied;
}

} // namespace crossdesk

#endif

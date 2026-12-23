#ifndef CROSSDESK_FOREIGN_ACCESSIBILITY_H_
#define CROSSDESK_FOREIGN_ACCESSIBILITY_H_

#include <ApplicationServices/ApplicationServices.h>
#include <unistd.h>

// Accessibility queries for worker threads.
//
// HIServices answers a query about the calling process in that process, on the
// calling thread. From a worker that runs AppKit and Slint's accessibility
// adapter next to the UI thread and aborts with "RefCell already borrowed".
//
// Checking the focused application first and then asking the system-wide element
// is not enough: focus can move to our window between the two calls, which is
// what a remote click does. So a worker never asks the system-wide element for
// a focused element. It asks one application whose pid is known to be foreign.
namespace crossdesk::foreign_accessibility {

// Reads the pid stored in the reference; sends no query.
inline bool IsOwn(AXUIElementRef element) {
  pid_t pid = 0;
  return element && AXUIElementGetPid(element, &pid) == kAXErrorSuccess &&
         pid == getpid();
}

inline AXUIElementRef CopyElement(AXUIElementRef element, CFStringRef name) {
  CFTypeRef value = nullptr;
  if (AXUIElementCopyAttributeValue(element, name, &value) != kAXErrorSuccess ||
      !value)
    return nullptr;
  if (CFGetTypeID(value) != AXUIElementGetTypeID()) {
    CFRelease(value);
    return nullptr;
  }
  return static_cast<AXUIElementRef>(value);
}

// The focused element of another application, or null when there is none or
// this application has the focus. The caller releases the result.
inline AXUIElementRef CopyFocusedElement(float timeout_seconds) {
  AXUIElementRef system = AXUIElementCreateSystemWide();
  if (!system) return nullptr;
  AXUIElementSetMessagingTimeout(system, timeout_seconds);
  AXUIElementRef application =
      CopyElement(system, kAXFocusedApplicationAttribute);
  CFRelease(system);
  if (!application) return nullptr;
  AXUIElementRef focused = nullptr;
  if (!IsOwn(application)) {
    AXUIElementSetMessagingTimeout(application, timeout_seconds);
    focused = CopyElement(application, kAXFocusedUIElementAttribute);
  }
  CFRelease(application);
  if (focused && IsOwn(focused)) {
    CFRelease(focused);
    return nullptr;
  }
  if (focused) AXUIElementSetMessagingTimeout(focused, timeout_seconds);
  return focused;
}

// True when this process owns the window under a point. Our panels above the
// floating level are click-through covers and do not take part in hit tests.
inline bool OwnWindowAt(CGPoint point) {
  CFArrayRef windows = CGWindowListCopyWindowInfo(
      kCGWindowListOptionOnScreenOnly, kCGNullWindowID);
  if (!windows) return false;
  const auto number = [](CFDictionaryRef info, CFStringRef key, double missing) {
    const auto value =
        static_cast<CFNumberRef>(CFDictionaryGetValue(info, key));
    double result = missing;
    if (value) CFNumberGetValue(value, kCFNumberDoubleType, &result);
    return result;
  };
  bool own = false;
  for (CFIndex index = 0; index < CFArrayGetCount(windows); ++index) {
    const auto info =
        static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(windows, index));
    const auto bounds = static_cast<CFDictionaryRef>(
        CFDictionaryGetValue(info, kCGWindowBounds));
    CGRect frame{};
    if (!bounds || !CGRectMakeWithDictionaryRepresentation(bounds, &frame) ||
        !CGRectContainsPoint(frame, point) ||
        number(info, kCGWindowAlpha, 1) <= 0)
      continue;
    const bool ours = number(info, kCGWindowOwnerPID, 0) == getpid();
    const double level = number(info, kCGWindowLayer, 0);
    if (ours && level > CGWindowLevelForKey(kCGFloatingWindowLevelKey)) continue;
    // Other processes' overlays may be click-through, so look below them.
    if (!ours && level > CGWindowLevelForKey(kCGNormalWindowLevelKey)) continue;
    own = ours;
    break;
  }
  CFRelease(windows);
  return own;
}

}  // namespace crossdesk::foreign_accessibility

#endif  // CROSSDESK_FOREIGN_ACCESSIBILITY_H_

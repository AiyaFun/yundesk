#import <AppKit/AppKit.h>
#include <ApplicationServices/ApplicationServices.h>
#include <objc/runtime.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <thread>

#include "../src/platform/macos/foreign_accessibility.h"
#include "macos_accessibility_thread_test.h"

// An accessibility query that a process makes about itself runs on the calling
// thread. The host's text focus probe reached the Slint window that way after a
// remote click, while the UI thread was building the accessibility tree, and
// the app aborted with "RefCell already borrowed" (v3.8.9).

namespace {

constexpr auto kQueryTime = std::chrono::seconds(2);
constexpr auto kTimeLimit = std::chrono::seconds(20);

[[noreturn]] void Finish(bool ok, const char* message) {
  std::fprintf(stderr, "%s: %s\n", ok ? "PASS" : "FAIL", message);
  _exit(ok ? 0 : 1);
}

NSView* SlintView() {
  for (NSWindow* window in NSApp.windows)
    if ([NSStringFromClass(object_getClass(window.contentView))
            containsString:@"Winit"])
      return window.contentView;
  return nil;
}

// Runs on a worker, like the host's focus probe.
void QueryFromWorker(NSView* view) {
  AXUIElementRef own = AXUIElementCreateApplication(getpid());
  if (!crossdesk::foreign_accessibility::IsOwn(own))
    Finish(false, "own application is not recognized");
  const auto end = std::chrono::steady_clock::now() + kQueryTime;
  while (std::chrono::steady_clock::now() < end) {
    @autoreleasepool {
      CFTypeRef focused = nullptr;
      AXUIElementCopyAttributeValue(own, kAXFocusedUIElementAttribute, &focused);
      if (focused) CFRelease(focused);
      if ([view accessibilityFocusedUIElement] || [view accessibilityChildren] ||
          [view accessibilityHitTest:NSMakePoint(10, 10)])
        Finish(false, "a worker thread reached the accessibility tree");
      if (AXUIElementRef foreign =
              crossdesk::foreign_accessibility::CopyFocusedElement(0.12f)) {
        if (crossdesk::foreign_accessibility::IsOwn(foreign))
          Finish(false, "the focused element belongs to this process");
        CFRelease(foreign);
      }
    }
  }
  CFRelease(own);
}

// Assistive clients are answered on the UI thread. The first query requests the
// tree, and the event loop then builds it.
void CheckUiThread(NSView* view) {
  (void)[view accessibilityChildren];
  slint::Timer::single_shot(std::chrono::milliseconds(300), [view] {
    NSArray* children = [view accessibilityChildren];
    if (children.count == 0 ||
        [[children.firstObject accessibilityChildren] count] == 0)
      Finish(false, "the UI thread has no accessibility tree");
    Finish(true, "accessibility stays on the UI thread");
  });
}

}  // namespace

int main() {
  std::thread([] {
    std::this_thread::sleep_for(kTimeLimit);
    Finish(false, "timed out");
  }).detach();

  auto window = crossdesk::ui::AccessibilityThreadWindow::create();
  window->show();
  // Launch Services does not notify a process without a login session, and
  // winit creates its windows only after the notification.
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 500 * NSEC_PER_MSEC),
                 dispatch_get_main_queue(), ^{
    if (SlintView()) return;
    [NSApp.delegate applicationDidFinishLaunching:
        [NSNotification notificationWithName:NSApplicationDidFinishLaunchingNotification
                                      object:NSApp]];
  });
  slint::Timer wait_for_view;
  wait_for_view.start(slint::TimerMode::Repeated, std::chrono::milliseconds(100),
                      [&wait_for_view] {
    NSView* view = SlintView();
    if (!view) return;
    wait_for_view.stop();
    std::thread([view] {
      QueryFromWorker(view);
      slint::invoke_from_event_loop([view] { CheckUiThread(view); });
    }).detach();
  });
  slint::run_event_loop(slint::EventLoopMode::RunUntilQuit);
  Finish(false, "the event loop ended");
}

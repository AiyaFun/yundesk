// The window handling against scripted applications. Accessibility and window
// queries are replaced, so no window on this machine is touched.
#import <AppKit/AppKit.h>
#include <ApplicationServices/ApplicationServices.h>

#include <fstream>
#include <iostream>
#include <thread>

@interface TestWindow : NSObject
@property CGWindowID number;
@property CGRect frame;
@property CGSize minimum;
@property BOOL minimized, fullScreen, closed;
@end
@implementation TestWindow
@end
@interface TestApplication : NSObject
@property pid_t processIdentifier;
@property(copy) NSString *bundleIdentifier, *localizedName;
@property(copy) NSURL* bundleURL;
@property NSApplicationActivationPolicy activationPolicy;
@property BOOL terminated, active, hidden;
@property(strong) NSMutableArray<TestWindow*>* windows;
+ (instancetype)runningApplicationWithProcessIdentifier:(pid_t)pid;
- (BOOL)terminate;
- (BOOL)forceTerminate;
- (BOOL)unhide;
- (BOOL)activateWithOptions:(NSUInteger)options;
@end
@interface TestWorkspace : NSObject
@property(readonly) NSArray<TestApplication*>* runningApplications;
+ (instancetype)sharedWorkspace;
- (NSURL*)URLForApplicationWithBundleIdentifier:(NSString*)identifier;
- (NSImage*)iconForFile:(NSString*)path;
- (void)openApplicationAtURL:(NSURL*)url configuration:(id)configuration completionHandler:(id)handler;
@end

static NSMutableArray<TestApplication*>* applications;
static bool trusted = true;
static int zoom_keys = 0;
@implementation TestApplication
+ (instancetype)runningApplicationWithProcessIdentifier:(pid_t)pid {
  for (TestApplication* app in applications) if (app.processIdentifier == pid) return app;
  return nil;
}
- (BOOL)terminate { return YES; }
- (BOOL)forceTerminate { return YES; }
- (BOOL)unhide { self.hidden = NO; return YES; }
- (BOOL)activateWithOptions:(NSUInteger)options { return YES; }
@end
@implementation TestWorkspace
+ (instancetype)sharedWorkspace { static TestWorkspace* shared = [TestWorkspace new]; return shared; }
- (NSArray*)runningApplications { return applications; }
- (NSURL*)URLForApplicationWithBundleIdentifier:(NSString*)identifier { return nil; }
- (NSImage*)iconForFile:(NSString*)path { return [NSImage imageWithSize:NSMakeSize(64, 64) flipped:NO drawingHandler:^BOOL(NSRect rect) { [NSColor.redColor set]; NSRectFill(rect); return YES; }]; }
- (void)openApplicationAtURL:(NSURL*)url configuration:(id)configuration completionHandler:(id)handler {}
@end

static AXUIElementRef FakeApplication(pid_t pid) {
  return (AXUIElementRef)CFBridgingRetain([TestApplication runningApplicationWithProcessIdentifier:pid] ?: (id)[NSNull null]);
}
static AXError FakeCopy(AXUIElementRef element, CFStringRef name, CFTypeRef* value) {
  id object = (__bridge id)element; NSString* key = (__bridge NSString*)name; id result = nil;
  if ([object isKindOfClass:TestApplication.class] && [key isEqual:@"AXWindows"])
    result = [[object windows] filteredArrayUsingPredicate:[NSPredicate predicateWithFormat:@"closed == NO"]];
  if ([object isKindOfClass:TestWindow.class]) {
    TestWindow* window = object; CGPoint origin = window.frame.origin; CGSize size = window.frame.size;
    if ([key isEqual:@"AXSubrole"]) result = @"AXStandardWindow";
    else if ([key isEqual:@"AXTitle"]) result = @"标题";
    else if ([key isEqual:@"AXMinimized"]) result = @(window.minimized);
    else if ([key isEqual:@"AXFullScreen"]) result = @(window.fullScreen);
    else if ([key isEqual:@"AXCloseButton"]) result = window;
    else if ([key isEqual:@"AXPosition"]) result = CFBridgingRelease(AXValueCreate(kAXValueTypeCGPoint, &origin));
    else if ([key isEqual:@"AXSize"]) result = CFBridgingRelease(AXValueCreate(kAXValueTypeCGSize, &size));
  }
  if (!result) return kAXErrorNoValue;
  *value = CFBridgingRetain(result);
  return kAXErrorSuccess;
}
static std::string journal_path;
static bool journal_was_written_first = true;
static AXError FakeSet(AXUIElementRef element, CFStringRef name, CFTypeRef value) {
  TestWindow* window = (__bridge id)element; NSString* key = (__bridge NSString*)name; CGRect frame = window.frame;
  if ([key isEqual:@"AXPosition"] || [key isEqual:@"AXSize"]) {
    if (!std::ifstream(journal_path)) journal_was_written_first = false;
    if ([key isEqual:@"AXPosition"]) AXValueGetValue((AXValueRef)value, kAXValueTypeCGPoint, &frame.origin);
    else {
      AXValueGetValue((AXValueRef)value, kAXValueTypeCGSize, &frame.size);
      frame.size.width = std::max(frame.size.width, window.minimum.width);
      frame.size.height = std::max(frame.size.height, window.minimum.height);
    }
    window.frame = frame;
  } else if ([key isEqual:@"AXMinimized"]) window.minimized = [(__bridge id)value boolValue];
  else if ([key isEqual:@"AXFullScreen"]) window.fullScreen = [(__bridge id)value boolValue];
  return kAXErrorSuccess;
}
static AXError FakePerform(AXUIElementRef element, CFStringRef action) {
  if ([(__bridge NSString*)action isEqual:@"AXPress"]) ((TestWindow*)(__bridge id)element).closed = YES;
  return kAXErrorSuccess;
}
static AXError FakeTimeout(AXUIElementRef, float) { return kAXErrorSuccess; }
extern "C" AXError FakeWindowID(AXUIElementRef element, CGWindowID* number) {
  id object = (__bridge id)element;
  *number = [object isKindOfClass:TestWindow.class] ? [(TestWindow*)object number] : 0;
  return *number ? kAXErrorSuccess : kAXErrorFailure;
}
extern "C" AXUIElementRef FakeRemote(CFDataRef) { return nullptr; }
static Boolean FakeTrusted() { return trusted; }
static CFArrayRef FakeWindowList(CGWindowListOption, CGWindowID) {
  NSMutableArray* list = [NSMutableArray array];
  for (TestApplication* app in applications) for (TestWindow* window in app.windows)
    if (!window.closed && !window.minimized)
      [list addObject:@{@"kCGWindowLayer": @0, @"kCGWindowOwnerPID": @(app.processIdentifier), @"kCGWindowNumber": @(window.number)}];
  return (CFArrayRef)CFBridgingRetain(list);
}
static CFArrayRef FakeDescription(CFArrayRef ids) {
  const auto number = CGWindowID(uintptr_t(CFArrayGetValueAtIndex(ids, 0)));
  for (TestApplication* app in applications) for (TestWindow* window in app.windows)
    if (window.number == number && !window.closed)
      return (CFArrayRef)CFBridgingRetain(@[@{@"kCGWindowOwnerPID": @(app.processIdentifier)}]);
  return (CFArrayRef)CFBridgingRetain(@[]);
}
static void FakePost(pid_t, CGEventRef event) {
  if (CGEventGetType(event) == kCGEventKeyDown)
    zoom_keys += CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode) == 0x18 ? 1 : -1;
}

#define NSRunningApplication TestApplication
#define NSWorkspace TestWorkspace
#define AXUIElementCreateApplication FakeApplication
#define AXUIElementCopyAttributeValue FakeCopy
#define AXUIElementSetAttributeValue FakeSet
#define AXUIElementPerformAction FakePerform
#define AXUIElementSetMessagingTimeout FakeTimeout
#define _AXUIElementGetWindow FakeWindowID
#define _AXUIElementCreateWithRemoteToken FakeRemote
#define AXIsProcessTrusted FakeTrusted
#define CGWindowListCopyWindowInfo FakeWindowList
#define CGWindowListCreateDescriptionFromArray FakeDescription
#define CGEventPostToPid FakePost
#include "platform/macos/gui/runtime/phone_workspace.mm"

using namespace crossdesk;
static int failures = 0;
static void Expect(bool condition, const char* message) {
  if (condition) return;
  std::cerr << "FAILED: " << message << "\n";
  ++failures;
}

int main() {
  @autoreleasepool {
    const auto make = [](pid_t pid, NSString* identifier, std::vector<CGWindowID> numbers) {
      TestApplication* app = [TestApplication new];
      app.processIdentifier = pid; app.bundleIdentifier = identifier; app.localizedName = identifier;
      app.bundleURL = [NSURL fileURLWithPath:@"/Applications/Test.app"];
      app.windows = [NSMutableArray array];
      for (auto number : numbers) {
        TestWindow* window = [TestWindow new];
        window.number = number; window.frame = CGRectMake(100 + number, 50, 1200, 800);
        [app.windows addObject:window];
      }
      return app;
    };
    TestApplication* editor = make(70001, @"com.microsoft.VSCode", {11, 12});
    TestApplication* wide = make(70002, @"com.example.wide", {21});
    applications = [NSMutableArray arrayWithObjects:editor, wide, nil];
    wide.windows[0].minimum = CGSizeMake(700, 300);
    wide.windows[0].minimized = YES;
    editor.windows[1].fullScreen = YES;

    NSString* folder = [@(std::filesystem::temp_directory_path().c_str()) stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
    [NSFileManager.defaultManager createDirectoryAtPath:folder withIntermediateDirectories:YES attributes:nil error:nil];
    journal_path = std::string(folder.UTF8String) + "/windows.json";

    MacPhoneWorkspace* target = nullptr;
    std::vector<int> resizes;
    const auto screen = [](double width) {
      return MacPhoneWorkspace::Screen{5, CGRectMake(3000, 30, width, width * 2), CGRectZero, true};
    };
    auto workspace = std::make_unique<MacPhoneWorkspace>(journal_path,
        [&](uint64_t sequence, int width, int) {
          resizes.push_back(width);
          target->SetScreen(screen(std::max(540, width)), sequence);
        });
    target = workspace.get();
    unsigned next = 0;
    const auto call = [&](json request) {
      request["request_id"] = ++next;
      dispatch_semaphore_t done = dispatch_semaphore_create(0);
      json result;
      workspace->Handle(request, [&](json reply) { result = std::move(reply); dispatch_semaphore_signal(done); });
      if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC))) return json{{"error", "NO_REPLY"}};
      return result;
    };
    const auto open = [&](const char* app, const char* window) {
      auto result = call({{"op", "open"}, {"app_id", app}, {"window_id", window}});
      if (std::getenv("PHONE_TEST_VERBOSE")) std::cerr << window << " " << result.dump() << "\n";
      return result;
    };

    Expect(open("com.microsoft.VSCode", "70001:11")["error"] == "PHONE_SCREEN_OFF", "opening needs the display");
    auto list = call({{"op", "list"}});
    Expect(list["ok"] == true && list["type"] == "yundesk_apps_status" && list["request_id"] == next &&
           list["apps"].size() == 2 && list["apps"][0]["windows"].size() == 2, "applications are listed");
    Expect(list["apps"][1]["windows"][0]["minimized"] == true, "minimized windows are marked");

    workspace->SetScreen(screen(540));
    TestWindow* first = editor.windows[0];
    const CGRect original = first.frame;
    Expect(open("com.microsoft.VSCode", "70001:11")["ok"] == true, "a window opens");
    Expect(CGRectEqualToRect(first.frame, CGRectMake(3000, 30, 540, 1080)), "it fills the display");
    Expect(zoom_keys == 2, "an editor is enlarged on a phone");
    Expect(journal_was_written_first, "the original place is stored before the window moves");
    list = call({{"op", "list"}});
    Expect(list["apps"][0]["windows"][0]["placed"] == true && list["apps"][0]["windows"][0]["zoom"] == true, "it is marked as placed");
    call({{"op", "zoom"}, {"steps", 1}});
    Expect(zoom_keys == 3, "the text size can be changed");
    Expect(call({{"op", "zoom"}, {"steps", 5}})["error"] == "INVALID_ARGUMENT", "only one step at a time");

    resizes.clear();
    Expect(open("com.example.wide", "70002:21")["ok"] == true, "another window replaces it");
    Expect(CGRectEqualToRect(first.frame, original) && zoom_keys == 0, "the previous window returns unchanged");
    Expect(resizes == std::vector<int>({0, 700}) && wide.windows[0].frame.size.width == 700 && !wide.windows[0].minimized,
           "a window with a minimum width selects a larger size");

    Expect(open("com.microsoft.VSCode", "70001:12")["ok"] == true && !editor.windows[1].fullScreen, "a full screen window opens");
    Expect(wide.windows[0].minimized, "a minimized window is minimized again");
    workspace->SetScreen(screen(600));
    Expect(call({{"op", "list"}})["ok"] == true && editor.windows[1].frame.size.width == 600, "a new display size refills the window");
    Expect(call({{"op", "restore"}})["ok"] == true && editor.windows[1].fullScreen, "restoring returns to full screen");
    Expect(!std::ifstream(journal_path), "nothing is left in the journal");

    Expect(open("com.example.wide", "70001:11")["error"] == "NOT_FOUND", "a window of another application is refused");
    Expect(open("com.example.wide", "70002:21;")["error"] == "INVALID_ARGUMENT", "malformed window ids are refused");
    Expect(open("com.example.wide", "70002:99")["error"] == "NOT_FOUND", "a closed window is reported");
    Expect(call({{"op", "open"}, {"app_id", 5}})["error"] == "INVALID_ARGUMENT", "wrong types are refused");
    Expect(call({{"op", "dance"}, {"app_id", "a"}})["error"] == "UNSUPPORTED", "unknown operations are refused");
    Expect(!call({{"op", "icon"}, {"app_id", "com.example.wide"}})["icon"].get<std::string>().empty(), "icons are encoded");
    Expect(call({{"op", "close"}, {"app_id", "com.microsoft.VSCode"}, {"window_id", "70001:12"}})["ok"] == true && editor.windows[1].closed, "windows close");
    trusted = false;
    Expect(call({{"op", "list"}})["error"] == "ACCESSIBILITY_PERMISSION_REQUIRED", "a missing permission is reported");
    trusted = true;

    // A crash leaves the journal; the next start undoes the placement.
    open("com.microsoft.VSCode", "70001:11");
    std::string saved;
    { std::ifstream file(journal_path); std::getline(file, saved); }
    workspace.reset();
    Expect(CGRectEqualToRect(first.frame, original), "quitting restores the window");
    first.frame = CGRectMake(0, 0, 540, 1080);
    { std::ofstream file(journal_path); file << saved; }
    workspace = std::make_unique<MacPhoneWorkspace>(journal_path, [](uint64_t, int, int) {});
    target = workspace.get();
    call({{"op", "list"}});
    Expect(CGRectEqualToRect(first.frame, original), "the next start restores it after a crash");
    { std::ofstream file(journal_path); file << "[{\"pid\":\"x\"},5]"; }
    workspace = std::make_unique<MacPhoneWorkspace>(journal_path, [](uint64_t, int, int) {});
    Expect(call({{"op", "list"}})["ok"] == true, "a damaged journal is ignored");
    workspace.reset();
    [NSFileManager.defaultManager removeItemAtPath:folder error:nil];
  }
  if (!failures) std::cout << "phone workspace tests passed\n";
  return failures != 0;
}

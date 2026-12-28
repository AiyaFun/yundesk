// The window handling follows measurements published by Snug (MIT), WindowService.swift
// and NewWindowMenu.swift. See apps/desktop/resources/macos/Snug-LICENSE.txt.
#include "phone_workspace.h"

#import <AppKit/AppKit.h>
#include <ApplicationServices/ApplicationServices.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "rd_log.h"

extern "C" AXError _AXUIElementGetWindow(AXUIElementRef element, CGWindowID* window);
extern "C" AXUIElementRef _AXUIElementCreateWithRemoteToken(CFDataRef token);

namespace crossdesk {
namespace {

using nlohmann::json;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr float kTimeout = 1.0f;
constexpr float kProbeTimeout = 0.25f;
constexpr size_t kMaxReply = 48 * 1000;
constexpr int kMaxPending = 16;
constexpr int kDefaultPhoneZoom = 2;
constexpr int kMaxZoom = 8;

// An accessibility element. Never create one for this process: HIServices would
// answer on this thread and race the UI (see foreign_accessibility.h).
using Element = id;
AXUIElementRef AX(Element element) { return (__bridge AXUIElementRef)element; }

Element Application(pid_t pid) {
  if (pid <= 0 || pid == getpid()) return nil;
  Element element = CFBridgingRelease(AXUIElementCreateApplication(pid));
  AXUIElementSetMessagingTimeout(AX(element), kTimeout);
  return element;
}

id Attribute(Element element, CFStringRef name) {
  CFTypeRef value = nullptr;
  if (!element || AXUIElementCopyAttributeValue(AX(element), name, &value) != kAXErrorSuccess)
    return nil;
  return CFBridgingRelease(value);
}

NSString* Text(Element element, CFStringRef name) {
  id value = Attribute(element, name);
  return [value isKindOfClass:NSString.class] ? value : @"";
}

bool Flag(Element element, CFStringRef name) {
  id value = Attribute(element, name);
  return [value isKindOfClass:NSNumber.class] && [value boolValue];
}

void Set(Element element, CFStringRef name, CFTypeRef value) {
  AXUIElementSetAttributeValue(AX(element), name, value);
}

NSArray* Elements(Element element, CFStringRef name) {
  id value = Attribute(element, name);
  if (![value isKindOfClass:NSArray.class]) return @[];
  for (id item in value)
    if (CFGetTypeID((__bridge CFTypeRef)item) == AXUIElementGetTypeID())
      AXUIElementSetMessagingTimeout(AX(item), kTimeout);
  return value;
}

CGWindowID WindowID(Element element) {
  CGWindowID window = 0;
  return element && _AXUIElementGetWindow(AX(element), &window) == kAXErrorSuccess ? window : 0;
}

std::optional<CGRect> Frame(Element element) {
  id position = Attribute(element, kAXPositionAttribute), size = Attribute(element, kAXSizeAttribute);
  CGRect frame{};
  if (!position || !size ||
      CFGetTypeID((__bridge CFTypeRef)position) != AXValueGetTypeID() ||
      CFGetTypeID((__bridge CFTypeRef)size) != AXValueGetTypeID() ||
      !AXValueGetValue((__bridge AXValueRef)position, kAXValueTypeCGPoint, &frame.origin) ||
      !AXValueGetValue((__bridge AXValueRef)size, kAXValueTypeCGSize, &frame.size))
    return std::nullopt;
  return frame;
}

bool Near(CGFloat a, CGFloat b) { return std::abs(a - b) < 2; }
bool Same(const CGRect& a, const CGRect& b) {
  return Near(a.origin.x, b.origin.x) && Near(a.origin.y, b.origin.y) &&
         Near(a.size.width, b.size.width) && Near(a.size.height, b.size.height);
}

std::string Utf8(NSString* text) { return text.UTF8String ?: ""; }

std::string Trimmed(NSString* text, NSUInteger limit) {
  if (text.length > limit) {
    const NSRange whole = [text rangeOfComposedCharacterSequencesForRange:NSMakeRange(0, limit)];
    text = [text substringWithRange:whole];
  }
  return Utf8(text);
}

std::string AppId(NSRunningApplication* app) {
  if (app.bundleIdentifier.length) return Utf8(app.bundleIdentifier);
  return app.bundleURL.path.length ? "path:" + Utf8(app.bundleURL.path) : std::string{};
}

NSArray<NSRunningApplication*>* RegularApps() {
  NSMutableArray* apps = [NSMutableArray array];
  for (NSRunningApplication* app in NSWorkspace.sharedWorkspace.runningApplications)
    if (app.activationPolicy == NSApplicationActivationPolicyRegular && !app.terminated &&
        app.processIdentifier > 0 && app.processIdentifier != getpid() && !AppId(app).empty())
      [apps addObject:app];
  return apps;
}

struct ServerWindow {
  pid_t pid;
  CGWindowID id;
};

// Ordinary windows on screen, front to back.
std::vector<ServerWindow> FrontToBack() {
  std::vector<ServerWindow> result;
  NSArray* windows = CFBridgingRelease(CGWindowListCopyWindowInfo(
      kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID));
  for (NSDictionary* info in windows) {
    if ([info[(__bridge NSString*)kCGWindowLayer] intValue] != 0) continue;
    result.push_back({[info[(__bridge NSString*)kCGWindowOwnerPID] intValue],
                      [info[(__bridge NSString*)kCGWindowNumber] unsignedIntValue]});
  }
  return result;
}

// Asks WindowServer rather than the application, which may be hung.
bool WindowExists(pid_t pid, CGWindowID window) {
  const void* values[] = {reinterpret_cast<const void*>(uintptr_t(window))};
  CFArrayRef ids = CFArrayCreate(nullptr, values, 1, nullptr);
  NSArray* found = CFBridgingRelease(CGWindowListCreateDescriptionFromArray(ids));
  CFRelease(ids);
  if (!found) return true;
  NSDictionary* info = found.firstObject;
  return info && [info[(__bridge NSString*)kCGWindowOwnerPID] intValue] == pid;
}

bool Zoomable(const std::string& app_id) {
  static const std::set<std::string> apps = {
      "com.mitchellh.ghostty", "com.apple.Terminal", "com.googlecode.iterm2",
      "com.microsoft.VSCode", "com.todesktop.230313mzl4w4u92", "dev.zed.Zed"};
  return apps.contains(app_id);
}

struct Placement {
  pid_t pid = 0;
  CGWindowID window = 0;
  std::string app_id;
  CGRect frame{};
  bool full_screen = false;
  bool minimized = false;
  int zoom = 0;
};

json ToJson(const Placement& item) {
  return {{"pid", item.pid}, {"window", item.window}, {"app_id", item.app_id},
          {"x", item.frame.origin.x}, {"y", item.frame.origin.y},
          {"width", item.frame.size.width}, {"height", item.frame.size.height},
          {"full_screen", item.full_screen}, {"minimized", item.minimized}, {"zoom", item.zoom}};
}

Placement FromJson(const json& value) {
  Placement item;
  item.pid = value.at("pid").get<int>();
  item.window = value.at("window").get<uint32_t>();
  item.app_id = value.at("app_id").get<std::string>();
  item.frame = CGRectMake(value.at("x").get<double>(), value.at("y").get<double>(),
                          value.at("width").get<double>(), value.at("height").get<double>());
  item.full_screen = value.at("full_screen").get<bool>();
  item.minimized = value.at("minimized").get<bool>();
  item.zoom = std::clamp(value.at("zoom").get<int>(), -kMaxZoom, kMaxZoom);
  return item;
}

struct Failure {
  const char* code;
};

}  // namespace

struct MacPhoneWorkspace::State : std::enable_shared_from_this<State> {
  dispatch_queue_t queue = dispatch_queue_create("cn.iyunci.yundesk.phone-windows",
                                                 DISPATCH_QUEUE_SERIAL);
  const std::filesystem::path journal;
  const ResizeDisplay resize;
  std::atomic<bool> stopping{false};
  std::atomic<int> pending{0};

  std::mutex mutex;
  std::condition_variable changed;
  std::optional<Screen> screen;     // Guarded by mutex.
  uint64_t answered = 0;            // Guarded by mutex.
  uint64_t waiting_for = 0;         // Guarded by mutex.

  // The rest is used on the queue only.
  uint64_t sequence = 0;
  std::vector<Placement> records;
  CGWindowID placed = 0;
  struct Scan {
    NSArray* windows;
    Clock::time_point at;
  };
  std::map<pid_t, Scan> other_spaces;

  State(std::filesystem::path path, ResizeDisplay callback)
      : journal(std::move(path)), resize(std::move(callback)) {}

  void Post(std::function<void()> work) {
    auto self = shared_from_this();
    dispatch_async(queue, ^{
      @autoreleasepool {
        (void)self;
        work();
      }
    });
  }

  bool Sleep(Clock::duration duration) {
    std::unique_lock lock(mutex);
    changed.wait_for(lock, duration, [&] { return stopping.load(); });
    return !stopping;
  }

  std::optional<Screen> CurrentScreen() {
    std::lock_guard lock(mutex);
    return screen;
  }

  // --- Journal. Written before a window moves, so a crash can be undone.
  void Save() {
    std::error_code error;
    if (records.empty()) {
      std::filesystem::remove(journal, error);
      return;
    }
    json items = json::array();
    for (const auto& record : records) items.push_back(ToJson(record));
    const auto temporary = journal.string() + ".tmp";
    {
      std::ofstream file(temporary, std::ios::trunc);
      file << items.dump();
      if (!file.flush()) throw Failure{"FAILED"};
    }
    std::filesystem::rename(temporary, journal, error);
    if (error) throw Failure{"FAILED"};
  }

  void Load() {
    std::ifstream file(journal);
    if (!file) return;
    const auto items = json::parse(file, nullptr, false);
    if (!items.is_array()) return;
    for (const auto& item : items) {
      try {
        auto record = FromJson(item);
        // A process ID can be reused after a restart.
        NSRunningApplication* app =
            [NSRunningApplication runningApplicationWithProcessIdentifier:record.pid];
        if (app && AppId(app) == record.app_id && record.pid != getpid())
          records.push_back(std::move(record));
      } catch (const std::exception&) {
      }
    }
  }

  // --- Windows
  // AXWindows omits other Spaces. Their elements can only be found by trying
  // element numbers, as AltTab does; the result is cached because it is slow.
  NSArray* OtherSpaces(pid_t pid) {
    const auto now = Clock::now();
    const auto cached = other_spaces.find(pid);
    if (cached != other_spaces.end() && now - cached->second.at < 10s) return cached->second.windows;
    NSMutableArray* found = [NSMutableArray array];
    uint8_t token[20]{};
    memcpy(token, &pid, 4);
    const int32_t magic = 0x636f636f;
    memcpy(token + 8, &magic, 4);
    for (uint64_t number = 0; number < 1000 && !stopping; ++number) {
      memcpy(token + 12, &number, 8);
      NSData* data = [NSData dataWithBytes:token length:sizeof(token)];
      Element element =
          CFBridgingRelease(_AXUIElementCreateWithRemoteToken((__bridge CFDataRef)data));
      if (!element) continue;
      AXUIElementSetMessagingTimeout(AX(element), kProbeTimeout);
      CFTypeRef role = nullptr;
      const auto error = AXUIElementCopyAttributeValue(AX(element), kAXRoleAttribute, &role);
      NSString* text = CFBridgingRelease(role);
      if (error == kAXErrorCannotComplete) return found;  // Hung: do not cache a partial result.
      if (error != kAXErrorSuccess || ![text isEqual:(__bridge NSString*)kAXWindowRole]) continue;
      AXUIElementSetMessagingTimeout(AX(element), kTimeout);
      [found addObject:element];
    }
    other_spaces[pid] = {found, now};
    return found;
  }

  std::vector<std::pair<CGWindowID, Element>> Windows(pid_t pid, bool every_space) {
    std::vector<std::pair<CGWindowID, Element>> result;
    std::set<CGWindowID> seen;
    const auto add = [&](NSArray* elements) {
      for (id element in elements) {
        if (![Text(element, kAXSubroleAttribute)
                isEqual:(__bridge NSString*)kAXStandardWindowSubrole]) continue;
        const auto window = WindowID(element);
        if (window && seen.insert(window).second) result.emplace_back(window, element);
      }
    };
    Element application = Application(pid);
    if (!application) return result;
    CFTypeRef value = nullptr;
    const auto error =
        AXUIElementCopyAttributeValue(AX(application), kAXWindowsAttribute, &value);
    if (value) CFRelease(value);
    if (error == kAXErrorCannotComplete) return result;  // Hung.
    add(Elements(application, kAXWindowsAttribute));
    if (every_space) add(OtherSpaces(pid));
    return result;
  }

  Element Find(pid_t pid, CGWindowID window) {
    for (const auto& [id, element] : Windows(pid, false))
      if (id == window) return element;
    other_spaces.erase(pid);
    for (const auto& [id, element] : Windows(pid, true))
      if (id == window) return element;
    return nil;
  }

  // Applications clamp to the display they believe they are on, so set the size
  // on both sides of the move and retry until it stays the same.
  std::optional<CGRect> Move(Element element, CGRect target) {
    std::optional<CGRect> now;
    for (int attempt = 0; attempt < 10; ++attempt) {
      id size = CFBridgingRelease(AXValueCreate(kAXValueTypeCGSize, &target.size));
      id origin = CFBridgingRelease(AXValueCreate(kAXValueTypeCGPoint, &target.origin));
      Set(element, kAXSizeAttribute, (__bridge CFTypeRef)size);
      Set(element, kAXPositionAttribute, (__bridge CFTypeRef)origin);
      Set(element, kAXSizeAttribute, (__bridge CFTypeRef)size);
      if (!Sleep(200ms)) return now;
      const auto previous = now;
      now = Frame(element);
      if (!now || Same(*now, target)) return now;
      if (previous && Same(*previous, *now) && Near(now->origin.x, target.origin.x) &&
          Near(now->origin.y, target.origin.y))
        return now;  // A minimum or maximum size of the application.
    }
    return now;
  }

  bool WaitFor(Clock::duration limit, const std::function<bool()>& done) {
    const auto deadline = Clock::now() + limit;
    while (!done()) {
      if (Clock::now() >= deadline || !Sleep(200ms)) return false;
    }
    return true;
  }

  void Activate(pid_t pid, Element window) {
    AXUIElementPerformAction(AX(window), kAXRaiseAction);
    Set(window, kAXMainAttribute, kCFBooleanTrue);
    dispatch_async(dispatch_get_main_queue(), ^{
      [[NSRunningApplication runningApplicationWithProcessIdentifier:pid] activateWithOptions:0];
    });
  }

  void SendZoom(pid_t pid, Element window, int steps) {
    if (!steps) return;
    AXUIElementPerformAction(AX(window), kAXRaiseAction);
    Set(window, kAXMainAttribute, kCFBooleanTrue);
    const CGKeyCode key = steps > 0 ? 0x18 : 0x1b;  // = and -
    for (int step = 0; step < std::abs(steps); ++step) {
      for (bool down : {true, false}) {
        CGEventRef event = CGEventCreateKeyboardEvent(nullptr, key, down);
        if (!event) continue;
        CGEventSetFlags(event, kCGEventFlagMaskCommand);
        CGEventPostToPid(pid, event);
        CFRelease(event);
      }
      if (!Sleep(80ms)) return;
    }
  }

  // Waits for the UI thread to answer, then returns the current screen.
  std::optional<Screen> Resize(CGFloat width, CGFloat height) {
    uint64_t wanted;
    {
      std::lock_guard lock(mutex);
      if (!screen) return std::nullopt;
      wanted = waiting_for = ++sequence;
    }
    resize(wanted, int(std::ceil(width)), int(std::ceil(height)));
    std::unique_lock lock(mutex);
    changed.wait_for(lock, 8s, [&] { return stopping || !screen || answered >= wanted; });
    waiting_for = 0;
    return screen;
  }

  // True when nothing is left to restore for this record.
  bool Restore(const Placement& record) {
    if (!WindowExists(record.pid, record.window)) return true;
    Element window = Find(record.pid, record.window);
    if (!window) return false;
    SendZoom(record.pid, window, -record.zoom);
    if (Flag(window, CFSTR("AXFullScreen"))) {
      Set(window, CFSTR("AXFullScreen"), kCFBooleanFalse);
      Sleep(1200ms);
    }
    const auto now = Move(window, record.frame);
    if (!now) return false;
    if (record.full_screen) Set(window, CFSTR("AXFullScreen"), kCFBooleanTrue);
    if (record.minimized) Set(window, kAXMinimizedAttribute, kCFBooleanTrue);
    return true;
  }

  void RestoreRecords() {
    placed = 0;
    if (records.empty() || !AXIsProcessTrusted()) return;
    std::erase_if(records, [&](const Placement& record) { return Restore(record); });
    if (!records.empty()) LOG_WARN("{} phone windows could not be restored yet", records.size());
    try { Save(); } catch (const Failure&) { LOG_WARN("Could not update the phone window journal"); }
  }

  Placement* PlacedRecord() {
    const auto found = std::find_if(records.begin(), records.end(),
        [&](const Placement& record) { return placed && record.window == placed; });
    return found == records.end() ? nullptr : &*found;
  }

  void Fill(Element window, Screen on) {
    auto now = Move(window, on.area);
    if (!now) throw Failure{"FAILED"};
    if (now->size.width > on.area.size.width + 2 || now->size.height > on.area.size.height + 2) {
      const auto larger = Resize(now->size.width, now->size.height);
      if (!larger) throw Failure{"PHONE_SCREEN_OFF"};
      if (!Move(window, larger->area)) throw Failure{"FAILED"};
    }
  }

  void Place(const std::string& app_id, pid_t pid, CGWindowID id, Element window) {
    if (!CurrentScreen()) throw Failure{"PHONE_SCREEN_OFF"};
    if (placed != id) {
      if (placed || !records.empty()) RestoreRecords();
      const auto frame = Frame(window);
      if (!frame) throw Failure{"FAILED"};
      Placement record{pid, id, app_id, *frame, Flag(window, CFSTR("AXFullScreen")),
                       Flag(window, kAXMinimizedAttribute), 0};
      std::erase_if(records, [&](const Placement& old) { return old.window == id; });
      records.push_back(record);
      Save();
      placed = id;
    }
    if (Flag(window, kAXMinimizedAttribute)) {
      Set(window, kAXMinimizedAttribute, kCFBooleanFalse);
      WaitFor(3s, [&] { return !Flag(window, kAXMinimizedAttribute); });
      Sleep(400ms);
    }
    if (Flag(window, CFSTR("AXFullScreen"))) {
      // Ignored while the window is still animating, so keep asking.
      WaitFor(5s, [&] {
        Set(window, CFSTR("AXFullScreen"), kCFBooleanFalse);
        return !Flag(window, CFSTR("AXFullScreen"));
      });
      Sleep(1200ms);
      if (auto* record = PlacedRecord())
        if (const auto frame = Frame(window)) { record->frame = *frame; Save(); }
    }
    const auto base = Resize(0, 0);
    if (!base) throw Failure{"PHONE_SCREEN_OFF"};
    Fill(window, *base);
    Activate(pid, window);
    auto* record = PlacedRecord();
    if (record && !record->zoom && base->compact && Zoomable(app_id)) {
      record->zoom = kDefaultPhoneZoom;
      Save();
      SendZoom(pid, window, kDefaultPhoneZoom);
    }
  }

  void Refill() {
    const auto on = CurrentScreen();
    const auto* record = PlacedRecord();
    if (!on || !record) return;
    Element window = Find(record->pid, record->window);
    if (!window) return;
    try { Fill(window, *on); } catch (const Failure& failure) {
      LOG_WARN("Could not refill the phone display: {}", failure.code);
    }
  }

  // Windows opened directly on the phone display would keep its narrow size.
  void Sweep(const Screen& leaving) {
    if (CGRectIsEmpty(leaving.home) || !AXIsProcessTrusted()) return;
    std::set<pid_t> visible;
    for (const auto& window : FrontToBack()) visible.insert(window.pid);
    for (NSRunningApplication* app in RegularApps()) {
      if (stopping || !visible.contains(app.processIdentifier)) continue;
      for (const auto& [id, element] : Windows(app.processIdentifier, false)) {
        const auto frame = Frame(element);
        if (!frame || !CGRectContainsPoint(CGDisplayBounds(leaving.id),
                CGPointMake(CGRectGetMidX(*frame), CGRectGetMidY(*frame)))) continue;
        CGRect target = leaving.home;
        target.size.width = std::min(target.size.width, std::max<CGFloat>(frame->size.width, 1000));
        target.size.height = std::min(target.size.height, std::max<CGFloat>(frame->size.height, 700));
        Move(element, target);
      }
    }
  }

  // --- Applications
  NSRunningApplication* Running(const std::string& app_id) {
    for (NSRunningApplication* app in RegularApps())
      if (AppId(app) == app_id) return app;
    return nil;
  }

  std::pair<NSRunningApplication*, CGWindowID> ParseWindow(const std::string& app_id,
                                                           const std::string& window_id) {
    int pid = 0;
    unsigned window = 0;
    char rest = 0;
    if (sscanf(window_id.c_str(), "%d:%u%c", &pid, &window, &rest) != 2) throw Failure{"INVALID_ARGUMENT"};
    for (NSRunningApplication* app in RegularApps())
      if (app.processIdentifier == pid && AppId(app) == app_id) return {app, window};
    throw Failure{"NOT_FOUND"};
  }

  json List(bool& truncated) {
    std::map<pid_t, size_t> app_order;
    std::map<CGWindowID, size_t> window_order;
    for (const auto& window : FrontToBack()) {
      app_order.emplace(window.pid, app_order.size());
      window_order.emplace(window.id, window_order.size());
    }
    const auto rank = [](const auto& order, auto key) {
      const auto found = order.find(key);
      return found == order.end() ? SIZE_MAX : found->second;
    };
    NSArray<NSRunningApplication*>* apps = [RegularApps()
        sortedArrayUsingComparator:^NSComparisonResult(NSRunningApplication* a,
                                                       NSRunningApplication* b) {
          const auto left = rank(app_order, a.processIdentifier);
          const auto right = rank(app_order, b.processIdentifier);
          if (left != right) return left < right ? NSOrderedAscending : NSOrderedDescending;
          return [a.localizedName ?: @"" localizedStandardCompare:b.localizedName ?: @""];
        }];
    std::set<pid_t> alive;
    json result = json::array();
    size_t bytes = 0;
    for (NSRunningApplication* app in apps) {
      if (stopping) break;
      const pid_t pid = app.processIdentifier;
      alive.insert(pid);
      const auto app_id = AppId(app);
      auto windows = Windows(pid, true);
      std::stable_sort(windows.begin(), windows.end(), [&](const auto& a, const auto& b) {
        return rank(window_order, a.first) < rank(window_order, b.first);
      });
      json list = json::array();
      for (const auto& [id, element] : windows) {
        if (list.size() >= 50) { truncated = true; break; }
        list.push_back({{"window_id", std::to_string(pid) + ":" + std::to_string(id)},
                        {"title", Trimmed(Text(element, kAXTitleAttribute), 120)},
                        {"minimized", Flag(element, kAXMinimizedAttribute)},
                        {"placed", id == placed},
                        {"zoom", id == placed && Zoomable(app_id)}});
      }
      json entry{{"app_id", app_id}, {"name", Trimmed(app.localizedName ?: @"", 80)},
                 {"active", bool(app.active)}, {"windows", std::move(list)}};
      bytes += entry.dump(-1, ' ', false, json::error_handler_t::replace).size() + 1;
      if (bytes > kMaxReply - 512) { truncated = true; break; }
      result.push_back(std::move(entry));
    }
    std::erase_if(other_spaces, [&](const auto& entry) { return !alive.contains(entry.first); });
    return result;
  }

  json Installed(bool& truncated) {
    NSFileManager* files = NSFileManager.defaultManager;
    NSMutableDictionary<NSString*, NSString*>* names = [NSMutableDictionary dictionary];
    const auto add = [&](NSString* path) {
      NSString* identifier = [NSBundle bundleWithPath:path].bundleIdentifier;
      if (!identifier.length || names[identifier]) return;
      NSString* name = [files displayNameAtPath:path];
      names[identifier] = [name.pathExtension isEqual:@"app"] ? name.stringByDeletingPathExtension : name;
    };
    for (NSString* root in @[@"/Applications", @"/System/Applications",
                             [NSHomeDirectory() stringByAppendingPathComponent:@"Applications"]]) {
      for (NSString* item in [files contentsOfDirectoryAtPath:root error:nil]) {
        if (stopping) break;
        NSString* path = [root stringByAppendingPathComponent:item];
        if ([item.pathExtension isEqual:@"app"]) { add(path); continue; }
        for (NSString* child in [files contentsOfDirectoryAtPath:path error:nil])
          if ([child.pathExtension isEqual:@"app"]) add([path stringByAppendingPathComponent:child]);
      }
    }
    add(@"/System/Library/CoreServices/Finder.app");
    std::set<std::string> running;
    for (NSRunningApplication* app in RegularApps()) running.insert(AppId(app));
    json result = json::array();
    size_t bytes = 0;
    for (NSString* identifier in [names keysSortedByValueUsingSelector:@selector(localizedStandardCompare:)]) {
      if ([identifier isEqual:NSBundle.mainBundle.bundleIdentifier]) continue;
      json entry{{"app_id", Utf8(identifier)}, {"name", Trimmed(names[identifier], 80)},
                 {"running", running.contains(Utf8(identifier))}};
      bytes += entry.dump(-1, ' ', false, json::error_handler_t::replace).size() + 1;
      if (bytes > kMaxReply - 512) { truncated = true; break; }
      result.push_back(std::move(entry));
    }
    return result;
  }

  std::string Icon(const std::string& app_id) {
    NSString* path = Running(app_id).bundleURL.path;
    if (!path && app_id.rfind("path:", 0) != 0)
      path = [NSWorkspace.sharedWorkspace
          URLForApplicationWithBundleIdentifier:@(app_id.c_str())].path;
    if (!path) throw Failure{"NOT_FOUND"};
    NSImage* icon = [NSWorkspace.sharedWorkspace iconForFile:path];
    NSBitmapImageRep* bitmap = [[NSBitmapImageRep alloc]
        initWithBitmapDataPlanes:nullptr pixelsWide:64 pixelsHigh:64 bitsPerSample:8
        samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace
        bytesPerRow:0 bitsPerPixel:0];
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:bitmap];
    [icon drawInRect:NSMakeRect(0, 0, 64, 64)];
    [NSGraphicsContext restoreGraphicsState];
    NSData* png = [bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    NSString* text = [png base64EncodedStringWithOptions:0];
    if (!text.length || text.length > kMaxReply - 1024) throw Failure{"FAILED"};
    return Utf8(text);
  }

  // The frontmost ordinary window, preferring one that is not minimized.
  std::pair<CGWindowID, Element> MainWindow(pid_t pid) {
    auto windows = Windows(pid, true);
    std::map<CGWindowID, size_t> order;
    for (const auto& window : FrontToBack()) order.emplace(window.id, order.size());
    std::pair<CGWindowID, Element> best{0, nil};
    size_t best_rank = 0;
    for (const auto& [id, element] : windows) {
      const auto found = order.find(id);
      const size_t rank = found != order.end() ? found->second
                          : Flag(element, kAXMinimizedAttribute) ? SIZE_MAX : SIZE_MAX - 1;
      if (!best.first || rank < best_rank) { best = {id, element}; best_rank = rank; }
    }
    return best;
  }

  void Open(const std::string& app_id, const std::string& window_id) {
    if (!CurrentScreen()) throw Failure{"PHONE_SCREEN_OFF"};
    if (!window_id.empty()) {
      const auto [app, id] = ParseWindow(app_id, window_id);
      Element window = Find(app.processIdentifier, id);
      if (!window) throw Failure{"NOT_FOUND"};
      if (app.hidden) [app unhide];
      Place(app_id, app.processIdentifier, id, window);
      return;
    }
    NSRunningApplication* app = Running(app_id);
    if (app) {
      if (app.hidden) [app unhide];
      const auto [id, window] = MainWindow(app.processIdentifier);
      if (id) { Place(app_id, app.processIdentifier, id, window); return; }
    }
    NSURL* url = app ? app.bundleURL
        : app_id.rfind("path:", 0) == 0 ? nil
        : [NSWorkspace.sharedWorkspace URLForApplicationWithBundleIdentifier:@(app_id.c_str())];
    if (!url) throw Failure{"NOT_FOUND"};
    // Opening a running application again makes it show a window.
    [NSWorkspace.sharedWorkspace openApplicationAtURL:url
        configuration:NSWorkspaceOpenConfiguration.configuration completionHandler:nil];
    std::pair<CGWindowID, Element> opened{0, nil};
    pid_t pid = 0;
    WaitFor(8s, [&] {
      NSRunningApplication* started = Running(app_id);
      if (!started) return false;
      pid = started.processIdentifier;
      for (const auto& [id, element] : Windows(pid, false)) { opened = {id, element}; return true; }
      return false;
    });
    if (!opened.first) throw Failure{"TIMEOUT"};
    Sleep(300ms);
    Place(app_id, pid, opened.first, opened.second);
  }

  // Shortcuts differ between applications and Command-N often creates a note or
  // an event instead, so choose the menu item by its title.
  Element NewWindowItem(pid_t pid) {
    struct Item { Element element; NSString* title; NSString* key; int modifiers; bool nested; };
    std::vector<Item> items;
    const auto normalized = [](NSString* title) {
      return [title.lowercaseString stringByTrimmingCharactersInSet:
          [NSCharacterSet characterSetWithCharactersInString:@" .…"]];
    };
    const auto new_window = [&](NSString* title) {
      return [@[@"new window", @"新建窗口", @"新增視窗", @"新視窗", @"新窗口"] containsObject:normalized(title)];
    };
    const auto about_window = [&](NSString* title) {
      return [normalized(title) containsString:@"window"] || [title containsString:@"窗口"] ||
             [title containsString:@"視窗"];
    };
    const auto read = [&](Element element, bool nested) {
      id modifiers = Attribute(element, kAXMenuItemCmdModifiersAttribute);
      return Item{element, Text(element, kAXTitleAttribute), Text(element, kAXMenuItemCmdCharAttribute),
                  [modifiers isKindOfClass:NSNumber.class] ? [modifiers intValue] : 0, nested};
    };
    Element bar = Attribute(Application(pid), kAXMenuBarAttribute);
    NSArray* menus = bar ? Elements(bar, kAXChildrenAttribute) : @[];
    for (NSUInteger index = 1; index < menus.count && !stopping; ++index) {
      for (id item in Elements(Elements(menus[index], kAXChildrenAttribute).firstObject, kAXChildrenAttribute)) {
        auto entry = read(item, false);
        if (!about_window(entry.title)) {
          if (entry.key.length) items.push_back(entry);
          continue;
        }
        Element submenu = Elements(item, kAXChildrenAttribute).firstObject;
        if (!submenu) { items.push_back(entry); continue; }
        if (new_window(entry.title))
          for (id child in Elements(submenu, kAXChildrenAttribute)) items.push_back(read(child, true));
      }
    }
    const std::vector<std::function<bool(const Item&)>> tiers = {
        [&](const Item& item) { return !item.nested && new_window(item.title); },
        [&](const Item& item) { return item.nested && item.key.length > 0; },
        [&](const Item& item) { return item.nested && item.title.length > 0; },
        [&](const Item& item) {
          return about_window(item.title) &&
                 ([normalized(item.title) hasPrefix:@"new "] || [item.title hasPrefix:@"新"]);
        },
        [&](const Item& item) { return about_window(item.title) && [item.key.uppercaseString isEqual:@"N"]; },
        [&](const Item& item) {
          return [@[@"new", @"新建", @"new document", @"新建文稿"] containsObject:normalized(item.title)] &&
                 [item.key.uppercaseString isEqual:@"N"] && item.modifiers == 0;
        }};
    for (const auto& tier : tiers)
      for (const auto& item : items)
        if (tier(item)) return item.element;
    return nil;
  }

  void NewWindow(const std::string& app_id) {
    if (!CurrentScreen()) throw Failure{"PHONE_SCREEN_OFF"};
    NSRunningApplication* app = Running(app_id);
    if (!app) { Open(app_id, {}); return; }
    const pid_t pid = app.processIdentifier;
    std::set<CGWindowID> before;
    for (const auto& [id, _] : Windows(pid, true)) before.insert(id);
    Element item = NewWindowItem(pid);
    if (!item) throw Failure{"UNSUPPORTED"};
    if (AXUIElementPerformAction(AX(item), kAXPressAction) != kAXErrorSuccess) throw Failure{"FAILED"};
    std::pair<CGWindowID, Element> opened{0, nil};
    WaitFor(6s, [&] {
      for (const auto& [id, element] : Windows(pid, false))
        if (!before.contains(id)) { opened = {id, element}; return true; }
      return false;
    });
    if (!opened.first) throw Failure{"TIMEOUT"};
    Sleep(300ms);
    Place(app_id, pid, opened.first, opened.second);
  }

  void Close(const std::string& app_id, const std::string& window_id) {
    const auto [app, id] = ParseWindow(app_id, window_id);
    const pid_t pid = app.processIdentifier;
    const CGWindowID target = id;
    Element window = Find(pid, target);
    Element button = window ? Attribute(window, kAXCloseButtonAttribute) : nil;
    if (!button) throw Failure{"NOT_FOUND"};
    if (AXUIElementPerformAction(AX(button), kAXPressAction) != kAXErrorSuccess) throw Failure{"FAILED"};
    // The application may ask about unsaved changes and keep the window.
    if (WaitFor(1500ms, [&] { return !WindowExists(pid, target); })) {
      std::erase_if(records, [&](const Placement& record) { return record.window == target; });
      Save();
      if (placed == target) { placed = 0; Resize(0, 0); }
    }
  }

  void Zoom(int steps) {
    auto* record = PlacedRecord();
    if (!CurrentScreen() || !record) throw Failure{"PHONE_SCREEN_OFF"};
    if (!Zoomable(record->app_id)) throw Failure{"UNSUPPORTED"};
    if (std::abs(record->zoom + steps) > kMaxZoom) return;
    Element window = Find(record->pid, record->window);
    if (!window) throw Failure{"NOT_FOUND"};
    record->zoom += steps;
    Save();
    SendZoom(record->pid, window, steps);
  }

  json Execute(const json& request) {
    const auto op = request.at("op").get<std::string>();
    const auto text = [&](const char* key) {
      const auto found = request.find(key);
      if (found == request.end()) return std::string{};
      const auto value = found->get<std::string>();
      if (value.size() > 1024 || value.find('\0') != std::string::npos) throw Failure{"INVALID_ARGUMENT"};
      return value;
    };
    const auto app_id = text("app_id"), window_id = text("window_id");
    json reply{{"ok", true}, {"error", ""}};
    if (op == "installed" || op == "list") {
      bool truncated = false;
      if (op == "list" && !AXIsProcessTrusted()) throw Failure{"ACCESSIBILITY_PERMISSION_REQUIRED"};
      reply["apps"] = op == "list" ? List(truncated) : Installed(truncated);
      reply["truncated"] = truncated;
      return reply;
    }
    if (op == "restore") {
      if (!CurrentScreen()) throw Failure{"PHONE_SCREEN_OFF"};
      if (!AXIsProcessTrusted()) throw Failure{"ACCESSIBILITY_PERMISSION_REQUIRED"};
      RestoreRecords();
      Resize(0, 0);
      return reply;
    }
    if (op != "zoom" && app_id.empty()) throw Failure{"INVALID_ARGUMENT"};
    if (op == "icon") {
      reply["app_id"] = app_id;
      reply["icon"] = Icon(app_id);
      return reply;
    }
    if (op == "quit") {
      NSRunningApplication* app = Running(app_id);
      if (!app) throw Failure{"NOT_FOUND"};
      const bool force = request.value("force", false);
      if (!(force ? [app forceTerminate] : [app terminate])) throw Failure{"FAILED"};
      return reply;
    }
    if (!AXIsProcessTrusted()) throw Failure{"ACCESSIBILITY_PERMISSION_REQUIRED"};
    if (op == "open") Open(app_id, window_id);
    else if (op == "new_window") NewWindow(app_id);
    else if (op == "close") Close(app_id, window_id);
    else if (op == "zoom") {
      const int steps = request.at("steps").get<int>();
      if (steps != 1 && steps != -1) throw Failure{"INVALID_ARGUMENT"};
      Zoom(steps);
    } else throw Failure{"UNSUPPORTED"};
    return reply;
  }
};

MacPhoneWorkspace::MacPhoneWorkspace(std::filesystem::path journal, ResizeDisplay resize)
    : state_(std::make_shared<State>(std::move(journal), std::move(resize))) {
  state_->Post([state = state_.get()] {
    state->Load();
    state->RestoreRecords();
  });
}

MacPhoneWorkspace::~MacPhoneWorkspace() {
  // Give the windows a moment to return; the journal covers whatever is left.
  dispatch_semaphore_t finished = dispatch_semaphore_create(0);
  RestoreAll([finished] { dispatch_semaphore_signal(finished); });
  dispatch_semaphore_wait(finished, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC));
  {
    std::lock_guard lock(state_->mutex);
    state_->stopping = true;
    state_->screen.reset();
  }
  state_->changed.notify_all();
  // The callbacks belong to the owner, so nothing may outlive this object.
  dispatch_sync(state_->queue, ^{});
}

void MacPhoneWorkspace::SetScreen(std::optional<Screen> screen, uint64_t answered) {
  bool refill = false;
  {
    std::lock_guard lock(state_->mutex);
    refill = screen && !state_->waiting_for &&
             (!state_->screen || state_->screen->id != screen->id ||
              !CGRectEqualToRect(state_->screen->area, screen->area));
    state_->screen = screen;
    state_->answered = std::max(state_->answered, answered);
  }
  state_->changed.notify_all();
  if (refill) state_->Post([state = state_.get()] { state->Refill(); });
}

void MacPhoneWorkspace::Handle(json request, Reply reply) {
  const auto respond = [request_id = request.value("request_id", json{}),
                        op = request.value("op", json{}), reply = std::move(reply)](json result) {
    result["type"] = "yundesk_apps_status";
    result["request_id"] = request_id;
    result["op"] = op;
    reply(std::move(result));
  };
  const auto fail = [](const char* code) { return json{{"ok", false}, {"error", code}}; };
  if (state_->stopping || state_->pending.fetch_add(1) >= kMaxPending) {
    state_->pending.fetch_sub(1);
    respond(fail("BUSY"));
    return;
  }
  state_->Post([state = state_.get(), request = std::move(request), respond, fail] {
    json result;
    try {
      result = state->Execute(request);
    } catch (const Failure& failure) {
      result = fail(failure.code);
    } catch (const std::exception&) {
      result = fail("INVALID_ARGUMENT");
    }
    state->pending.fetch_sub(1);
    if (!state->stopping) respond(std::move(result));
  });
}

void MacPhoneWorkspace::RestoreAll(std::function<void()> done) {
  std::optional<Screen> leaving = state_->CurrentScreen();
  state_->Post([state = state_.get(), leaving, done = std::move(done)] {
    state->RestoreRecords();
    if (leaving) state->Sweep(*leaving);
    if (done) done();
  });
}

}  // namespace crossdesk

#include "features/capture/capture_toolkit.h"

#if defined(__APPLE__)

#import <AVFoundation/AVFoundation.h>
#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <sstream>
#include <utility>
#include <vector>

#include "features/capture/capture_image_mac.h"
#include "features/capture/capture_paths.h"
#include "features/capture/capture_style_mac.h"
#include "features/capture/live_text_view_mac.h"
#include "features/capture/long_image_window_mac.h"
#include "features/capture/ocr_translate_mac.h"
#include "features/capture/recording_ready.h"
#include "features/capture/scroll_stitcher.h"
#include "features/capture/selection_translate_mac.h"
#include "features/capture/video_editor_mac.h"
#include "filesystem_utf8.h"
#include "rd_log.h"

namespace style = crossdesk::capture::style;

namespace crossdesk {
namespace {

NSString* ToNS(const std::string& s) {
  if (s.empty()) return @"";
  NSString* ns = [[NSString alloc] initWithBytes:s.data()
                                          length:s.size()
                                        encoding:NSUTF8StringEncoding];
  return ns ? ns : @"";
}

std::string FromNS(NSString* ns) {
  if (!ns) return {};
  const char* utf8 = [ns UTF8String];
  return utf8 ? std::string(utf8) : std::string();
}

std::string DefaultSaveDirectory() {
  const char* home = std::getenv("HOME");
  if (home && *home) {
    return std::string(home) + "/Desktop/YunDesk Captures";
  }
  return "/tmp/YunDesk Captures";
}

std::string DefaultConfigDirectory() {
  const char* home = std::getenv("HOME");
  if (home && *home) {
    return std::string(home) + "/Library/Application Support/CrossDesk";
  }
  return "/tmp/YunDesk";
}

CGDirectDisplayID DisplayIDForScreen(NSScreen* screen) {
  if (!screen) return CGMainDisplayID();
  NSNumber* num = screen.deviceDescription[@"NSScreenNumber"];
  return num ? static_cast<CGDirectDisplayID>([num unsignedIntValue])
             : CGMainDisplayID();
}

NSScreen* ScreenUnderCursor() {
  NSPoint mouse = [NSEvent mouseLocation];
  for (NSScreen* screen in [NSScreen screens]) {
    if (NSPointInRect(mouse, screen.frame)) {
      return screen;
    }
  }
  return [NSScreen mainScreen] ?: [[NSScreen screens] firstObject];
}

// Keycode <-> Name helpers for customizable Carbon global hotkeys.
struct KeyEntry {
  UInt32 code;
  const char* name;
};

const KeyEntry kKeyTable[] = {
    {kVK_ANSI_A, "A"}, {kVK_ANSI_B, "B"}, {kVK_ANSI_C, "C"}, {kVK_ANSI_D, "D"},
    {kVK_ANSI_E, "E"}, {kVK_ANSI_F, "F"}, {kVK_ANSI_G, "G"}, {kVK_ANSI_H, "H"},
    {kVK_ANSI_I, "I"}, {kVK_ANSI_J, "J"}, {kVK_ANSI_K, "K"}, {kVK_ANSI_L, "L"},
    {kVK_ANSI_M, "M"}, {kVK_ANSI_N, "N"}, {kVK_ANSI_O, "O"}, {kVK_ANSI_P, "P"},
    {kVK_ANSI_Q, "Q"}, {kVK_ANSI_R, "R"}, {kVK_ANSI_S, "S"}, {kVK_ANSI_T, "T"},
    {kVK_ANSI_U, "U"}, {kVK_ANSI_V, "V"}, {kVK_ANSI_W, "W"}, {kVK_ANSI_X, "X"},
    {kVK_ANSI_Y, "Y"}, {kVK_ANSI_Z, "Z"},
    {kVK_ANSI_0, "0"}, {kVK_ANSI_1, "1"}, {kVK_ANSI_2, "2"}, {kVK_ANSI_3, "3"},
    {kVK_ANSI_4, "4"}, {kVK_ANSI_5, "5"}, {kVK_ANSI_6, "6"}, {kVK_ANSI_7, "7"},
    {kVK_ANSI_8, "8"}, {kVK_ANSI_9, "9"},
    {kVK_F1, "F1"}, {kVK_F2, "F2"}, {kVK_F3, "F3"}, {kVK_F4, "F4"},
    {kVK_F5, "F5"}, {kVK_F6, "F6"}, {kVK_F7, "F7"}, {kVK_F8, "F8"},
    {kVK_F9, "F9"}, {kVK_F10, "F10"}, {kVK_F11, "F11"}, {kVK_F12, "F12"},
    {kVK_Space, "Space"}, {kVK_ANSI_Minus, "-"}, {kVK_ANSI_Equal, "="},
    {kVK_ANSI_LeftBracket, "["}, {kVK_ANSI_RightBracket, "]"},
    {kVK_ANSI_Semicolon, ";"}, {kVK_ANSI_Quote, "'"},
    {kVK_ANSI_Comma, ","}, {kVK_ANSI_Period, "."}, {kVK_ANSI_Slash, "/"},
    {kVK_ANSI_Grave, "`"},
};

std::string KeyNameForCode(UInt32 keycode) {
  for (const auto& e : kKeyTable) {
    if (e.code == keycode) return e.name;
  }
  return {};
}

bool KeyCodeForName(const std::string& raw, UInt32& out_code) {
  std::string upper = raw;
  for (char& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  for (const auto& e : kKeyTable) {
    std::string candidate = e.name;
    for (char& c : candidate) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (upper == candidate) {
      out_code = e.code;
      return true;
    }
  }
  return false;
}

bool ParseHotkeySpec(const std::string& spec, UInt32& out_keycode, UInt32& out_mods) {
  if (spec.empty()) return false;
  out_mods = 0;
  std::string key_token;
  std::istringstream iss(spec);
  std::string part;
  while (std::getline(iss, part, '+')) {
    std::string p;
    for (char c : part) {
      if (!std::isspace(static_cast<unsigned char>(c))) {
        p.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
      }
    }
    if (p.empty()) continue;
    if (p == "cmd" || p == "command" || p == "meta") {
      out_mods |= cmdKey;
    } else if (p == "shift") {
      out_mods |= shiftKey;
    } else if (p == "opt" || p == "option" || p == "alt") {
      out_mods |= optionKey;
    } else if (p == "ctrl" || p == "control") {
      out_mods |= controlKey;
    } else {
      key_token = p;
    }
  }
  if (key_token.empty()) return false;
  if (!KeyCodeForName(key_token, out_keycode)) return false;
  // A global shortcut is taken away from every other app. Shift or no modifier
  // at all would swallow ordinary typing, so only function keys may do that.
  const bool function_key = key_token.size() >= 2 && key_token[0] == 'f';
  return function_key || (out_mods & (cmdKey | controlKey | optionKey)) != 0;
}

std::string FormatHotkeyDisplay(const std::string& spec) {
  UInt32 kc = 0;
  UInt32 mods = 0;
  if (!ParseHotkeySpec(spec, kc, mods)) return "未设置";
  std::string out;
  if (mods & controlKey) out += "⌃";
  if (mods & optionKey) out += "⌥";
  if (mods & shiftKey) out += "⇧";
  if (mods & cmdKey) out += "⌘";
  out += KeyNameForCode(kc);
  return out;
}

std::string SpecFromNSEvent(NSEvent* event) {
  if (!event) return {};
  const std::string key_name = KeyNameForCode(event.keyCode);
  if (key_name.empty()) return {};
  const NSEventModifierFlags flags =
      event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
  std::string spec;
  if (flags & NSEventModifierFlagControl) spec += "Ctrl+";
  if (flags & NSEventModifierFlagOption) spec += "Opt+";
  if (flags & NSEventModifierFlagShift) spec += "Shift+";
  if (flags & NSEventModifierFlagCommand) spec += "Cmd+";
  spec += key_name;
  UInt32 keycode = 0;
  UInt32 mods = 0;
  return ParseHotkeySpec(spec, keycode, mods) ? spec : std::string();
}

void LoadHotkeysFromDisk(const std::string& config_dir, CaptureHotkeys& hotkeys) {
  const auto path = PathFromUtf8(config_dir + "/capture_hotkeys.json");
  std::ifstream in(path);
  if (!in.is_open()) return;
  try {
    nlohmann::json j;
    in >> j;
    if (j.contains("screenshot") && j["screenshot"].is_string())
      hotkeys.screenshot = j["screenshot"].get<std::string>();
    if (j.contains("screen_record") && j["screen_record"].is_string())
      hotkeys.screen_record = j["screen_record"].get<std::string>();
    if (j.contains("long_screenshot") && j["long_screenshot"].is_string())
      hotkeys.long_screenshot = j["long_screenshot"].get<std::string>();
    if (j.contains("ocr_extract") && j["ocr_extract"].is_string())
      hotkeys.ocr_extract = j["ocr_extract"].get<std::string>();
    if (j.contains("translate") && j["translate"].is_string())
      hotkeys.translate = j["translate"].get<std::string>();
    if (j.contains("translate_selection") && j["translate_selection"].is_string())
      hotkeys.translate_selection = j["translate_selection"].get<std::string>();
  } catch (...) {
  }
}

bool SaveHotkeysToDisk(const std::string& config_dir, const CaptureHotkeys& hotkeys) {
  std::error_code ec;
  const auto path = PathFromUtf8(config_dir + "/capture_hotkeys.json");
  std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::trunc);
  if (!out.is_open()) return false;
  nlohmann::json j = {
      {"screenshot", hotkeys.screenshot},
      {"screen_record", hotkeys.screen_record},
      {"long_screenshot", hotkeys.long_screenshot},
      {"ocr_extract", hotkeys.ocr_extract},
      {"translate", hotkeys.translate},
      {"translate_selection", hotkeys.translate_selection},
  };
  out << j.dump(2);
  out.close();
  return out.good();
}

void LogCaptureError(const char* msg) {
  LOG_ERROR("{}", msg);
}

void CaptureScreenWithSCK(NSScreen* screen, std::function<void(CGImageRef)> callback) {
  if (!screen) {
    dispatch_async(dispatch_get_main_queue(), ^{
      if (callback) callback(nullptr);
    });
    return;
  }
  const CGDirectDisplayID target_id = DisplayIDForScreen(screen);
  const CGFloat scale = screen.backingScaleFactor > 0 ? screen.backingScaleFactor : 2.0;
  const size_t px_w = static_cast<size_t>(std::round(screen.frame.size.width * scale));
  const size_t px_h = static_cast<size_t>(std::round(screen.frame.size.height * scale));
  const CGRect target_bounds = CGDisplayBounds(target_id);

  [SCShareableContent
      getShareableContentExcludingDesktopWindows:NO
                             onScreenWindowsOnly:YES
                               completionHandler:^(SCShareableContent* content, NSError* error) {
                                 if (error || !content) {
                                   dispatch_async(dispatch_get_main_queue(), ^{
                                     if (callback) callback(nullptr);
                                   });
                                   return;
                                 }
                                 SCDisplay* target = nil;
                                 for (SCDisplay* d in content.displays) {
                                   if (d.displayID == target_id) {
                                     target = d;
                                     break;
                                   }
                                 }
                                 // Mirrored screens may be listed under another number.
                                 for (SCDisplay* d in content.displays) {
                                   if (!target && CGRectEqualToRect(d.frame, target_bounds)) target = d;
                                 }
                                 if (!target) target = content.displays.firstObject;
                                 if (!target) {
                                   dispatch_async(dispatch_get_main_queue(), ^{
                                     if (callback) callback(nullptr);
                                   });
                                   return;
                                 }

                                 SCContentFilter* filter =
                                     [[SCContentFilter alloc] initWithDisplay:target
                                                             excludingWindows:@[]];
                                 SCStreamConfiguration* cfg = [[SCStreamConfiguration alloc] init];
                                 cfg.width = px_w;
                                 cfg.height = px_h;
                                 cfg.showsCursor = NO;
                                 // Always the whole screen. Without this a screen whose
                                 // real size differs is cut off and looks enlarged.
                                 cfg.scalesToFit = YES;

                                 [SCScreenshotManager
                                     captureImageWithFilter:filter
                                              configuration:cfg
                                          completionHandler:^(CGImageRef img, NSError* capErr) {
                                            (void)capErr;
                                            if (img) CGImageRetain(img);
                                            dispatch_async(dispatch_get_main_queue(), ^{
                                              if (callback) callback(img);
                                              else if (img) CGImageRelease(img);
                                            });
                                          }];
                               }];
}

CGImageRef CropScreenCGImage(CGImageRef screen_img, NSScreen* screen,
                             NSRect local_rect) {
  if (!screen_img || !screen) return nullptr;
  const CGFloat img_w = static_cast<CGFloat>(CGImageGetWidth(screen_img));
  const CGFloat img_h = static_cast<CGFloat>(CGImageGetHeight(screen_img));
  const CGFloat scale_x = img_w / std::max<CGFloat>(1.0, screen.frame.size.width);
  const CGFloat scale_y = img_h / std::max<CGFloat>(1.0, screen.frame.size.height);

  const CGFloat cx = std::round(local_rect.origin.x * scale_x);
  const CGFloat cy = std::round(
      (screen.frame.size.height - (local_rect.origin.y + local_rect.size.height)) *
      scale_y);
  const CGFloat cw = std::round(local_rect.size.width * scale_x);
  const CGFloat ch = std::round(local_rect.size.height * scale_y);

  CGRect crop = CGRectIntersection(CGRectMake(0, 0, img_w, img_h),
                                   CGRectMake(cx, cy, cw, ch));
  if (CGRectIsEmpty(crop) || crop.size.width < 2 || crop.size.height < 2) {
    return nullptr;
  }
  return CGImageCreateWithImageInRect(screen_img, crop);
}

CGImageRef CreateCGImageFromRgba(const uint8_t* rgba, int width, int height) {
  if (!rgba || width <= 0 || height <= 0) return nullptr;
  const size_t bytes_per_row = static_cast<size_t>(width) * 4;
  const size_t total_bytes = bytes_per_row * static_cast<size_t>(height);
  CFDataRef data = CFDataCreate(kCFAllocatorDefault, rgba, static_cast<CFIndex>(total_bytes));
  if (!data) return nullptr;
  CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
  CFRelease(data);
  if (!provider) return nullptr;
  CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
  CGImageRef img = CGImageCreate(
      static_cast<size_t>(width), static_cast<size_t>(height), 8, 32,
      bytes_per_row, cs,
      static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedLast) |
          static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Big),
      provider, nullptr, false, kCGRenderingIntentDefault);
  CGColorSpaceRelease(cs);
  CGDataProviderRelease(provider);
  return img;
}

bool CGImageToRgbaBuffer(CGImageRef img, std::vector<uint8_t>& out_rgba,
                         int& out_w, int& out_h) {
  if (!img) return false;
  out_w = static_cast<int>(CGImageGetWidth(img));
  out_h = static_cast<int>(CGImageGetHeight(img));
  if (out_w <= 0 || out_h <= 0) return false;
  const size_t bpr = static_cast<size_t>(out_w) * 4;
  out_rgba.resize(bpr * static_cast<size_t>(out_h));
  CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
  CGContextRef ctx = CGBitmapContextCreate(
      out_rgba.data(), static_cast<size_t>(out_w), static_cast<size_t>(out_h),
      8, bpr, cs,
      static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedLast) |
          static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Big));
  CGColorSpaceRelease(cs);
  if (!ctx) return false;
  CGContextDrawImage(ctx, CGRectMake(0, 0, out_w, out_h), img);
  CGContextRelease(ctx);
  return true;
}

// Keeps a window alive until the current event is over. Buttons and views give
// up their window from their own action, and AppKit still uses it afterwards.
void ReleaseWindowLater(NSWindow* window) {
  dispatch_async(dispatch_get_main_queue(), ^{
    [window setDelegate:nil];
  });
}

void RetireWindow(NSWindow* window) {
  if (!window) return;
  [window orderOut:nil];
  ReleaseWindowLater(window);
}

NSString* RecordingTimeText(int seconds) {
  char time[16];
  std::snprintf(time, sizeof(time), "%02d:%02d", seconds / 60, seconds % 60);
  return capture::style::L("录制中 {0}", {time});
}

void ShowSaveFailedToast(const std::string& save_dir) {
  capture::ShowCaptureToast(crossdesk::localization::Tr("保存失败"), crossdesk::localization::Tr("请检查保存目录的权限：{0}", {save_dir}));
}

// Keep pinned floating screenshots alive until closed by the user.
NSMutableArray<NSWindow*>* PinnedWindows() {
  static NSMutableArray<NSWindow*>* arr = nil;
  static dispatch_once_t once;
  dispatch_once(&once, ^{ arr = [NSMutableArray array]; });
  return arr;
}

}  // namespace
}  // namespace crossdesk

// ============================================================================
// Pin-to-Screen Floating Image Window (像飞书/Snipaste 贴图置顶)
// ============================================================================
// NSImageView neither lets the window server drag its window nor passes clicks
// on reliably, so the pinned window handles the mouse itself.
@interface YDPinnedImageView : NSImageView
@end

@implementation YDPinnedImageView
- (BOOL)acceptsFirstMouse:(NSEvent*)event { (void)event; return YES; }
- (void)mouseDown:(NSEvent*)event { [self.window mouseDown:event]; }
- (void)rightMouseDown:(NSEvent*)event { [self.window rightMouseDown:event]; }
@end

@interface YDPinnedImageWindow : NSPanel <NSWindowDelegate> {
  CGImageRef image_;
  std::string saveDir_;
  CGFloat zoomScale_;
  NSSize baseSize_;
}
- (instancetype)initWithCGImage:(CGImageRef)img
                     globalRect:(NSRect)globalRect
                        saveDir:(const std::string&)dir;
@end

@implementation YDPinnedImageWindow

- (instancetype)initWithCGImage:(CGImageRef)img
                     globalRect:(NSRect)globalRect
                        saveDir:(const std::string&)dir {
  self = [super initWithContentRect:globalRect
                          styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                            backing:NSBackingStoreBuffered
                              defer:NO];
  if (self) {
    image_ = CGImageRetain(img);
    saveDir_ = dir;
    zoomScale_ = 1.0;
    baseSize_ = globalRect.size;

    self.level = NSFloatingWindowLevel + 4;
    self.animationBehavior = NSWindowAnimationBehaviorNone;
    self.opaque = NO;
    self.backgroundColor = [NSColor clearColor];
    self.hasShadow = YES;
    self.releasedWhenClosed = NO;
    self.delegate = self;
    self.collectionBehavior =
        NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;

    NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:image_];
    NSImage* nsImg = [[NSImage alloc] initWithSize:baseSize_];
    [nsImg addRepresentation:rep];

    YDPinnedImageView* iv = [[YDPinnedImageView alloc]
        initWithFrame:NSMakeRect(0, 0, baseSize_.width, baseSize_.height)];
    iv.image = nsImg;
    iv.imageScaling = NSImageScaleAxesIndependently;
    iv.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    iv.wantsLayer = YES;
    iv.layer.borderWidth = 1.5;
    iv.layer.borderColor = [[NSColor colorWithCalibratedRed:0.23 green:0.51 blue:0.96 alpha:0.85] CGColor];
    iv.layer.cornerRadius = 4.0;
    iv.layer.masksToBounds = YES;
    self.contentView = iv;
  }
  return self;
}

- (void)dealloc {
  if (image_) {
    CGImageRelease(image_);
    image_ = nullptr;
  }
}

- (BOOL)canBecomeKeyWindow { return YES; }

- (void)scrollWheel:(NSEvent*)event {
  CGFloat delta = event.scrollingDeltaY * (event.hasPreciseScrollingDeltas ? 0.004 : 0.04);
  zoomScale_ = std::clamp<CGFloat>(zoomScale_ + delta, 0.25, 3.0);
  NSRect f = self.frame;
  CGFloat cx = NSMidX(f), cy = NSMidY(f);
  CGFloat nw = std::round(baseSize_.width * zoomScale_);
  CGFloat nh = std::round(baseSize_.height * zoomScale_);
  [self setFrame:NSMakeRect(cx - nw / 2.0, cy - nh / 2.0, nw, nh) display:YES];
}

- (void)mouseDown:(NSEvent*)event {
  if (event.clickCount == 2) {
    [self closePinned];
    return;
  }
  [self performWindowDragWithEvent:event];
}

- (void)rightMouseDown:(NSEvent*)event {
  NSMenu* menu = [[NSMenu alloc] initWithTitle:@"Pin"];
  NSMenuItem* copyItem = [[NSMenuItem alloc] initWithTitle:style::L("复制图片") action:@selector(copyPinned:) keyEquivalent:@""];
  copyItem.target = self;
  [menu addItem:copyItem];

  NSMenuItem* saveItem = [[NSMenuItem alloc] initWithTitle:style::L("保存为 PNG") action:@selector(savePinned:) keyEquivalent:@""];
  saveItem.target = self;
  [menu addItem:saveItem];

  [menu addItem:[NSMenuItem separatorItem]];
  NSMenuItem* closeItem = [[NSMenuItem alloc] initWithTitle:style::L("关闭贴图 (Esc)") action:@selector(closePinnedAction:) keyEquivalent:@""];
  closeItem.target = self;
  [menu addItem:closeItem];

  [NSMenu popUpContextMenu:menu withEvent:event forView:self.contentView];
}

- (void)keyDown:(NSEvent*)event {
  if (event.keyCode == kVK_Escape) {
    [self closePinned];
    return;
  }
  const NSEventModifierFlags mods = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
  if (event.keyCode == kVK_ANSI_C && (mods & NSEventModifierFlagCommand)) {
    [self copyPinned:nil];
    return;
  }
  if (event.keyCode == kVK_ANSI_S && (mods & NSEventModifierFlagCommand)) {
    [self savePinned:nil];
    return;
  }
}

- (void)copyPinned:(id)sender {
  (void)sender;
  if (crossdesk::CopyCGImageToPasteboard(image_)) {
    crossdesk::capture::ShowCaptureToast(crossdesk::localization::Tr("贴图已复制到剪贴板"));
  }
}

- (void)savePinned:(id)sender {
  (void)sender;
  std::string path = crossdesk::capture::MakeCapturePath(saveDir_, "pinned", "png");
  if (crossdesk::SaveCGImageToPng(image_, path)) {
    crossdesk::capture::ShowCaptureToast(crossdesk::localization::Tr("贴图已保存"), path, path);
  } else {
    crossdesk::ShowSaveFailedToast(saveDir_);
  }
}

- (void)closePinnedAction:(id)sender { (void)sender; [self closePinned]; }

- (void)closePinned {
  crossdesk::RetireWindow(self);
  [crossdesk::PinnedWindows() removeObject:self];
}

@end

// ============================================================================
// Click-Through Border Frame Window (for Video Recording & Scroll Capture)
// ============================================================================
@interface YDRegionFrameView : NSView
@property(nonatomic, strong) NSColor* borderColor;
@end

// Everything is drawn in the margin around the region, never inside it: the
// region itself is being recorded.
static const CGFloat kRegionFrameMargin = 8.0;

@implementation YDRegionFrameView
- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  [[NSColor clearColor] setFill];
  NSRectFill(self.bounds);

  const NSRect line = NSInsetRect(self.bounds, kRegionFrameMargin - 3.0, kRegionFrameMargin - 3.0);
  // White halo first, so the frame stands out on dark and colored content too.
  [[NSColor colorWithWhite:1.0 alpha:0.9] setStroke];
  NSBezierPath* halo = [NSBezierPath bezierPathWithRect:line];
  halo.lineWidth = 4.0;
  [halo stroke];
  [self.borderColor setStroke];
  NSBezierPath* border = [NSBezierPath bezierPathWithRect:line];
  border.lineWidth = 2.0;
  [border stroke];

  const CGFloat arm = std::min<CGFloat>(22.0, std::min(line.size.width, line.size.height) / 3.0);
  NSBezierPath* corners = [NSBezierPath bezierPath];
  corners.lineWidth = 4.0;
  corners.lineCapStyle = NSLineCapStyleRound;
  corners.lineJoinStyle = NSLineJoinStyleRound;
  for (int i = 0; i < 4; ++i) {
    const bool right = i & 1, top = i & 2;
    const CGFloat x = right ? NSMaxX(line) : NSMinX(line);
    const CGFloat y = top ? NSMaxY(line) : NSMinY(line);
    [corners moveToPoint:NSMakePoint(x + (right ? -arm : arm), y)];
    [corners lineToPoint:NSMakePoint(x, y)];
    [corners lineToPoint:NSMakePoint(x, y + (top ? -arm : arm))];
  }
  [corners stroke];
}
@end

@interface YDRegionFrameWindow : NSPanel
+ (instancetype)frameWindowAroundGlobalRect:(NSRect)globalRect color:(NSColor*)color;
@end

@implementation YDRegionFrameWindow
+ (instancetype)frameWindowAroundGlobalRect:(NSRect)globalRect color:(NSColor*)color {
  NSRect frame = NSInsetRect(globalRect, -kRegionFrameMargin, -kRegionFrameMargin);
  YDRegionFrameWindow* win = [[YDRegionFrameWindow alloc]
      initWithContentRect:frame
                styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                  backing:NSBackingStoreBuffered
                    defer:NO];
  win.level = NSFloatingWindowLevel + 5;
  win.animationBehavior = NSWindowAnimationBehaviorNone;
  win.opaque = NO;
  win.backgroundColor = [NSColor clearColor];
  win.hasShadow = NO;
  win.ignoresMouseEvents = YES;
  win.collectionBehavior =
      NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorTransient;

  YDRegionFrameView* view = [[YDRegionFrameView alloc]
      initWithFrame:NSMakeRect(0, 0, frame.size.width, frame.size.height)];
  view.borderColor = color;
  win.contentView = view;
  return win;
}
@end

// ============================================================================
// Region / Fullscreen Video Recorder + Floating HUD
// ============================================================================
@interface YDRegionMovieDelegate : NSObject <AVCaptureFileOutputRecordingDelegate>
// Set and called on AVFoundation's queue; atomic because exit looks at it too.
@property(atomic, copy) void (^onFinished)(NSString* path, BOOL ok);
@property(atomic, assign) BOOL finished;
@end

@implementation YDRegionMovieDelegate
- (void)captureOutput:(AVCaptureFileOutput*)output
    didFinishRecordingToOutputFileAtURL:(NSURL*)outputFileURL
                        fromConnections:(NSArray<AVCaptureConnection*>*)connections
                                  error:(NSError*)error {
  (void)output;
  (void)connections;
  const BOOL ok = (error == nil) ||
      ([error.userInfo[AVErrorRecordingSuccessfullyFinishedKey] boolValue]);
  self.finished = YES;
  void (^callback)(NSString*, BOOL) = self.onFinished;
  if (callback) callback(outputFileURL.path ?: @"", ok);
}
@end

// AVCaptureMovieFileOutput always writes a QuickTime file, whatever the name says.
// Rewraps it as MP4 without re-encoding. Calls back on the main queue with the
// file that exists: the MP4, or the untouched recording if rewrapping failed.
static void RewrapMovieAsMp4(NSString* movPath, void (^completion)(NSString* path)) {
  NSString* mp4Path = [[movPath stringByDeletingPathExtension] stringByAppendingPathExtension:@"mp4"];
  AVURLAsset* asset = [AVURLAsset assetWithURL:[NSURL fileURLWithPath:movPath]];
  AVAssetExportSession* session =
      [[AVAssetExportSession alloc] initWithAsset:asset
                                       presetName:AVAssetExportPresetPassthrough];
  if (!session || [NSFileManager.defaultManager fileExistsAtPath:mp4Path]) {
    completion(movPath);
    return;
  }
  session.outputURL = [NSURL fileURLWithPath:mp4Path];
  session.outputFileType = AVFileTypeMPEG4;
  [session exportAsynchronouslyWithCompletionHandler:^{
    const BOOL ok = session.status == AVAssetExportSessionStatusCompleted;
    [NSFileManager.defaultManager removeItemAtPath:ok ? movPath : mp4Path error:nil];
    dispatch_async(dispatch_get_main_queue(), ^{ completion(ok ? mp4Path : movPath); });
  }];
}

@interface YDRegionVideoRecorder : NSObject {
  AVCaptureSession* session_;
  AVCaptureMovieFileOutput* output_;
  YDRegionMovieDelegate* delegate_;
  // Delegates of recordings whose file is still being written. The previous one
  // may finish after the next recording has started.
  NSMutableSet<YDRegionMovieDelegate*>* pendingDelegates_;
  YDRegionFrameWindow* frameWindow_;
  NSPanel* hudPanel_;
  NSTextField* timerLabel_;
  NSTimer* tickTimer_;
  NSDate* startedAt_;
  std::string outputPath_;
  BOOL recording_;
}
- (BOOL)isRecording;
- (BOOL)startRecordingScreen:(NSScreen*)screen
               localCropRect:(NSRect)localRect
                     saveDir:(const std::string&)saveDir;
- (void)stopRecording;
// For application exit: returns once the file is complete, or after a timeout.
- (void)stopRecordingAndWait;
@end

@implementation YDRegionVideoRecorder

- (BOOL)isRecording { return recording_; }

- (BOOL)startRecordingScreen:(NSScreen*)screen
               localCropRect:(NSRect)localRect
                     saveDir:(const std::string&)saveDir {
  if (recording_ || !screen) return NO;

  // The encoder needs at least 16 points. A smaller selection used to skip the
  // crop below and silently record the whole screen.
  localRect.size.width = std::max<CGFloat>(localRect.size.width, 16.0);
  localRect.size.height = std::max<CGFloat>(localRect.size.height, 16.0);
  localRect.origin.x = std::clamp<CGFloat>(
      localRect.origin.x, 0.0, screen.frame.size.width - localRect.size.width);
  localRect.origin.y = std::clamp<CGFloat>(
      localRect.origin.y, 0.0, screen.frame.size.height - localRect.size.height);

  outputPath_ = crossdesk::capture::MakeCapturePath(saveDir, "recording", "mov");
  std::error_code ec;
  std::filesystem::create_directories(crossdesk::PathFromUtf8(outputPath_).parent_path(), ec);

  AVCaptureSession* session = [[AVCaptureSession alloc] init];
  if ([session canSetSessionPreset:AVCaptureSessionPresetHigh]) {
    session.sessionPreset = AVCaptureSessionPresetHigh;
  }

  CGDirectDisplayID display_id = crossdesk::DisplayIDForScreen(screen);
  AVCaptureScreenInput* input = [[AVCaptureScreenInput alloc] initWithDisplayID:display_id];
  if (!input) {
    crossdesk::LogCaptureError("CaptureToolkit: failed to create AVCaptureScreenInput");
    crossdesk::capture::ShowCaptureToast(crossdesk::localization::Tr("录屏启动失败"), crossdesk::localization::Tr("请检查系统录屏权限"));
    return NO;
  }
  input.minFrameDuration = CMTimeMake(1, 30);
  input.capturesCursor = YES;
  input.capturesMouseClicks = YES;

  if (localRect.size.width < screen.frame.size.width - 2 ||
      localRect.size.height < screen.frame.size.height - 2) {
    CGRect bounds = CGRectMake(0, 0, screen.frame.size.width, screen.frame.size.height);
    input.cropRect = CGRectIntersection(bounds, CGRectIntegral(NSRectToCGRect(localRect)));
  }

  if (![session canAddInput:input]) {
    crossdesk::LogCaptureError("CaptureToolkit: cannot add AVCaptureScreenInput");
    crossdesk::capture::ShowCaptureToast(crossdesk::localization::Tr("录屏启动失败"), crossdesk::localization::Tr("请检查系统录屏权限"));
    return NO;
  }
  [session addInput:input];

  AVCaptureMovieFileOutput* output = [[AVCaptureMovieFileOutput alloc] init];
  if (![session canAddOutput:output]) {
    crossdesk::LogCaptureError("CaptureToolkit: cannot add AVCaptureMovieFileOutput");
    crossdesk::capture::ShowCaptureToast(crossdesk::localization::Tr("录屏启动失败"));
    return NO;
  }
  [session addOutput:output];

  if (AVCaptureConnection* conn = [output connectionWithMediaType:AVMediaTypeVideo]) {
    if ([output respondsToSelector:@selector(setOutputSettings:forConnection:)]) {
      [output setOutputSettings:@{ AVVideoCodecKey : AVVideoCodecTypeH264 }
                  forConnection:conn];
    }
  }

  __weak YDRegionVideoRecorder* weakSelf = self;
  YDRegionMovieDelegate* delegate = [[YDRegionMovieDelegate alloc] init];
  __weak YDRegionMovieDelegate* weakDelegate = delegate;
  delegate.onFinished = ^(NSString* path, BOOL ok) {
    dispatch_async(dispatch_get_main_queue(), ^{
      [weakSelf recordingFinished:weakDelegate session:session];
      if (ok && path.length > 0) {
        RewrapMovieAsMp4(path, ^(NSString* finalPath) {
          std::string utf8 = finalPath.UTF8String ? finalPath.UTF8String : "";
          crossdesk::capture::RecordingReady::Notify(utf8, false);
          // The file is complete either way. The editor stays away while the next
          // recording is already running, or it would be part of that one.
          if ([weakSelf isRecording] || !crossdesk::capture::OpenVideoEditor(utf8)) {
            crossdesk::capture::ShowCaptureToast(crossdesk::localization::Tr("录屏已保存"), utf8, utf8);
          }
        });
      } else {
        crossdesk::capture::ShowCaptureToast(crossdesk::localization::Tr("录屏已取消或保存失败"));
      }
    });
  };

  session_ = session;
  output_ = output;
  delegate_ = delegate;
  if (!pendingDelegates_) pendingDelegates_ = [NSMutableSet set];
  [pendingDelegates_ addObject:delegate];
  startedAt_ = [NSDate date];
  recording_ = YES;

  NSRect globalRect = NSMakeRect(screen.frame.origin.x + localRect.origin.x,
                                 screen.frame.origin.y + localRect.origin.y,
                                 localRect.size.width, localRect.size.height);
  frameWindow_ = [YDRegionFrameWindow
      frameWindowAroundGlobalRect:globalRect
                            color:style::Red()];
  [frameWindow_ orderFrontRegardless];
  [self showHudForGlobalRect:globalRect screen:screen];

  [session startRunning];
  NSURL* fileURL = [NSURL fileURLWithPath:crossdesk::ToNS(outputPath_)];
  [output startRecordingToOutputFileURL:fileURL recordingDelegate:delegate];
  return YES;
}

- (void)showHudForGlobalRect:(NSRect)globalRect screen:(NSScreen*)screen {
  NSFont* timer_font = [NSFont monospacedDigitSystemFontOfSize:13.0 weight:NSFontWeightSemibold];
  const CGFloat timer_w = style::TextWidth(crossdesk::RecordingTimeText(0), timer_font, 104.0);
  const CGFloat stop_w = style::ButtonWidth(style::L("停止录制"), 76.0);
  const CGFloat w = 34.0 + timer_w + 4.0 + stop_w + 10.0;
  const CGFloat h = 42.0;
  CGFloat x = std::clamp<CGFloat>(NSMidX(globalRect) - w / 2.0,
                                  NSMinX(screen.visibleFrame) + 12.0,
                                  NSMaxX(screen.visibleFrame) - w - 12.0);
  CGFloat y = NSMinY(globalRect) - h - 14.0;
  if (y < NSMinY(screen.visibleFrame) + 12.0) y = NSMaxY(globalRect) + 14.0;
  if (y + h > NSMaxY(screen.visibleFrame) - 8.0) y = NSMaxY(screen.visibleFrame) - h - 16.0;

  hudPanel_ = [[NSPanel alloc]
      initWithContentRect:NSMakeRect(x, y, w, h)
                styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                  backing:NSBackingStoreBuffered
                    defer:NO];
  hudPanel_.level = NSFloatingWindowLevel + 8;
  hudPanel_.animationBehavior = NSWindowAnimationBehaviorNone;
  hudPanel_.opaque = NO;
  hudPanel_.backgroundColor = [NSColor clearColor];
  hudPanel_.hasShadow = YES;
  hudPanel_.movableByWindowBackground = YES;
  hudPanel_.collectionBehavior =
      NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorTransient;

  NSView* bg = style::MakePanelBackground(NSMakeRect(0, 0, w, h));

  NSView* dot = [[NSView alloc] initWithFrame:NSMakeRect(14, 15, 12, 12)];
  dot.wantsLayer = YES;
  dot.layer.backgroundColor = style::Red().CGColor;
  dot.layer.cornerRadius = 6.0;
  [bg addSubview:dot];

  timerLabel_ = [NSTextField labelWithString:crossdesk::RecordingTimeText(0)];
  timerLabel_.font = timer_font;
  timerLabel_.textColor = style::Text();
  timerLabel_.frame = NSMakeRect(34, 11, timer_w, 20);
  [bg addSubview:timerLabel_];

  NSButton* stopBtn = style::MakePillButton(style::L("停止录制"), style::Red(), NSColor.whiteColor, self,
                                            @selector(stopButtonClicked:),
                                            NSMakeRect(w - 10 - stop_w, 8, stop_w, 26));
  [bg addSubview:stopBtn];

  hudPanel_.contentView = bg;
  [hudPanel_ orderFrontRegardless];

  __weak YDRegionVideoRecorder* weakSelf = self;
  tickTimer_ = [NSTimer scheduledTimerWithTimeInterval:0.5
                                               repeats:YES
                                                 block:^(NSTimer* t) {
                                                   (void)t;
                                                   [weakSelf updateTimerLabel];
                                                 }];
}

- (void)updateTimerLabel {
  if (!startedAt_ || !timerLabel_) return;
  int elapsed = static_cast<int>([[NSDate date] timeIntervalSinceDate:startedAt_]);
  if (elapsed < 0) elapsed = 0;
  timerLabel_.stringValue =
      crossdesk::RecordingTimeText(elapsed);
}

- (void)stopButtonClicked:(id)sender { (void)sender; [self stopRecording]; }

- (void)dismissOverlays {
  [tickTimer_ invalidate];
  tickTimer_ = nil;
  crossdesk::RetireWindow(frameWindow_);
  frameWindow_ = nil;
  crossdesk::RetireWindow(hudPanel_);
  hudPanel_ = nil;
  timerLabel_ = nil;
}

// The file is complete, or the recording ended by itself (disk full, display
// unplugged). Only the current recording may touch the shared state.
- (void)recordingFinished:(YDRegionMovieDelegate*)delegate
                  session:(AVCaptureSession*)session {
  if (session.isRunning) [session stopRunning];
  if (delegate) [pendingDelegates_ removeObject:delegate];
  if (!delegate || delegate_ != delegate) return;
  delegate_ = nil;
  session_ = nil;
  output_ = nil;
  recording_ = NO;
  [self dismissOverlays];
}

- (void)stopRecording {
  [self dismissOverlays];
  if (!recording_) return;
  recording_ = NO;
  // The session keeps running until the file is finished; recordingFinished:
  // stops it. The timer only covers a recording that never got going.
  AVCaptureSession* session = session_;
  [output_ stopRecording];
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC),
                 dispatch_get_main_queue(), ^{
                   if (session.isRunning) [session stopRunning];
                 });
}

- (void)stopRecordingAndWait {
  // The main queue is no longer served at this point, so there is nothing to
  // show; the .mov is playable as it is.
  const dispatch_time_t deadline = dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC);
  NSMutableArray<dispatch_semaphore_t>* waits = [NSMutableArray array];
  for (YDRegionMovieDelegate* delegate in pendingDelegates_) {
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    delegate.onFinished = ^(NSString* path, BOOL ok) {
      (void)path;
      (void)ok;
      dispatch_semaphore_signal(done);
    };
    if (!delegate.finished) [waits addObject:done];
  }
  [self stopRecording];
  for (dispatch_semaphore_t done in waits) dispatch_semaphore_wait(done, deadline);
}

@end

// ============================================================================
// Scrolling Long Screenshot Session + Floating HUD (ScreenCaptureKit)
// ============================================================================
@interface YDScrollCaptureSession : NSObject {
  crossdesk::ScrollStitcher stitcher_;
  std::unique_ptr<crossdesk::ScrollPreview> preview_;
  CGFloat scale_;  // pixels per point
  SCContentFilter* scFilter_;
  SCStreamConfiguration* scConfig_;
  std::string saveDir_;
  YDRegionFrameWindow* frameWindow_;
  NSPanel* hudPanel_;
  YDLongPreviewPanel* previewPanel_;
  NSTextField* statusLabel_;
  NSTimer* sampleTimer_;
  BOOL active_;
  BOOL captureInFlight_;
  // Identifies one run. The object is reused, and replies that belong to a
  // cancelled run must not reach the next one.
  NSUInteger run_;
}
- (BOOL)isActive;
- (void)startWithScreen:(NSScreen*)screen
          localCropRect:(NSRect)localRect
                saveDir:(const std::string&)saveDir;
- (void)cancel;
@end

@implementation YDScrollCaptureSession

- (BOOL)isActive { return active_; }

- (void)startWithScreen:(NSScreen*)screen
          localCropRect:(NSRect)localRect
                saveDir:(const std::string&)saveDir {
  if (active_ || !screen) return;
  const CGFloat min_points = 64.0;
  if (localRect.size.width < min_points || localRect.size.height < min_points) {
    crossdesk::capture::ShowCaptureToast(crossdesk::localization::Tr("选区太小，无法截长图"), crossdesk::localization::Tr("请框选更大的滚动区域"));
    return;
  }
  const NSUInteger run = ++run_;
  stitcher_.Reset();
  preview_ = std::make_unique<crossdesk::ScrollPreview>(304);
  saveDir_ = saveDir;
  active_ = YES;
  captureInFlight_ = NO;

  NSRect globalRect = NSMakeRect(screen.frame.origin.x + localRect.origin.x,
                                 screen.frame.origin.y + localRect.origin.y,
                                 localRect.size.width, localRect.size.height);

  frameWindow_ = [YDRegionFrameWindow
      frameWindowAroundGlobalRect:globalRect
                            color:style::Green()];
  [frameWindow_ orderFrontRegardless];
  previewPanel_ = [YDLongPreviewPanel panelBesideRegion:globalRect onScreen:screen];
  [previewPanel_ orderFrontRegardless];

  // Wide enough for the longest state shown while scrolling.
  NSFont* status_font = [NSFont systemFontOfSize:12.0 weight:NSFontWeightMedium];
  CGFloat status_w = 204.0;
  for (NSString* text in @[ style::L("请缓慢向下滚动页面 · 正在初始化..."),
                            style::L("向下滚动中 · {0}×{1} px ({2}帧)", {"8888", "88888", "888"}),
                            style::L("已到最大长度，请点“完成”"),
                            style::L("没接上，请回滚一点再慢慢向下") ]) {
    status_w = style::TextWidth(text, status_font, status_w);
  }
  const CGFloat open_w = style::ButtonWidth(style::L("完成"), 62.0);
  const CGFloat copy_w = style::ButtonWidth(style::L("复制"), 44.0);
  const CGFloat save_w = style::ButtonWidth(style::L("保存"), 44.0);
  const CGFloat open_x = 14.0 + status_w + 4.0, copy_x = open_x + open_w + 6.0;
  const CGFloat save_x = copy_x + copy_w + 4.0, cancel_x = save_x + save_w + 4.0;
  const CGFloat w = cancel_x + 32.0 + 10.0;
  const CGFloat h = 44.0;
  CGFloat x = std::clamp<CGFloat>(NSMidX(globalRect) - w / 2.0,
                                  NSMinX(screen.visibleFrame) + 12.0,
                                  NSMaxX(screen.visibleFrame) - w - 12.0);
  CGFloat y = NSMinY(globalRect) - h - 14.0;
  if (y < NSMinY(screen.visibleFrame) + 12.0) y = NSMaxY(globalRect) + 14.0;
  if (y + h > NSMaxY(screen.visibleFrame) - 8.0) y = NSMaxY(screen.visibleFrame) - h - 16.0;

  hudPanel_ = [[NSPanel alloc]
      initWithContentRect:NSMakeRect(x, y, w, h)
                styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                  backing:NSBackingStoreBuffered
                    defer:NO];
  hudPanel_.level = NSFloatingWindowLevel + 8;
  hudPanel_.animationBehavior = NSWindowAnimationBehaviorNone;
  hudPanel_.opaque = NO;
  hudPanel_.backgroundColor = [NSColor clearColor];
  hudPanel_.hasShadow = YES;
  hudPanel_.movableByWindowBackground = YES;
  hudPanel_.collectionBehavior =
      NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorTransient;

  NSView* bg = style::MakePanelBackground(NSMakeRect(0, 0, w, h));

  statusLabel_ = [NSTextField labelWithString:style::L("请缓慢向下滚动页面 · 正在初始化...")];
  statusLabel_.font = status_font;
  statusLabel_.textColor = style::Text();
  statusLabel_.frame = NSMakeRect(14, 13, status_w, 18);
  [bg addSubview:statusLabel_];

  NSButton* openBtn = style::MakePrimaryButton(style::L("完成"), self, @selector(openClicked:),
                                               NSMakeRect(open_x, 9, open_w, 26));
  openBtn.toolTip = style::L("打开长图：查看、裁剪、选文字");
  [bg addSubview:openBtn];

  NSButton* copyBtn = style::MakeSecondaryButton(style::L("复制"), self, @selector(copyClicked:),
                                                 NSMakeRect(copy_x, 9, copy_w, 26));
  copyBtn.toolTip = style::L("直接复制长图");
  [bg addSubview:copyBtn];

  NSButton* saveBtn = style::MakeSecondaryButton(style::L("保存"), self, @selector(saveClicked:),
                                                 NSMakeRect(save_x, 9, save_w, 26));
  saveBtn.toolTip = style::L("直接保存长图");
  [bg addSubview:saveBtn];

  NSButton* cancelBtn = style::MakeSecondaryButton(@"✕", self, @selector(cancelClicked:),
                                                   NSMakeRect(cancel_x, 9, 32, 26));
  cancelBtn.toolTip = style::L("取消");
  [bg addSubview:cancelBtn];

  hudPanel_.contentView = bg;
  [hudPanel_ orderFrontRegardless];

  const CGDirectDisplayID target_id = crossdesk::DisplayIDForScreen(screen);
  const CGFloat scale = screen.backingScaleFactor > 0 ? screen.backingScaleFactor : 2.0;
  scale_ = scale;
  const CGRect display_bounds = CGRectMake(0, 0, screen.frame.size.width, screen.frame.size.height);
  const CGRect source_rect = CGRectIntersection(
      display_bounds,
      CGRectIntegral(CGRectMake(
          localRect.origin.x,
          screen.frame.size.height - (localRect.origin.y + localRect.size.height),
          localRect.size.width, localRect.size.height)));
  const size_t px_w = std::max<size_t>(16, static_cast<size_t>(std::round(source_rect.size.width * scale)));
  const size_t px_h = std::max<size_t>(32, static_cast<size_t>(std::round(source_rect.size.height * scale)));

  // The toolbar moves inside the region when there is no room around it; keep it
  // and the border out of the captured picture.
  const CGWindowID hud_id = static_cast<CGWindowID>(hudPanel_.windowNumber);
  const CGWindowID frame_id = static_cast<CGWindowID>(frameWindow_.windowNumber);
  const CGWindowID preview_id = static_cast<CGWindowID>(previewPanel_.windowNumber);

  __weak YDScrollCaptureSession* weakSelf = self;
  [SCShareableContent
      getShareableContentExcludingDesktopWindows:NO
                             onScreenWindowsOnly:YES
                               completionHandler:^(SCShareableContent* content, NSError* error) {
                                 dispatch_async(dispatch_get_main_queue(), ^{
                                   YDScrollCaptureSession* s = weakSelf;
                                   if (!s || !s->active_ || s->run_ != run) return;
                                   if (error || !content) {
                                     crossdesk::capture::ShowCaptureToast(crossdesk::localization::Tr("截长图初始化失败"), crossdesk::localization::Tr("请检查录屏权限"));
                                     [s cleanup];
                                     return;
                                   }
                                   SCDisplay* target = nil;
                                   for (SCDisplay* d in content.displays) {
                                     if (d.displayID == target_id) { target = d; break; }
                                   }
                                   if (!target) target = content.displays.firstObject;
                                   if (!target) { [s cleanup]; return; }
                                   NSMutableArray<SCWindow*>* own = [NSMutableArray array];
                                   for (SCWindow* window in content.windows) {
                                     if (window.windowID == hud_id || window.windowID == frame_id ||
                                         window.windowID == preview_id)
                                       [own addObject:window];
                                   }
                                   s->scFilter_ = [[SCContentFilter alloc] initWithDisplay:target
                                                                          excludingWindows:own];
                                   s->scConfig_ = [[SCStreamConfiguration alloc] init];
                                   s->scConfig_.sourceRect = source_rect;
                                   s->scConfig_.width = px_w;
                                   s->scConfig_.height = px_h;
                                   s->scConfig_.showsCursor = NO;
                                   s->scConfig_.scalesToFit = NO;

                                   [s captureSampleFrame];
                                   s->sampleTimer_ = [NSTimer
                                       scheduledTimerWithTimeInterval:0.12
                                                              repeats:YES
                                                                block:^(NSTimer* t) {
                                                                  (void)t;
                                                                  [weakSelf captureSampleFrame];
                                                                }];
                                 });
                               }];
}

- (void)captureSampleFrame {
  if (!active_ || captureInFlight_ || !scFilter_ || !scConfig_) return;
  captureInFlight_ = YES;
  const NSUInteger run = run_;
  __weak YDScrollCaptureSession* weakSelf = self;
  [SCScreenshotManager
      captureImageWithFilter:scFilter_
               configuration:scConfig_
           completionHandler:^(CGImageRef shot, NSError* error) {
             (void)error;
             if (shot) CGImageRetain(shot);
             dispatch_async(dispatch_get_main_queue(), ^{
               YDScrollCaptureSession* s = weakSelf;
               if (!s || s->run_ != run) { if (shot) CGImageRelease(shot); return; }
               s->captureInFlight_ = NO;
               if (!s->active_ || !shot) { if (shot) CGImageRelease(shot); return; }
               std::vector<uint8_t> rgba;
               int w = 0, h = 0;
               bool ok = crossdesk::CGImageToRgbaBuffer(shot, rgba, w, h);
               CGImageRelease(shot);
               if (ok && s->stitcher_.AppendFrame(rgba.data(), w, h, w * 4)) {
                 s->statusLabel_.stringValue = style::L(
                     "向下滚动中 · {0}×{1} px ({2}帧)",
                     {std::to_string(s->stitcher_.Width()), std::to_string(s->stitcher_.Height()),
                      std::to_string(s->stitcher_.FrameCount())});
                 if (s->stitcher_.Full()) {
                   s->statusLabel_.stringValue = style::L("已到最大长度，请点“完成”");
                 }
                 if (s->preview_->Update(s->stitcher_.RgbaPixels(), s->stitcher_.Width(),
                                         s->stitcher_.Height(), s->stitcher_.ChangedFrom())) {
                   [s->previewPanel_ showPreview:*s->preview_];
                 }
               } else if (ok && s->stitcher_.Unmatched()) {
                 s->statusLabel_.stringValue = style::L("没接上，请回滚一点再慢慢向下");
               }
             });
           }];
}

// Ends the session. Null, after telling the user, when nothing was captured;
// otherwise the caller releases the picture.
- (CGImageRef)finish {
  CGImageRef image = stitcher_.Empty()
      ? nullptr
      : crossdesk::CreateCGImageFromRgba(stitcher_.RgbaPixels().data(), stitcher_.Width(),
                                         stitcher_.Height());
  [self cleanup];
  if (!image) crossdesk::capture::ShowCaptureToast(crossdesk::localization::Tr("还没有截到画面"));
  return image;
}

- (void)openClicked:(id)sender {
  (void)sender;
  if (CGImageRef image = [self finish]) {
    crossdesk::capture::OpenLongImage(image, scale_, saveDir_);
    CGImageRelease(image);
  }
}

- (void)copyClicked:(id)sender {
  (void)sender;
  if (CGImageRef image = [self finish]) {
    const bool copied = crossdesk::CopyCGImageToPasteboard(image);
    CGImageRelease(image);
    crossdesk::capture::ShowCaptureToast(copied ? crossdesk::localization::Tr("长图已复制到剪贴板") : crossdesk::localization::Tr("长图复制失败"));
  }
}

- (void)saveClicked:(id)sender {
  (void)sender;
  if (CGImageRef image = [self finish]) {
    std::string path = crossdesk::capture::MakeCapturePath(saveDir_, "longshot", "png");
    if (crossdesk::SaveCGImageToPng(image, path)) {
      crossdesk::capture::ShowCaptureToast(crossdesk::localization::Tr("长图已保存"), path, path);
    } else {
      crossdesk::ShowSaveFailedToast(saveDir_);
    }
    CGImageRelease(image);
  }
}

- (void)cancelClicked:(id)sender { (void)sender; [self cancel]; }
- (void)cancel { [self cleanup]; }

- (void)cleanup {
  [sampleTimer_ invalidate];
  sampleTimer_ = nil;
  crossdesk::RetireWindow(frameWindow_);
  frameWindow_ = nil;
  crossdesk::RetireWindow(hudPanel_);
  hudPanel_ = nil;
  crossdesk::RetireWindow(previewPanel_);
  previewPanel_ = nil;
  statusLabel_ = nil;
  // A long picture takes hundreds of megabytes.
  stitcher_ = crossdesk::ScrollStitcher();
  preview_.reset();
  scFilter_ = nil;
  scConfig_ = nil;
  active_ = NO;
  captureInFlight_ = NO;
}

@end

// ============================================================================
// Interactive Shortcut Customization Panel
// ============================================================================
@interface YDShortcutSettingsWindow : NSPanel <NSWindowDelegate> {
  crossdesk::CaptureHotkeys draft_;
  int recordingIndex_;
  NSArray<NSButton*>* keyButtons_;  // tag = CaptureMode
  NSTextField* tipLabel_;
  NSButton* autoTranslateBox_;
  id localKeyMonitor_;
}
@property(nonatomic, copy) void (^onApply)(const crossdesk::CaptureHotkeys& hotkeys);
@property(nonatomic, copy) void (^onClose)(void);
// YES while the panel waits for a key press. The current global shortcut has to
// be released for that time, or pressing it starts a capture instead.
@property(nonatomic, copy) void (^onRecordingChanged)(BOOL recording);
- (instancetype)initWithHotkeys:(const crossdesk::CaptureHotkeys&)current;
@end

@implementation YDShortcutSettingsWindow

- (instancetype)initWithHotkeys:(const crossdesk::CaptureHotkeys&)current {
  NSScreen* screen = [NSScreen mainScreen];
  NSRect sf = screen ? screen.visibleFrame : NSMakeRect(0, 0, 1440, 900);
  NSFont* row_font = [NSFont systemFontOfSize:13.0 weight:NSFontWeightMedium];
  NSFont* tip_font = [NSFont systemFontOfSize:12.0];
  CGFloat label_w = 230.0;
  for (NSString* text in @[ style::L("截图工具（截图/录屏/长图/翻译）"), style::L("翻译选中的文字") ])
    label_w = style::TextWidth(text, row_font, label_w);
  const CGFloat w = std::max({
      440.0, label_w + 210.0,
      style::TextWidth(style::L("点右侧按钮后按下新的组合键，按 Delete 关闭该快捷键"), tip_font, 0.0) + 40.0,
      style::TextWidth(style::L("两个快捷键不能相同，请改掉其中一个"), tip_font, 0.0) + 40.0,
      style::TextWidth(style::L("选中文字后自动弹出译文，不用按快捷键"), row_font, 0.0) + 64.0});
  const CGFloat h = 240.0;
  NSRect frame = NSMakeRect(NSMidX(sf) - w / 2.0, NSMidY(sf) - h / 2.0, w, h);

  self = [super initWithContentRect:frame
                          styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                            backing:NSBackingStoreBuffered
                              defer:NO];
  if (self) {
    draft_ = current;
    recordingIndex_ = -1;
    self.title = [@"YunDesk · " stringByAppendingString:style::L("截图与翻译设置")];
    self.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
    self.level = NSFloatingWindowLevel;
    self.delegate = self;
    self.releasedWhenClosed = NO;
    self.hidesOnDeactivate = NO;

    NSView* content = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];

    NSTextField* tip =
        [NSTextField labelWithString:style::L("点右侧按钮后按下新的组合键，按 Delete 关闭该快捷键")];
    tip.font = tip_font;
    tip.textColor = style::SecondaryText();
    tip.frame = NSMakeRect(20, h - 34, w - 40, 18);
    [content addSubview:tip];
    tipLabel_ = tip;

    NSMutableArray<NSButton*>* btns = [NSMutableArray arrayWithCapacity:2];
    struct Row {
      NSString* title;
      crossdesk::CaptureMode mode;
    };
    const Row rows[] = {
        {style::L("截图工具（截图/录屏/长图/翻译）"), crossdesk::CaptureMode::Screenshot},
        {style::L("翻译选中的文字"), crossdesk::CaptureMode::TranslateSelection},
    };
    CGFloat row_y = h - 80;
    for (const Row& row : rows) {
      NSTextField* lbl = [NSTextField labelWithString:row.title];
      lbl.font = row_font;
      lbl.frame = NSMakeRect(20, row_y + 4, label_w, 20);
      [content addSubview:lbl];

      NSButton* btn = [NSButton buttonWithTitle:@""
                                         target:self
                                         action:@selector(recordButtonClicked:)];
      btn.bezelStyle = NSBezelStyleRounded;
      btn.tag = static_cast<NSInteger>(row.mode);
      btn.frame = NSMakeRect(w - 184, row_y, 164, 28);
      [content addSubview:btn];
      [btns addObject:btn];
      row_y -= 40;
    }
    keyButtons_ = btns;
    [self refreshButtonTitles];

    autoTranslateBox_ = [NSButton checkboxWithTitle:style::L("选中文字后自动弹出译文，不用按快捷键")
                                             target:nil
                                             action:nil];
    autoTranslateBox_.font = [NSFont systemFontOfSize:13.0 weight:NSFontWeightMedium];
    autoTranslateBox_.toolTip = style::L("选中的文字会发送给在线翻译服务（Google、MyMemory）");
    autoTranslateBox_.state = crossdesk::capture::SelectionAutoTranslateEnabled()
                                  ? NSControlStateValueOn
                                  : NSControlStateValueOff;
    autoTranslateBox_.frame = NSMakeRect(18, row_y + 6, w - 38, 22);
    [content addSubview:autoTranslateBox_];

    const CGFloat save_w = style::ButtonWidth(style::L("保存并生效"), 98.0);
    const CGFloat cancel_w = style::ButtonWidth(style::L("取消"), 82.0);
    NSButton* resetBtn = style::MakeSecondaryButton(style::L("恢复默认"), self, @selector(resetDefaults:),
                                                    NSMakeRect(20, 16, style::ButtonWidth(style::L("恢复默认"), 92.0), 28));
    [content addSubview:resetBtn];

    NSButton* cancelBtn = style::MakeSecondaryButton(style::L("取消"), self, @selector(cancelClicked:),
                                                     NSMakeRect(w - 20 - save_w - 8 - cancel_w, 16, cancel_w, 28));
    [content addSubview:cancelBtn];

    NSButton* saveBtn = style::MakePrimaryButton(style::L("保存并生效"), self, @selector(saveClicked:),
                                                 NSMakeRect(w - 20 - save_w, 16, save_w, 28));
    saveBtn.keyEquivalent = @"\r";
    [content addSubview:saveBtn];

    self.contentView = content;

    __weak YDShortcutSettingsWindow* weakSelf = self;
    localKeyMonitor_ = [NSEvent
        addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown
                                     handler:^NSEvent*(NSEvent* event) {
                                       YDShortcutSettingsWindow* s = weakSelf;
                                       if (!s || s->recordingIndex_ < 0 || !s.isKeyWindow) return event;
                                       if (event.keyCode == kVK_Escape) {
                                         [s setRecordingIndex:-1];
                                         return nil;
                                       }
                                       if (event.keyCode == kVK_Delete || event.keyCode == kVK_ForwardDelete) {
                                         [s setSpec:"" forIndex:s->recordingIndex_];
                                         [s setRecordingIndex:-1];
                                         return nil;
                                       }
                                       std::string spec = crossdesk::SpecFromNSEvent(event);
                                       if (!spec.empty()) {
                                         [s setSpec:spec forIndex:s->recordingIndex_];
                                         [s setRecordingIndex:-1];
                                         return nil;
                                       }
                                       return nil;
                                     }];
  }
  return self;
}

- (void)dealloc {
  if (localKeyMonitor_) {
    [NSEvent removeMonitor:localKeyMonitor_];
    localKeyMonitor_ = nil;
  }
}

- (std::string)specForIndex:(int)idx {
  switch (idx) {
    case 0: return draft_.screenshot;
    case 1: return draft_.screen_record;
    case 2: return draft_.long_screenshot;
    case 3: return draft_.ocr_extract;
    case 4: return draft_.translate;
    case 5: return draft_.translate_selection;
    default: return {};
  }
}

- (void)setSpec:(const std::string&)spec forIndex:(int)idx {
  switch (idx) {
    case 0: draft_.screenshot = spec; break;
    case 1: draft_.screen_record = spec; break;
    case 2: draft_.long_screenshot = spec; break;
    case 3: draft_.ocr_extract = spec; break;
    case 4: draft_.translate = spec; break;
    case 5: draft_.translate_selection = spec; break;
    default: break;
  }
}

- (void)refreshButtonTitles {
  for (NSButton* btn in keyButtons_) {
    const int mode = static_cast<int>(btn.tag);
    btn.title = mode == recordingIndex_
        ? style::L("请按下新快捷键...")
        : crossdesk::ToNS(crossdesk::localization::Tr(crossdesk::FormatHotkeyDisplay([self specForIndex:mode])));
  }
}

- (void)setRecordingIndex:(int)index {
  const BOOL was = recordingIndex_ >= 0;
  recordingIndex_ = index;
  [self refreshButtonTitles];
  const BOOL now = index >= 0;
  if (was != now && self.onRecordingChanged) self.onRecordingChanged(now);
}

- (void)recordButtonClicked:(id)sender {
  [self setRecordingIndex:static_cast<int>([(NSButton*)sender tag])];
}

- (void)windowDidResignKey:(NSNotification*)notification {
  (void)notification;
  [self setRecordingIndex:-1];
}

- (void)resetDefaults:(id)sender {
  (void)sender;
  draft_ = crossdesk::CaptureHotkeys{};
  [self setRecordingIndex:-1];
}

- (void)cancelClicked:(id)sender { (void)sender; [self close]; }

- (void)saveClicked:(id)sender {
  (void)sender;
  [self setRecordingIndex:-1];
  if (!draft_.screenshot.empty() &&
      crossdesk::FormatHotkeyDisplay(draft_.screenshot) ==
          crossdesk::FormatHotkeyDisplay(draft_.translate_selection)) {
    tipLabel_.stringValue = style::L("两个快捷键不能相同，请改掉其中一个");
    tipLabel_.textColor = style::Red();
    return;
  }
  // Left alone when unchanged, so an unanswered question stays unanswered.
  const bool automatic = autoTranslateBox_.state == NSControlStateValueOn;
  if (automatic != crossdesk::capture::SelectionAutoTranslateEnabled()) {
    crossdesk::capture::SetSelectionAutoTranslateEnabled(automatic);
  }
  if (self.onApply) self.onApply(draft_);
  [self close];
}

- (void)windowWillClose:(NSNotification*)notification {
  (void)notification;
  if (localKeyMonitor_) {
    [NSEvent removeMonitor:localKeyMonitor_];
    localKeyMonitor_ = nil;
  }
  [self setRecordingIndex:-1];
  if (self.onClose) {
    auto cb = self.onClose;
    self.onClose = nil;
    cb();
  }
}

@end

// ============================================================================
// Feishu-Style Fullscreen Selection Overlay + Top Mode Tabs + Annotation Bar
// ============================================================================
enum class SelectionAction {
  Cancel,
  Copy,
  Save,
  Pin,
  Ocr,
  Translate,
  LongScreenshot,
  RecordVideo,
};

enum class AnnotationTool {
  None = 0,
  Rect,
  Ellipse,
  Line,
  Arrow,
  Freehand,
  Text,
  Mosaic,
};

// Whether the text of screenshots was translated or extracted in the last two weeks.
static NSString* const kTextUsedKey = @"CaptureTextUsedAt";
static void RememberUseOfText() {
  [NSUserDefaults.standardUserDefaults setDouble:NSDate.date.timeIntervalSince1970 forKey:kTextUsedKey];
}
static bool TextWasUsedLately() {
  const double age = NSDate.date.timeIntervalSince1970 -
                     [NSUserDefaults.standardUserDefaults doubleForKey:kTextUsedKey];
  return age < 14 * 24 * 3600.0;
}

struct YDAnnotationItem {
  AnnotationTool tool = AnnotationTool::None;
  NSColor* color = nil;
  CGFloat lineWidth = 2.5;
  CGFloat mosaicSide = 48.0;  // of the square brush
  NSPoint start = NSZeroPoint;
  NSPoint end = NSZeroPoint;
  std::vector<NSPoint> points;
  // Mosaic only: covered grid cells and their color, sampled once.
  std::map<std::pair<int, int>, NSColor*> cells;
  std::string text;
};

// The brush is a square of whole cells: three across while it is small, more as
// it grows, so the cells stay large enough to hide text and small enough to
// follow a stroke.
constexpr CGFloat kMinMosaicSide = 24.0;
constexpr CGFloat kMaxMosaicSide = 160.0;
static int MosaicRadius(CGFloat side) {
  return std::max(1, static_cast<int>(std::lround((side / 20.0 - 1.0) / 2.0)));
}
static CGFloat MosaicBlock(CGFloat side) { return side / (2 * MosaicRadius(side) + 1); }

constexpr CGFloat kMinLineWidth = 1.0;
constexpr CGFloat kMaxLineWidth = 16.0;

// Average color of a cell of the frozen screen, given in view coordinates.
static NSColor* SampleCell(CGImageRef image, NSSize viewSize, NSRect cell) {
  const CGFloat sx = CGImageGetWidth(image) / std::max<CGFloat>(1.0, viewSize.width);
  const CGFloat sy = CGImageGetHeight(image) / std::max<CGFloat>(1.0, viewSize.height);
  CGImageRef tile = CGImageCreateWithImageInRect(
      image, CGRectMake(cell.origin.x * sx, (viewSize.height - NSMaxY(cell)) * sy,
                        std::max<CGFloat>(1.0, cell.size.width * sx),
                        std::max<CGFloat>(1.0, cell.size.height * sy)));
  if (!tile) return nil;
  uint8_t px[4] = {};
  CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef ctx = CGBitmapContextCreate(
      px, 1, 1, 8, 4, space, static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedLast));
  CGColorSpaceRelease(space);
  if (ctx) {
    CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
    CGContextDrawImage(ctx, CGRectMake(0, 0, 1, 1), tile);
    CGContextRelease(ctx);
  }
  CGImageRelease(tile);
  return ctx ? style::Rgb(px[0] / 255.0, px[1] / 255.0, px[2] / 255.0) : nil;
}

// Covers the brush path between two mouse positions. Mouse events can be far
// apart on a fast stroke; stamping only at the events left readable gaps.
static void AddMosaicStroke(YDAnnotationItem& item, NSPoint from, NSPoint to,
                            CGImageRef image, NSSize viewSize) {
  if (!image) return;
  const CGFloat block = MosaicBlock(item.mosaicSide);
  const int radius = MosaicRadius(item.mosaicSide);
  const int steps = std::max(
      1, static_cast<int>(std::ceil(std::hypot(to.x - from.x, to.y - from.y) / block)));
  for (int i = 0; i <= steps; ++i) {
    const CGFloat t = static_cast<CGFloat>(i) / steps;
    const int cx = static_cast<int>(std::floor((from.x + (to.x - from.x) * t) / block));
    const int cy = static_cast<int>(std::floor((from.y + (to.y - from.y) * t) / block));
    for (int gx = cx - radius; gx <= cx + radius; ++gx) {
      for (int gy = cy - radius; gy <= cy + radius; ++gy) {
        auto [cell, inserted] = item.cells.try_emplace({gx, gy}, nil);
        if (!inserted) continue;
        cell->second = SampleCell(image, viewSize, NSMakeRect(gx * block, gy * block, block, block))
                           ?: [NSColor colorWithWhite:0.7 alpha:1.0];
      }
    }
  }
}

enum class DragKind {
  None,
  NewSelection,
  MoveSelection,
  ResizeNW, ResizeN, ResizeNE,
  ResizeW,           ResizeE,
  ResizeSW, ResizeS, ResizeSE,
  DrawAnnotation,
};

static void DrawSingleAnnotation(const YDAnnotationItem& item, NSPoint originOffset) {
  auto shift = [&](NSPoint p) {
    return NSMakePoint(p.x - originOffset.x, p.y - originOffset.y);
  };
  NSColor* col = item.color ?: [NSColor systemRedColor];
  [col setStroke];
  [col setFill];

  switch (item.tool) {
    case AnnotationTool::Rect: {
      NSPoint a = shift(item.start), b = shift(item.end);
      NSRect r = NSMakeRect(std::min(a.x, b.x), std::min(a.y, b.y),
                            std::abs(b.x - a.x), std::abs(b.y - a.y));
      NSBezierPath* p = [NSBezierPath bezierPathWithRect:r];
      p.lineWidth = item.lineWidth;
      [p stroke];
      break;
    }
    case AnnotationTool::Ellipse: {
      NSPoint a = shift(item.start), b = shift(item.end);
      NSRect r = NSMakeRect(std::min(a.x, b.x), std::min(a.y, b.y),
                            std::abs(b.x - a.x), std::abs(b.y - a.y));
      NSBezierPath* p = [NSBezierPath bezierPathWithOvalInRect:r];
      p.lineWidth = item.lineWidth;
      [p stroke];
      break;
    }
    case AnnotationTool::Line: {
      NSBezierPath* p = [NSBezierPath bezierPath];
      p.lineWidth = item.lineWidth;
      p.lineCapStyle = NSLineCapStyleRound;
      [p moveToPoint:shift(item.start)];
      [p lineToPoint:shift(item.end)];
      [p stroke];
      break;
    }
    case AnnotationTool::Arrow: {
      NSPoint a = shift(item.start), b = shift(item.end);
      NSBezierPath* shaft = [NSBezierPath bezierPath];
      shaft.lineWidth = item.lineWidth;
      shaft.lineCapStyle = NSLineCapStyleRound;
      [shaft moveToPoint:a];
      [shaft lineToPoint:b];
      [shaft stroke];

      const CGFloat dx = b.x - a.x, dy = b.y - a.y;
      const CGFloat len = std::hypot(dx, dy);
      if (len >= 6.0) {
        const CGFloat head =
            std::min<CGFloat>(std::max<CGFloat>(16.0, item.lineWidth * 3.5), len * 0.45);
        const CGFloat ang = std::atan2(dy, dx);
        const CGFloat spread = 0.48;
        NSPoint p1 = NSMakePoint(b.x - head * std::cos(ang - spread),
                                 b.y - head * std::sin(ang - spread));
        NSPoint p2 = NSMakePoint(b.x - head * std::cos(ang + spread),
                                 b.y - head * std::sin(ang + spread));
        NSBezierPath* tri = [NSBezierPath bezierPath];
        [tri moveToPoint:b];
        [tri lineToPoint:p1];
        [tri lineToPoint:p2];
        [tri closePath];
        [tri fill];
      }
      break;
    }
    case AnnotationTool::Freehand: {
      if (item.points.size() < 2) break;
      NSBezierPath* p = [NSBezierPath bezierPath];
      p.lineWidth = item.lineWidth;
      p.lineCapStyle = NSLineCapStyleRound;
      p.lineJoinStyle = NSLineJoinStyleRound;
      [p moveToPoint:shift(item.points[0])];
      for (size_t i = 1; i < item.points.size(); ++i) {
        [p lineToPoint:shift(item.points[i])];
      }
      [p stroke];
      break;
    }
    case AnnotationTool::Mosaic: {
      const CGFloat block = MosaicBlock(item.mosaicSide);
      for (const auto& [cell, color] : item.cells) {
        [color setFill];
        // Cells rarely end on a whole pixel. Drawn to exact edges, the seams
        // would let the covered picture shine through.
        const CGFloat x0 = std::floor(cell.first * block - originOffset.x);
        const CGFloat y0 = std::floor(cell.second * block - originOffset.y);
        const CGFloat x1 = std::ceil((cell.first + 1) * block - originOffset.x);
        const CGFloat y1 = std::ceil((cell.second + 1) * block - originOffset.y);
        NSRectFill(NSMakeRect(x0, y0, x1 - x0, y1 - y0));
      }
      break;
    }
    case AnnotationTool::Text: {
      if (item.text.empty()) break;
      NSDictionary* attrs = @{
        NSFontAttributeName : [NSFont systemFontOfSize:16.0 weight:NSFontWeightSemibold],
        NSForegroundColorAttributeName : col,
      };
      [crossdesk::ToNS(item.text) drawAtPoint:shift(item.start) withAttributes:attrs];
      break;
    }
    default:
      break;
  }
}

// A slider from small to large. NSSlider turns grey while YunDesk is not the
// active application, which is always the case over a screenshot.
@interface YDSizeSlider : NSView
@property(nonatomic) double value;  // 0 to 1
@property(nonatomic, copy) void (^onChange)(double value);
@property(nonatomic, copy) void (^onEnd)(void);  // the mouse was released
@end

@implementation YDSizeSlider
- (BOOL)acceptsFirstMouse:(NSEvent*)event { (void)event; return YES; }
- (NSRect)track { return NSMakeRect(20.0, NSMidY(self.bounds) - 2.0, NSWidth(self.bounds) - 46.0, 4.0); }
- (void)setValue:(double)value {
  _value = std::clamp(value, 0.0, 1.0);
  [self setNeedsDisplay:YES];
}
- (void)resetCursorRects { [self addCursorRect:self.bounds cursor:NSCursor.pointingHandCursor]; }
- (void)follow:(NSEvent*)event {
  const NSRect track = [self track];
  self.value = ([self convertPoint:event.locationInWindow fromView:nil].x - NSMinX(track)) /
               NSWidth(track);
  if (self.onChange) self.onChange(self.value);
}
- (void)mouseDown:(NSEvent*)event { [self follow:event]; }
- (void)mouseDragged:(NSEvent*)event { [self follow:event]; }
- (void)mouseUp:(NSEvent*)event { (void)event; if (self.onEnd) self.onEnd(); }
- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  const NSRect track = [self track];
  const CGFloat y = NSMidY(track);
  // A small and a large dot say what the ends mean.
  [style::SecondaryText() setFill];
  [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(6.0, y - 2.5, 5.0, 5.0)] fill];
  [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(NSMaxX(track) + 11.0, y - 6.5, 13.0, 13.0)] fill];
  const CGFloat x = NSMinX(track) + NSWidth(track) * self.value;
  [[NSColor colorWithWhite:0.84 alpha:1.0] setFill];
  [[NSBezierPath bezierPathWithRoundedRect:track xRadius:2.0 yRadius:2.0] fill];
  [style::Accent() setFill];
  [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(NSMinX(track), NSMinY(track), x - NSMinX(track), 4.0)
                                   xRadius:2.0
                                   yRadius:2.0] fill];
  [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(x - 8.0, y - 8.0, 16.0, 16.0)] fill];
  [NSColor.whiteColor setFill];
  [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(x - 5.0, y - 5.0, 10.0, 10.0)] fill];
}
@end

static NSString* const kMosaicSideKey = @"CaptureMosaicSide";
static NSString* const kLineWidthKey = @"CaptureLineWidth";

// The size used last time, or `usual`.
static CGFloat SavedSize(NSString* key, CGFloat usual, CGFloat least, CGFloat most) {
  const CGFloat saved = [NSUserDefaults.standardUserDefaults doubleForKey:key];
  return saved >= least && saved <= most ? saved : usual;
}

@interface YDSelectionOverlayView : NSView <NSTextFieldDelegate> {
  CGImageRef screenImage_;
  crossdesk::CaptureMode mode_;
  DragKind dragKind_;
  BOOL hasSelection_;
  NSPoint dragStart_;
  NSRect dragOrigRect_;
  NSPoint currentCursor_;
  NSRect selectionRect_;

  // Feishu-style UI bars
  NSView* topModeBar_;
  NSArray<NSButton*>* topModeButtons_;
  NSView* bottomToolbar_;
  NSView* colorBar_;
  NSMutableDictionary<NSNumber*, NSButton*>* toolButtons_;

  // Annotations
  AnnotationTool activeTool_;
  NSColor* activeColor_;
  CGFloat mosaicSide_;
  CGFloat lineWidth_;
  YDSizeSlider* sizeSlider_;
  BOOL showsSizeSample_;  // while the size is being changed
  NSUInteger sizeSampleTurn_;
  std::vector<YDAnnotationItem> annotations_;
  YDAnnotationItem activeDraft_;
  BOOL hasDraft_;
  NSTextField* activeTextField_;
  NSPoint activeTextPoint_;

  // What a new selection replaces; a click without a drag brings it back.
  BOOL hasReplaced_;
  NSRect replacedRect_;
  std::vector<YDAnnotationItem> replacedAnnotations_;
  AnnotationTool replacedTool_;

  // Translation drawn in place over the selection.
  BOOL translating_;
  NSUInteger translateRequest_;
  CGImageRef translatedImage_;
  NSRect translatedRect_;  // selection the image belongs to
  NSRect recognizedRect_;  // selection the paragraphs belong to
  std::vector<crossdesk::capture::OcrBlock> paragraphs_;
  std::string recognizedText_;
  std::string translateStatus_;
  std::string translateProblem_;  // the exact reason of a failure
  BOOL translatePending_;
  NSView* translateBar_;
  __weak NSButton* translateButton_;

  // What has been recognized, shared by the translation and the text selection.
  std::function<void()> stopRecognition_;
  std::function<void(std::string)> recognitionDone_;
  NSUInteger recognitionTurn_;
  std::vector<crossdesk::capture::OcrBlock> lines_;
  std::string linesText_;
  NSRect linesRect_;         // selection they belong to, or will when it is running
  std::string linesCovers_;  // what was covered at that time

  // Text of the selection made selectable in place.
  BOOL extracting_;
  NSUInteger extractRequest_;
  std::string extractStatus_;
  YDLiveTextView* liveText_;
  NSRect liveTextRect_;  // selection it belongs to
}
@property(nonatomic, copy) void (^onAction)(SelectionAction action, NSRect localRect, CGImageRef annotatedCrop);
- (instancetype)initWithFrame:(NSRect)frame
                  screenImage:(CGImageRef)image
                         mode:(crossdesk::CaptureMode)mode;
@end

@implementation YDSelectionOverlayView

- (instancetype)initWithFrame:(NSRect)frame
                  screenImage:(CGImageRef)image
                         mode:(crossdesk::CaptureMode)mode {
  self = [super initWithFrame:frame];
  if (self) {
    screenImage_ = CGImageRetain(image);
    mode_ = mode;
    dragKind_ = DragKind::None;
    hasSelection_ = NO;
    selectionRect_ = NSZeroRect;
    currentCursor_ = NSMakePoint(NSMidX(frame), NSMidY(frame));
    activeTool_ = AnnotationTool::None;
    activeColor_ = [NSColor colorWithCalibratedRed:0.94 green:0.27 blue:0.27 alpha:1.0];
    mosaicSide_ = SavedSize(kMosaicSideKey, 48.0, kMinMosaicSide, kMaxMosaicSide);
    lineWidth_ = SavedSize(kLineWidthKey, 3.5, kMinLineWidth, kMaxLineWidth);
    hasDraft_ = NO;
    toolButtons_ = [NSMutableDictionary dictionary];

    NSTrackingArea* area = [[NSTrackingArea alloc]
        initWithRect:self.bounds
             options:NSTrackingMouseMoved | NSTrackingActiveAlways | NSTrackingInVisibleRect
               owner:self
            userInfo:nil];
    [self addTrackingArea:area];
    [self buildTopModeBar];
  }
  return self;
}

- (void)dealloc {
  if (stopRecognition_) stopRecognition_();
  if (screenImage_) {
    CGImageRelease(screenImage_);
    screenImage_ = nullptr;
  }
  CGImageRelease(translatedImage_);
}

- (BOOL)acceptsFirstResponder { return YES; }

// Feishu-style top center pill: [截图] 滚动截图 录屏 提取文字 翻译
- (void)buildTopModeBar {
  struct ModeTab {
    NSString* title;
    crossdesk::CaptureMode mode;
    CGFloat width;
  };
  ModeTab tabs[] = {
      {style::L("截图"), crossdesk::CaptureMode::Screenshot, 64},
      {style::L("滚动截图"), crossdesk::CaptureMode::LongScreenshot, 84},
      {style::L("录屏"), crossdesk::CaptureMode::ScreenRecord, 64},
      {style::L("提取文字"), crossdesk::CaptureMode::OcrExtract, 84},
      {style::L("翻译"), crossdesk::CaptureMode::Translate, 64},
  };
  const CGFloat pad = 8.0, gap = 4.0, h = 40.0;
  CGFloat total_w = pad * 2.0;
  for (auto& t : tabs) {
    t.width = style::ButtonWidth(t.title, t.width);
    total_w += t.width + gap;
  }
  total_w -= gap;

  NSView* bar = style::MakePanelBackground(
      NSMakeRect(std::round((self.bounds.size.width - total_w) / 2.0),
                 self.bounds.size.height - h - 22.0, total_w, h));

  NSMutableArray<NSButton*>* btns = [NSMutableArray array];
  CGFloat cx = pad;
  for (const auto& t : tabs) {
    NSButton* btn = [[NSButton alloc] initWithFrame:NSMakeRect(cx, 5.0, t.width, 30.0)];
    btn.bordered = NO;
    btn.wantsLayer = YES;
    btn.layer.cornerRadius = 7.0;
    btn.title = t.title;
    btn.tag = static_cast<NSInteger>(t.mode);
    btn.target = self;
    btn.action = @selector(topModeClicked:);
    [bar addSubview:btn];
    [btns addObject:btn];
    cx += t.width + gap;
  }
  topModeBar_ = bar;
  topModeButtons_ = btns;
  [self addSubview:topModeBar_];
  [self refreshTopModeBar];
}

- (void)refreshTopModeBar {
  for (NSButton* btn in topModeButtons_) {
    const BOOL selected = (btn.tag == static_cast<NSInteger>(mode_));
    btn.layer.backgroundColor = selected
        ? style::Accent().CGColor
        : [[NSColor clearColor] CGColor];
    NSMutableParagraphStyle* centered = [[NSMutableParagraphStyle alloc] init];
    centered.alignment = NSTextAlignmentCenter;
    NSDictionary* attrs = @{
      NSParagraphStyleAttributeName : centered,
      NSFontAttributeName : [NSFont systemFontOfSize:13.5
                                              weight:selected ? NSFontWeightSemibold : NSFontWeightMedium],
      NSForegroundColorAttributeName : selected
          ? NSColor.whiteColor
          : style::Text(),
    };
    btn.attributedTitle = [[NSAttributedString alloc] initWithString:btn.title attributes:attrs];
  }
}

- (void)topModeClicked:(id)sender {
  NSButton* btn = (NSButton*)sender;
  mode_ = static_cast<crossdesk::CaptureMode>(btn.tag);
  [self refreshTopModeBar];
  if (mode_ != crossdesk::CaptureMode::Translate) [self setTranslating:NO];
  if (mode_ != crossdesk::CaptureMode::OcrExtract) [self setExtracting:NO];
  if (hasSelection_ && selectionRect_.size.width >= 10.0 && selectionRect_.size.height >= 10.0) {
    switch (mode_) {
      case crossdesk::CaptureMode::LongScreenshot:
        [self emitAction:SelectionAction::LongScreenshot];
        return;
      case crossdesk::CaptureMode::ScreenRecord:
        [self emitAction:SelectionAction::RecordVideo];
        return;
      case crossdesk::CaptureMode::OcrExtract:
        [self setExtracting:YES];
        return;
      case crossdesk::CaptureMode::Translate:
        [self setTranslating:YES];
        return;
      case crossdesk::CaptureMode::Screenshot:
      case crossdesk::CaptureMode::TranslateSelection:
        [self showBottomToolbar];
        break;
    }
  }
}

// Render the cropped region + all annotations at full Retina resolution!
- (CGImageRef)renderAnnotatedCropCF {
  return [self renderCropTranslated:YES annotations:annotations_];
}

- (BOOL)showsTranslation {
  return translating_ && translatedImage_ && NSEqualRects(translatedRect_, selectionRect_);
}

- (CGImageRef)renderCropTranslated:(BOOL)translated
                       annotations:(const std::vector<YDAnnotationItem>&)items {
  if (!screenImage_ || !hasSelection_) return nullptr;
  CGImageRef translation = translated && [self showsTranslation] ? translatedImage_ : nullptr;
  const CGFloat img_w = static_cast<CGFloat>(CGImageGetWidth(screenImage_));
  const CGFloat img_h = static_cast<CGFloat>(CGImageGetHeight(screenImage_));
  const CGFloat scale_x = img_w / std::max<CGFloat>(1.0, self.bounds.size.width);
  const CGFloat scale_y = img_h / std::max<CGFloat>(1.0, self.bounds.size.height);

  const size_t px_w = std::max<size_t>(2, static_cast<size_t>(std::round(selectionRect_.size.width * scale_x)));
  const size_t px_h = std::max<size_t>(2, static_cast<size_t>(std::round(selectionRect_.size.height * scale_y)));

  // If no annotations, fast-path direct crop.
  if (items.empty() && translation) return CGImageRetain(translation);
  if (items.empty()) {
    CGRect crop = CGRectIntersection(
        CGRectMake(0, 0, img_w, img_h),
        CGRectMake(std::round(selectionRect_.origin.x * scale_x),
                   std::round((self.bounds.size.height - NSMaxY(selectionRect_)) * scale_y),
                   px_w, px_h));
    return CGImageCreateWithImageInRect(screenImage_, crop);
  }

  NSBitmapImageRep* rep = [[NSBitmapImageRep alloc]
      initWithBitmapDataPlanes:nullptr
                    pixelsWide:static_cast<NSInteger>(px_w)
                    pixelsHigh:static_cast<NSInteger>(px_h)
                 bitsPerSample:8
               samplesPerPixel:4
                      hasAlpha:YES
                      isPlanar:NO
                colorSpaceName:NSCalibratedRGBColorSpace
                   bytesPerRow:0
                  bitsPerPixel:0];
  if (!rep) return nullptr;

  [NSGraphicsContext saveGraphicsState];
  NSGraphicsContext* gctx = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
  [NSGraphicsContext setCurrentContext:gctx];
  CGContextRef cg = [gctx CGContext];

  // Draw cropped base image
  CGRect crop = CGRectIntersection(
      CGRectMake(0, 0, img_w, img_h),
      CGRectMake(std::round(selectionRect_.origin.x * scale_x),
                 std::round((self.bounds.size.height - NSMaxY(selectionRect_)) * scale_y),
                 px_w, px_h));
  CGImageRef base = translation ? CGImageRetain(translation)
                                : CGImageCreateWithImageInRect(screenImage_, crop);
  if (base) {
    CGContextDrawImage(cg, CGRectMake(0, 0, px_w, px_h), base);
    CGImageRelease(base);
  }

  // Scale context to logical points so annotations render crisply at Retina resolution
  CGContextScaleCTM(cg, scale_x, scale_y);
  for (const auto& item : items) {
    DrawSingleAnnotation(item, selectionRect_.origin);
  }
  [NSGraphicsContext restoreGraphicsState];

  CGImageRef out = [rep CGImage];
  return out ? CGImageRetain(out) : nullptr;
}

- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
  if (screenImage_) {
    CGContextDrawImage(ctx, NSRectToCGRect(self.bounds), screenImage_);
  }

  // Lighter scrim so screen contents remain clearly visible while selecting.
  [[NSColor colorWithCalibratedWhite:0.0 alpha:0.26] setFill];
  if (hasSelection_ && selectionRect_.size.width > 1 && selectionRect_.size.height > 1) {
    NSBezierPath* scrim = [NSBezierPath bezierPathWithRect:self.bounds];
    [scrim appendBezierPathWithRect:selectionRect_];
    scrim.windingRule = NSWindingRuleEvenOdd;
    [scrim fill];

    // Clip and render all committed + in-progress annotations inside selectionRect_
    CGContextSaveGState(ctx);
    [[NSBezierPath bezierPathWithRect:selectionRect_] addClip];
    if ([self showsTranslation]) {
      CGContextDrawImage(ctx, NSRectToCGRect(selectionRect_), translatedImage_);
    }
    for (const auto& item : annotations_) {
      DrawSingleAnnotation(item, NSZeroPoint);
    }
    if (hasDraft_) {
      DrawSingleAnnotation(activeDraft_, NSZeroPoint);
    }
    CGContextRestoreGState(ctx);

    [self drawSelectionFrame];

    if (showsSizeSample_ && bottomToolbar_) {
      // In the middle of the selection, as the pointer is on the slider.
      [self drawSizeSampleAt:NSMakePoint(NSMidX(selectionRect_), NSMidY(selectionRect_))];
    } else if (activeTool_ == AnnotationTool::Mosaic && bottomToolbar_ &&
               NSPointInRect(currentCursor_, selectionRect_)) {
      [self drawMosaicBrushAt:currentCursor_];
    }

    // Feishu-style crisp white dimension badge ("410 x 227") above top-left
    NSString* dimText = [NSString stringWithFormat:@"%d × %d",
                                                   (int)std::round(selectionRect_.size.width),
                                                   (int)std::round(selectionRect_.size.height)];
    NSDictionary* dimAttrs = @{
      NSFontAttributeName : [NSFont monospacedDigitSystemFontOfSize:12.0 weight:NSFontWeightMedium],
      NSForegroundColorAttributeName : [NSColor colorWithCalibratedWhite:0.18 alpha:1.0],
    };
    NSSize dimSize = [dimText sizeWithAttributes:dimAttrs];
    CGFloat bx = NSMinX(selectionRect_);
    CGFloat by = NSMaxY(selectionRect_) + 8.0;
    if (by + dimSize.height + 10.0 > NSMaxY(self.bounds)) {
      by = NSMaxY(selectionRect_) - dimSize.height - 12.0;
    }
    NSRect badgeRect = NSMakeRect(bx, by, dimSize.width + 18.0, dimSize.height + 8.0);
    [[NSColor colorWithCalibratedWhite:0.98 alpha:0.95] setFill];
    [[NSBezierPath bezierPathWithRoundedRect:badgeRect xRadius:5 yRadius:5] fill];
    [dimText drawAtPoint:NSMakePoint(bx + 9.0, by + 4.0) withAttributes:dimAttrs];
  } else {
    NSRectFillUsingOperation(self.bounds, NSCompositingOperationSourceOver);
  }

  // Pixel magnifier loupe only while choosing initial selection
  if (screenImage_ && !bottomToolbar_ && dragKind_ != DragKind::DrawAnnotation) {
    const CGFloat loupe = 112.0;
    CGFloat lx = currentCursor_.x + 22.0;
    CGFloat ly = currentCursor_.y - loupe - 22.0;
    if (lx + loupe > NSMaxX(self.bounds) - 8.0) lx = currentCursor_.x - loupe - 22.0;
    if (ly < 8.0) ly = currentCursor_.y + 22.0;
    NSRect loupeRect = NSMakeRect(lx, ly, loupe, loupe);

    const CGFloat img_w = static_cast<CGFloat>(CGImageGetWidth(screenImage_));
    const CGFloat img_h = static_cast<CGFloat>(CGImageGetHeight(screenImage_));
    const CGFloat sx = img_w / std::max<CGFloat>(1.0, self.bounds.size.width);
    const CGFloat sy = img_h / std::max<CGFloat>(1.0, self.bounds.size.height);
    const CGFloat sample_pts = 28.0;
    CGRect srcRect = CGRectMake(
        (currentCursor_.x - sample_pts / 2.0) * sx,
        (self.bounds.size.height - currentCursor_.y - sample_pts / 2.0) * sy,
        sample_pts * sx, sample_pts * sy);

    // Near a screen edge only part of the sample exists. Place that part where it
    // belongs instead of stretching it over the loupe, which moved the crosshair
    // off the real cursor position.
    const CGRect visible = CGRectIntersection(srcRect, CGRectMake(0, 0, img_w, img_h));
    CGImageRef zoomed = CGRectIsEmpty(visible)
        ? nullptr : CGImageCreateWithImageInRect(screenImage_, visible);
    if (zoomed) {
      const CGFloat zx = loupe / srcRect.size.width;
      const CGFloat zy = loupe / srcRect.size.height;
      const CGRect target = CGRectMake(
          loupeRect.origin.x + (visible.origin.x - srcRect.origin.x) * zx,
          loupeRect.origin.y + (CGRectGetMaxY(srcRect) - CGRectGetMaxY(visible)) * zy,
          visible.size.width * zx, visible.size.height * zy);
      CGContextSaveGState(ctx);
      NSBezierPath* clip = [NSBezierPath bezierPathWithRoundedRect:loupeRect xRadius:10 yRadius:10];
      [clip addClip];
      CGContextSetInterpolationQuality(ctx, kCGInterpolationNone);
      [[NSColor blackColor] setFill];
      NSRectFill(loupeRect);
      CGContextDrawImage(ctx, target, zoomed);
      CGContextRestoreGState(ctx);
      CGImageRelease(zoomed);

      [[NSColor colorWithCalibratedRed:0.15 green:0.56 blue:0.98 alpha:0.9] setStroke];
      NSBezierPath* ch = [NSBezierPath bezierPath];
      ch.lineWidth = 1.0;
      [ch moveToPoint:NSMakePoint(NSMidX(loupeRect), NSMinY(loupeRect))];
      [ch lineToPoint:NSMakePoint(NSMidX(loupeRect), NSMaxY(loupeRect))];
      [ch moveToPoint:NSMakePoint(NSMinX(loupeRect), NSMidY(loupeRect))];
      [ch lineToPoint:NSMakePoint(NSMaxX(loupeRect), NSMidY(loupeRect))];
      [ch stroke];

      NSBezierPath* border = [NSBezierPath bezierPathWithRoundedRect:loupeRect xRadius:10 yRadius:10];
      border.lineWidth = 2.0;
      [[NSColor whiteColor] setStroke];
      [border stroke];
    }
  }
}

// Border and handles sit just outside the selected pixels. The white halo keeps
// them visible on any background.
- (void)drawSelectionFrame {
  const NSRect r = selectionRect_;
  NSBezierPath* halo = [NSBezierPath bezierPathWithRect:NSInsetRect(r, -1.5, -1.5)];
  halo.lineWidth = 3.0;
  [[NSColor colorWithWhite:1.0 alpha:0.9] setStroke];
  [halo stroke];
  NSBezierPath* border = [NSBezierPath bezierPathWithRect:NSInsetRect(r, -1.0, -1.0)];
  border.lineWidth = 2.0;
  [style::Accent() setStroke];
  [border stroke];

  [NSGraphicsContext saveGraphicsState];
  NSShadow* shadow = [[NSShadow alloc] init];
  shadow.shadowBlurRadius = 3.0;
  shadow.shadowColor = [NSColor colorWithWhite:0.0 alpha:0.35];
  shadow.shadowOffset = NSMakeSize(0, -1);
  [shadow set];
  auto handle = [](CGFloat cx, CGFloat cy, CGFloat w, CGFloat h) {
    const NSRect box = NSMakeRect(cx - w / 2.0, cy - h / 2.0, w, h);
    const CGFloat radius = std::min(w, h) / 2.0;
    [style::Accent() setFill];
    [[NSBezierPath bezierPathWithRoundedRect:box xRadius:radius yRadius:radius] fill];
  };
  auto core = [](CGFloat cx, CGFloat cy, CGFloat w, CGFloat h) {
    const NSRect box = NSMakeRect(cx - w / 2.0 + 2.0, cy - h / 2.0 + 2.0, w - 4.0, h - 4.0);
    const CGFloat radius = std::min(w, h) / 2.0 - 2.0;
    [NSColor.whiteColor setFill];
    [[NSBezierPath bezierPathWithRoundedRect:box xRadius:radius yRadius:radius] fill];
  };
  // Round corner handles, bar-shaped edge handles; the bars only when they fit.
  struct Handle { CGFloat x, y, w, h; };
  std::vector<Handle> handles = {
      {NSMinX(r), NSMinY(r), 12, 12}, {NSMaxX(r), NSMinY(r), 12, 12},
      {NSMinX(r), NSMaxY(r), 12, 12}, {NSMaxX(r), NSMaxY(r), 12, 12}};
  if (r.size.width >= 64.0) {
    handles.push_back({NSMidX(r), NSMinY(r), 26, 9});
    handles.push_back({NSMidX(r), NSMaxY(r), 26, 9});
  }
  if (r.size.height >= 64.0) {
    handles.push_back({NSMinX(r), NSMidY(r), 9, 26});
    handles.push_back({NSMaxX(r), NSMidY(r), 9, 26});
  }
  for (const auto& h : handles) handle(h.x, h.y, h.w, h.h);
  [NSGraphicsContext restoreGraphicsState];
  for (const auto& h : handles) core(h.x, h.y, h.w, h.h);
}

// What the current size looks like, in its real size.
- (void)drawSizeSampleAt:(NSPoint)center {
  if (activeTool_ == AnnotationTool::Mosaic) {
    [self drawMosaicBrushAt:center];
    return;
  }
  NSBezierPath* line = [NSBezierPath bezierPath];
  [line moveToPoint:NSMakePoint(center.x - 40.0, center.y)];
  [line lineToPoint:NSMakePoint(center.x + 40.0, center.y)];
  line.lineCapStyle = NSLineCapStyleRound;
  line.lineWidth = lineWidth_ + 3.0;
  [[NSColor colorWithWhite:1.0 alpha:0.9] setStroke];
  [line stroke];
  line.lineWidth = lineWidth_;
  [activeColor_ setStroke];
  [line stroke];
}

// Outline of the mosaic brush, so its size is visible before painting.
- (void)drawMosaicBrushAt:(NSPoint)center {
  const CGFloat side = mosaicSide_;
  const NSRect box = NSMakeRect(center.x - side / 2.0, center.y - side / 2.0, side, side);
  NSBezierPath* path = [NSBezierPath bezierPathWithRoundedRect:box xRadius:3 yRadius:3];
  path.lineWidth = 3.0;
  [[NSColor colorWithWhite:1.0 alpha:0.9] setStroke];
  [path stroke];
  path.lineWidth = 1.5;
  [style::Accent() setStroke];
  [path stroke];
}

// Mosaics are applied first: what the user has covered must not be read.
- (CGImageRef)renderForRecognition {
  std::vector<YDAnnotationItem> covers;
  for (const auto& item : annotations_)
    if (item.tool == AnnotationTool::Mosaic) covers.push_back(item);
  return [self renderCropTranslated:NO annotations:covers];
}

- (void)setExtracting:(BOOL)on {
  if (!on && !extracting_) return;
  if (on) {
    [self setTranslating:NO];
    [self commitActiveTextField];
    activeTool_ = AnnotationTool::None;
  }
  if (on) RememberUseOfText();
  extracting_ = on;
  ++extractRequest_;
  extractStatus_.clear();
  [self removeLiveText];
  if (on || bottomToolbar_) [self showBottomToolbar];
  if (on) [self startExtraction];
  [self setNeedsDisplay:YES];
}

- (void)removeLiveText {
  [liveText_ removeFromSuperview];
  liveText_ = nil;
}

- (void)setExtractStatus:(const std::string&)status {
  extractStatus_ = status;
  if (bottomToolbar_ && dragKind_ == DragKind::None) [self layoutOptionBars];
}

// Different for different mosaics, not only for another number of them: one can be
// undone and another one drawn.
- (std::string)coveredCells {
  std::string cells;
  for (const auto& item : annotations_) {
    if (item.tool != AnnotationTool::Mosaic) continue;
    cells += std::to_string(item.mosaicSide) + ":";
    for (const auto& [cell, color] : item.cells)
      cells += std::to_string(cell.first) + "," + std::to_string(cell.second) + ";";
  }
  return cells;
}

- (void)stopRecognition {
  if (stopRecognition_) stopRecognition_();
  stopRecognition_ = nullptr;
  recognitionDone_ = nullptr;
}

// Fills lines_ for the current selection. `done` gets what went wrong, or nothing;
// it is not called when something else is recognized before the end, or when another
// one waits for the same. A recognition takes all the machine can give, so an outdated
// one must not go on.
- (void)recognizeThen:(std::function<void(std::string)>)done {
  const std::string covers = [self coveredCells];
  const NSRect rect = selectionRect_;
  const bool same = NSEqualRects(linesRect_, rect) && linesCovers_ == covers;
  if (same && stopRecognition_) {
    recognitionDone_ = std::move(done);
    [self explainLateRecognition];
    return;
  }
  [self stopRecognition];
  if (same && !lines_.empty()) {
    done("");
    return;
  }
  lines_.clear();
  CGImageRef crop = [self renderForRecognition];
  if (!crop) {
    done(crossdesk::localization::Tr("截图失败，请重新框选"));
    return;
  }
  linesRect_ = rect;
  linesCovers_ = covers;
  recognitionDone_ = std::move(done);
  ++recognitionTurn_;
  __weak YDSelectionOverlayView* weakSelf = self;
  stopRecognition_ = crossdesk::capture::RunVisionOcrAsync(
      crop, [weakSelf](std::vector<crossdesk::capture::OcrBlock> blocks, std::string text,
                       std::string error) {
        YDSelectionOverlayView* view = weakSelf;
        if (!view) return;
        view->stopRecognition_ = nullptr;
        view->lines_ = std::move(blocks);
        view->linesText_ = std::move(text);
        const auto done = std::exchange(view->recognitionDone_, nullptr);
        if (!done) return;
        done(!error.empty() ? crossdesk::localization::Tr("文字识别失败，请重试")
             : view->lines_.empty() ? crossdesk::localization::Tr("没有识别到文字") : std::string());
      });
  CGImageRelease(crop);
  [self explainLateRecognition];
}

- (void)explainLateRecognition {
  const NSUInteger turn = recognitionTurn_;
  __weak YDSelectionOverlayView* weakSelf = self;
  crossdesk::capture::WhenRecognizerIsLate([weakSelf, turn](const std::string& status) {
    YDSelectionOverlayView* view = weakSelf;
    if (!view || !view->stopRecognition_ || view->recognitionTurn_ != turn) return;
    if (view->extracting_) [view setExtractStatus:status];
    if (view->translating_) [view setTranslateStatus:status pending:YES];
  });
}

// Reading the text can take longer than translating it. For somebody who uses it, it
// starts with the selection, so that most of it is done when the button is clicked.
// Nothing leaves the computer before that.
- (void)recognizeAhead {
  if (translating_ || extracting_ || !TextWasUsedLately()) return;
  const NSRect rect = selectionRect_;
  __weak YDSelectionOverlayView* weakSelf = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 150 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
    YDSelectionOverlayView* view = weakSelf;
    if (!view || !view.window || !view->hasSelection_ || !view->bottomToolbar_) return;
    if (view->dragKind_ != DragKind::None || view->translating_ || view->extracting_) return;
    if (!NSEqualRects(view->selectionRect_, rect)) return;
    [view recognizeThen:[](std::string) {}];
  });
}

- (void)startExtraction {
  const NSUInteger request = ++extractRequest_;
  [self removeLiveText];
  [self setExtractStatus:crossdesk::localization::Tr("正在识别文字…")];
  const NSRect rect = selectionRect_;
  __weak YDSelectionOverlayView* weakSelf = self;
  [self recognizeThen:[weakSelf, request, rect](std::string problem) {
    YDSelectionOverlayView* view = weakSelf;
    if (!view || view->extractRequest_ != request) return;
    if (!problem.empty()) {
      [view setExtractStatus:problem];
      return;
    }
    [view showLiveText:crossdesk::capture::ImageText(view->lines_) inRect:rect];
  }];
}

- (void)showLiveText:(crossdesk::capture::ImageText)text inRect:(NSRect)rect {
  // The selection is being dragged; releasing it starts over.
  if (!NSEqualRects(rect, selectionRect_)) return;
  [self removeLiveText];
  liveText_ = [[YDLiveTextView alloc] initWithFrame:rect];
  // The keyboard stays here, and the edges of the selection can still be dragged.
  liveText_.edgeMargin = 7.0;
  [liveText_ setText:std::move(text)];
  __weak YDSelectionOverlayView* weakSelf = self;
  liveText_.onSelectionChanged = ^{
    [weakSelf setExtractStatus:crossdesk::localization::Tr("拖动选择文字")];
  };
  // Below the bars, which may lie inside a large selection.
  [self addSubview:liveText_ positioned:NSWindowBelow relativeTo:bottomToolbar_];
  [self setExtractStatus:crossdesk::localization::Tr("拖动选择文字")];
}

// The selected text, or all of it, is what copying means in this mode.
- (void)actCopyText:(id)sender {
  (void)sender;
  if (!liveText_) {
    NSBeep();
    return;
  }
  NSString* text = liveText_.selectedCount > 0 ? liveText_.selectedText : liveText_.allText;
  if (!crossdesk::CopyTextToPasteboard(text)) {
    crossdesk::capture::ShowCaptureToast(crossdesk::localization::Tr("复制失败，请重试"));
    return;
  }
  crossdesk::capture::ShowCaptureToast(crossdesk::localization::Tr("文字已复制"), crossdesk::FromNS(text.length > 40
      ? [[text substringWithRange:[text rangeOfComposedCharacterSequencesForRange:NSMakeRange(0, 40)]]
            stringByAppendingString:@"…"]
      : text));
  [self emitAction:SelectionAction::Cancel];
}

- (void)actTranslateLiveText:(id)sender {
  (void)sender;
  if (liveText_.selectedCount == 0) {
    [self setTranslating:YES];
    return;
  }
  NSString* text = liveText_.selectedText;
  [self emitAction:SelectionAction::Cancel];
  crossdesk::capture::TranslateText(text, NSEvent.mouseLocation);
}

- (NSView*)makeExtractBar {
  const CGFloat h = 34.0;
  const size_t count = liveText_.selectedCount;
  NSString* copy_title = count > 0 ? style::L("复制 {0} 个字", {std::to_string(count)})
                                   : style::L("复制全部文字");
  // Sized for both titles, so the buttons stay put while text is selected.
  const CGFloat copy_w = std::max(style::ButtonWidth(copy_title, 108.0),
                                  style::ButtonWidth(style::L("复制全部文字"), 108.0));
  const CGFloat translate_w = style::ButtonWidth(style::L("翻译"), 52.0);
  const CGFloat window_w = style::ButtonWidth(style::L("在窗口编辑"), 72.0);
  NSFont* status_font = [NSFont systemFontOfSize:12.0 weight:NSFontWeightMedium];
  const CGFloat status_w = style::TextWidth(crossdesk::ToNS(extractStatus_), status_font, 130.0);
  const CGFloat copy_x = 12.0 + status_w + 4.0, translate_x = copy_x + copy_w + 6.0;
  const CGFloat window_x = translate_x + translate_w + 6.0;
  NSView* bar = style::MakePanelBackground(NSMakeRect(0, 0, window_x + window_w + 8.0, h), 8.0);
  NSTextField* status = [NSTextField labelWithString:crossdesk::ToNS(extractStatus_)];
  status.font = status_font;
  status.textColor = style::Text();
  status.lineBreakMode = NSLineBreakByTruncatingTail;
  status.frame = NSMakeRect(12, 9, status_w, 16);
  [bar addSubview:status];
  NSButton* copy = style::MakePrimaryButton(
      copy_title, self, @selector(actCopyText:), NSMakeRect(copy_x, 5, copy_w, 24));
  copy.toolTip = style::L("回车或 ⌘C");
  NSButton* translate = style::MakeSecondaryButton(style::L("翻译"), self, @selector(actTranslateLiveText:),
                                                   NSMakeRect(translate_x, 5, translate_w, 24));
  NSButton* window = style::MakeSecondaryButton(style::L("在窗口编辑"), self, @selector(actOcrWindow:),
                                                NSMakeRect(window_x, 5, window_w, 24));
  for (NSButton* button in @[ copy, translate, window ]) {
    button.enabled = liveText_ != nil;
    button.alphaValue = liveText_ ? 1.0 : 0.5;
    [bar addSubview:button];
  }
  return bar;
}

- (void)setTranslating:(BOOL)on {
  if (!on && !translating_) return;
  if (on) {
    RememberUseOfText();
    [self setExtracting:NO];
  }
  translating_ = on;
  ++translateRequest_;
  translatePending_ = NO;
  translateStatus_.clear();
  if (on || bottomToolbar_) [self showBottomToolbar];
  if (on) [self startTranslation];
  [self setNeedsDisplay:YES];
}

- (void)setTranslateStatus:(const std::string&)status pending:(BOOL)pending {
  translateStatus_ = status;
  translatePending_ = pending;
  if (bottomToolbar_ && dragKind_ == DragKind::None) [self layoutOptionBars];
  [self setNeedsDisplay:YES];
}

// Recognizes and translates the current selection.
- (void)startTranslation {
  const NSUInteger request = ++translateRequest_;
  [self setTranslateStatus:crossdesk::localization::Tr("正在识别文字…") pending:YES];
  crossdesk::capture::PrepareTranslation();
  const NSRect rect = selectionRect_;
  __weak YDSelectionOverlayView* weakSelf = self;
  [self recognizeThen:[weakSelf, request, rect](std::string problem) {
    YDSelectionOverlayView* view = weakSelf;
    if (!view || view->translateRequest_ != request) return;
    if (!problem.empty()) {
      [view setTranslateStatus:problem pending:NO];
      return;
    }
    view->paragraphs_ = crossdesk::capture::MergeParagraphs(
        view->lines_, NSWidth(rect) / std::max(1.0, NSHeight(rect)));
    view->recognizedText_ = view->linesText_;
    view->recognizedRect_ = rect;
    [view translateParagraphs:request];
  }];
}

- (void)translateParagraphs:(NSUInteger)request {
  const std::string target = crossdesk::capture::ResolveTargetLanguage(
      crossdesk::capture::PreferredTargetLanguage(), recognizedText_);
  translateProblem_.clear();
  [self setTranslateStatus:crossdesk::localization::Tr("正在翻译…") pending:YES];
  __weak YDSelectionOverlayView* weakSelf = self;
  crossdesk::capture::RunTranslateBlocksAsync(
      paragraphs_, target,
      [weakSelf, request, target](std::vector<std::string> translated, std::string,
                                  std::string error) {
        YDSelectionOverlayView* view = weakSelf;
        if (!view || view->translateRequest_ != request) return;
        // The selection is being dragged; releasing it starts over.
        if (!NSEqualRects(view->recognizedRect_, view->selectionRect_)) return;
        if (!error.empty()) {
          view->translateProblem_ = error;
          [view setTranslateStatus:error pending:NO];
          return;
        }
        CGImageRef source = [view renderCropTranslated:NO annotations:{}];
        CGImageRef image = crossdesk::capture::CreateTranslatedImage(source, view->paragraphs_,
                                                                     translated);
        CGImageRelease(source);
        CGImageRelease(view->translatedImage_);
        view->translatedImage_ = image;
        view->translatedRect_ = view->recognizedRect_;
        [view setTranslateStatus:image ? crossdesk::localization::Tr("已译为 {0}", {crossdesk::capture::TranslateLanguageName(target)})
                                       : crossdesk::localization::Tr("译图生成失败")
                         pending:NO];
      });
}

- (void)selectLanguageClicked:(id)sender {
  const auto& languages = crossdesk::capture::TranslateLanguages();
  const NSInteger index = [(NSButton*)sender tag];
  if (index < 0 || index >= static_cast<NSInteger>(languages.size())) return;
  crossdesk::capture::SetPreferredTargetLanguage(languages[index].code);
  [self startTranslation];
}

// Status, target languages and the text window. Buttons instead of a pop-up
// menu: menus open below the level of this full-screen window.
- (NSView*)makeTranslateBar {
  const auto& languages = crossdesk::capture::TranslateLanguages();
  const std::string preferred = crossdesk::capture::PreferredTargetLanguage();
  const CGFloat h = 34.0;
  NSView* bar = style::MakePanelBackground(NSMakeRect(0, 0, 10, h), 8.0);
  NSTextField* status = [NSTextField labelWithString:crossdesk::ToNS(translateStatus_)];
  status.font = [NSFont systemFontOfSize:12.0 weight:NSFontWeightMedium];
  status.textColor = style::Text();
  status.lineBreakMode = NSLineBreakByTruncatingTail;
  if (!translateProblem_.empty()) status.toolTip = crossdesk::ToNS(translateProblem_);
  const CGFloat status_w = std::min<CGFloat>(360.0, style::TextWidth(status.stringValue, status.font, 146.0));
  status.frame = NSMakeRect(12, 9, status_w, 16);
  [bar addSubview:status];
  CGFloat x = 12.0 + status_w + 4.0;
  for (size_t i = 0; i < languages.size(); ++i) {
    NSString* title = style::L(languages[i].short_name);
    const CGFloat width =
        title.length > 1 ? std::max(38.0, style::TextWidth(title, [NSFont systemFontOfSize:12.5
                                                                             weight:NSFontWeightSemibold],
                                                        0.0) + 6.0)
                         : 27.0;
    const bool selected = preferred == languages[i].code;
    NSButton* button = style::MakePillButton(
        title, selected ? style::Accent() : style::Neutral(),
        selected ? NSColor.whiteColor : style::Text(), self, @selector(selectLanguageClicked:),
        NSMakeRect(x, 5, width, 24));
    button.tag = static_cast<NSInteger>(i);
    button.toolTip = style::L(languages[i].name);
    [bar addSubview:button];
    x += width + 4.0;
  }
  const CGFloat text_w = style::ButtonWidth(style::L("看文字"), 52.0);
  NSButton* text = style::MakeSecondaryButton(style::L("看文字"), self, @selector(actTranslateText:),
                                              NSMakeRect(x + 6.0, 5, text_w, 24));
  text.toolTip = style::L("在窗口里对照原文和译文");
  [bar addSubview:text];
  [bar setFrameSize:NSMakeSize(x + 6.0 + text_w + 10.0, h)];
  return bar;
}

- (void)hideBottomToolbar {
  if (bottomToolbar_) { [bottomToolbar_ removeFromSuperview]; bottomToolbar_ = nil; }
  [translateBar_ removeFromSuperview];
  translateBar_ = nil;
  if (colorBar_) { [colorBar_ removeFromSuperview]; colorBar_ = nil; }
  [toolButtons_ removeAllObjects];
}

// Applying a second configuration replaces the first one, so size and color are
// always set together. Setting the color alone shrank the tool icons.
- (NSImage*)symbolImage:(NSString*)name tooltip:(NSString*)tooltip tint:(NSColor*)tint {
  NSImage* image = [NSImage imageWithSystemSymbolName:name accessibilityDescription:tooltip];
  if (!image) return nil;
  NSImageSymbolConfiguration* size =
      [NSImageSymbolConfiguration configurationWithPointSize:16.0 weight:NSFontWeightSemibold];
  NSImageSymbolConfiguration* color =
      [NSImageSymbolConfiguration configurationWithPaletteColors:@[ tint, tint, tint ]];
  image = [image imageWithSymbolConfiguration:[size configurationByApplyingConfiguration:color]];
  [image setTemplate:NO];
  return image;
}

- (NSButton*)makeIconBtn:(NSString*)sfSymbol
                fallback:(NSString*)fallback
                 tooltip:(NSString*)tooltip
                   tint:(NSColor*)tint
                 action:(SEL)action
                    tag:(NSInteger)tag
                  frame:(NSRect)frame {
  NSButton* btn = [[NSButton alloc] initWithFrame:frame];
  btn.bordered = NO;
  btn.wantsLayer = YES;
  btn.layer.cornerRadius = 6.0;
  btn.toolTip = tooltip;
  btn.target = self;
  btn.action = action;
  btn.tag = tag;
  btn.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];

  btn.identifier = sfSymbol;
  NSImage* img = [self symbolImage:sfSymbol tooltip:tooltip tint:tint ?: style::Text()];
  if (img) {
    btn.image = img;
    btn.imagePosition = NSImageOnly;
  } else {
    btn.title = fallback;
    btn.font = [NSFont systemFontOfSize:13.5 weight:NSFontWeightSemibold];
  }
  return btn;
}

// Feishu-style white floating icon toolbar below selection
- (void)showBottomToolbar {
  [self hideBottomToolbar];

  const CGFloat pad = 10.0;
  const CGFloat bw = 32.0, bh = 30.0, gap = 3.0, sep_w = 11.0;
  // 7 annotation tools | 5 capture/pin tools | 4 finish actions (undo, save, cancel, ok)
  const CGFloat total_w = pad * 2 + 16 * bw + 15 * gap + 2 * sep_w;
  const CGFloat h = 42.0;

  CGFloat x = std::clamp<CGFloat>(NSMaxX(selectionRect_) - total_w,
                                  12.0, self.bounds.size.width - total_w - 12.0);
  CGFloat y = NSMinY(selectionRect_) - h - 10.0;
  if (y < 12.0) y = NSMaxY(selectionRect_) + 10.0;
  if (y + h > self.bounds.size.height - 74.0) y = NSMinY(selectionRect_) + 12.0;

  NSView* bar = [[NSView alloc] initWithFrame:NSMakeRect(x, y, total_w, h)];
  bar.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
  bar.wantsLayer = YES;
  bar.layer.backgroundColor = [[NSColor colorWithCalibratedWhite:1.0 alpha:0.98] CGColor];
  bar.layer.cornerRadius = 10.0;
  bar.layer.borderWidth = 1.0;
  bar.layer.borderColor = [[NSColor colorWithCalibratedWhite:0.0 alpha:0.14] CGColor];
  bar.shadow = [[NSShadow alloc] init];
  bar.shadow.shadowBlurRadius = 12.0;
  bar.shadow.shadowColor = [NSColor colorWithCalibratedWhite:0.0 alpha:0.22];
  bar.shadow.shadowOffset = NSMakeSize(0, -2);

  CGFloat cx = pad;
  auto addSep = [&]() {
    NSView* sep = [[NSView alloc] initWithFrame:NSMakeRect(cx + 4.0, 11.0, 1.0, 20.0)];
    sep.wantsLayer = YES;
    sep.layer.backgroundColor = [[NSColor colorWithCalibratedWhite:0.84 alpha:1.0] CGColor];
    [bar addSubview:sep];
    cx += sep_w;
  };

  struct ToolSpec {
    NSString* sym;
    NSString* fb;
    NSString* tip;
    AnnotationTool tool;
  };
  const ToolSpec tools[] = {
      {@"square", @"□", style::L("矩形标注"), AnnotationTool::Rect},
      {@"circle", @"○", style::L("圆形标注"), AnnotationTool::Ellipse},
      {@"line.diagonal", @"/", style::L("直线标注"), AnnotationTool::Line},
      {@"arrow.up.right", @"↗", style::L("箭头标注"), AnnotationTool::Arrow},
      {@"scribble.variable", @"✎", style::L("画笔涂鸦"), AnnotationTool::Freehand},
      {@"textformat", @"T", style::L("添加文字"), AnnotationTool::Text},
      {@"checkerboard.rectangle", @"▦", style::L("马赛克"), AnnotationTool::Mosaic},
  };
  for (const auto& t : tools) {
    NSButton* btn = [self makeIconBtn:t.sym fallback:t.fb tooltip:t.tip tint:nil
                               action:@selector(selectToolClicked:)
                                  tag:static_cast<NSInteger>(t.tool)
                                frame:NSMakeRect(cx, 6.0, bw, bh)];
    toolButtons_[@(static_cast<NSInteger>(t.tool))] = btn;
    [bar addSubview:btn];
    cx += bw + gap;
  }

  addSep();

  struct ActionSpec {
    NSString* sym;
    NSString* fb;
    NSString* tip;
    SEL sel;
    NSColor* tint;
  };
  const ActionSpec mid[] = {
      {@"pin", @"钉", style::L("贴图置顶"), @selector(actPin:), nil},
      {@"character.bubble", @"译", style::L("在截图上直接翻译"), @selector(actTranslate:),
       translating_ ? style::Accent() : nil},
      {@"text.viewfinder", @"文", style::L("提取文字：直接在图上选"), @selector(actOcr:),
       extracting_ ? style::Accent() : nil},
      {@"arrow.up.and.down.text.horizontal", @"长", style::L("滚动截长图"), @selector(actLongShot:), nil},
      {@"video", @"录", style::L("录制此区域"), @selector(actRecord:), nil},
  };
  for (const auto& m : mid) {
    NSButton* btn = [self makeIconBtn:m.sym fallback:m.fb tooltip:m.tip tint:m.tint
                               action:m.sel tag:0 frame:NSMakeRect(cx, 6.0, bw, bh)];
    if ((translating_ && m.sel == @selector(actTranslate:)) ||
        (extracting_ && m.sel == @selector(actOcr:))) {
      btn.layer.backgroundColor = [style::Accent() colorWithAlphaComponent:0.2].CGColor;
    }
    if (m.sel == @selector(actTranslate:)) translateButton_ = btn;
    [bar addSubview:btn];
    cx += bw + gap;
  }

  addSep();

  const ActionSpec tail[] = {
      {@"arrow.uturn.backward", @"↶", style::L("撤销 (⌘Z)"), @selector(actUndo:), nil},
      {@"arrow.down.to.line", @"↓", style::L("保存 PNG (⌘S)"), @selector(actSave:), nil},
      {@"xmark", @"✕", style::L("取消 (Esc)"), @selector(actCancel:),
       [NSColor colorWithCalibratedRed:0.90 green:0.25 blue:0.25 alpha:1.0]},
      {@"checkmark", @"✓", style::L("完成并复制 (Enter)"), @selector(actCopy:),
       [NSColor colorWithCalibratedRed:0.13 green:0.68 blue:0.36 alpha:1.0]},
  };
  for (const auto& t : tail) {
    NSButton* btn = [self makeIconBtn:t.sym fallback:t.fb tooltip:t.tip tint:t.tint
                               action:t.sel tag:0 frame:NSMakeRect(cx, 6.0, bw, bh)];
    [bar addSubview:btn];
    cx += bw + gap;
  }

  bottomToolbar_ = bar;
  [self addSubview:bottomToolbar_];
  [self refreshToolHighlights];
}

- (void)refreshToolHighlights {
  for (NSNumber* key in toolButtons_) {
    NSButton* btn = toolButtons_[key];
    const BOOL active = (key.integerValue == static_cast<NSInteger>(activeTool_));
    btn.layer.backgroundColor = active
        ? [[NSColor colorWithCalibratedRed:0.15 green:0.56 blue:0.98 alpha:0.22] CGColor]
        : [[NSColor clearColor] CGColor];
    if (btn.image) {
      btn.image = [self symbolImage:btn.identifier
                            tooltip:btn.toolTip
                               tint:active ? style::Accent() : style::Text()];
    }
  }

  [self layoutOptionBars];
}

// Bars that belong to the toolbar, stacked next to it on the side with room.
- (void)layoutOptionBars {
  [translateBar_ removeFromSuperview];
  translateBar_ = nil;
  if (colorBar_) { [colorBar_ removeFromSuperview]; colorBar_ = nil; }
  if (activeTool_ != AnnotationTool::None && bottomToolbar_) {
    const BOOL isMosaic = (activeTool_ == AnnotationTool::Mosaic);
    const BOOL isText = (activeTool_ == AnnotationTool::Text);
    const CGFloat cw = isMosaic ? 212.0 : (isText ? 188.0 : 376.0);
    const CGFloat ch = 34.0;
    CGFloat cx = bottomToolbar_.frame.origin.x;
    CGFloat cy = bottomToolbar_.frame.origin.y - ch - 6.0;
    if (cy < 8.0) cy = NSMaxY(bottomToolbar_.frame) + 6.0;

    NSView* cb = [[NSView alloc] initWithFrame:NSMakeRect(cx, cy, cw, ch)];
    cb.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
    cb.wantsLayer = YES;
    cb.layer.backgroundColor = [[NSColor colorWithCalibratedWhite:1.0 alpha:0.98] CGColor];
    cb.layer.cornerRadius = 8.0;
    cb.layer.borderWidth = 1.0;
    cb.layer.borderColor = [[NSColor colorWithCalibratedWhite:0.0 alpha:0.14] CGColor];

    CGFloat xOff = 10.0;
    if (!isText) {
      // Kept while the bar is rebuilt: it may be what the mouse is holding.
      if (!sizeSlider_) sizeSlider_ = [self makeSizeSlider];
      sizeSlider_.value = [self sizeFraction];
      sizeSlider_.toolTip = isMosaic ? style::L("拖动调整马赛克大小，也可以在图上滚动滚轮")
                                     : style::L("拖动调整粗细，也可以在图上滚动滚轮");
      [sizeSlider_ setFrameOrigin:NSMakePoint(xOff, 3.0)];
      [cb addSubview:sizeSlider_];
      xOff += NSWidth(sizeSlider_.frame);
      if (!isMosaic) {
        NSView* div = [[NSView alloc] initWithFrame:NSMakeRect(xOff + 2, 8, 1, 18)];
        div.wantsLayer = YES;
        div.layer.backgroundColor = [[NSColor colorWithCalibratedWhite:0.84 alpha:1.0] CGColor];
        [cb addSubview:div];
        xOff += 10.0;
      }
    }

    if (!isMosaic) {
      NSArray<NSColor*>* palette = @[
        [NSColor colorWithCalibratedRed:0.94 green:0.27 blue:0.27 alpha:1.0],
        [NSColor colorWithCalibratedRed:0.96 green:0.62 blue:0.04 alpha:1.0],
        [NSColor colorWithCalibratedRed:0.15 green:0.56 blue:0.98 alpha:1.0],
        [NSColor colorWithCalibratedRed:0.13 green:0.77 blue:0.37 alpha:1.0],
        [NSColor colorWithCalibratedWhite:0.12 alpha:1.0],
        [NSColor colorWithCalibratedWhite:1.0 alpha:1.0],
      ];
      for (NSUInteger i = 0; i < palette.count; ++i) {
        NSButton* dot = [[NSButton alloc] initWithFrame:NSMakeRect(xOff + i * 26, 7, 20, 20)];
        dot.bordered = NO;
        dot.title = @"";
        dot.wantsLayer = YES;
        dot.layer.backgroundColor = [palette[i] CGColor];
        dot.layer.cornerRadius = 10.0;
        const BOOL isSel = [palette[i] isEqual:activeColor_];
        dot.layer.borderWidth = isSel ? 2.5 : 1.0;
        dot.layer.borderColor = isSel
            ? [[NSColor colorWithCalibratedRed:0.15 green:0.56 blue:0.98 alpha:1.0] CGColor]
            : [[NSColor colorWithCalibratedWhite:0.0 alpha:0.24] CGColor];
        dot.tag = static_cast<NSInteger>(i);
        dot.target = self;
        dot.action = @selector(selectColorClicked:);
        [cb addSubview:dot];
      }
    }
    colorBar_ = cb;
    [self addSubview:colorBar_];
  }
  if ((translating_ || extracting_) && bottomToolbar_) {
    translateBar_ = extracting_ ? [self makeExtractBar] : [self makeTranslateBar];
    const NSSize size = translateBar_.frame.size;
    const NSRect tools = bottomToolbar_.frame;
    const CGFloat below = std::min(NSMinY(tools), colorBar_ ? NSMinY(colorBar_.frame) : 1e9);
    const CGFloat above = std::max(NSMaxY(tools), colorBar_ ? NSMaxY(colorBar_.frame) : 0.0);
    const CGFloat y = below - size.height - 6.0 >= 8.0 ? below - size.height - 6.0 : above + 6.0;
    const CGFloat x = std::max<CGFloat>(
        12.0, std::min(NSMaxX(tools) - size.width, self.bounds.size.width - size.width - 12.0));
    [translateBar_ setFrameOrigin:NSMakePoint(x, y)];
    [self addSubview:translateBar_];
  }
}

- (YDSizeSlider*)makeSizeSlider {
  YDSizeSlider* slider = [[YDSizeSlider alloc] initWithFrame:NSMakeRect(0, 0, 192.0, 28.0)];
  __weak YDSelectionOverlayView* weakSelf = self;
  slider.onChange = ^(double value) { [weakSelf setSizeFraction:value]; };
  slider.onEnd = ^{ [weakSelf sizeChosen]; };
  return slider;
}

// Position between the smallest and the largest size of the active tool. Small
// sizes get more of the way, where a little makes a visible difference.
- (double)sizeFraction {
  const bool mosaic = activeTool_ == AnnotationTool::Mosaic;
  const double least = mosaic ? kMinMosaicSide : kMinLineWidth;
  const double most = mosaic ? kMaxMosaicSide : kMaxLineWidth;
  return std::log((mosaic ? mosaicSide_ : lineWidth_) / least) / std::log(most / least);
}

- (void)setSizeFraction:(double)fraction {
  fraction = std::clamp(fraction, 0.0, 1.0);
  if (activeTool_ == AnnotationTool::Mosaic) {
    mosaicSide_ = std::round(kMinMosaicSide * std::pow(kMaxMosaicSide / kMinMosaicSide, fraction));
  } else {
    lineWidth_ = std::round(2.0 * kMinLineWidth *
                            std::pow(kMaxLineWidth / kMinLineWidth, fraction)) / 2.0;
  }
  showsSizeSample_ = YES;
  ++sizeSampleTurn_;
  [self setNeedsDisplay:YES];
}

- (void)sizeChosen {
  NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
  [defaults setDouble:mosaicSide_ forKey:kMosaicSideKey];
  [defaults setDouble:lineWidth_ forKey:kLineWidthKey];
  showsSizeSample_ = NO;
  [self setNeedsDisplay:YES];
}

- (void)scrollWheel:(NSEvent*)event {
  // Without a tool that has a size there is no bar with the slider.
  if (!colorBar_ || sizeSlider_.superview != colorBar_ || dragKind_ != DragKind::None) return;
  const CGFloat delta = event.scrollingDeltaY * (event.hasPreciseScrollingDeltas ? 0.004 : 0.04);
  if (delta == 0.0) return;
  // From the slider, not from the rounded size: small steps would get lost.
  const double fraction = std::clamp(sizeSlider_.value + delta, 0.0, 1.0);
  [self setSizeFraction:fraction];
  sizeSlider_.value = fraction;
  if (activeTool_ == AnnotationTool::Mosaic && NSPointInRect(currentCursor_, selectionRect_)) {
    showsSizeSample_ = NO;  // the brush under the pointer shows it
  }
  const NSUInteger turn = sizeSampleTurn_;
  __weak YDSelectionOverlayView* weakSelf = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 600 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
    YDSelectionOverlayView* view = weakSelf;
    if (view && view->sizeSampleTurn_ == turn) [view sizeChosen];
  });
}

- (void)selectToolClicked:(id)sender {
  [self commitActiveTextField];
  AnnotationTool clicked = static_cast<AnnotationTool>([(NSButton*)sender tag]);
  activeTool_ = (activeTool_ == clicked) ? AnnotationTool::None : clicked;
  [self setExtracting:NO];  // the mouse draws now
  [self refreshToolHighlights];
  [self setNeedsDisplay:YES];
}

- (void)selectColorClicked:(id)sender {
  NSArray<NSColor*>* palette = @[
    [NSColor colorWithCalibratedRed:0.94 green:0.27 blue:0.27 alpha:1.0],
    [NSColor colorWithCalibratedRed:0.96 green:0.62 blue:0.04 alpha:1.0],
    [NSColor colorWithCalibratedRed:0.15 green:0.56 blue:0.98 alpha:1.0],
    [NSColor colorWithCalibratedRed:0.13 green:0.77 blue:0.37 alpha:1.0],
    [NSColor colorWithCalibratedWhite:0.12 alpha:1.0],
    [NSColor colorWithCalibratedWhite:1.0 alpha:1.0],
  ];
  NSInteger idx = [(NSButton*)sender tag];
  if (idx >= 0 && idx < (NSInteger)palette.count) {
    activeColor_ = palette[idx];
    activeTextField_.textColor = activeColor_;
    [self refreshToolHighlights];
  }
}

// Ends text input and hands the keyboard back to the overlay, so Esc, Enter and
// the ⌘ shortcuts keep working. Returns what was typed.
- (std::string)closeActiveTextField {
  NSTextField* field = activeTextField_;
  if (!field) return {};
  std::string text = crossdesk::FromNS(field.stringValue);
  // Cleared first: ending the edit calls controlTextDidEndEditing:, which would
  // otherwise come back here and add the same text twice.
  activeTextField_ = nil;
  [self.window makeFirstResponder:self];
  [field removeFromSuperview];
  return text;
}

- (void)commitActiveTextField {
  std::string text = [self closeActiveTextField];
  if (text.empty()) return;
  YDAnnotationItem item;
  item.tool = AnnotationTool::Text;
  item.color = activeColor_;
  item.start = activeTextPoint_;
  item.text = std::move(text);
  annotations_.push_back(std::move(item));
  [self setNeedsDisplay:YES];
}

- (void)controlTextDidEndEditing:(NSNotification*)obj {
  if (obj.object != activeTextField_) return;
  [self commitActiveTextField];
  // On Enter, AppKit is still finishing the edit here and takes the first
  // responder back once this returns.
  __weak YDSelectionOverlayView* weakSelf = self;
  dispatch_async(dispatch_get_main_queue(), ^{
    YDSelectionOverlayView* view = weakSelf;
    if (view && !view->activeTextField_) [view.window makeFirstResponder:view];
  });
}

- (BOOL)control:(NSControl*)control
               textView:(NSTextView*)textView
    doCommandBySelector:(SEL)command {
  (void)control;
  (void)textView;
  if (command != @selector(cancelOperation:)) return NO;
  [self closeActiveTextField];
  return YES;
}

- (void)actUndo:(id)sender {
  (void)sender;
  [self commitActiveTextField];
  if (!annotations_.empty()) {
    annotations_.pop_back();
    [self setNeedsDisplay:YES];
  }
}

- (void)emitAction:(SelectionAction)action {
  [self commitActiveTextField];
  if (translating_ && translatePending_ &&
      (action == SelectionAction::Copy || action == SelectionAction::Save ||
       action == SelectionAction::Pin)) {
    // The result would still be the untranslated picture.
    NSBeep();
    return;
  }
  if (self.onAction) {
    CGImageRef annotated = nullptr;
    if (action == SelectionAction::Copy || action == SelectionAction::Save ||
        action == SelectionAction::Pin) {
      annotated = [self renderAnnotatedCropCF];
    } else if (action == SelectionAction::Ocr || action == SelectionAction::Translate) {
      // Text is read from the original picture, not from its translation.
      annotated = [self renderCropTranslated:NO annotations:annotations_];
    }
    auto cb = self.onAction;
    self.onAction = nil;
    cb(action, selectionRect_, annotated);
    if (annotated) CGImageRelease(annotated);
  }
}

- (void)actCopy:(id)sender {
  if (extracting_) {
    [self actCopyText:sender];
  } else {
    [self emitAction:SelectionAction::Copy];
  }
}
- (void)actSave:(id)sender { (void)sender; [self emitAction:SelectionAction::Save]; }
- (void)actPin:(id)sender { (void)sender; [self emitAction:SelectionAction::Pin]; }
- (void)actOcr:(id)sender { (void)sender; [self setExtracting:!extracting_]; }
- (void)actOcrWindow:(id)sender { (void)sender; [self emitAction:SelectionAction::Ocr]; }
- (void)actTranslate:(id)sender { (void)sender; [self setTranslating:!translating_]; }
- (void)actTranslateText:(id)sender { (void)sender; [self emitAction:SelectionAction::Translate]; }
- (void)actLongShot:(id)sender { (void)sender; [self emitAction:SelectionAction::LongScreenshot]; }
- (void)actRecord:(id)sender { (void)sender; [self emitAction:SelectionAction::RecordVideo]; }
- (void)actCancel:(id)sender { (void)sender; [self emitAction:SelectionAction::Cancel]; }

- (DragKind)hitTestSelection:(NSPoint)pt {
  if (!hasSelection_) return DragKind::NewSelection;
  const CGFloat tol = 14.0;
  const CGFloat x0 = NSMinX(selectionRect_), xm = NSMidX(selectionRect_), x1 = NSMaxX(selectionRect_);
  const CGFloat y0 = NSMinY(selectionRect_), ym = NSMidY(selectionRect_), y1 = NSMaxY(selectionRect_);
  auto near = [&](CGFloat ax, CGFloat ay) {
    return std::abs(pt.x - ax) <= tol && std::abs(pt.y - ay) <= tol;
  };
  if (near(x0, y1)) return DragKind::ResizeNW;
  if (near(x1, y1)) return DragKind::ResizeNE;
  if (near(x0, y0)) return DragKind::ResizeSW;
  if (near(x1, y0)) return DragKind::ResizeSE;
  // Also allow grabbing anywhere along the 4 border edges for effortless resizing!
  if (std::abs(pt.y - y1) <= 7.0 && pt.x >= x0 - tol && pt.x <= x1 + tol) return DragKind::ResizeN;
  if (std::abs(pt.y - y0) <= 7.0 && pt.x >= x0 - tol && pt.x <= x1 + tol) return DragKind::ResizeS;
  if (std::abs(pt.x - x0) <= 7.0 && pt.y >= y0 - tol && pt.y <= y1 + tol) return DragKind::ResizeW;
  if (std::abs(pt.x - x1) <= 7.0 && pt.y >= y0 - tol && pt.y <= y1 + tol) return DragKind::ResizeE;
  if (near(xm, y1)) return DragKind::ResizeN;
  if (near(x0, ym)) return DragKind::ResizeW;
  if (near(x1, ym)) return DragKind::ResizeE;
  if (near(xm, y0)) return DragKind::ResizeS;
  if (NSPointInRect(pt, selectionRect_)) return DragKind::MoveSelection;
  return DragKind::NewSelection;
}

- (void)mouseMoved:(NSEvent*)event {
  currentCursor_ = [self convertPoint:event.locationInWindow fromView:nil];
  if (!bottomToolbar_) {
    [[NSCursor crosshairCursor] set];
    [self setNeedsDisplay:YES];
    return;
  }
  if (activeTool_ == AnnotationTool::Mosaic) [self setNeedsDisplay:YES];
  if ((topModeBar_ && NSPointInRect(currentCursor_, topModeBar_.frame)) ||
      (bottomToolbar_ && NSPointInRect(currentCursor_, bottomToolbar_.frame)) ||
      (translateBar_ && NSPointInRect(currentCursor_, translateBar_.frame)) ||
      (colorBar_ && NSPointInRect(currentCursor_, colorBar_.frame))) {
    [[NSCursor arrowCursor] set];
    // About to be clicked: by then the connection is there.
    if (NSButton* button = translateButton_; button.window && !translating_ && TextWasUsedLately() &&
        NSPointInRect([button convertPoint:currentCursor_ fromView:self], button.bounds)) {
      crossdesk::capture::PrepareTranslation();
    }
    return;
  }
  // The text shows its own pointer.
  if (liveText_ && [liveText_ hitTest:currentCursor_]) return;
  DragKind hit = [self hitTestSelection:currentCursor_];
  switch (hit) {
    case DragKind::ResizeN:
    case DragKind::ResizeS:
      [[NSCursor resizeUpDownCursor] set];
      break;
    case DragKind::ResizeW:
    case DragKind::ResizeE:
      [[NSCursor resizeLeftRightCursor] set];
      break;
    case DragKind::ResizeNW:
    case DragKind::ResizeNE:
    case DragKind::ResizeSW:
    case DragKind::ResizeSE:
      [[NSCursor crosshairCursor] set];
      break;
    case DragKind::MoveSelection:
      if (activeTool_ == AnnotationTool::None) {
        [[NSCursor openHandCursor] set];
      } else {
        [[NSCursor crosshairCursor] set];
      }
      break;
    default:
      [[NSCursor crosshairCursor] set];
      break;
  }
}

- (void)mouseDown:(NSEvent*)event {
  NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
  if ((topModeBar_ && NSPointInRect(pt, topModeBar_.frame)) ||
      (bottomToolbar_ && NSPointInRect(pt, bottomToolbar_.frame)) ||
      (translateBar_ && NSPointInRect(pt, translateBar_.frame)) ||
      (colorBar_ && NSPointInRect(pt, colorBar_.frame))) {
    [super mouseDown:event];
    return;
  }

  [self commitActiveTextField];

  // Always allow grabbing any of the 8 handles/edges to resize the selection!
  DragKind hit = [self hitTestSelection:pt];
  const BOOL isResizeHit = (hit >= DragKind::ResizeNW && hit <= DragKind::ResizeSE);

  // If an annotation tool is active and click is strictly inside selectionRect_ (not on resize handle)
  if (!isResizeHit && hasSelection_ && activeTool_ != AnnotationTool::None &&
      NSPointInRect(pt, selectionRect_)) {
    if (activeTool_ == AnnotationTool::Text) {
      activeTextPoint_ = pt;
      NSTextField* tf = [[NSTextField alloc] initWithFrame:NSMakeRect(pt.x, pt.y - 4, 220, 26)];
      tf.font = [NSFont systemFontOfSize:16.0 weight:NSFontWeightSemibold];
      tf.textColor = activeColor_;
      tf.backgroundColor = [NSColor colorWithCalibratedWhite:1.0 alpha:0.88];
      tf.bordered = YES;
      tf.focusRingType = NSFocusRingTypeNone;
      tf.delegate = self;
      [self addSubview:tf];
      [self.window makeFirstResponder:tf];
      activeTextField_ = tf;
      return;
    }
    dragKind_ = DragKind::DrawAnnotation;
    activeDraft_ = YDAnnotationItem{};
    activeDraft_.tool = activeTool_;
    activeDraft_.color = activeColor_;
    showsSizeSample_ = NO;
    activeDraft_.lineWidth = lineWidth_;
    activeDraft_.mosaicSide = mosaicSide_;
    activeDraft_.start = pt;
    activeDraft_.end = pt;
    if (activeTool_ == AnnotationTool::Freehand) activeDraft_.points.push_back(pt);
    if (activeTool_ == AnnotationTool::Mosaic) {
      AddMosaicStroke(activeDraft_, pt, pt, screenImage_, self.bounds.size);
    }
    hasDraft_ = YES;
    [self setNeedsDisplay:YES];
    return;
  }

  dragKind_ = hit;
  dragStart_ = pt;
  dragOrigRect_ = selectionRect_;
  currentCursor_ = pt;
  [self removeLiveText];
  [self stopRecognition];  // the selection changes; releasing it starts over

  if (hit == DragKind::NewSelection) {
    hasReplaced_ = hasSelection_ && bottomToolbar_;
    if (hasReplaced_) {
      replacedRect_ = selectionRect_;
      replacedAnnotations_ = std::move(annotations_);
      replacedTool_ = activeTool_;
    }
    [self hideBottomToolbar];
    annotations_.clear();
    activeTool_ = AnnotationTool::None;
    hasSelection_ = YES;
    selectionRect_ = NSMakeRect(pt.x, pt.y, 0, 0);
  }
  [self setNeedsDisplay:YES];
}

- (void)mouseDragged:(NSEvent*)event {
  NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
  currentCursor_ = pt;

  if (dragKind_ == DragKind::DrawAnnotation && hasDraft_) {
    if (activeDraft_.tool == AnnotationTool::Mosaic) {
      AddMosaicStroke(activeDraft_, activeDraft_.end, pt, screenImage_, self.bounds.size);
    } else if (activeDraft_.tool == AnnotationTool::Freehand) {
      activeDraft_.points.push_back(pt);
    }
    activeDraft_.end = pt;
    [self setNeedsDisplay:YES];
    return;
  }

  if (dragKind_ == DragKind::NewSelection) {
    CGFloat x = std::min(dragStart_.x, pt.x);
    CGFloat y = std::min(dragStart_.y, pt.y);
    selectionRect_ = NSIntersectionRect(
        self.bounds, NSMakeRect(x, y, std::abs(pt.x - dragStart_.x), std::abs(pt.y - dragStart_.y)));
    [self setNeedsDisplay:YES];
    return;
  }

  if (dragKind_ == DragKind::MoveSelection) {
    CGFloat dx = pt.x - dragStart_.x;
    CGFloat dy = pt.y - dragStart_.y;
    CGFloat nx = std::clamp<CGFloat>(dragOrigRect_.origin.x + dx, 0.0,
                                     self.bounds.size.width - dragOrigRect_.size.width);
    CGFloat ny = std::clamp<CGFloat>(dragOrigRect_.origin.y + dy, 0.0,
                                     self.bounds.size.height - dragOrigRect_.size.height);
    selectionRect_ = NSMakeRect(nx, ny, dragOrigRect_.size.width, dragOrigRect_.size.height);
    if (bottomToolbar_) [self showBottomToolbar];
    [self setNeedsDisplay:YES];
    return;
  }

  // 8-handle resize
  CGFloat x0 = NSMinX(dragOrigRect_), y0 = NSMinY(dragOrigRect_);
  CGFloat x1 = NSMaxX(dragOrigRect_), y1 = NSMaxY(dragOrigRect_);
  switch (dragKind_) {
    case DragKind::ResizeNW: x0 = pt.x; y1 = pt.y; break;
    case DragKind::ResizeN:  y1 = pt.y; break;
    case DragKind::ResizeNE: x1 = pt.x; y1 = pt.y; break;
    case DragKind::ResizeW:  x0 = pt.x; break;
    case DragKind::ResizeE:  x1 = pt.x; break;
    case DragKind::ResizeSW: x0 = pt.x; y0 = pt.y; break;
    case DragKind::ResizeS:  y0 = pt.y; break;
    case DragKind::ResizeSE: x1 = pt.x; y0 = pt.y; break;
    default: return;
  }
  selectionRect_ = NSIntersectionRect(
      self.bounds, NSMakeRect(std::min(x0, x1), std::min(y0, y1),
                              std::max<CGFloat>(12.0, std::abs(x1 - x0)),
                              std::max<CGFloat>(12.0, std::abs(y1 - y0))));
  if (bottomToolbar_) [self showBottomToolbar];
  [self setNeedsDisplay:YES];
}

- (void)mouseUp:(NSEvent*)event {
  (void)event;
  if (dragKind_ == DragKind::DrawAnnotation) {
    dragKind_ = DragKind::None;
    if (hasDraft_) {
      // A click without a drag draws nothing; keeping it would make the next undo
      // appear to do nothing.
      const bool visible =
          activeDraft_.tool == AnnotationTool::Mosaic ||
          std::hypot(activeDraft_.end.x - activeDraft_.start.x,
                     activeDraft_.end.y - activeDraft_.start.y) >= 2.0 ||
          activeDraft_.points.size() > 2;
      if (visible) annotations_.push_back(std::move(activeDraft_));
      hasDraft_ = NO;
      [self setNeedsDisplay:YES];
    }
    return;
  }

  const DragKind finished = dragKind_;
  dragKind_ = DragKind::None;
  if (finished == DragKind::None) return;

  const BOOL replaced = hasReplaced_;
  hasReplaced_ = NO;
  if (selectionRect_.size.width < 10.0 || selectionRect_.size.height < 10.0) {
    if (finished != DragKind::NewSelection) {
      // Resized against the screen edge until nothing was left: undo the drag.
      selectionRect_ = dragOrigRect_;
      [self showBottomToolbar];
    } else if (replaced) {
      // A stray click next to the selection must not throw the work away.
      selectionRect_ = replacedRect_;
      annotations_ = std::move(replacedAnnotations_);
      activeTool_ = replacedTool_;
      [self showBottomToolbar];
    } else {
      hasSelection_ = NO;
      selectionRect_ = NSZeroRect;
    }
    replacedAnnotations_.clear();
    if (extracting_ && hasSelection_) [self startExtraction];
    [self setNeedsDisplay:YES];
    return;
  }
  replacedAnnotations_.clear();

  if (finished == DragKind::NewSelection) {
    switch (mode_) {
      case crossdesk::CaptureMode::OcrExtract:
        [self setExtracting:YES];
        return;
      case crossdesk::CaptureMode::Translate:
        [self showBottomToolbar];
        [self setTranslating:YES];
        return;
      case crossdesk::CaptureMode::ScreenRecord:
        [self emitAction:SelectionAction::RecordVideo];
        return;
      case crossdesk::CaptureMode::LongScreenshot:
        [self emitAction:SelectionAction::LongScreenshot];
        return;
      case crossdesk::CaptureMode::Screenshot:
      case crossdesk::CaptureMode::TranslateSelection:
        [self setTranslating:NO];
        [self setExtracting:NO];
        [self showBottomToolbar];
        [self recognizeAhead];
        [self setNeedsDisplay:YES];
        return;
    }
  } else {
    [self showBottomToolbar];
    if (translating_ && ![self showsTranslation]) [self startTranslation];
    if (extracting_) [self startExtraction];
    [self recognizeAhead];
    [self setNeedsDisplay:YES];
  }
}

- (void)rightMouseDown:(NSEvent*)event {
  (void)event;
  [self emitAction:SelectionAction::Cancel];
}

- (void)keyDown:(NSEvent*)event {
  const unsigned short kc = event.keyCode;
  const NSEventModifierFlags mods = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
  if (kc == kVK_Escape) {
    [self emitAction:SelectionAction::Cancel];
    return;
  }
  if (kc == kVK_ANSI_Z && (mods & NSEventModifierFlagCommand)) {
    [self actUndo:nil];
    return;
  }
  if (kc == kVK_Space) {
    selectionRect_ = self.bounds;
    hasSelection_ = YES;
    if (mode_ == crossdesk::CaptureMode::ScreenRecord) {
      [self emitAction:SelectionAction::RecordVideo];
    } else if (mode_ == crossdesk::CaptureMode::OcrExtract) {
      [self setExtracting:YES];
    } else if (mode_ == crossdesk::CaptureMode::Translate) {
      [self showBottomToolbar];
      [self setTranslating:YES];
    } else if (mode_ == crossdesk::CaptureMode::LongScreenshot) {
      [self emitAction:SelectionAction::LongScreenshot];
    } else {
      [self showBottomToolbar];
      [self recognizeAhead];
      [self setNeedsDisplay:YES];
    }
    return;
  }
  if (hasSelection_ && selectionRect_.size.width >= 10.0 && selectionRect_.size.height >= 10.0) {
    if (kc == kVK_Return || kc == kVK_ANSI_KeypadEnter ||
        (kc == kVK_ANSI_C && (mods & NSEventModifierFlagCommand))) {
      [self actCopy:nil];
      return;
    }
    if (kc == kVK_ANSI_A && (mods & NSEventModifierFlagCommand) && liveText_) {
      [liveText_ selectAll:nil];
      return;
    }
    if (kc == kVK_ANSI_S && (mods & NSEventModifierFlagCommand)) {
      [self emitAction:SelectionAction::Save];
      return;
    }
  }
}

@end

@interface YDSelectionOverlayWindow : NSPanel
@end

@implementation YDSelectionOverlayWindow
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }
@end

// ============================================================================
// CaptureToolkit::Impl (macOS)
// ============================================================================
namespace crossdesk {

struct CaptureToolkit::Impl {
  std::string save_dir;
  std::string config_dir;
  CaptureHotkeys hotkey_config;
  ClipboardBorrowing clipboard_borrowing;
  EventHandlerRef hotkey_handler = nullptr;
  std::vector<EventHotKeyRef> hotkeys;

  YDSelectionOverlayWindow* overlay_window = nil;
  YDRegionVideoRecorder* video_recorder = nil;
  YDScrollCaptureSession* scroll_session = nil;
  YDShortcutSettingsWindow* settings_window = nil;

  // Screen capture answers asynchronously. Only the latest request may open an
  // overlay; two of them would leave one covering the screen for good.
  uint64_t capture_request = 0;
  bool enabled = false;
  bool hotkeys_paused = false;
  bool recording_shortcut = false;
  // Expires with this object. Everything here runs on the main thread, so blocks
  // that check it first never touch a destroyed toolkit.
  std::shared_ptr<bool> alive = std::make_shared<bool>(true);

  static constexpr OSType kHotKeySignature = 'YDCK';

  static OSStatus HotKeyCallback(EventHandlerCallRef next_handler,
                                 EventRef event, void* user_data) {
    (void)next_handler;
    auto* self = static_cast<Impl*>(user_data);
    EventHotKeyID hk_id{};
    if (!self ||
        GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, nullptr,
                          sizeof(hk_id), nullptr, &hk_id) != noErr ||
        hk_id.signature != kHotKeySignature) {
      return eventNotHandledErr;
    }
    std::weak_ptr<bool> token = self->alive;
    const auto mode = static_cast<CaptureMode>(hk_id.id);
    dispatch_async(dispatch_get_main_queue(), ^{
      if (token.expired() || !self->enabled || self->hotkeys_paused ||
          self->recording_shortcut) {
        return;
      }
      if (mode == CaptureMode::TranslateSelection) {
        self->TranslateSelection();
      } else if (self->video_recorder && [self->video_recorder isRecording]) {
        [self->video_recorder stopRecording];
      } else {
        self->Trigger(CaptureMode::Screenshot);
      }
    });
    return noErr;
  }

  // Two global shortcuts: one opens the full Feishu-style toolbar (Screenshot /
  // Long Screenshot / Screen Record / OCR / Translate), one translates the text
  // selected in the active application. Returns the shortcuts that are configured
  // but could not be registered.
  std::vector<std::string> RegisterHotkeys() {
    UnregisterHotkeys();
    std::vector<std::string> failed;
    if (!enabled || hotkeys_paused || recording_shortcut) return failed;
    EventTypeSpec spec{};
    spec.eventClass = kEventClassKeyboard;
    spec.eventKind = kEventHotKeyPressed;
    const bool installed =
        InstallApplicationEventHandler(&Impl::HotKeyCallback, 1, &spec, this,
                                       &hotkey_handler) == noErr;
    if (!installed) LOG_WARN("CaptureToolkit: failed to install Carbon hotkey handler");
    for (const CaptureMode mode : {CaptureMode::Screenshot, CaptureMode::TranslateSelection}) {
      const std::string shortcut = hotkey_config.ForMode(mode);
      if (shortcut.empty()) continue;
      UInt32 keycode = 0;
      UInt32 mods = 0;
      EventHotKeyID hk_id{};
      hk_id.signature = kHotKeySignature;
      hk_id.id = static_cast<UInt32>(mode);
      EventHotKeyRef ref = nullptr;
      if (installed && ParseHotkeySpec(shortcut, keycode, mods) &&
          RegisterEventHotKey(keycode, mods, hk_id, GetApplicationEventTarget(), 0,
                              &ref) == noErr && ref) {
        hotkeys.push_back(ref);
      } else {
        LOG_WARN("CaptureToolkit: failed to register hotkey '{}'", shortcut);
        failed.push_back(FormatHotkeyDisplay(shortcut));
      }
    }
    return failed;
  }

  void UnregisterHotkeys() {
    for (EventHotKeyRef ref : hotkeys) {
      if (ref) UnregisterEventHotKey(ref);
    }
    hotkeys.clear();
    if (hotkey_handler) {
      RemoveEventHandler(hotkey_handler);
      hotkey_handler = nullptr;
    }
  }

  void DismissSelectionOverlay() {
    // The overlay's view calls this from its own mouse and key handlers.
    RetireWindow(overlay_window);
    overlay_window = nil;
  }

  // Ends what is running. A recording is finished and saved.
  void TurnOff() {
    ++capture_request;  // a picture that is still being taken opens nothing
    capture::StopSelectionWatcher();
    DismissSelectionOverlay();
    // Closing the settings panel may register the shortcut again, so unregister last.
    [settings_window close];
    recording_shortcut = false;
    UnregisterHotkeys();
    if (video_recorder && [video_recorder isRecording]) [video_recorder stopRecording];
    if (scroll_session && [scroll_session isActive]) [scroll_session cancel];
  }

  bool IsActive() const {
    return overlay_window || (video_recorder && [video_recorder isRecording]) ||
           (scroll_session && [scroll_session isActive]);
  }

  void ShowShortcutSettings() {
    if (!enabled) return;
    std::weak_ptr<bool> token = alive;
    dispatch_async(dispatch_get_main_queue(), ^{
      if (token.expired()) return;
      @autoreleasepool {
        if (settings_window) {
          [NSApp activateIgnoringOtherApps:YES];
          [settings_window makeKeyAndOrderFront:nil];
          return;
        }
        YDShortcutSettingsWindow* win =
            [[YDShortcutSettingsWindow alloc] initWithHotkeys:hotkey_config];
        win.onApply = ^(const CaptureHotkeys& updated) {
          hotkey_config = updated;
          const bool saved = SaveHotkeysToDisk(config_dir, hotkey_config);
          const std::vector<std::string> failed = RegisterHotkeys();
          if (!failed.empty()) {
            capture::ShowCaptureToast(crossdesk::localization::Tr("快捷键无法启用：{0}", {failed.front()}),
                                      crossdesk::localization::Tr("可能被其他应用占用，请换一个组合"));
          } else if (!saved) {
            capture::ShowCaptureToast(crossdesk::localization::Tr("快捷键已生效，但保存失败"), crossdesk::localization::Tr("重启后会恢复原来的设置"));
          } else {
            capture::ShowCaptureToast(crossdesk::localization::Tr("设置已保存并生效"));
          }
        };
        win.onClose = ^{
          ReleaseWindowLater(settings_window);
          settings_window = nil;
        };
        win.onRecordingChanged = ^(BOOL recording) {
          recording_shortcut = (recording != NO);
          if (recording_shortcut) {
            UnregisterHotkeys();
          } else {
            RegisterHotkeys();
          }
        };
        settings_window = win;
        [NSApp activateIgnoringOtherApps:YES];
        [win makeKeyAndOrderFront:nil];
      }
    });
  }

  void ToggleRecording() {
    if (video_recorder && [video_recorder isRecording]) {
      [video_recorder stopRecording];
      return;
    }
    Trigger(CaptureMode::ScreenRecord);
  }

  // For readers on other threads, which may finish after this object is gone.
  ClipboardBorrowing SafeBorrowing() {
    std::weak_ptr<bool> token = alive;
    ClipboardBorrowing safe;
    safe.begin = [this, token]() {
      return !token.expired() && (!clipboard_borrowing.begin || clipboard_borrowing.begin());
    };
    safe.end = [this, token](uint64_t handled_change) {
      if (!token.expired() && clipboard_borrowing.end) clipboard_borrowing.end(handled_change);
    };
    return safe;
  }

  void TranslateSelection() { capture::TranslateSelectedText(SafeBorrowing()); }

  void Trigger(CaptureMode mode) {
    if (!enabled) return;
    std::weak_ptr<bool> token = alive;
    dispatch_async(dispatch_get_main_queue(), ^{
      if (token.expired()) return;
      if (mode == CaptureMode::TranslateSelection) {
        TranslateSelection();
        return;
      }
      @autoreleasepool {
        if (mode == CaptureMode::ScreenRecord && video_recorder &&
            [video_recorder isRecording]) {
          [video_recorder stopRecording];
          return;
        }
        DismissSelectionOverlay();
        if (scroll_session && [scroll_session isActive]) {
          [scroll_session cancel];
        }

        NSScreen* screen = ScreenUnderCursor();
        if (!screen) return;

        const uint64_t request = ++capture_request;
        CaptureScreenWithSCK(screen, [this, token, request, screen, mode](CGImageRef captured) {
          // Owns the image: the overlay may go away without reporting an action.
          std::shared_ptr<CGImage> screenShot(captured, CGImageRelease);
          if (token.expired() || request != capture_request) return;
          if (!screenShot) {
            capture::ShowCaptureToast(
                crossdesk::localization::Tr("无法捕获屏幕画面"),
                crossdesk::localization::Tr("请在 系统设置 -> 隐私与安全性 -> 录屏 中授权 YunDesk"));
            return;
          }

          YDSelectionOverlayWindow* win = [[YDSelectionOverlayWindow alloc]
              initWithContentRect:screen.frame
                        // Takes key input without activating YunDesk. Activating
                        // would raise the main window over the area being recorded
                        // and leave the focus there afterwards.
                        styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                          backing:NSBackingStoreBuffered
                            defer:NO];
          win.level = NSScreenSaverWindowLevel;
          // The system zooms new windows in, which on a picture of the whole screen
          // looks as if the screen itself were enlarged for a moment.
          win.animationBehavior = NSWindowAnimationBehaviorNone;
          win.opaque = YES;
          win.backgroundColor = [NSColor blackColor];
          win.hasShadow = NO;
          win.collectionBehavior =
              NSWindowCollectionBehaviorCanJoinAllSpaces |
              NSWindowCollectionBehaviorFullScreenAuxiliary;

          YDSelectionOverlayView* view = [[YDSelectionOverlayView alloc]
              initWithFrame:NSMakeRect(0, 0, screen.frame.size.width, screen.frame.size.height)
                screenImage:screenShot.get()
                       mode:mode];

          view.onAction = ^(SelectionAction action, NSRect localRect, CGImageRef annotatedCrop) {
            DismissSelectionOverlay();
            if (action == SelectionAction::Cancel) return;

            if (action == SelectionAction::RecordVideo) {
              if (!video_recorder) video_recorder = [[YDRegionVideoRecorder alloc] init];
              if ([video_recorder isRecording]) {
                capture::ShowCaptureToast(crossdesk::localization::Tr("正在录制中，请先停止当前录制"));
                return;
              }
              [video_recorder startRecordingScreen:screen localCropRect:localRect saveDir:save_dir];
              return;
            }

            if (action == SelectionAction::LongScreenshot) {
              if (!scroll_session) scroll_session = [[YDScrollCaptureSession alloc] init];
              [scroll_session startWithScreen:screen localCropRect:localRect saveDir:save_dir];
              return;
            }

            CGImageRef finalImg = annotatedCrop
                ? CGImageRetain(annotatedCrop)
                : CropScreenCGImage(screenShot.get(), screen, localRect);
            if (!finalImg) {
              capture::ShowCaptureToast(crossdesk::localization::Tr("截图失败，请重试"));
              return;
            }

            switch (action) {
              case SelectionAction::Copy:
                if (CopyCGImageToPasteboard(finalImg)) {
                  capture::ShowCaptureToast(crossdesk::localization::Tr("截图已复制到剪贴板"));
                } else {
                  capture::ShowCaptureToast(crossdesk::localization::Tr("截图复制失败，请重试"));
                }
                break;
              case SelectionAction::Save: {
                std::string path = capture::MakeCapturePath(save_dir, "screenshot", "png");
                if (SaveCGImageToPng(finalImg, path)) {
                  capture::ShowCaptureToast(crossdesk::localization::Tr("截图已保存"), path, path);
                } else {
                  ShowSaveFailedToast(save_dir);
                }
                break;
              }
              case SelectionAction::Pin: {
                NSRect globalRect = NSMakeRect(screen.frame.origin.x + localRect.origin.x,
                                               screen.frame.origin.y + localRect.origin.y,
                                               localRect.size.width, localRect.size.height);
                YDPinnedImageWindow* pinWin =
                    [[YDPinnedImageWindow alloc] initWithCGImage:finalImg
                                                      globalRect:globalRect
                                                         saveDir:save_dir];
                [PinnedWindows() addObject:pinWin];
                [pinWin orderFrontRegardless];
                capture::ShowCaptureToast(crossdesk::localization::Tr("已贴图置顶（双击或按 Esc 关闭，滚轮缩放）"));
                break;
              }
              case SelectionAction::Ocr:
                capture::ShowOcrResultWindow(finalImg, save_dir);
                break;
              case SelectionAction::Translate:
                capture::ShowTranslateResultWindow(finalImg, save_dir);
                break;
              default:
                break;
            }
            CGImageRelease(finalImg);
          };

          win.contentView = view;
          overlay_window = win;
          [view display];  // so its first frame on the screen is complete
          [win makeKeyAndOrderFront:nil];
          [win makeFirstResponder:view];
          // Ready by the time an area is selected.
          capture::PrepareRecognition();
        });
      }
    });
  }
};

CaptureToolkit::CaptureToolkit() : impl_(std::make_unique<Impl>()) {}

CaptureToolkit::~CaptureToolkit() { Shutdown(); }

bool CaptureToolkit::Initialize(const std::string& save_dir,
                                const std::string& config_dir) {
  impl_->save_dir = save_dir.empty() ? DefaultSaveDirectory() : save_dir;
  impl_->config_dir = config_dir.empty() ? DefaultConfigDirectory() : config_dir;
  LoadHotkeysFromDisk(impl_->config_dir, impl_->hotkey_config);
  LOG_INFO("CaptureToolkit initialized (save_dir={})", impl_->save_dir);
  return true;
}

void CaptureToolkit::SetEnabled(bool enabled) {
  if (!impl_ || impl_->enabled == enabled) return;
  impl_->enabled = enabled;
  LOG_INFO("Capture tools turned {}", enabled ? "on" : "off");
  if (!enabled) {
    impl_->TurnOff();
    return;
  }
  impl_->RegisterHotkeys();
  std::weak_ptr<bool> token = impl_->alive;
  Impl* impl = impl_.get();
  capture::StartSelectionWatcher(
      impl->SafeBorrowing(),
      // A bubble would end up in the recording or the long screenshot.
      [impl, token]() { return token.expired() || impl->IsActive(); });
  capture::PrepareRecognitionAfterUpdate();
}

bool CaptureToolkit::IsEnabled() const { return impl_ && impl_->enabled; }

void CaptureToolkit::SetHotkeysPaused(bool paused) {
  if (!impl_ || impl_->hotkeys_paused == paused) return;
  impl_->hotkeys_paused = paused;
  if (!impl_->enabled) return;
  if (paused) {
    impl_->UnregisterHotkeys();
  } else {
    impl_->RegisterHotkeys();
  }
}

void CaptureToolkit::SetTranslation(const capture::TranslationSettings& settings) {
  capture::SetTranslationSettings(settings);
}

void CaptureToolkit::TestTranslation(const capture::TranslationSettings& settings,
                                     std::function<void(bool, const std::string&)> done) {
  capture::TestTranslationSettings(settings, std::move(done));
}

void CaptureToolkit::ListTranslationModels(
    const capture::ModelService& service,
    std::function<void(const std::vector<std::string>&, const std::string&)> done) {
  capture::ListModels(service, capture::SystemHttp(), std::move(done));
}

bool CaptureToolkit::HasSystemTranslation() { return capture::SystemTranslationExists(); }

void CaptureToolkit::DownloadSystemTranslation() { capture::DownloadSystemTranslation(); }

void CaptureToolkit::Shutdown() {
  if (!impl_) return;
  impl_->alive.reset();
  impl_->enabled = false;
  impl_->TurnOff();
  // Quitting must not leave a truncated, unplayable recording behind.
  [impl_->video_recorder stopRecordingAndWait];
}

void CaptureToolkit::SetClipboardBorrowing(ClipboardBorrowing borrowing) {
  if (impl_) impl_->clipboard_borrowing = std::move(borrowing);
}

bool CaptureToolkit::AutoTranslateSelection() const {
  return capture::SelectionAutoTranslateEnabled();
}

void CaptureToolkit::SetAutoTranslateSelection(bool enabled) {
  capture::SetSelectionAutoTranslateEnabled(enabled);
}

void CaptureToolkit::Trigger(CaptureMode mode) {
  if (impl_) impl_->Trigger(mode);
}

void CaptureToolkit::ToggleRecording() {
  if (impl_) impl_->ToggleRecording();
}

void CaptureToolkit::ShowShortcutSettings() {
  if (impl_) impl_->ShowShortcutSettings();
}

bool CaptureToolkit::IsRecording() const {
  return impl_ && impl_->video_recorder && [impl_->video_recorder isRecording];
}

bool CaptureToolkit::IsActive() const {
  return impl_ && impl_->IsActive();
}

CaptureHotkeys CaptureToolkit::Hotkeys() const {
  return impl_ ? impl_->hotkey_config : CaptureHotkeys{};
}

bool CaptureToolkit::SetHotkeys(const CaptureHotkeys& hotkeys) {
  if (!impl_) return false;
  impl_->hotkey_config = hotkeys;
  const bool saved = SaveHotkeysToDisk(impl_->config_dir, impl_->hotkey_config);
  return impl_->RegisterHotkeys().empty() && saved;
}

std::string CaptureToolkit::HotkeyDisplayLabel(CaptureMode mode) const {
  if (!impl_) return {};
  return FormatHotkeyDisplay(impl_->hotkey_config.ForMode(mode));
}

void CaptureToolkit::SetSaveDirectory(const std::string& dir) {
  if (impl_ && !dir.empty()) impl_->save_dir = dir;
}

std::string CaptureToolkit::SaveDirectory() const {
  return impl_ ? impl_->save_dir : std::string();
}

}  // namespace crossdesk

#endif  // __APPLE__

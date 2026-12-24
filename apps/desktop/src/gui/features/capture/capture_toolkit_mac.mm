#include "features/capture/capture_toolkit.h"

#if defined(__APPLE__)

#import <AVFoundation/AVFoundation.h>
#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <nlohmann/json.hpp>
#include <sstream>
#include <vector>

#include "features/capture/ocr_translate_mac.h"
#include "features/capture/scroll_stitcher.h"
#include "filesystem_utf8.h"
#include "rd_log.h"

namespace crossdesk {
namespace {

NSString* ToNS(const std::string& s) {
  if (s.empty()) return @"";
  NSString* ns = [[NSString alloc] initWithBytes:s.data()
                                          length:s.size()
                                        encoding:NSUTF8StringEncoding];
  return ns ? ns : @"";
}

NSButton* MakePillButton(NSString* title, NSColor* bgColor, NSColor* textColor,
                         id target, SEL action, NSRect frame) {
  NSButton* btn = [[NSButton alloc] initWithFrame:frame];
  btn.bordered = NO;
  btn.wantsLayer = YES;
  btn.layer.backgroundColor = [bgColor CGColor];
  btn.layer.cornerRadius = 6.0;
  btn.attributedTitle = [[NSAttributedString alloc]
      initWithString:title
          attributes:@{
            NSFontAttributeName : [NSFont systemFontOfSize:12.0 weight:NSFontWeightSemibold],
            NSForegroundColorAttributeName : textColor,
          }];
  btn.target = target;
  btn.action = action;
  return btn;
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

std::string MakeTimestampPath(const std::string& dir, const std::string& prefix,
                              const std::string& ext) {
  auto now = std::chrono::system_clock::now();
  std::time_t tt = std::chrono::system_clock::to_time_t(now);
  std::tm tm_buf{};
  localtime_r(&tt, &tm_buf);
  std::ostringstream oss;
  oss << dir << "/" << prefix << "_" << std::put_time(&tm_buf, "%Y%m%d_%H%M%S")
      << "." << ext;
  return oss.str();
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
  return KeyCodeForName(key_token, out_keycode);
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
  const bool is_fn_key = (key_name.size() >= 2 && key_name[0] == 'F' &&
                          std::isdigit(static_cast<unsigned char>(key_name[1])));
  const bool has_mod = (flags & (NSEventModifierFlagCommand | NSEventModifierFlagControl |
                                 NSEventModifierFlagOption | NSEventModifierFlagShift)) != 0;
  if (!has_mod && !is_fn_key) return {};

  std::string spec;
  if (flags & NSEventModifierFlagControl) spec += "Ctrl+";
  if (flags & NSEventModifierFlagOption) spec += "Opt+";
  if (flags & NSEventModifierFlagShift) spec += "Shift+";
  if (flags & NSEventModifierFlagCommand) spec += "Cmd+";
  spec += key_name;
  return spec;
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
  };
  out << j.dump(2);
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
                                 cfg.scalesToFit = NO;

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

bool CopyCGImageToPasteboard(CGImageRef cg_image) {
  if (!cg_image) return false;
  NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:cg_image];
  if (!rep) return false;
  NSImage* img = [[NSImage alloc] initWithSize:NSMakeSize(rep.pixelsWide, rep.pixelsHigh)];
  [img addRepresentation:rep];
  NSPasteboard* pb = [NSPasteboard generalPasteboard];
  [pb clearContents];
  return [pb writeObjects:@[ img ]];
}

bool SaveCGImageToPng(CGImageRef cg_image, const std::string& path) {
  if (!cg_image || path.empty()) return false;
  NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:cg_image];
  NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
  if (!png) return false;
  std::error_code ec;
  std::filesystem::create_directories(PathFromUtf8(path).parent_path(), ec);
  return [png writeToFile:ToNS(path) atomically:YES];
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
    self.opaque = NO;
    self.backgroundColor = [NSColor clearColor];
    self.hasShadow = YES;
    self.movableByWindowBackground = YES;
    self.releasedWhenClosed = NO;
    self.delegate = self;
    self.collectionBehavior =
        NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;

    NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:image_];
    NSImage* nsImg = [[NSImage alloc] initWithSize:baseSize_];
    [nsImg addRepresentation:rep];

    NSImageView* iv = [[NSImageView alloc] initWithFrame:NSMakeRect(0, 0, baseSize_.width, baseSize_.height)];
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
  [super mouseDown:event];
}

- (void)rightMouseDown:(NSEvent*)event {
  NSMenu* menu = [[NSMenu alloc] initWithTitle:@"Pin"];
  NSMenuItem* copyItem = [[NSMenuItem alloc] initWithTitle:@"复制图片" action:@selector(copyPinned:) keyEquivalent:@""];
  copyItem.target = self;
  [menu addItem:copyItem];

  NSMenuItem* saveItem = [[NSMenuItem alloc] initWithTitle:@"保存为 PNG" action:@selector(savePinned:) keyEquivalent:@""];
  saveItem.target = self;
  [menu addItem:saveItem];

  [menu addItem:[NSMenuItem separatorItem]];
  NSMenuItem* closeItem = [[NSMenuItem alloc] initWithTitle:@"关闭贴图 (Esc)" action:@selector(closePinnedAction:) keyEquivalent:@""];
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
    crossdesk::capture::ShowCaptureToast("贴图已复制到剪贴板");
  }
}

- (void)savePinned:(id)sender {
  (void)sender;
  std::string path = crossdesk::MakeTimestampPath(saveDir_, "pinned", "png");
  if (crossdesk::SaveCGImageToPng(image_, path)) {
    crossdesk::capture::ShowCaptureToast("贴图已保存", path, path);
  }
}

- (void)closePinnedAction:(id)sender { (void)sender; [self closePinned]; }

- (void)closePinned {
  [self orderOut:nil];
  [crossdesk::PinnedWindows() removeObject:self];
}

@end

// ============================================================================
// Click-Through Border Frame Window (for Video Recording & Scroll Capture)
// ============================================================================
@interface YDRegionFrameView : NSView
@property(nonatomic, strong) NSColor* borderColor;
@property(nonatomic, assign) BOOL dashed;
@end

@implementation YDRegionFrameView
- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  [[NSColor clearColor] setFill];
  NSRectFill(self.bounds);

  NSRect strokeRect = NSInsetRect(self.bounds, 2.0, 2.0);
  NSBezierPath* path = [NSBezierPath bezierPathWithRoundedRect:strokeRect xRadius:4 yRadius:4];
  path.lineWidth = 3.0;
  if (self.dashed) {
    CGFloat pattern[2] = {8.0, 5.0};
    [path setLineDash:pattern count:2 phase:0.0];
  }
  [self.borderColor setStroke];
  [path stroke];
}
@end

@interface YDRegionFrameWindow : NSPanel
+ (instancetype)frameWindowAroundGlobalRect:(NSRect)globalRect
                                      color:(NSColor*)color
                                     dashed:(BOOL)dashed;
@end

@implementation YDRegionFrameWindow
+ (instancetype)frameWindowAroundGlobalRect:(NSRect)globalRect
                                      color:(NSColor*)color
                                     dashed:(BOOL)dashed {
  const CGFloat pad = 5.0;
  NSRect frame = NSInsetRect(globalRect, -pad, -pad);
  YDRegionFrameWindow* win = [[YDRegionFrameWindow alloc]
      initWithContentRect:frame
                styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                  backing:NSBackingStoreBuffered
                    defer:NO];
  win.level = NSFloatingWindowLevel + 5;
  win.opaque = NO;
  win.backgroundColor = [NSColor clearColor];
  win.hasShadow = NO;
  win.ignoresMouseEvents = YES;
  win.collectionBehavior =
      NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorTransient;

  YDRegionFrameView* view = [[YDRegionFrameView alloc]
      initWithFrame:NSMakeRect(0, 0, frame.size.width, frame.size.height)];
  view.borderColor = color;
  view.dashed = dashed;
  win.contentView = view;
  return win;
}
@end

// ============================================================================
// Region / Fullscreen Video Recorder + Floating HUD
// ============================================================================
@interface YDRegionMovieDelegate : NSObject <AVCaptureFileOutputRecordingDelegate>
@property(nonatomic, copy) void (^onFinished)(NSString* path, BOOL ok);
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
  if (self.onFinished) {
    self.onFinished(outputFileURL.path ?: @"", ok);
  }
}
@end

@interface YDRegionVideoRecorder : NSObject {
  AVCaptureSession* session_;
  AVCaptureMovieFileOutput* output_;
  YDRegionMovieDelegate* delegate_;
  YDRegionFrameWindow* frameWindow_;
  NSPanel* hudPanel_;
  NSTextField* timerLabel_;
  NSTimer* tickTimer_;
  NSDate* startedAt_;
  std::string outputPath_;
  BOOL recording_;
}
@property(nonatomic, copy) void (^onStopped)(void);
- (BOOL)isRecording;
- (BOOL)startRecordingScreen:(NSScreen*)screen
               localCropRect:(NSRect)localRect
                     saveDir:(const std::string&)saveDir;
- (void)stopRecording;
@end

@implementation YDRegionVideoRecorder

- (BOOL)isRecording { return recording_; }

- (BOOL)startRecordingScreen:(NSScreen*)screen
               localCropRect:(NSRect)localRect
                     saveDir:(const std::string&)saveDir {
  if (recording_ || !screen) return NO;

  outputPath_ = crossdesk::MakeTimestampPath(saveDir, "recording", "mp4");
  std::error_code ec;
  std::filesystem::create_directories(crossdesk::PathFromUtf8(outputPath_).parent_path(), ec);
  std::filesystem::remove(crossdesk::PathFromUtf8(outputPath_), ec);

  AVCaptureSession* session = [[AVCaptureSession alloc] init];
  if ([session canSetSessionPreset:AVCaptureSessionPresetHigh]) {
    session.sessionPreset = AVCaptureSessionPresetHigh;
  }

  CGDirectDisplayID display_id = crossdesk::DisplayIDForScreen(screen);
  AVCaptureScreenInput* input = [[AVCaptureScreenInput alloc] initWithDisplayID:display_id];
  if (!input) {
    crossdesk::LogCaptureError("CaptureToolkit: failed to create AVCaptureScreenInput");
    crossdesk::capture::ShowCaptureToast("录屏启动失败", "请检查系统录屏权限");
    return NO;
  }
  input.minFrameDuration = CMTimeMake(1, 30);
  input.capturesCursor = YES;
  input.capturesMouseClicks = YES;

  if (localRect.size.width >= 16 && localRect.size.height >= 16 &&
      (localRect.size.width < screen.frame.size.width - 2 ||
       localRect.size.height < screen.frame.size.height - 2)) {
    CGRect bounds = CGRectMake(0, 0, screen.frame.size.width, screen.frame.size.height);
    CGRect crop = CGRectIntersection(bounds, CGRectIntegral(NSRectToCGRect(localRect)));
    if (crop.size.width >= 16 && crop.size.height >= 16) {
      input.cropRect = crop;
    }
  }

  if (![session canAddInput:input]) {
    crossdesk::LogCaptureError("CaptureToolkit: cannot add AVCaptureScreenInput");
    return NO;
  }
  [session addInput:input];

  AVCaptureMovieFileOutput* output = [[AVCaptureMovieFileOutput alloc] init];
  if (![session canAddOutput:output]) {
    crossdesk::LogCaptureError("CaptureToolkit: cannot add AVCaptureMovieFileOutput");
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
  delegate.onFinished = ^(NSString* path, BOOL ok) {
    dispatch_async(dispatch_get_main_queue(), ^{
      YDRegionVideoRecorder* s = weakSelf;
      if (s) {
        s->recording_ = NO;
        [s dismissOverlays];
        if (s.onStopped) s.onStopped();
      }
      if (ok && path.length > 0) {
        std::string utf8 = path.UTF8String ? path.UTF8String : "";
        crossdesk::capture::ShowCaptureToast("录屏已保存", utf8, utf8);
      } else {
        crossdesk::capture::ShowCaptureToast("录屏已取消或保存失败");
      }
    });
  };

  session_ = session;
  output_ = output;
  delegate_ = delegate;
  startedAt_ = [NSDate date];
  recording_ = YES;

  NSRect globalRect = NSMakeRect(screen.frame.origin.x + localRect.origin.x,
                                 screen.frame.origin.y + localRect.origin.y,
                                 localRect.size.width, localRect.size.height);
  frameWindow_ = [YDRegionFrameWindow
      frameWindowAroundGlobalRect:globalRect
                            color:[NSColor colorWithCalibratedRed:0.94 green:0.27 blue:0.27 alpha:0.95]
                           dashed:YES];
  [frameWindow_ orderFrontRegardless];
  [self showHudForGlobalRect:globalRect screen:screen];

  [session startRunning];
  NSURL* fileURL = [NSURL fileURLWithPath:crossdesk::ToNS(outputPath_)];
  [output startRecordingToOutputFileURL:fileURL recordingDelegate:delegate];
  return YES;
}

- (void)showHudForGlobalRect:(NSRect)globalRect screen:(NSScreen*)screen {
  const CGFloat w = 228.0;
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
  hudPanel_.opaque = NO;
  hudPanel_.backgroundColor = [NSColor clearColor];
  hudPanel_.hasShadow = YES;
  hudPanel_.movableByWindowBackground = YES;
  hudPanel_.collectionBehavior =
      NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorTransient;

  NSView* bg = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
  bg.wantsLayer = YES;
  bg.layer.backgroundColor =
      [[NSColor colorWithCalibratedRed:0.10 green:0.12 blue:0.16 alpha:0.94] CGColor];
  bg.layer.cornerRadius = 10.0;
  bg.layer.borderWidth = 1.0;
  bg.layer.borderColor = [[NSColor colorWithWhite:1.0 alpha:0.16] CGColor];

  NSView* dot = [[NSView alloc] initWithFrame:NSMakeRect(14, 15, 12, 12)];
  dot.wantsLayer = YES;
  dot.layer.backgroundColor = [[NSColor systemRedColor] CGColor];
  dot.layer.cornerRadius = 6.0;
  [bg addSubview:dot];

  timerLabel_ = [NSTextField labelWithString:@"录制中 00:00"];
  timerLabel_.font = [NSFont monospacedDigitSystemFontOfSize:13.0 weight:NSFontWeightSemibold];
  timerLabel_.textColor = [NSColor whiteColor];
  timerLabel_.frame = NSMakeRect(34, 11, 104, 20);
  [bg addSubview:timerLabel_];

  NSButton* stopBtn = crossdesk::MakePillButton(
      @"停止录制",
      [NSColor colorWithCalibratedRed:0.92 green:0.24 blue:0.24 alpha:1.0],
      [NSColor whiteColor], self, @selector(stopButtonClicked:),
      NSMakeRect(w - 86, 8, 76, 26));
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
      [NSString stringWithFormat:@"录制中 %02d:%02d", elapsed / 60, elapsed % 60];
}

- (void)stopButtonClicked:(id)sender { (void)sender; [self stopRecording]; }

- (void)dismissOverlays {
  [tickTimer_ invalidate];
  tickTimer_ = nil;
  [frameWindow_ orderOut:nil];
  frameWindow_ = nil;
  [hudPanel_ orderOut:nil];
  hudPanel_ = nil;
  timerLabel_ = nil;
}

- (void)stopRecording {
  if (!recording_) { [self dismissOverlays]; return; }
  [self dismissOverlays];
  if (output_ && output_.isRecording) [output_ stopRecording];
  if (session_ && session_.isRunning) [session_ stopRunning];
  session_ = nil;
  output_ = nil;
  recording_ = NO;
}

@end

// ============================================================================
// Scrolling Long Screenshot Session + Floating HUD (ScreenCaptureKit)
// ============================================================================
@interface YDScrollCaptureSession : NSObject {
  crossdesk::ScrollStitcher stitcher_;
  SCContentFilter* scFilter_;
  SCStreamConfiguration* scConfig_;
  std::string saveDir_;
  YDRegionFrameWindow* frameWindow_;
  NSPanel* hudPanel_;
  NSTextField* statusLabel_;
  NSTimer* sampleTimer_;
  BOOL active_;
  BOOL captureInFlight_;
}
@property(nonatomic, copy) void (^onFinished)(void);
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
  stitcher_.Reset();
  saveDir_ = saveDir;
  active_ = YES;
  captureInFlight_ = NO;

  NSRect globalRect = NSMakeRect(screen.frame.origin.x + localRect.origin.x,
                                 screen.frame.origin.y + localRect.origin.y,
                                 localRect.size.width, localRect.size.height);

  frameWindow_ = [YDRegionFrameWindow
      frameWindowAroundGlobalRect:globalRect
                            color:[NSColor colorWithCalibratedRed:0.16 green:0.78 blue:0.46 alpha:0.95]
                           dashed:NO];
  [frameWindow_ orderFrontRegardless];

  const CGFloat w = 440.0;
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
  hudPanel_.opaque = NO;
  hudPanel_.backgroundColor = [NSColor clearColor];
  hudPanel_.hasShadow = YES;
  hudPanel_.movableByWindowBackground = YES;
  hudPanel_.collectionBehavior =
      NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorTransient;

  NSView* bg = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
  bg.wantsLayer = YES;
  bg.layer.backgroundColor =
      [[NSColor colorWithCalibratedRed:0.10 green:0.12 blue:0.16 alpha:0.94] CGColor];
  bg.layer.cornerRadius = 10.0;
  bg.layer.borderWidth = 1.0;
  bg.layer.borderColor = [[NSColor colorWithWhite:1.0 alpha:0.16] CGColor];

  statusLabel_ = [NSTextField labelWithString:@"请缓慢向下滚动页面 · 正在初始化..."];
  statusLabel_.font = [NSFont systemFontOfSize:12.0 weight:NSFontWeightMedium];
  statusLabel_.textColor = [NSColor whiteColor];
  statusLabel_.frame = NSMakeRect(14, 13, 210, 18);
  [bg addSubview:statusLabel_];

  NSButton* copyBtn = crossdesk::MakePillButton(
      @"复制长图",
      [NSColor colorWithCalibratedRed:0.15 green:0.52 blue:0.98 alpha:1.0],
      [NSColor whiteColor], self, @selector(copyClicked:),
      NSMakeRect(226, 9, 70, 26));
  [bg addSubview:copyBtn];

  NSButton* saveBtn = crossdesk::MakePillButton(
      @"保存长图",
      [NSColor colorWithCalibratedRed:0.13 green:0.70 blue:0.38 alpha:1.0],
      [NSColor whiteColor], self, @selector(saveClicked:),
      NSMakeRect(302, 9, 70, 26));
  [bg addSubview:saveBtn];

  NSButton* cancelBtn = crossdesk::MakePillButton(
      @"取消",
      [NSColor colorWithCalibratedWhite:0.90 alpha:1.0],
      [NSColor colorWithCalibratedWhite:0.12 alpha:1.0], self, @selector(cancelClicked:),
      NSMakeRect(378, 9, 50, 26));
  [bg addSubview:cancelBtn];

  hudPanel_.contentView = bg;
  [hudPanel_ orderFrontRegardless];

  const CGDirectDisplayID target_id = crossdesk::DisplayIDForScreen(screen);
  const CGFloat scale = screen.backingScaleFactor > 0 ? screen.backingScaleFactor : 2.0;
  const CGRect display_bounds = CGRectMake(0, 0, screen.frame.size.width, screen.frame.size.height);
  const CGRect source_rect = CGRectIntersection(
      display_bounds,
      CGRectIntegral(CGRectMake(
          localRect.origin.x,
          screen.frame.size.height - (localRect.origin.y + localRect.size.height),
          localRect.size.width, localRect.size.height)));
  const size_t px_w = std::max<size_t>(16, static_cast<size_t>(std::round(source_rect.size.width * scale)));
  const size_t px_h = std::max<size_t>(32, static_cast<size_t>(std::round(source_rect.size.height * scale)));

  __weak YDScrollCaptureSession* weakSelf = self;
  [SCShareableContent
      getShareableContentExcludingDesktopWindows:NO
                             onScreenWindowsOnly:YES
                               completionHandler:^(SCShareableContent* content, NSError* error) {
                                 dispatch_async(dispatch_get_main_queue(), ^{
                                   YDScrollCaptureSession* s = weakSelf;
                                   if (!s || !s->active_) return;
                                   if (error || !content) {
                                     crossdesk::capture::ShowCaptureToast("截长图初始化失败", "请检查录屏权限");
                                     [s cleanup];
                                     return;
                                   }
                                   SCDisplay* target = nil;
                                   for (SCDisplay* d in content.displays) {
                                     if (d.displayID == target_id) { target = d; break; }
                                   }
                                   if (!target) target = content.displays.firstObject;
                                   if (!target) { [s cleanup]; return; }
                                   s->scFilter_ = [[SCContentFilter alloc] initWithDisplay:target excludingWindows:@[]];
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
  __weak YDScrollCaptureSession* weakSelf = self;
  [SCScreenshotManager
      captureImageWithFilter:scFilter_
               configuration:scConfig_
           completionHandler:^(CGImageRef shot, NSError* error) {
             (void)error;
             if (shot) CGImageRetain(shot);
             dispatch_async(dispatch_get_main_queue(), ^{
               YDScrollCaptureSession* s = weakSelf;
               if (!s) { if (shot) CGImageRelease(shot); return; }
               s->captureInFlight_ = NO;
               if (!s->active_ || !shot) { if (shot) CGImageRelease(shot); return; }
               std::vector<uint8_t> rgba;
               int w = 0, h = 0;
               bool ok = crossdesk::CGImageToRgbaBuffer(shot, rgba, w, h);
               CGImageRelease(shot);
               if (ok && s->stitcher_.AppendFrame(rgba.data(), w, h, w * 4)) {
                 s->statusLabel_.stringValue = [NSString
                     stringWithFormat:@"向下滚动中 · %d×%d px (%d帧)",
                                      s->stitcher_.Width(), s->stitcher_.Height(),
                                      s->stitcher_.FrameCount()];
               }
             });
           }];
}

- (void)copyClicked:(id)sender {
  (void)sender;
  if (stitcher_.Empty()) { [self cleanup]; return; }
  CGImageRef img = crossdesk::CreateCGImageFromRgba(
      stitcher_.RgbaPixels().data(), stitcher_.Width(), stitcher_.Height());
  [self cleanup];
  if (img) {
    crossdesk::CopyCGImageToPasteboard(img);
    CGImageRelease(img);
    crossdesk::capture::ShowCaptureToast("长图已复制到剪贴板");
  }
}

- (void)saveClicked:(id)sender {
  (void)sender;
  if (stitcher_.Empty()) { [self cleanup]; return; }
  CGImageRef img = crossdesk::CreateCGImageFromRgba(
      stitcher_.RgbaPixels().data(), stitcher_.Width(), stitcher_.Height());
  [self cleanup];
  if (img) {
    std::string path = crossdesk::MakeTimestampPath(saveDir_, "longshot", "png");
    if (crossdesk::SaveCGImageToPng(img, path)) {
      crossdesk::capture::ShowCaptureToast("长图已保存", path, path);
    }
    CGImageRelease(img);
  }
}

- (void)cancelClicked:(id)sender { (void)sender; [self cancel]; }
- (void)cancel { [self cleanup]; }

- (void)cleanup {
  [sampleTimer_ invalidate];
  sampleTimer_ = nil;
  [frameWindow_ orderOut:nil];
  frameWindow_ = nil;
  [hudPanel_ orderOut:nil];
  hudPanel_ = nil;
  statusLabel_ = nil;
  scFilter_ = nil;
  scConfig_ = nil;
  active_ = NO;
  captureInFlight_ = NO;
  if (self.onFinished) {
    auto cb = self.onFinished;
    self.onFinished = nil;
    cb();
  }
}

@end

// ============================================================================
// Interactive Shortcut Customization Panel
// ============================================================================
@interface YDShortcutSettingsWindow : NSPanel <NSWindowDelegate> {
  crossdesk::CaptureHotkeys draft_;
  int recordingIndex_;
  NSArray<NSButton*>* keyButtons_;
  id localKeyMonitor_;
}
@property(nonatomic, copy) void (^onApply)(const crossdesk::CaptureHotkeys& hotkeys);
@property(nonatomic, copy) void (^onClose)(void);
- (instancetype)initWithHotkeys:(const crossdesk::CaptureHotkeys&)current;
@end

@implementation YDShortcutSettingsWindow

- (instancetype)initWithHotkeys:(const crossdesk::CaptureHotkeys&)current {
  NSScreen* screen = [NSScreen mainScreen];
  NSRect sf = screen ? screen.visibleFrame : NSMakeRect(0, 0, 1440, 900);
  const CGFloat w = 440.0;
  const CGFloat h = 166.0;
  NSRect frame = NSMakeRect(NSMidX(sf) - w / 2.0, NSMidY(sf) - h / 2.0, w, h);

  self = [super initWithContentRect:frame
                          styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                            backing:NSBackingStoreBuffered
                              defer:NO];
  if (self) {
    draft_ = current;
    recordingIndex_ = -1;
    self.title = @"YunDesk · 截图录屏快捷键设置";
    self.level = NSFloatingWindowLevel;
    self.delegate = self;
    self.releasedWhenClosed = NO;

    NSView* content = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];

    NSTextField* tip =
        [NSTextField labelWithString:@"一个快捷键即可呼出全部功能（截图/录屏/长图/OCR/翻译）"];
    tip.font = [NSFont systemFontOfSize:12.0];
    tip.textColor = [NSColor secondaryLabelColor];
    tip.frame = NSMakeRect(20, h - 34, w - 40, 18);
    [content addSubview:tip];

    NSMutableArray<NSButton*>* btns = [NSMutableArray arrayWithCapacity:1];
    const CGFloat row_y = h - 84;
    NSTextField* lbl = [NSTextField labelWithString:@"全局唤起快捷键"];
    lbl.font = [NSFont systemFontOfSize:13.5 weight:NSFontWeightMedium];
    lbl.frame = NSMakeRect(20, row_y + 4, 180, 20);
    [content addSubview:lbl];

    NSButton* btn = [NSButton buttonWithTitle:@""
                                       target:self
                                       action:@selector(recordButtonClicked:)];
    btn.bezelStyle = NSBezelStyleRounded;
    btn.tag = 0;
    btn.frame = NSMakeRect(w - 204, row_y, 184, 28);
    [content addSubview:btn];
    [btns addObject:btn];
    keyButtons_ = btns;
    [self refreshButtonTitles];

    NSButton* resetBtn = [NSButton buttonWithTitle:@"恢复默认" target:self action:@selector(resetDefaults:)];
    resetBtn.bezelStyle = NSBezelStyleRounded;
    resetBtn.frame = NSMakeRect(20, 16, 92, 28);
    [content addSubview:resetBtn];

    NSButton* cancelBtn = [NSButton buttonWithTitle:@"取消" target:self action:@selector(cancelClicked:)];
    cancelBtn.bezelStyle = NSBezelStyleRounded;
    cancelBtn.frame = NSMakeRect(w - 208, 16, 82, 28);
    [content addSubview:cancelBtn];

    NSButton* saveBtn = [NSButton buttonWithTitle:@"保存并生效" target:self action:@selector(saveClicked:)];
    saveBtn.bezelStyle = NSBezelStyleRounded;
    saveBtn.keyEquivalent = @"\r";
    saveBtn.frame = NSMakeRect(w - 118, 16, 98, 28);
    [content addSubview:saveBtn];

    self.contentView = content;

    __weak YDShortcutSettingsWindow* weakSelf = self;
    localKeyMonitor_ = [NSEvent
        addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown
                                     handler:^NSEvent*(NSEvent* event) {
                                       YDShortcutSettingsWindow* s = weakSelf;
                                       if (!s || s->recordingIndex_ < 0 || !s.isKeyWindow) return event;
                                       if (event.keyCode == kVK_Escape) {
                                         s->recordingIndex_ = -1;
                                         [s refreshButtonTitles];
                                         return nil;
                                       }
                                       if (event.keyCode == kVK_Delete || event.keyCode == kVK_ForwardDelete) {
                                         [s setSpec:"" forIndex:s->recordingIndex_];
                                         s->recordingIndex_ = -1;
                                         [s refreshButtonTitles];
                                         return nil;
                                       }
                                       std::string spec = crossdesk::SpecFromNSEvent(event);
                                       if (!spec.empty()) {
                                         [s setSpec:spec forIndex:s->recordingIndex_];
                                         s->recordingIndex_ = -1;
                                         [s refreshButtonTitles];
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
    default: break;
  }
}

- (void)refreshButtonTitles {
  for (NSUInteger i = 0; i < keyButtons_.count; ++i) {
    NSButton* btn = keyButtons_[i];
    if (static_cast<int>(i) == recordingIndex_) {
      btn.title = @"请按下新快捷键...";
    } else {
      btn.title = crossdesk::ToNS(crossdesk::FormatHotkeyDisplay([self specForIndex:static_cast<int>(i)]));
    }
  }
}

- (void)recordButtonClicked:(id)sender {
  recordingIndex_ = static_cast<int>([(NSButton*)sender tag]);
  [self refreshButtonTitles];
}

- (void)resetDefaults:(id)sender {
  (void)sender;
  draft_ = crossdesk::CaptureHotkeys{};
  recordingIndex_ = -1;
  [self refreshButtonTitles];
}

- (void)cancelClicked:(id)sender { (void)sender; [self close]; }

- (void)saveClicked:(id)sender {
  (void)sender;
  recordingIndex_ = -1;
  if (self.onApply) self.onApply(draft_);
  [self close];
}

- (void)windowWillClose:(NSNotification*)notification {
  (void)notification;
  if (localKeyMonitor_) {
    [NSEvent removeMonitor:localKeyMonitor_];
    localKeyMonitor_ = nil;
  }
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

struct YDAnnotationItem {
  AnnotationTool tool = AnnotationTool::None;
  NSColor* color = nil;
  CGFloat lineWidth = 2.5;
  int mosaicSize = 1;  // 0 = small (8px), 1 = medium (14px), 2 = large (22px)
  NSPoint start = NSZeroPoint;
  NSPoint end = NSZeroPoint;
  std::vector<NSPoint> points;
  std::string text;
};

enum class DragKind {
  None,
  NewSelection,
  MoveSelection,
  ResizeNW, ResizeN, ResizeNE,
  ResizeW,           ResizeE,
  ResizeSW, ResizeS, ResizeSE,
  DrawAnnotation,
};

static void DrawSingleAnnotation(const YDAnnotationItem& item,
                                 CGImageRef screenImage,
                                 NSSize viewSize,
                                 NSPoint originOffset) {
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
        const CGFloat head = std::min<CGFloat>(16.0, len * 0.45);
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
      if (!screenImage || item.points.empty()) break;
      const CGFloat img_w = static_cast<CGFloat>(CGImageGetWidth(screenImage));
      const CGFloat img_h = static_cast<CGFloat>(CGImageGetHeight(screenImage));
      const CGFloat sx = img_w / std::max<CGFloat>(1.0, viewSize.width);
      const CGFloat sy = img_h / std::max<CGFloat>(1.0, viewSize.height);
      const CGFloat block = (item.mosaicSize == 0) ? 8.0 : ((item.mosaicSize == 2) ? 20.0 : 14.0);
      const int radius = (item.mosaicSize == 0) ? 1 : ((item.mosaicSize == 2) ? 2 : 1);
      for (const NSPoint& pt : item.points) {
        CGFloat gx = std::floor(pt.x / block) * block;
        CGFloat gy = std::floor(pt.y / block) * block;
        for (int dx = -radius; dx <= radius; ++dx) {
          for (int dy = -radius; dy <= radius; ++dy) {
            CGFloat bx = gx + dx * block;
            CGFloat by = gy + dy * block;
            int parity = ((int)(bx / block) + (int)(by / block)) & 1;
            NSColor* cell = parity
                ? [NSColor colorWithCalibratedWhite:0.82 alpha:0.96]
                : [NSColor colorWithCalibratedWhite:0.64 alpha:0.96];
            CGRect sample = CGRectMake(bx * sx, (viewSize.height - by - block) * sy,
                                       std::max<CGFloat>(1.0, block * sx),
                                       std::max<CGFloat>(1.0, block * sy));
            CGImageRef tile = CGImageCreateWithImageInRect(screenImage, sample);
            if (tile) {
              NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:tile];
              CGImageRelease(tile);
              if (rep && rep.pixelsWide > 0 && rep.pixelsHigh > 0) {
                NSColor* sampled = [rep colorAtX:rep.pixelsWide / 2 y:rep.pixelsHigh / 2];
                if (sampled) cell = sampled;
              }
            }
            [cell setFill];
            NSRectFill(NSMakeRect(bx - originOffset.x, by - originOffset.y, block, block));
          }
        }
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
  int brushSizeIndex_;  // 0 = small, 1 = medium, 2 = large
  std::vector<YDAnnotationItem> annotations_;
  YDAnnotationItem activeDraft_;
  BOOL hasDraft_;
  NSTextField* activeTextField_;
  NSPoint activeTextPoint_;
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
    brushSizeIndex_ = 1;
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
  if (screenImage_) {
    CGImageRelease(screenImage_);
    screenImage_ = nullptr;
  }
}

- (BOOL)acceptsFirstResponder { return YES; }

// Feishu-style top center dark translucent pill: [截图] 滚动截图 录屏 提取文字 翻译
- (void)buildTopModeBar {
  struct ModeTab {
    NSString* title;
    crossdesk::CaptureMode mode;
    CGFloat width;
  };
  const ModeTab tabs[] = {
      {@"截图", crossdesk::CaptureMode::Screenshot, 64},
      {@"滚动截图", crossdesk::CaptureMode::LongScreenshot, 84},
      {@"录屏", crossdesk::CaptureMode::ScreenRecord, 64},
      {@"提取文字", crossdesk::CaptureMode::OcrExtract, 84},
      {@"翻译", crossdesk::CaptureMode::Translate, 64},
  };
  const CGFloat pad = 8.0, gap = 4.0, h = 40.0;
  CGFloat total_w = pad * 2.0;
  for (const auto& t : tabs) total_w += t.width + gap;
  total_w -= gap;

  NSView* bar = [[NSView alloc]
      initWithFrame:NSMakeRect(std::round((self.bounds.size.width - total_w) / 2.0),
                               self.bounds.size.height - h - 22.0, total_w, h)];
  bar.wantsLayer = YES;
  bar.layer.backgroundColor =
      [[NSColor colorWithCalibratedRed:0.13 green:0.14 blue:0.17 alpha:0.86] CGColor];
  bar.layer.cornerRadius = 10.0;
  bar.layer.borderWidth = 1.0;
  bar.layer.borderColor = [[NSColor colorWithWhite:1.0 alpha:0.14] CGColor];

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
        ? [[NSColor colorWithCalibratedWhite:0.97 alpha:1.0] CGColor]
        : [[NSColor clearColor] CGColor];
    NSDictionary* attrs = @{
      NSFontAttributeName : [NSFont systemFontOfSize:13.5
                                              weight:selected ? NSFontWeightSemibold : NSFontWeightMedium],
      NSForegroundColorAttributeName : selected
          ? [NSColor colorWithCalibratedRed:0.10 green:0.12 blue:0.16 alpha:1.0]
          : [NSColor colorWithCalibratedWhite:0.92 alpha:1.0],
    };
    btn.attributedTitle = [[NSAttributedString alloc] initWithString:btn.title attributes:attrs];
  }
}

- (void)topModeClicked:(id)sender {
  NSButton* btn = (NSButton*)sender;
  mode_ = static_cast<crossdesk::CaptureMode>(btn.tag);
  [self refreshTopModeBar];
  if (hasSelection_ && selectionRect_.size.width >= 10.0 && selectionRect_.size.height >= 10.0) {
    switch (mode_) {
      case crossdesk::CaptureMode::LongScreenshot:
        [self emitAction:SelectionAction::LongScreenshot];
        return;
      case crossdesk::CaptureMode::ScreenRecord:
        [self emitAction:SelectionAction::RecordVideo];
        return;
      case crossdesk::CaptureMode::OcrExtract:
        [self emitAction:SelectionAction::Ocr];
        return;
      case crossdesk::CaptureMode::Translate:
        [self emitAction:SelectionAction::Translate];
        return;
      case crossdesk::CaptureMode::Screenshot:
        [self showBottomToolbar];
        break;
    }
  }
}

// Render the cropped region + all annotations at full Retina resolution!
- (CGImageRef)renderAnnotatedCropCF {
  if (!screenImage_ || !hasSelection_) return nullptr;
  const CGFloat img_w = static_cast<CGFloat>(CGImageGetWidth(screenImage_));
  const CGFloat img_h = static_cast<CGFloat>(CGImageGetHeight(screenImage_));
  const CGFloat scale_x = img_w / std::max<CGFloat>(1.0, self.bounds.size.width);
  const CGFloat scale_y = img_h / std::max<CGFloat>(1.0, self.bounds.size.height);

  const size_t px_w = std::max<size_t>(2, static_cast<size_t>(std::round(selectionRect_.size.width * scale_x)));
  const size_t px_h = std::max<size_t>(2, static_cast<size_t>(std::round(selectionRect_.size.height * scale_y)));

  // If no annotations, fast-path direct crop.
  if (annotations_.empty()) {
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
  CGImageRef base = CGImageCreateWithImageInRect(screenImage_, crop);
  if (base) {
    CGContextDrawImage(cg, CGRectMake(0, 0, px_w, px_h), base);
    CGImageRelease(base);
  }

  // Scale context to logical points so annotations render crisply at Retina resolution
  CGContextScaleCTM(cg, scale_x, scale_y);
  for (const auto& item : annotations_) {
    DrawSingleAnnotation(item, screenImage_, self.bounds.size, selectionRect_.origin);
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
    for (const auto& item : annotations_) {
      DrawSingleAnnotation(item, screenImage_, self.bounds.size, NSZeroPoint);
    }
    if (hasDraft_) {
      DrawSingleAnnotation(activeDraft_, screenImage_, self.bounds.size, NSZeroPoint);
    }
    CGContextRestoreGState(ctx);

    // Feishu-style bright blue selection border
    NSBezierPath* border = [NSBezierPath bezierPathWithRect:selectionRect_];
    border.lineWidth = 2.0;
    [[NSColor colorWithCalibratedRed:0.15 green:0.56 blue:0.98 alpha:1.0] setStroke];
    [border stroke];

    // 8 white-filled blue-ring resize handles (larger for easy secondary resizing)
    const CGFloat hs = 9.0;
    const CGFloat xs[3] = {NSMinX(selectionRect_), NSMidX(selectionRect_), NSMaxX(selectionRect_)};
    const CGFloat ys[3] = {NSMinY(selectionRect_), NSMidY(selectionRect_), NSMaxY(selectionRect_)};
    for (int i = 0; i < 3; ++i) {
      for (int j = 0; j < 3; ++j) {
        if (i == 1 && j == 1) continue;
        NSRect hr = NSMakeRect(xs[i] - hs / 2.0, ys[j] - hs / 2.0, hs, hs);
        [[NSColor whiteColor] setFill];
        [[NSColor colorWithCalibratedRed:0.15 green:0.56 blue:0.98 alpha:1.0] setStroke];
        NSBezierPath* hp = [NSBezierPath bezierPathWithOvalInRect:hr];
        hp.lineWidth = 1.5;
        [hp fill];
        [hp stroke];
      }
    }

    // Feishu-style crisp white dimension badge ("410 x 227") above top-left
    NSString* dimText = [NSString stringWithFormat:@"%d x %d",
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

    CGImageRef zoomed = CGImageCreateWithImageInRect(screenImage_, srcRect);
    if (zoomed) {
      CGContextSaveGState(ctx);
      NSBezierPath* clip = [NSBezierPath bezierPathWithRoundedRect:loupeRect xRadius:10 yRadius:10];
      [clip addClip];
      CGContextSetInterpolationQuality(ctx, kCGInterpolationNone);
      CGContextDrawImage(ctx, NSRectToCGRect(loupeRect), zoomed);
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

- (void)hideBottomToolbar {
  if (bottomToolbar_) { [bottomToolbar_ removeFromSuperview]; bottomToolbar_ = nil; }
  if (colorBar_) { [colorBar_ removeFromSuperview]; colorBar_ = nil; }
  [toolButtons_ removeAllObjects];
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

  NSColor* finalTint = tint ?: [NSColor colorWithCalibratedRed:0.08 green:0.10 blue:0.14 alpha:1.0];
  NSImage* img = [NSImage imageWithSystemSymbolName:sfSymbol accessibilityDescription:tooltip];
  if (img) {
    NSImageSymbolConfiguration* sizeCfg =
        [NSImageSymbolConfiguration configurationWithPointSize:16.0 weight:NSFontWeightSemibold];
    NSImageSymbolConfiguration* colorCfg =
        [NSImageSymbolConfiguration configurationWithHierarchicalColor:finalTint];
    img = [img imageWithSymbolConfiguration:[sizeCfg configurationByApplyingConfiguration:colorCfg]];
    [img setTemplate:NO];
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
      {@"square", @"□", @"矩形标注", AnnotationTool::Rect},
      {@"circle", @"○", @"圆形标注", AnnotationTool::Ellipse},
      {@"line.diagonal", @"/", @"直线标注", AnnotationTool::Line},
      {@"arrow.up.right", @"↗", @"箭头标注", AnnotationTool::Arrow},
      {@"scribble.variable", @"✎", @"画笔涂鸦", AnnotationTool::Freehand},
      {@"textformat", @"T", @"添加文字", AnnotationTool::Text},
      {@"checkerboard.rectangle", @"▦", @"马赛克", AnnotationTool::Mosaic},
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
      {@"pin", @"钉", @"贴图置顶", @selector(actPin:), nil},
      {@"character.bubble", @"译", @"截图直接翻译", @selector(actTranslate:), nil},
      {@"text.viewfinder", @"文", @"提取文字 (OCR)", @selector(actOcr:), nil},
      {@"arrow.up.and.down.text.horizontal", @"长", @"滚动截长图", @selector(actLongShot:), nil},
      {@"video", @"录", @"录制此区域", @selector(actRecord:), nil},
  };
  for (const auto& m : mid) {
    NSButton* btn = [self makeIconBtn:m.sym fallback:m.fb tooltip:m.tip tint:m.tint
                               action:m.sel tag:0 frame:NSMakeRect(cx, 6.0, bw, bh)];
    [bar addSubview:btn];
    cx += bw + gap;
  }

  addSep();

  const ActionSpec tail[] = {
      {@"arrow.uturn.backward", @"↶", @"撤销 (⌘Z)", @selector(actUndo:), nil},
      {@"arrow.down.to.line", @"↓", @"保存 PNG (⌘S)", @selector(actSave:), nil},
      {@"xmark", @"✕", @"取消 (Esc)", @selector(actCancel:),
       [NSColor colorWithCalibratedRed:0.90 green:0.25 blue:0.25 alpha:1.0]},
      {@"checkmark", @"✓", @"完成并复制 (Enter)", @selector(actCopy:),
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
    NSColor* tint = active
        ? [NSColor colorWithCalibratedRed:0.08 green:0.44 blue:0.96 alpha:1.0]
        : [NSColor colorWithCalibratedRed:0.08 green:0.10 blue:0.14 alpha:1.0];
    if (btn.image) {
      NSImageSymbolConfiguration* colorCfg =
          [NSImageSymbolConfiguration configurationWithHierarchicalColor:tint];
      NSImage* tinted = [btn.image imageWithSymbolConfiguration:colorCfg];
      [tinted setTemplate:NO];
      btn.image = tinted;
    }
  }

  if (colorBar_) { [colorBar_ removeFromSuperview]; colorBar_ = nil; }
  if (activeTool_ != AnnotationTool::None && bottomToolbar_) {
    const BOOL isMosaic = (activeTool_ == AnnotationTool::Mosaic);
    const BOOL isText = (activeTool_ == AnnotationTool::Text);
    const CGFloat cw = isMosaic ? 142.0 : (isText ? 188.0 : 292.0);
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
      NSArray<NSString*>* sizeLabels = isMosaic ? @[ @"小", @"中", @"大" ] : @[ @"细", @"中", @"粗" ];
      for (int i = 0; i < 3; ++i) {
        const BOOL sel = (brushSizeIndex_ == i);
        NSButton* sb = crossdesk::MakePillButton(
            sizeLabels[i],
            sel ? [NSColor colorWithCalibratedRed:0.15 green:0.52 blue:0.98 alpha:1.0]
                : [NSColor colorWithCalibratedWhite:0.92 alpha:1.0],
            sel ? [NSColor whiteColor]
                : [NSColor colorWithCalibratedWhite:0.14 alpha:1.0],
            self, @selector(selectSizeClicked:), NSMakeRect(xOff, 5, 36, 24));
        sb.tag = i;
        [cb addSubview:sb];
        xOff += 40.0;
      }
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
}

- (void)selectSizeClicked:(id)sender {
  brushSizeIndex_ = static_cast<int>([(NSButton*)sender tag]);
  [self refreshToolHighlights];
}

- (void)selectToolClicked:(id)sender {
  [self commitActiveTextField];
  AnnotationTool clicked = static_cast<AnnotationTool>([(NSButton*)sender tag]);
  activeTool_ = (activeTool_ == clicked) ? AnnotationTool::None : clicked;
  [self refreshToolHighlights];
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
    [self refreshToolHighlights];
  }
}

- (void)commitActiveTextField {
  if (!activeTextField_) return;
  std::string text = crossdesk::FromNS(activeTextField_.stringValue);
  [activeTextField_ removeFromSuperview];
  activeTextField_ = nil;
  if (!text.empty()) {
    YDAnnotationItem item;
    item.tool = AnnotationTool::Text;
    item.color = activeColor_;
    item.start = activeTextPoint_;
    item.text = std::move(text);
    annotations_.push_back(std::move(item));
    [self setNeedsDisplay:YES];
  }
}

- (void)controlTextDidEndEditing:(NSNotification*)obj {
  (void)obj;
  [self commitActiveTextField];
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
  if (self.onAction) {
    CGImageRef annotated = nullptr;
    if (action == SelectionAction::Copy || action == SelectionAction::Save ||
        action == SelectionAction::Pin || action == SelectionAction::Ocr ||
        action == SelectionAction::Translate) {
      annotated = [self renderAnnotatedCropCF];
    }
    auto cb = self.onAction;
    self.onAction = nil;
    cb(action, selectionRect_, annotated);
    if (annotated) CGImageRelease(annotated);
  }
}

- (void)actCopy:(id)sender { (void)sender; [self emitAction:SelectionAction::Copy]; }
- (void)actSave:(id)sender { (void)sender; [self emitAction:SelectionAction::Save]; }
- (void)actPin:(id)sender { (void)sender; [self emitAction:SelectionAction::Pin]; }
- (void)actOcr:(id)sender { (void)sender; [self emitAction:SelectionAction::Ocr]; }
- (void)actTranslate:(id)sender { (void)sender; [self emitAction:SelectionAction::Translate]; }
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
  if ((topModeBar_ && NSPointInRect(currentCursor_, topModeBar_.frame)) ||
      (bottomToolbar_ && NSPointInRect(currentCursor_, bottomToolbar_.frame)) ||
      (colorBar_ && NSPointInRect(currentCursor_, colorBar_.frame))) {
    [[NSCursor arrowCursor] set];
    return;
  }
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
    activeDraft_.lineWidth = (brushSizeIndex_ == 0) ? 2.0 : ((brushSizeIndex_ == 2) ? 6.0 : 3.5);
    activeDraft_.mosaicSize = brushSizeIndex_;
    activeDraft_.start = pt;
    activeDraft_.end = pt;
    if (activeTool_ == AnnotationTool::Freehand || activeTool_ == AnnotationTool::Mosaic) {
      activeDraft_.points.push_back(pt);
    }
    hasDraft_ = YES;
    [self setNeedsDisplay:YES];
    return;
  }

  dragKind_ = hit;
  dragStart_ = pt;
  dragOrigRect_ = selectionRect_;
  currentCursor_ = pt;

  if (hit == DragKind::NewSelection) {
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
    activeDraft_.end = pt;
    if (activeDraft_.tool == AnnotationTool::Freehand ||
        activeDraft_.tool == AnnotationTool::Mosaic) {
      activeDraft_.points.push_back(pt);
    }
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
      annotations_.push_back(std::move(activeDraft_));
      hasDraft_ = NO;
      [self setNeedsDisplay:YES];
    }
    return;
  }

  const DragKind finished = dragKind_;
  dragKind_ = DragKind::None;
  if (finished == DragKind::None) return;

  if (selectionRect_.size.width < 10.0 || selectionRect_.size.height < 10.0) {
    hasSelection_ = NO;
    selectionRect_ = NSZeroRect;
    [self setNeedsDisplay:YES];
    return;
  }

  if (finished == DragKind::NewSelection) {
    switch (mode_) {
      case crossdesk::CaptureMode::OcrExtract:
        [self emitAction:SelectionAction::Ocr];
        return;
      case crossdesk::CaptureMode::Translate:
        [self emitAction:SelectionAction::Translate];
        return;
      case crossdesk::CaptureMode::ScreenRecord:
        [self emitAction:SelectionAction::RecordVideo];
        return;
      case crossdesk::CaptureMode::LongScreenshot:
        [self emitAction:SelectionAction::LongScreenshot];
        return;
      case crossdesk::CaptureMode::Screenshot:
        [self showBottomToolbar];
        [self setNeedsDisplay:YES];
        return;
    }
  } else {
    [self showBottomToolbar];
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
      [self emitAction:SelectionAction::Ocr];
    } else if (mode_ == crossdesk::CaptureMode::Translate) {
      [self emitAction:SelectionAction::Translate];
    } else if (mode_ == crossdesk::CaptureMode::LongScreenshot) {
      [self emitAction:SelectionAction::LongScreenshot];
    } else {
      [self showBottomToolbar];
      [self setNeedsDisplay:YES];
    }
    return;
  }
  if (hasSelection_ && selectionRect_.size.width >= 10.0 && selectionRect_.size.height >= 10.0) {
    if (kc == kVK_Return || kc == kVK_ANSI_KeypadEnter ||
        (kc == kVK_ANSI_C && (mods & NSEventModifierFlagCommand))) {
      [self emitAction:SelectionAction::Copy];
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
  EventHandlerRef hotkey_handler = nullptr;
  std::vector<EventHotKeyRef> hotkeys;

  YDSelectionOverlayWindow* overlay_window = nil;
  YDRegionVideoRecorder* video_recorder = nil;
  YDScrollCaptureSession* scroll_session = nil;
  YDShortcutSettingsWindow* settings_window = nil;
  std::atomic<bool> active{false};

  static OSStatus HotKeyCallback(EventHandlerCallRef next_handler,
                                 EventRef event, void* user_data) {
    (void)next_handler;
    auto* self = static_cast<Impl*>(user_data);
    if (!self) return noErr;
    EventHotKeyID hk_id{};
    if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID,
                          nullptr, sizeof(hk_id), nullptr, &hk_id) != noErr) {
      return noErr;
    }
    const uint32_t id = hk_id.id;
    dispatch_async(dispatch_get_main_queue(), ^{
      if (id == 1) {
        if (self->video_recorder && [self->video_recorder isRecording]) {
          [self->video_recorder stopRecording];
        } else {
          self->Trigger(CaptureMode::Screenshot);
        }
      }
    });
    return noErr;
  }

  void RegisterHotkeys() {
    UnregisterHotkeys();
    EventTypeSpec spec{};
    spec.eventClass = kEventClassKeyboard;
    spec.eventKind = kEventHotKeyPressed;
    if (InstallApplicationEventHandler(&Impl::HotKeyCallback, 1, &spec, this,
                                       &hotkey_handler) != noErr) {
      LOG_WARN("CaptureToolkit: failed to install Carbon hotkey handler");
      return;
    }

    // Single unified global shortcut that opens the full Feishu-style toolbar
    // (Screenshot / Long Screenshot / Screen Record / OCR / Translate).
    UInt32 keycode = 0;
    UInt32 mods = 0;
    if (ParseHotkeySpec(hotkey_config.screenshot, keycode, mods)) {
      EventHotKeyID hk_id{};
      hk_id.signature = 'YDCK';
      hk_id.id = 1;
      EventHotKeyRef ref = nullptr;
      if (RegisterEventHotKey(keycode, mods, hk_id,
                              GetApplicationEventTarget(), 0, &ref) == noErr &&
          ref) {
        hotkeys.push_back(ref);
      } else {
        LOG_WARN("CaptureToolkit: failed to register hotkey '{}'", hotkey_config.screenshot);
      }
    }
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
    if (overlay_window) {
      [overlay_window orderOut:nil];
      overlay_window = nil;
    }
  }

  void ShowShortcutSettings() {
    dispatch_async(dispatch_get_main_queue(), ^{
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
          SaveHotkeysToDisk(config_dir, hotkey_config);
          RegisterHotkeys();
          capture::ShowCaptureToast("快捷键已保存并生效");
        };
        win.onClose = ^{
          settings_window = nil;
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

  void Trigger(CaptureMode mode) {
    dispatch_async(dispatch_get_main_queue(), ^{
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

        CaptureScreenWithSCK(screen, [this, screen, mode](CGImageRef screenShot) {
          if (!screenShot) {
            capture::ShowCaptureToast(
                "无法捕获屏幕画面",
                "请在 系统设置 -> 隐私与安全性 -> 录屏 中授权 YunDesk");
            return;
          }

          YDSelectionOverlayWindow* win = [[YDSelectionOverlayWindow alloc]
              initWithContentRect:screen.frame
                        styleMask:NSWindowStyleMaskBorderless
                          backing:NSBackingStoreBuffered
                            defer:NO];
          win.level = NSScreenSaverWindowLevel;
          win.opaque = YES;
          win.backgroundColor = [NSColor blackColor];
          win.hasShadow = NO;
          win.collectionBehavior =
              NSWindowCollectionBehaviorCanJoinAllSpaces |
              NSWindowCollectionBehaviorFullScreenAuxiliary;

          YDSelectionOverlayView* view = [[YDSelectionOverlayView alloc]
              initWithFrame:NSMakeRect(0, 0, screen.frame.size.width, screen.frame.size.height)
                screenImage:screenShot
                       mode:mode];

          CGImageRetain(screenShot);
          view.onAction = ^(SelectionAction action, NSRect localRect, CGImageRef annotatedCrop) {
            DismissSelectionOverlay();
            if (action == SelectionAction::Cancel) {
              CGImageRelease(screenShot);
              active.store(false, std::memory_order_release);
              return;
            }

            if (action == SelectionAction::RecordVideo) {
              CGImageRelease(screenShot);
              if (!video_recorder) {
                video_recorder = [[YDRegionVideoRecorder alloc] init];
                video_recorder.onStopped = ^{
                  active.store(false, std::memory_order_release);
                };
              }
              active.store(true, std::memory_order_release);
              if (![video_recorder startRecordingScreen:screen
                                          localCropRect:localRect
                                                saveDir:save_dir]) {
                active.store(false, std::memory_order_release);
              }
              return;
            }

            if (action == SelectionAction::LongScreenshot) {
              CGImageRelease(screenShot);
              if (!scroll_session) {
                scroll_session = [[YDScrollCaptureSession alloc] init];
              }
              scroll_session.onFinished = ^{
                active.store(false, std::memory_order_release);
              };
              active.store(true, std::memory_order_release);
              [scroll_session startWithScreen:screen
                                localCropRect:localRect
                                      saveDir:save_dir];
              return;
            }

            CGImageRef finalImg = annotatedCrop
                ? CGImageRetain(annotatedCrop)
                : CropScreenCGImage(screenShot, screen, localRect);
            CGImageRelease(screenShot);
            active.store(false, std::memory_order_release);
            if (!finalImg) return;

            switch (action) {
              case SelectionAction::Copy:
                if (CopyCGImageToPasteboard(finalImg)) {
                  capture::ShowCaptureToast("截图已复制到剪贴板");
                }
                break;
              case SelectionAction::Save: {
                std::string path = MakeTimestampPath(save_dir, "screenshot", "png");
                if (SaveCGImageToPng(finalImg, path)) {
                  capture::ShowCaptureToast("截图已保存", path, path);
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
                capture::ShowCaptureToast("已贴图置顶（双击或按 Esc 关闭，滚轮缩放）");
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

          CGImageRelease(screenShot);
          win.contentView = view;
          overlay_window = win;
          active.store(true, std::memory_order_release);
          [NSApp activateIgnoringOtherApps:YES];
          [win makeKeyAndOrderFront:nil];
          [win makeFirstResponder:view];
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
  impl_->RegisterHotkeys();
  LOG_INFO("CaptureToolkit initialized (save_dir={})", impl_->save_dir);
  return true;
}

void CaptureToolkit::Shutdown() {
  if (!impl_) return;
  impl_->UnregisterHotkeys();
  impl_->DismissSelectionOverlay();
  if (impl_->settings_window) {
    [impl_->settings_window close];
    impl_->settings_window = nil;
  }
  if (impl_->video_recorder && [impl_->video_recorder isRecording]) {
    [impl_->video_recorder stopRecording];
  }
  if (impl_->scroll_session && [impl_->scroll_session isActive]) {
    [impl_->scroll_session cancel];
  }
  impl_->active.store(false, std::memory_order_release);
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
  return impl_ && impl_->active.load(std::memory_order_acquire);
}

CaptureHotkeys CaptureToolkit::Hotkeys() const {
  return impl_ ? impl_->hotkey_config : CaptureHotkeys{};
}

bool CaptureToolkit::SetHotkeys(const CaptureHotkeys& hotkeys) {
  if (!impl_) return false;
  impl_->hotkey_config = hotkeys;
  SaveHotkeysToDisk(impl_->config_dir, impl_->hotkey_config);
  impl_->RegisterHotkeys();
  return true;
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

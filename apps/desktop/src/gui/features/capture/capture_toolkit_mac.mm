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
  NSString* ns = [NSString stringWithUTF8String:s.c_str()];
  return ns ? ns : @"";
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

// Captures a full display image via ScreenCaptureKit (macOS 14.0+).
// Callback runs on the main queue with a retained CGImageRef (or nullptr on error);
// caller must CGImageRelease it when non-null.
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

// Crop a screen-local AppKit rect (origin at bottom-left of screen.frame)
// from a CGImage captured at full screen resolution.
CGImageRef CropScreenCGImage(CGImageRef screen_img, NSScreen* screen,
                             NSRect local_rect) {
  if (!screen_img || !screen) return nullptr;
  const CGFloat img_w = static_cast<CGFloat>(CGImageGetWidth(screen_img));
  const CGFloat img_h = static_cast<CGFloat>(CGImageGetHeight(screen_img));
  const CGFloat scale_x = img_w / std::max<CGFloat>(1.0, screen.frame.size.width);
  const CGFloat scale_y = img_h / std::max<CGFloat>(1.0, screen.frame.size.height);

  // CGImage coordinates have top-left origin.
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
      provider,
      nullptr, false, kCGRenderingIntentDefault);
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

}  // namespace
}  // namespace crossdesk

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

- (BOOL)isRecording {
  return recording_;
}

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
    input.cropRect = NSRectToCGRect(localRect);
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
  if (y < NSMinY(screen.visibleFrame) + 12.0) {
    y = NSMaxY(globalRect) + 14.0;
  }
  if (y + h > NSMaxY(screen.visibleFrame) - 8.0) {
    y = NSMaxY(screen.visibleFrame) - h - 16.0;
  }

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

  NSButton* stopBtn = [NSButton buttonWithTitle:@"停止录制"
                                         target:self
                                         action:@selector(stopButtonClicked:)];
  stopBtn.bezelStyle = NSBezelStyleRounded;
  stopBtn.controlSize = NSControlSizeSmall;
  stopBtn.frame = NSMakeRect(w - 84, 9, 74, 24);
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

- (void)stopButtonClicked:(id)sender {
  (void)sender;
  [self stopRecording];
}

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
  if (!recording_) {
    [self dismissOverlays];
    return;
  }
  [self dismissOverlays];
  if (output_ && output_.isRecording) {
    [output_ stopRecording];
  }
  if (session_ && session_.isRunning) {
    [session_ stopRunning];
  }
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

- (BOOL)isActive {
  return active_;
}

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
  if (y < NSMinY(screen.visibleFrame) + 12.0) {
    y = NSMaxY(globalRect) + 14.0;
  }
  if (y + h > NSMaxY(screen.visibleFrame) - 8.0) {
    y = NSMaxY(screen.visibleFrame) - h - 16.0;
  }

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

  NSButton* copyBtn = [NSButton buttonWithTitle:@"复制长图"
                                         target:self
                                         action:@selector(copyClicked:)];
  copyBtn.bezelStyle = NSBezelStyleRounded;
  copyBtn.controlSize = NSControlSizeSmall;
  copyBtn.frame = NSMakeRect(228, 10, 68, 24);
  [bg addSubview:copyBtn];

  NSButton* saveBtn = [NSButton buttonWithTitle:@"保存长图"
                                         target:self
                                         action:@selector(saveClicked:)];
  saveBtn.bezelStyle = NSBezelStyleRounded;
  saveBtn.controlSize = NSControlSizeSmall;
  saveBtn.frame = NSMakeRect(302, 10, 68, 24);
  [bg addSubview:saveBtn];

  NSButton* cancelBtn = [NSButton buttonWithTitle:@"取消"
                                           target:self
                                           action:@selector(cancelClicked:)];
  cancelBtn.bezelStyle = NSBezelStyleRounded;
  cancelBtn.controlSize = NSControlSizeSmall;
  cancelBtn.frame = NSMakeRect(376, 10, 52, 24);
  [bg addSubview:cancelBtn];

  hudPanel_.contentView = bg;
  [hudPanel_ orderFrontRegardless];

  // Prepare reusable ScreenCaptureKit filter & sourceRect (display-local top-left points).
  const CGDirectDisplayID target_id = crossdesk::DisplayIDForScreen(screen);
  const CGFloat scale = screen.backingScaleFactor > 0 ? screen.backingScaleFactor : 2.0;
  const CGRect source_rect = CGRectMake(
      localRect.origin.x,
      screen.frame.size.height - (localRect.origin.y + localRect.size.height),
      localRect.size.width, localRect.size.height);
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
                                     if (d.displayID == target_id) {
                                       target = d;
                                       break;
                                     }
                                   }
                                   if (!target) target = content.displays.firstObject;
                                   if (!target) {
                                     [s cleanup];
                                     return;
                                   }
                                   s->scFilter_ = [[SCContentFilter alloc] initWithDisplay:target
                                                                          excludingWindows:@[]];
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
               if (!s) {
                 if (shot) CGImageRelease(shot);
                 return;
               }
               s->captureInFlight_ = NO;
               if (!s->active_ || !shot) {
                 if (shot) CGImageRelease(shot);
                 return;
               }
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

- (void)cancelClicked:(id)sender {
  (void)sender;
  [self cancel];
}

- (void)cancel {
  [self cleanup];
}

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
  const CGFloat h = 326.0;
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
        [NSTextField labelWithString:@"点击右侧按钮后按下新快捷键（Esc 取消，Delete 清除）"];
    tip.font = [NSFont systemFontOfSize:12.0];
    tip.textColor = [NSColor secondaryLabelColor];
    tip.frame = NSMakeRect(20, h - 34, w - 40, 18);
    [content addSubview:tip];

    const char* labels[5] = {
        "快速截图", "录制屏幕 / 停止录制", "滚动截长图",
        "截图提取文字 (OCR)", "截图直接翻译",
    };

    NSMutableArray<NSButton*>* btns = [NSMutableArray arrayWithCapacity:5];
    CGFloat row_y = h - 76;
    for (int i = 0; i < 5; ++i) {
      NSTextField* lbl = [NSTextField labelWithString:crossdesk::ToNS(labels[i])];
      lbl.font = [NSFont systemFontOfSize:13.0 weight:NSFontWeightMedium];
      lbl.frame = NSMakeRect(20, row_y + 4, 200, 20);
      [content addSubview:lbl];

      NSButton* btn = [NSButton buttonWithTitle:@""
                                         target:self
                                         action:@selector(recordButtonClicked:)];
      btn.bezelStyle = NSBezelStyleRounded;
      btn.tag = i;
      btn.frame = NSMakeRect(w - 196, row_y, 176, 28);
      [content addSubview:btn];
      [btns addObject:btn];
      row_y -= 42;
    }
    keyButtons_ = btns;
    [self refreshButtonTitles];

    NSButton* resetBtn = [NSButton buttonWithTitle:@"恢复默认"
                                            target:self
                                            action:@selector(resetDefaults:)];
    resetBtn.bezelStyle = NSBezelStyleRounded;
    resetBtn.frame = NSMakeRect(20, 16, 92, 28);
    [content addSubview:resetBtn];

    NSButton* cancelBtn = [NSButton buttonWithTitle:@"取消"
                                             target:self
                                             action:@selector(cancelClicked:)];
    cancelBtn.bezelStyle = NSBezelStyleRounded;
    cancelBtn.frame = NSMakeRect(w - 208, 16, 82, 28);
    [content addSubview:cancelBtn];

    NSButton* saveBtn = [NSButton buttonWithTitle:@"保存并生效"
                                           target:self
                                           action:@selector(saveClicked:)];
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
                                       if (!s || s->recordingIndex_ < 0 || !s.isKeyWindow) {
                                         return event;
                                       }
                                       if (event.keyCode == kVK_Escape) {
                                         s->recordingIndex_ = -1;
                                         [s refreshButtonTitles];
                                         return nil;
                                       }
                                       if (event.keyCode == kVK_Delete ||
                                           event.keyCode == kVK_ForwardDelete) {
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
  for (int i = 0; i < 5; ++i) {
    NSButton* btn = keyButtons_[i];
    if (i == recordingIndex_) {
      btn.title = @"请按下新快捷键...";
    } else {
      std::string display = crossdesk::FormatHotkeyDisplay([self specForIndex:i]);
      btn.title = crossdesk::ToNS(display);
    }
  }
}

- (void)recordButtonClicked:(id)sender {
  NSButton* btn = (NSButton*)sender;
  recordingIndex_ = static_cast<int>(btn.tag);
  [self refreshButtonTitles];
}

- (void)resetDefaults:(id)sender {
  (void)sender;
  draft_ = crossdesk::CaptureHotkeys{};
  recordingIndex_ = -1;
  [self refreshButtonTitles];
}

- (void)cancelClicked:(id)sender {
  (void)sender;
  [self close];
}

- (void)saveClicked:(id)sender {
  (void)sender;
  recordingIndex_ = -1;
  if (self.onApply) {
    self.onApply(draft_);
  }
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
// Interactive Fullscreen Selection Overlay + Floating Action Toolbar
// ============================================================================
enum class SelectionAction {
  Cancel,
  Copy,
  Save,
  Ocr,
  Translate,
  LongScreenshot,
  RecordVideo,
};

@interface YDSelectionOverlayView : NSView {
  CGImageRef screenImage_;
  crossdesk::CaptureMode mode_;
  BOOL isDragging_;
  BOOL hasSelection_;
  NSPoint dragStart_;
  NSPoint currentCursor_;
  NSRect selectionRect_;
  NSView* toolbar_;
}
@property(nonatomic, copy) void (^onAction)(SelectionAction action, NSRect localRect);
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
    isDragging_ = NO;
    hasSelection_ = NO;
    selectionRect_ = NSZeroRect;
    currentCursor_ = NSMakePoint(NSMidX(frame), NSMidY(frame));

    NSTrackingArea* area = [[NSTrackingArea alloc]
        initWithRect:self.bounds
             options:NSTrackingMouseMoved | NSTrackingActiveAlways | NSTrackingInVisibleRect
               owner:self
            userInfo:nil];
    [self addTrackingArea:area];
  }
  return self;
}

- (void)dealloc {
  if (screenImage_) {
    CGImageRelease(screenImage_);
    screenImage_ = nullptr;
  }
}

- (BOOL)acceptsFirstResponder {
  return YES;
}

- (NSString*)modeBannerText {
  switch (mode_) {
    case crossdesk::CaptureMode::Screenshot:
      return @"快速截图 · 拖拽框选区域 · Space 全屏 · Esc 取消";
    case crossdesk::CaptureMode::ScreenRecord:
      return @"录制视频 · 拖拽框选录制区域 · Space 全屏录制 · Esc 取消";
    case crossdesk::CaptureMode::LongScreenshot:
      return @"滚动截长图 · 拖拽框选可滚动区域 · Esc 取消";
    case crossdesk::CaptureMode::OcrExtract:
      return @"提取文字 (OCR) · 拖拽框选文字区域 · Esc 取消";
    case crossdesk::CaptureMode::Translate:
      return @"截图直接翻译 · 拖拽框选要翻译的区域 · Esc 取消";
  }
  return @"拖拽框选区域 · Esc 取消";
}

- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
  if (screenImage_) {
    CGContextDrawImage(ctx, NSRectToCGRect(self.bounds), screenImage_);
  }

  [[NSColor colorWithCalibratedWhite:0.0 alpha:0.42] setFill];
  if (hasSelection_ && selectionRect_.size.width > 1 && selectionRect_.size.height > 1) {
    NSBezierPath* scrim = [NSBezierPath bezierPathWithRect:self.bounds];
    [scrim appendBezierPathWithRect:selectionRect_];
    scrim.windingRule = NSWindingRuleEvenOdd;
    [scrim fill];

    NSBezierPath* border = [NSBezierPath bezierPathWithRect:selectionRect_];
    border.lineWidth = 2.0;
    [[NSColor colorWithCalibratedRed:0.23 green:0.51 blue:0.96 alpha:1.0] setStroke];
    [border stroke];

    const CGFloat hs = 6.0;
    const CGFloat xs[3] = {NSMinX(selectionRect_), NSMidX(selectionRect_), NSMaxX(selectionRect_)};
    const CGFloat ys[3] = {NSMinY(selectionRect_), NSMidY(selectionRect_), NSMaxY(selectionRect_)};
    for (int i = 0; i < 3; ++i) {
      for (int j = 0; j < 3; ++j) {
        if (i == 1 && j == 1) continue;
        NSRect hr = NSMakeRect(xs[i] - hs / 2.0, ys[j] - hs / 2.0, hs, hs);
        [[NSColor whiteColor] setFill];
        [[NSColor colorWithCalibratedRed:0.23 green:0.51 blue:0.96 alpha:1.0] setStroke];
        NSBezierPath* hp = [NSBezierPath bezierPathWithOvalInRect:hr];
        [hp fill];
        [hp stroke];
      }
    }

    NSString* dimText = [NSString stringWithFormat:@"%d × %d",
                                                   (int)std::round(selectionRect_.size.width),
                                                   (int)std::round(selectionRect_.size.height)];
    NSDictionary* dimAttrs = @{
      NSFontAttributeName : [NSFont monospacedDigitSystemFontOfSize:12.0 weight:NSFontWeightMedium],
      NSForegroundColorAttributeName : [NSColor whiteColor],
    };
    NSSize dimSize = [dimText sizeWithAttributes:dimAttrs];
    CGFloat bx = NSMinX(selectionRect_);
    CGFloat by = NSMaxY(selectionRect_) + 8.0;
    if (by + dimSize.height + 10.0 > NSMaxY(self.bounds)) {
      by = NSMaxY(selectionRect_) - dimSize.height - 12.0;
    }
    NSRect badgeRect = NSMakeRect(bx, by, dimSize.width + 16.0, dimSize.height + 8.0);
    [[NSColor colorWithCalibratedRed:0.10 green:0.12 blue:0.16 alpha:0.88] setFill];
    [[NSBezierPath bezierPathWithRoundedRect:badgeRect xRadius:6 yRadius:6] fill];
    [dimText drawAtPoint:NSMakePoint(bx + 8.0, by + 4.0) withAttributes:dimAttrs];
  } else {
    NSRectFillUsingOperation(self.bounds, NSCompositingOperationSourceOver);
  }

  if (!toolbar_) {
    NSString* hint = [self modeBannerText];
    NSDictionary* attrs = @{
      NSFontAttributeName : [NSFont systemFontOfSize:13.0 weight:NSFontWeightMedium],
      NSForegroundColorAttributeName : [NSColor whiteColor],
    };
    NSSize ts = [hint sizeWithAttributes:attrs];
    NSRect pill = NSMakeRect(NSMidX(self.bounds) - (ts.width + 32.0) / 2.0,
                             NSMaxY(self.bounds) - 58.0, ts.width + 32.0, 34.0);
    [[NSColor colorWithCalibratedRed:0.10 green:0.12 blue:0.16 alpha:0.90] setFill];
    [[NSBezierPath bezierPathWithRoundedRect:pill xRadius:17 yRadius:17] fill];
    [hint drawAtPoint:NSMakePoint(pill.origin.x + 16.0, pill.origin.y + 8.0) withAttributes:attrs];
  }

  if (screenImage_ && !toolbar_) {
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

      [[NSColor colorWithCalibratedRed:0.23 green:0.51 blue:0.96 alpha:0.9] setStroke];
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

- (void)hideToolbar {
  if (toolbar_) {
    [toolbar_ removeFromSuperview];
    toolbar_ = nil;
  }
}

- (void)showToolbar {
  [self hideToolbar];
  struct BtnSpec {
    NSString* title;
    SEL action;
    CGFloat width;
  };
  const BtnSpec specs[] = {
      {@"复制", @selector(actCopy:), 54},
      {@"保存", @selector(actSave:), 54},
      {@"提取文字", @selector(actOcr:), 72},
      {@"翻译", @selector(actTranslate:), 54},
      {@"截长图", @selector(actLongShot:), 64},
      {@"录屏", @selector(actRecord:), 54},
      {@"取消", @selector(actCancel:), 54},
  };

  const CGFloat pad = 8.0;
  const CGFloat gap = 6.0;
  CGFloat total_w = pad * 2.0;
  for (const auto& s : specs) total_w += s.width + gap;
  total_w -= gap;
  const CGFloat h = 38.0;

  CGFloat x = std::clamp<CGFloat>(NSMaxX(selectionRect_) - total_w,
                                  12.0, self.bounds.size.width - total_w - 12.0);
  CGFloat y = NSMinY(selectionRect_) - h - 10.0;
  if (y < 12.0) {
    y = NSMaxY(selectionRect_) + 10.0;
  }
  if (y + h > self.bounds.size.height - 12.0) {
    y = NSMinY(selectionRect_) + 12.0;
  }

  NSView* bar = [[NSView alloc] initWithFrame:NSMakeRect(x, y, total_w, h)];
  bar.wantsLayer = YES;
  bar.layer.backgroundColor =
      [[NSColor colorWithCalibratedRed:0.10 green:0.12 blue:0.16 alpha:0.95] CGColor];
  bar.layer.cornerRadius = 10.0;
  bar.layer.borderWidth = 1.0;
  bar.layer.borderColor = [[NSColor colorWithWhite:1.0 alpha:0.16] CGColor];

  CGFloat cx = pad;
  for (const auto& s : specs) {
    NSButton* btn = [NSButton buttonWithTitle:s.title target:self action:s.action];
    btn.bezelStyle = NSBezelStyleRounded;
    btn.controlSize = NSControlSizeSmall;
    btn.frame = NSMakeRect(cx, 7.0, s.width, 24.0);
    [bar addSubview:btn];
    cx += s.width + gap;
  }

  toolbar_ = bar;
  [self addSubview:toolbar_];
}

- (void)emitAction:(SelectionAction)action {
  if (self.onAction) {
    auto cb = self.onAction;
    self.onAction = nil;
    cb(action, selectionRect_);
  }
}

- (void)actCopy:(id)sender { (void)sender; [self emitAction:SelectionAction::Copy]; }
- (void)actSave:(id)sender { (void)sender; [self emitAction:SelectionAction::Save]; }
- (void)actOcr:(id)sender { (void)sender; [self emitAction:SelectionAction::Ocr]; }
- (void)actTranslate:(id)sender { (void)sender; [self emitAction:SelectionAction::Translate]; }
- (void)actLongShot:(id)sender { (void)sender; [self emitAction:SelectionAction::LongScreenshot]; }
- (void)actRecord:(id)sender { (void)sender; [self emitAction:SelectionAction::RecordVideo]; }
- (void)actCancel:(id)sender { (void)sender; [self emitAction:SelectionAction::Cancel]; }

- (void)mouseMoved:(NSEvent*)event {
  currentCursor_ = [self convertPoint:event.locationInWindow fromView:nil];
  if (!toolbar_) {
    [self setNeedsDisplay:YES];
  }
}

- (void)mouseDown:(NSEvent*)event {
  NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
  if (toolbar_ && NSPointInRect(pt, toolbar_.frame)) {
    [super mouseDown:event];
    return;
  }
  [self hideToolbar];
  isDragging_ = YES;
  hasSelection_ = YES;
  dragStart_ = pt;
  currentCursor_ = pt;
  selectionRect_ = NSMakeRect(pt.x, pt.y, 0, 0);
  [self setNeedsDisplay:YES];
}

- (void)mouseDragged:(NSEvent*)event {
  if (!isDragging_) return;
  NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
  currentCursor_ = pt;
  CGFloat x = std::min(dragStart_.x, pt.x);
  CGFloat y = std::min(dragStart_.y, pt.y);
  CGFloat w = std::abs(pt.x - dragStart_.x);
  CGFloat h = std::abs(pt.y - dragStart_.y);
  selectionRect_ = NSIntersectionRect(self.bounds, NSMakeRect(x, y, w, h));
  [self setNeedsDisplay:YES];
}

- (void)mouseUp:(NSEvent*)event {
  (void)event;
  if (!isDragging_) return;
  isDragging_ = NO;
  if (selectionRect_.size.width < 10.0 || selectionRect_.size.height < 10.0) {
    hasSelection_ = NO;
    selectionRect_ = NSZeroRect;
    [self setNeedsDisplay:YES];
    return;
  }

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
      [self showToolbar];
      [self setNeedsDisplay:YES];
      return;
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
      [self showToolbar];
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
      switch (id) {
        case 1: self->Trigger(CaptureMode::Screenshot); break;
        case 2: self->ToggleRecording(); break;
        case 3: self->Trigger(CaptureMode::LongScreenshot); break;
        case 4: self->Trigger(CaptureMode::OcrExtract); break;
        case 5: self->Trigger(CaptureMode::Translate); break;
        default: break;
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

    const std::pair<uint32_t, std::string> bindings[] = {
        {1, hotkey_config.screenshot},
        {2, hotkey_config.screen_record},
        {3, hotkey_config.long_screenshot},
        {4, hotkey_config.ocr_extract},
        {5, hotkey_config.translate},
    };
    for (const auto& [id, spec_str] : bindings) {
      UInt32 keycode = 0;
      UInt32 mods = 0;
      if (!ParseHotkeySpec(spec_str, keycode, mods)) continue;
      EventHotKeyID hk_id{};
      hk_id.signature = 'YDCK';
      hk_id.id = id;
      EventHotKeyRef ref = nullptr;
      if (RegisterEventHotKey(keycode, mods, hk_id,
                              GetApplicationEventTarget(), 0, &ref) == noErr &&
          ref) {
        hotkeys.push_back(ref);
      } else {
        LOG_WARN("CaptureToolkit: failed to register hotkey '{}' (id={})", spec_str, id);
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
          view.onAction = ^(SelectionAction action, NSRect localRect) {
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

            CGImageRef cropped = CropScreenCGImage(screenShot, screen, localRect);
            CGImageRelease(screenShot);
            active.store(false, std::memory_order_release);
            if (!cropped) return;

            switch (action) {
              case SelectionAction::Copy:
                if (CopyCGImageToPasteboard(cropped)) {
                  capture::ShowCaptureToast("截图已复制到剪贴板");
                }
                break;
              case SelectionAction::Save: {
                std::string path = MakeTimestampPath(save_dir, "screenshot", "png");
                if (SaveCGImageToPng(cropped, path)) {
                  capture::ShowCaptureToast("截图已保存", path, path);
                }
                break;
              }
              case SelectionAction::Ocr:
                capture::ShowOcrResultWindow(cropped, save_dir);
                break;
              case SelectionAction::Translate:
                capture::ShowTranslateResultWindow(cropped, save_dir);
                break;
              default:
                break;
            }
            CGImageRelease(cropped);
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

/*
 * @Author: DI JUNKUN
 * @Date: 2025-12-18
 * Copyright (c) 2025 by DI JUNKUN, All Rights Reserved.
 */

#include "clipboard.h"

#include <AppKit/AppKit.h>
#include <CoreFoundation/CoreFoundation.h>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <string>

#include "platform/clipboard_backend.h"
#include "rd_log.h"

namespace crossdesk {

static CFRunLoopRef g_monitor_runloop = nullptr;
static NSString* const kYunDeskRemoteType = @"com.yundesk.clipboard.remote";

std::string Clipboard::GetText() {
  @autoreleasepool {
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    NSString* string = [pasteboard stringForType:NSPasteboardTypeString];
    if (string == nil) {
      return "";
    }
    return std::string([string UTF8String]);
  }
}

bool Clipboard::SetText(const std::string& text) {
  @autoreleasepool {
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    [pasteboard clearContents];
    NSString* string = [NSString stringWithUTF8String:text.c_str()];
    if (string == nil) {
      LOG_ERROR("Clipboard::SetText: failed to create NSString");
      return false;
    }
    BOOL success = [pasteboard setString:string forType:NSPasteboardTypeString];
    return success == YES;
  }
}

bool Clipboard::HasText() {
  @autoreleasepool {
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    NSArray* types = [pasteboard types];
    return [types containsObject:NSPasteboardTypeString];
  }
}

bool Clipboard::HasImage() {
  @autoreleasepool {
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    return [pasteboard availableTypeFromArray:@[
        NSPasteboardTypePNG, NSPasteboardTypeTIFF, @"public.jpeg"]] != nil;
  }
}

bool Clipboard::IsRemoteWrite() {
  @autoreleasepool {
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    return [[pasteboard types] containsObject:kYunDeskRemoteType] == YES;
  }
}

static bool IsImagePlaceholderText(NSString* str) {
  if (!str) return true;
  NSString* trimmed = [str stringByTrimmingCharactersInSet:
      [NSCharacterSet whitespaceAndNewlineCharacterSet]];
  if (trimmed.length == 0) return true;
  // Strip U+FFFC (Object Replacement Character) used by Cocoa/WeChat/QQ for inline images.
  NSString* without_obj = [trimmed stringByReplacingOccurrencesOfString:@"\uFFFC" withString:@""];
  without_obj = [without_obj stringByTrimmingCharactersInSet:
      [NSCharacterSet whitespaceAndNewlineCharacterSet]];
  if (without_obj.length == 0) return true;
  static NSArray<NSString*>* placeholders = nil;
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    placeholders = @[
      @"[图片]", @"[Image]", @"[image]", @"[图片消息]",
      @"[动画表情]", @"[表情]", @"[Sticker]", @"[Photo]", @"[截图]"
    ];
  });
  return [placeholders containsObject:without_obj];
}

std::string Clipboard::GetImagePngBase64(size_t max_raw_bytes) {
  @autoreleasepool {
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    NSArray* types = [pasteboard types];
    NSString* img_type = [pasteboard availableTypeFromArray:@[
        NSPasteboardTypePNG, NSPasteboardTypeTIFF, @"public.jpeg"]];
    if (!img_type) return "";
    // Prefer text when rich-text apps (Excel, Word, Pages) put real text ahead
    // of a preview image, but NEVER let chat-app placeholders like "[图片]" or
    // U+FFFC shadow the actual image data on the pasteboard.
    const NSUInteger text_idx = [types indexOfObject:NSPasteboardTypeString];
    const NSUInteger img_idx = [types indexOfObject:img_type];
    if (text_idx != NSNotFound && img_idx != NSNotFound && text_idx < img_idx) {
      NSString* text = [pasteboard stringForType:NSPasteboardTypeString];
      if (!IsImagePlaceholderText(text)) {
        return "";
      }
    }
    NSData* data = [pasteboard dataForType:NSPasteboardTypePNG];
    if (!data) {
      NSData* tiff = [pasteboard dataForType:NSPasteboardTypeTIFF];
      if (tiff) {
        NSBitmapImageRep* rep = [NSBitmapImageRep imageRepWithData:tiff];
        if (rep) {
          data = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        }
      }
    }
    if (!data) {
      NSData* jpg = [pasteboard dataForType:@"public.jpeg"];
      if (jpg) {
        NSBitmapImageRep* rep = [NSBitmapImageRep imageRepWithData:jpg];
        if (rep) {
          data = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        }
      }
    }
    if (!data || data.length == 0) return "";
    if (data.length > max_raw_bytes) {
      NSBitmapImageRep* rep = [NSBitmapImageRep imageRepWithData:data];
      if (rep) {
        NSData* jpg = [rep representationUsingType:NSBitmapImageFileTypeJPEG
                                        properties:@{NSImageCompressionFactor: @0.82}];
        if (jpg && jpg.length > max_raw_bytes) {
          jpg = [rep representationUsingType:NSBitmapImageFileTypeJPEG
                                  properties:@{NSImageCompressionFactor: @0.60}];
        }
        if (jpg && jpg.length > max_raw_bytes) {
          // Progressively downscale 5K/6K Retina screenshots so they fit within budget.
          NSImage* src = [[NSImage alloc] initWithData:data];
          NSInteger w = rep.pixelsWide;
          NSInteger h = rep.pixelsHigh;
          for (int pass = 0; src && jpg && jpg.length > max_raw_bytes && pass < 4; ++pass) {
            w = std::max<NSInteger>(1, w * 7 / 10);
            h = std::max<NSInteger>(1, h * 7 / 10);
            NSBitmapImageRep* scaled = [[NSBitmapImageRep alloc]
                initWithBitmapDataPlanes:nil pixelsWide:w pixelsHigh:h
                           bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES
                                isPlanar:NO colorSpaceName:NSCalibratedRGBColorSpace
                             bytesPerRow:0 bitsPerPixel:0];
            if (!scaled) break;
            [NSGraphicsContext saveGraphicsState];
            [NSGraphicsContext setCurrentContext:
                [NSGraphicsContext graphicsContextWithBitmapImageRep:scaled]];
            [src drawInRect:NSMakeRect(0, 0, w, h)
                   fromRect:NSZeroRect
                  operation:NSCompositingOperationCopy
                   fraction:1.0];
            [NSGraphicsContext restoreGraphicsState];
            jpg = [scaled representationUsingType:NSBitmapImageFileTypeJPEG
                                       properties:@{NSImageCompressionFactor: @0.75}];
          }
        }
        if (jpg && jpg.length > 0) data = jpg;
      }
    }
    if (!data || data.length == 0 || data.length > max_raw_bytes) return "";
    NSString* b64 = [data base64EncodedStringWithOptions:0];
    return b64 && b64.UTF8String ? std::string(b64.UTF8String) : "";
  }
}

bool Clipboard::SetImagePngBase64(const std::string& base64) {
  @autoreleasepool {
    if (base64.empty()) return false;
    NSString* b64 = [NSString stringWithUTF8String:base64.c_str()];
    if (!b64) return false;
    NSData* data = [[NSData alloc] initWithBase64EncodedString:b64 options:0];
    if (!data || data.length < 4) return false;
    const uint8_t* bytes = static_cast<const uint8_t*>(data.bytes);
    const bool is_png = (bytes[0] == 0x89 && bytes[1] == 0x50 &&
                         bytes[2] == 0x4E && bytes[3] == 0x47);
    NSData* png_data = is_png ? data : nil;
    NSBitmapImageRep* rep = [NSBitmapImageRep imageRepWithData:data];
    if (!png_data && rep) {
      png_data = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    }

    // Materialize a real .png file in /tmp/yundesk_clipboard so SetImageFile
    // publishes FileURL + PNG + TIFF simultaneously — accepted by 100% of chat
    // boxes (WeChat, Feishu, Antigravity, Cursor, browsers, and Finder).
    NSData* file_payload = png_data ?: data;
    const char* ext = png_data ? ".png" : ".jpg";
    std::error_code ec;
    const auto dir = std::filesystem::temp_directory_path(ec) / "yundesk_clipboard";
    if (!ec) {
      std::filesystem::create_directories(dir, ec);
      static std::mutex sweep_mutex;
      static std::chrono::steady_clock::time_point last_sweep{};
      {
        std::lock_guard lock(sweep_mutex);
        const auto now = std::chrono::steady_clock::now();
        if (last_sweep.time_since_epoch().count() == 0 ||
            (now - last_sweep) >= std::chrono::minutes(10)) {
          last_sweep = now;
          std::error_code it_ec;
          const auto cutoff = std::filesystem::file_time_type::clock::now() - std::chrono::hours(6);
          for (const auto& entry : std::filesystem::directory_iterator(dir, it_ec)) {
            std::error_code st_ec;
            if (entry.is_regular_file(st_ec)) {
              const auto mt = entry.last_write_time(st_ec);
              if (!st_ec && mt < cutoff) std::filesystem::remove(entry.path(), st_ec);
            }
          }
        }
      }
      static std::atomic<uint64_t> seq{0};
      const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::system_clock::now().time_since_epoch()).count();
      const auto file_path = dir / ("screenshot_" + std::to_string(ms) + "_" +
                                    std::to_string(++seq) + ext);
      NSString* ns_out = [NSString stringWithUTF8String:file_path.string().c_str()];
      if (ns_out && [file_payload writeToFile:ns_out atomically:YES]) {
        if (SetImageFile(file_path.string())) return true;
      }
    }

    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    [pasteboard clearContents];
    NSPasteboardItem* item = [[NSPasteboardItem alloc] init];
    [item setString:@"1" forType:kYunDeskRemoteType];
    if (png_data) {
      [item setData:png_data forType:NSPasteboardTypePNG];
    }
    if (rep) {
      if (NSData* tiff = [rep TIFFRepresentation]) {
        [item setData:tiff forType:NSPasteboardTypeTIFF];
      }
    }
    if ([item types].count > 1) {
      return [pasteboard writeObjects:@[item]] == YES;
    }
    NSImage* img = [[NSImage alloc] initWithData:data];
    if (!img) return false;
    if (NSData* tiff = [img TIFFRepresentation]) {
      [item setData:tiff forType:NSPasteboardTypeTIFF];
      return [pasteboard writeObjects:@[item]] == YES;
    }
    return false;
  }
}

bool Clipboard::SetImageFile(const std::string& path) {
  @autoreleasepool {
    if (path.empty()) return false;
    NSString* ns_path = [NSString stringWithUTF8String:path.c_str()];
    if (!ns_path) return false;
    NSURL* url = [NSURL fileURLWithPath:ns_path];
    if (!url) return false;
    NSData* raw = [NSData dataWithContentsOfURL:url];
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    [pasteboard clearContents];
    // Publish FileURL + PNG + TIFF + remote marker simultaneously so every app
    // accepts Cmd+V while our own monitor never echoes it back as a local copy.
    NSPasteboardItem* item = [[NSPasteboardItem alloc] init];
    [item setString:@"1" forType:kYunDeskRemoteType];
    [item setString:url.absoluteString forType:NSPasteboardTypeFileURL];
    if (raw && raw.length >= 4) {
      const uint8_t* bytes = static_cast<const uint8_t*>(raw.bytes);
      const bool is_png = (bytes[0] == 0x89 && bytes[1] == 0x50 &&
                           bytes[2] == 0x4E && bytes[3] == 0x47);
      NSBitmapImageRep* rep = [NSBitmapImageRep imageRepWithData:raw];
      if (is_png) {
        [item setData:raw forType:NSPasteboardTypePNG];
      } else if (rep) {
        if (NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}]) {
          [item setData:png forType:NSPasteboardTypePNG];
        }
      }
      if (rep) {
        if (NSData* tiff = [rep TIFFRepresentation]) {
          [item setData:tiff forType:NSPasteboardTypeTIFF];
        }
      }
    }
    return [pasteboard writeObjects:@[item]] == YES;
  }
}

std::optional<std::vector<std::string>> Clipboard::GetFiles() {
  @autoreleasepool {
    NSArray* urls = [[NSPasteboard generalPasteboard]
        readObjectsForClasses:@[[NSURL class]]
        options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}];
    std::vector<std::string> paths;
    if (urls.count > 128) return std::nullopt;
    for (NSURL* url in urls) {
      if (url.fileURL && url.path.UTF8String) paths.emplace_back(url.path.UTF8String);
    }
    return paths;
  }
}

uint64_t Clipboard::ChangeCount() {
  @autoreleasepool { return [[NSPasteboard generalPasteboard] changeCount]; }
}

bool Clipboard::SetFiles(const std::vector<std::string>& paths) {
  @autoreleasepool {
    if (paths.empty()) return false;
    NSMutableArray* urls = [NSMutableArray arrayWithCapacity:paths.size()];
    for (const auto& path : paths) {
      NSString* value = [NSString stringWithUTF8String:path.c_str()];
      if (!value || !value.isAbsolutePath) return false;
      [urls addObject:[NSURL fileURLWithPath:value]];
    }
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    [pasteboard clearContents];
    const BOOL ok = [pasteboard writeObjects:urls];
    if (ok) {
      [pasteboard addTypes:@[kYunDeskRemoteType] owner:nil];
      [pasteboard setString:@"1" forType:kYunDeskRemoteType];
    }
    return ok == YES;
  }
}

namespace platform {

void RunClipboardMonitor(int) {
  @autoreleasepool {
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];

    // Store RunLoop reference for waking up
    NSRunLoop* runLoop = [NSRunLoop currentRunLoop];
    g_monitor_runloop = [runLoop getCFRunLoop];
    if (g_monitor_runloop) {
      CFRetain(g_monitor_runloop);
    }

    // Track changeCount to detect clipboard changes
    // Use __block to allow modification inside the block
    __block NSInteger lastChangeCount = [pasteboard changeCount];

    LOG_INFO("Clipboard event monitoring started (macOS)");

    // Use a timer to periodically check changeCount
    // This is more reliable than NSPasteboardDidChangeNotification which may not be available
    NSTimer* timer =
        [NSTimer scheduledTimerWithTimeInterval:0.1
                                        repeats:YES
                                          block:^(NSTimer* timer) {
                                            if (!ClipboardMonitoring()) {
                                              [timer invalidate];
                                              return;
                                            }
                                            NSInteger currentChangeCount = [pasteboard changeCount];
                                            if (currentChangeCount != lastChangeCount) {
                                              lastChangeCount = currentChangeCount;
                                              HandleClipboardChange();
                                            }
                                          }];

    while (ClipboardMonitoring()) {
      @autoreleasepool {
        NSDate* date = [NSDate dateWithTimeIntervalSinceNow:0.1];
        [runLoop runMode:NSDefaultRunLoopMode beforeDate:date];
      }
    }

    // Cleanup
    [timer invalidate];
    if (g_monitor_runloop) {
      CFRelease(g_monitor_runloop);
      g_monitor_runloop = nullptr;
    }
  }
}

void WakeClipboardMonitor() {
  // Wake up the RunLoop immediately so it can observe monitoring shutdown.
  // This ensures the RunLoop exits promptly instead of waiting up to 0.1 seconds
  if (g_monitor_runloop) {
    CFRunLoopWakeUp(g_monitor_runloop);
  }
}

}  // namespace platform
}  // namespace crossdesk

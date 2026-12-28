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
#include "platform/macos/input/mac_pasteboard_types.h"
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
    NSArray* types = [pasteboard types];
    return [types containsObject:kYunDeskRemoteType] ||
           [types containsObject:@(kMacPasteboardTypedTextType)];
  }
}

bool Clipboard::IsRestored() {
  @autoreleasepool {
    return [[[NSPasteboard generalPasteboard] types]
               containsObject:@(kMacPasteboardRestoredType)] == YES;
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
  static NSArray<NSString*>* metadata_prefixes = nil;
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    placeholders = @[
      @"[图片]", @"[Image]", @"[image]", @"[图片消息]",
      @"[动画表情]", @"[表情]", @"[Sticker]", @"[Photo]", @"[截图]"
    ];
    metadata_prefixes = @[
      @"\x01YUNDESK_IMG_PNG:", @"YUNDESK_IMG_PNG:", @"data:image/",
      @"<img", @"<IMG", @"<meta", @"file:///", @"/var/folders/",
      @"/private/var/folders/", @"/tmp/yundesk_clipboard/",
      @"iVBORw0KGgo", @"/9j/4AAQ"
    ];
  });
  if ([placeholders containsObject:without_obj]) return true;
  for (NSString* prefix in metadata_prefixes) {
    if ([without_obj hasPrefix:prefix]) return true;
  }
  return false;
}

// Safari and Firefox put the address of a copied picture ahead of the picture.
// A document that contains an address has neither a URL nor a lone <img> beside it.
static bool IsPictureAddress(NSPasteboard* pasteboard, NSString* text) {
  NSString* address = [text stringByTrimmingCharactersInSet:
      [NSCharacterSet whitespaceAndNewlineCharacterSet]];
  if ([address rangeOfCharacterFromSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]].length)
    return false;
  NSString* scheme = [address componentsSeparatedByString:@":"].firstObject.lowercaseString;
  if (![@[ @"http", @"https", @"blob", @"file" ] containsObject:scheme]) return false;
  if ([pasteboard availableTypeFromArray:@[ @"public.url" ]]) return true;
  NSString* html = [pasteboard stringForType:NSPasteboardTypeHTML];
  if (!html) return false;
  static NSRegularExpression* const lone_picture = [NSRegularExpression
      regularExpressionWithPattern:@"^\\s*(<(!--|/?html|/?head|/?body|meta)[^>]*>\\s*)*<img\\b[^>]*>"
                                   @"\\s*(<(!--|/?html|/?head|/?body)[^>]*>\\s*)*$"
                           options:NSRegularExpressionCaseInsensitive
                             error:nil];
  return [lone_picture firstMatchInString:html options:0
                                    range:NSMakeRange(0, html.length)] != nil;
}

static bool PrefersImage(NSPasteboard* pasteboard) {
  NSArray* types = [pasteboard types];
  NSString* img_type = [pasteboard availableTypeFromArray:@[
      NSPasteboardTypePNG, NSPasteboardTypeTIFF, @"public.jpeg"]];
  if (!img_type) return false;
  // Prefer text when rich-text apps (Excel, Word, Pages) put real text ahead
  // of a preview image, but NEVER let chat-app placeholders like "[图片]" or
  // U+FFFC shadow the actual image data on the pasteboard.
  const NSUInteger text_idx = [types indexOfObject:NSPasteboardTypeString];
  const NSUInteger img_idx = [types indexOfObject:img_type];
  if (text_idx != NSNotFound && img_idx != NSNotFound && text_idx < img_idx) {
    NSString* text = [pasteboard stringForType:NSPasteboardTypeString];
    return IsImagePlaceholderText(text) || IsPictureAddress(pasteboard, text);
  }
  return true;
}

bool Clipboard::PrefersMedia() {
  @autoreleasepool {
    // Finder puts the file name beside a copied file.
    const auto files = GetFiles();
    return !files || !files->empty() || PrefersImage([NSPasteboard generalPasteboard]);
  }
}

bool Clipboard::IsSensitive() {
  @autoreleasepool {
    // See nspasteboard.org.
    return [[NSPasteboard generalPasteboard] availableTypeFromArray:@[
               @"org.nspasteboard.ConcealedType", @"org.nspasteboard.TransientType",
               @"org.nspasteboard.AutoGeneratedType", @"com.agilebits.onepassword"
           ]] != nil;
  }
}

std::optional<Clipboard::ImageData> Clipboard::GetImage() {
  @autoreleasepool {
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    if (!PrefersImage(pasteboard)) return std::nullopt;
    // Every bitmap is also offered as TIFF, by the system if not by the
    // application, so that comes last.
    static NSArray<NSArray<NSString*>*>* const formats = @[
      @[ @"com.compuserve.gif", @"image/gif" ], @[ @"public.heic", @"image/heic" ],
      @[ @"org.webmproject.webp", @"image/webp" ], @[ NSPasteboardTypePNG, @"image/png" ],
      @[ @"public.jpeg", @"image/jpeg" ], @[ NSPasteboardTypeTIFF, @"image/tiff" ]
    ];
    for (NSArray<NSString*>* format in formats) {
      if (![pasteboard availableTypeFromArray:@[ format[0] ]]) continue;
      NSData* data = [pasteboard dataForType:format[0]];
      if (!data.length) continue;
      return ImageData{std::string(static_cast<const char*>(data.bytes), data.length),
                       format[1].UTF8String};
    }
    return std::nullopt;
  }
}

std::string Clipboard::GetImagePngBase64(size_t max_raw_bytes) {
  @autoreleasepool {
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    if (!PrefersImage(pasteboard)) return "";
    NSData* data = [pasteboard dataForType:NSPasteboardTypePNG];
    if (!data) {
      // Preserve original JPEG bytes directly without re-encoding to PNG.
      NSData* jpg = [pasteboard dataForType:@"public.jpeg"];
      if (jpg && jpg.length > 0) {
        data = jpg;
      }
    }
    if (!data) {
      NSData* tiff = [pasteboard dataForType:NSPasteboardTypeTIFF];
      if (tiff) {
        NSBitmapImageRep* rep = [NSBitmapImageRep imageRepWithData:tiff];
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
    const bool is_jpg = (bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF);
    NSData* png_data = is_png ? data : nil;
    NSBitmapImageRep* rep = [NSBitmapImageRep imageRepWithData:data];
    if (!png_data && rep) {
      png_data = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    }

    // Publish pure bitmap types (PNG + TIFF, matching native macOS screenshots)
    // WITHOUT NSPasteboardTypeFileURL so terminals, IDEs, and dual-mode chat
    // boxes never paste a temp /var/folders/... path string instead of the image!
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    [pasteboard clearContents];
    NSPasteboardItem* item = [[NSPasteboardItem alloc] init];
    [item setString:@"1" forType:kYunDeskRemoteType];
    if (png_data) {
      [item setData:png_data forType:NSPasteboardTypePNG];
    }
    if (is_jpg) {
      [item setData:data forType:@"public.jpeg"];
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
    // Publish PNG + TIFF BEFORE FileURL so image-capable editors/chat apps
    // always prefer the rendered image while Finder/Explorer file paste still works.
    NSPasteboardItem* item = [[NSPasteboardItem alloc] init];
    [item setString:@"1" forType:kYunDeskRemoteType];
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
    [item setString:url.absoluteString forType:NSPasteboardTypeFileURL];
    return [pasteboard writeObjects:@[item]] == YES;
  }
}

std::optional<std::vector<std::string>> Clipboard::GetFiles(size_t limit) {
  @autoreleasepool {
    NSArray* urls = [[NSPasteboard generalPasteboard]
        readObjectsForClasses:@[[NSURL class]]
        options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}];
    std::vector<std::string> paths;
    if (urls.count > limit) return std::nullopt;
    for (NSURL* url in urls) {
      if (url.fileURL && url.path.UTF8String) paths.emplace_back(url.path.UTF8String);
    }
    return paths;
  }
}

const char* Clipboard::ReadAccess() {
  if (@available(macOS 15.4, *)) {
    switch ([NSPasteboard generalPasteboard].accessBehavior) {
      case NSPasteboardAccessBehaviorDefault: return "default";
      case NSPasteboardAccessBehaviorAsk: return "ask";
      case NSPasteboardAccessBehaviorAlwaysAllow: return "allowed";
      case NSPasteboardAccessBehaviorAlwaysDeny: return "denied";
    }
  }
  return "unknown";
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

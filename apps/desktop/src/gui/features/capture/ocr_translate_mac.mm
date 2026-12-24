#include "features/capture/ocr_translate_mac.h"

#if defined(__APPLE__)

#import <Cocoa/Cocoa.h>
#import <Vision/Vision.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <sstream>

#include "features/capture/capture_paths.h"
#include "features/capture/capture_style_mac.h"
#include "filesystem_utf8.h"
#include "rd_log.h"

namespace crossdesk {
namespace capture {

namespace {

NSString* ToNSString(const std::string& s) {
  if (s.empty()) return @"";
  NSString* ns = [[NSString alloc] initWithBytes:s.data()
                                          length:s.size()
                                        encoding:NSUTF8StringEncoding];
  return ns ? ns : @"";
}

std::string FromNSString(NSString* ns) {
  if (!ns) return {};
  const char* utf8 = [ns UTF8String];
  return utf8 ? std::string(utf8) : std::string();
}

bool SaveNSImageToPng(NSImage* image, const std::string& path) {
  if (!image || path.empty()) return false;
  CGImageRef cg = [image CGImageForProposedRect:nil context:nil hints:nil];
  if (!cg) return false;
  NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:cg];
  NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
  if (!png) return false;
  std::error_code ec;
  auto fs_path = PathFromUtf8(path);
  std::filesystem::create_directories(fs_path.parent_path(), ec);
  return [png writeToFile:ToNSString(path) atomically:YES];
}

void CopyTextToPasteboard(const std::string& text) {
  NSPasteboard* pb = [NSPasteboard generalPasteboard];
  [pb clearContents];
  [pb setString:ToNSString(text) forType:NSPasteboardTypeString];
}

void CopyImageToPasteboard(NSImage* image) {
  if (!image) return;
  NSPasteboard* pb = [NSPasteboard generalPasteboard];
  [pb clearContents];
  [pb writeObjects:@[ image ]];
}

// Render the original screenshot with clean frosted boxes and translated text
// painted directly over each OCR bounding box.
NSImage* RenderTranslatedOverlayImage(
    CGImageRef source, const std::vector<OcrBlock>& blocks,
    const std::vector<std::string>& translated_blocks) {
  if (!source) return nil;
  const size_t w = CGImageGetWidth(source);
  const size_t h = CGImageGetHeight(source);
  if (w == 0 || h == 0) return nil;

  NSBitmapImageRep* rep = [[NSBitmapImageRep alloc]
      initWithBitmapDataPlanes:nullptr
                    pixelsWide:static_cast<NSInteger>(w)
                    pixelsHigh:static_cast<NSInteger>(h)
                 bitsPerSample:8
               samplesPerPixel:4
                      hasAlpha:YES
                      isPlanar:NO
                colorSpaceName:NSCalibratedRGBColorSpace
                   bytesPerRow:0
                  bitsPerPixel:0];
  if (!rep) return nil;

  [NSGraphicsContext saveGraphicsState];
  NSGraphicsContext* ctx = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
  [NSGraphicsContext setCurrentContext:ctx];

  CGContextRef cg_ctx = [ctx CGContext];
  CGContextDrawImage(cg_ctx, CGRectMake(0, 0, w, h), source);

  const size_t count = std::min(blocks.size(), translated_blocks.size());
  for (size_t i = 0; i < count; ++i) {
    const auto& b = blocks[i];
    const auto& tr = translated_blocks[i];
    if (tr.empty()) continue;

    // Convert normalized top-left coordinates to bottom-left pixel coordinates.
    const CGFloat pad = std::max<CGFloat>(3.0, std::round(b.h * h * 0.12));
    CGFloat rx = std::max<CGFloat>(0.0, b.x * w - pad);
    CGFloat ry = std::max<CGFloat>(0.0, (1.0 - b.y - b.h) * h - pad);
    CGFloat rw = std::min<CGFloat>(w - rx, b.w * w + pad * 2.0);
    CGFloat rh = std::min<CGFloat>(h - ry, b.h * h + pad * 2.0);
    CGRect box = CGRectMake(rx, ry, rw, rh);

    // Draw clean translucent dark-slate pill so white translated text is crisp.
    NSBezierPath* pill = [NSBezierPath bezierPathWithRoundedRect:box xRadius:4.0 yRadius:4.0];
    [[NSColor colorWithCalibratedRed:0.09 green:0.11 blue:0.16 alpha:0.88] setFill];
    [pill fill];

    // Pick font size that fits height & width cleanly.
    NSString* ns_tr = ToNSString(tr);
    CGFloat font_size = std::clamp<CGFloat>(b.h * h * 0.72, 11.0, 44.0);
    NSMutableParagraphStyle* style = [[NSMutableParagraphStyle alloc] init];
    style.lineBreakMode = NSLineBreakByWordWrapping;
    style.alignment = NSTextAlignmentLeft;

    NSDictionary* attrs = nil;
    NSRect text_rect = NSInsetRect(box, 4.0, 2.0);
    while (font_size >= 10.0) {
      NSFont* font = [NSFont systemFontOfSize:font_size weight:NSFontWeightMedium];
      attrs = @{
        NSFontAttributeName : font,
        NSForegroundColorAttributeName : [NSColor whiteColor],
        NSParagraphStyleAttributeName : style,
      };
      NSRect needed = [ns_tr
          boundingRectWithSize:NSMakeSize(text_rect.size.width, CGFLOAT_MAX)
                       options:NSStringDrawingUsesLineFragmentOrigin
                    attributes:attrs];
      if (needed.size.height <= text_rect.size.height * 1.15) {
        break;
      }
      font_size -= 2.0;
    }
    [ns_tr drawInRect:text_rect withAttributes:attrs];
  }

  [NSGraphicsContext restoreGraphicsState];

  NSImage* result = [[NSImage alloc] initWithSize:NSMakeSize(w, h)];
  [result addRepresentation:rep];
  return result;
}

// Parse Google Translate `translate_a/single` JSON response:
// [[["translated chunk","orig",null,null,10], ...], null, "en", ...]
bool ParseGoogleTranslateJson(NSData* data, std::string& out_translated) {
  if (!data) return false;
  NSError* err = nil;
  id json = [NSJSONSerialization JSONObjectWithData:data options:0 error:&err];
  if (err || ![json isKindOfClass:[NSArray class]]) return false;
  NSArray* root = (NSArray*)json;
  if (root.count == 0 || ![root[0] isKindOfClass:[NSArray class]]) return false;
  NSArray* sentences = (NSArray*)root[0];
  NSMutableString* combined = [NSMutableString string];
  for (id item in sentences) {
    if ([item isKindOfClass:[NSArray class]]) {
      NSArray* pair = (NSArray*)item;
      if (pair.count > 0 && [pair[0] isKindOfClass:[NSString class]]) {
        [combined appendString:(NSString*)pair[0]];
      }
    }
  }
  out_translated = FromNSString(combined);
  return !out_translated.empty();
}

// Parse MyMemory fallback JSON: {"responseData":{"translatedText":"..."}}
bool ParseMyMemoryJson(NSData* data, std::string& out_translated) {
  if (!data) return false;
  NSError* err = nil;
  id json = [NSJSONSerialization JSONObjectWithData:data options:0 error:&err];
  if (err || ![json isKindOfClass:[NSDictionary class]]) return false;
  // Failures (quota, over 500 characters) still arrive as HTTP 200 with the
  // error message in translatedText; only responseStatus tells them apart. It is
  // a number on success and may be a string on failure.
  id status = ((NSDictionary*)json)[@"responseStatus"];
  if (![status respondsToSelector:@selector(integerValue)] || [status integerValue] != 200) {
    return false;
  }
  id resp = ((NSDictionary*)json)[@"responseData"];
  if (![resp isKindOfClass:[NSDictionary class]]) return false;
  id text = ((NSDictionary*)resp)[@"translatedText"];
  if (![text isKindOfClass:[NSString class]]) return false;
  out_translated = FromNSString((NSString*)text);
  return !out_translated.empty();
}

void TranslateSingleStringAsync(
    const std::string& text, const std::string& target_lang,
    std::function<void(std::string translated, std::string error)> callback) {
  if (text.empty()) {
    dispatch_async(dispatch_get_main_queue(), ^{
      if (callback) callback("", "");
    });
    return;
  }

  NSString* ns_text = ToNSString(text);
  // Also escape '&', '+', '=' inside the query value.
  NSMutableCharacterSet* strict =
      [[NSCharacterSet URLQueryAllowedCharacterSet] mutableCopy];
  [strict removeCharactersInString:@"&+=#%"];
  NSString* encoded = [ns_text stringByAddingPercentEncodingWithAllowedCharacters:strict];

  // The text goes in the body: a full page of Chinese is nine bytes per
  // character once escaped and does not fit in a URL.
  NSMutableURLRequest* request = [NSMutableURLRequest
      requestWithURL:[NSURL URLWithString:
                                [NSString stringWithFormat:
                                              @"https://translate.googleapis.com/translate_a/"
                                              @"single?client=gtx&sl=auto&tl=%@&dt=t",
                                              ToNSString(target_lang)]]];
  request.HTTPMethod = @"POST";
  [request setValue:@"application/x-www-form-urlencoded;charset=UTF-8"
      forHTTPHeaderField:@"Content-Type"];
  request.HTTPBody = [[@"q=" stringByAppendingString:encoded ?: @""]
      dataUsingEncoding:NSUTF8StringEncoding];

  // A session is never freed until it is invalidated, so all requests share one.
  static NSURLSession* session = nil;
  static dispatch_once_t session_once;
  dispatch_once(&session_once, ^{
    NSURLSessionConfiguration* cfg =
        [NSURLSessionConfiguration ephemeralSessionConfiguration];
    cfg.timeoutIntervalForRequest = 10.0;
    cfg.timeoutIntervalForResource = 15.0;
    session = [NSURLSession sessionWithConfiguration:cfg];
  });

  auto cb_copy = callback;
  std::string lang_copy = target_lang;

  [[session dataTaskWithRequest:request
          completionHandler:^(NSData* data, NSURLResponse* response, NSError* error) {
            std::string translated;
            if (!error && ParseGoogleTranslateJson(data, translated)) {
              dispatch_async(dispatch_get_main_queue(), ^{
                if (cb_copy) cb_copy(translated, "");
              });
              return;
            }

            // Fallback: MyMemory free API (limited to 500 characters).
            NSString* fallback_url_str = [NSString
                stringWithFormat:@"https://api.mymemory.translated.net/get?q=%@"
                                 @"&langpair=Autodetect%%7C%@",
                                 encoded ? encoded : @"", ToNSString(lang_copy)];
            NSURL* fb_url = [NSURL URLWithString:fallback_url_str];
            [[session dataTaskWithURL:fb_url
                    completionHandler:^(NSData* fb_data, NSURLResponse* fb_resp,
                                        NSError* fb_err) {
                      (void)fb_resp;
                      std::string fb_tr;
                      if (!fb_err && ParseMyMemoryJson(fb_data, fb_tr)) {
                        dispatch_async(dispatch_get_main_queue(), ^{
                          if (cb_copy) cb_copy(fb_tr, "");
                        });
                      } else {
                        std::string err_msg = "翻译请求失败，请检查网络连接";
                        if (error) {
                          err_msg += " (" + FromNSString(error.localizedDescription) + ")";
                        }
                        dispatch_async(dispatch_get_main_queue(), ^{
                          if (cb_copy) cb_copy("", err_msg);
                        });
                      }
                    }] resume];
          }] resume];
}

// Track active floating result panels so they aren't deallocated prematurely.
NSMutableArray<NSWindow*>* ActivePanels() {
  static NSMutableArray<NSWindow*>* panels = nil;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    panels = [NSMutableArray array];
  });
  return panels;
}

// Called from windowWillClose:, where AppKit is still using the window. Dropping
// the last reference there would free it in the middle of -close.
void ReleasePanelLater(NSWindow* panel) {
  dispatch_async(dispatch_get_main_queue(), ^{
    [ActivePanels() removeObject:panel];
  });
}

}  // namespace

std::string DetectDefaultTargetLanguage(const std::string& utf8_text) {
  NSString* ns = ToNSString(utf8_text);
  NSUInteger cjk_count = 0;
  NSUInteger kana_hangul_count = 0;
  NSUInteger letter_count = 0;
  for (NSUInteger i = 0; i < ns.length; ++i) {
    unichar ch = [ns characterAtIndex:i];
    if ((ch >= 0x4E00 && ch <= 0x9FFF) || (ch >= 0x3400 && ch <= 0x4DBF)) {
      ++cjk_count;
      ++letter_count;
    } else if ((ch >= 0x3041 && ch <= 0x30FA) || (ch >= 0xAC00 && ch <= 0xD7A3)) {
      ++kana_hangul_count;
      ++letter_count;
    } else if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z')) {
      ++letter_count;
    }
  }
  // Japanese and Korean text mixes in Han characters; that does not make it
  // Chinese, so it still gets translated into Chinese.
  if (kana_hangul_count * 5 >= letter_count) return "zh-CN";
  if (static_cast<double>(cjk_count) / letter_count >= 0.25) {
    return "en";
  }
  return "zh-CN";
}

void RunVisionOcrAsync(
    CGImageRef image,
    std::function<void(std::vector<OcrBlock> blocks, std::string full_text,
                       std::string error)>
        callback) {
  if (!image) {
    dispatch_async(dispatch_get_main_queue(), ^{
      if (callback) callback({}, "", "无效的截图图像");
    });
    return;
  }

  CGImageRetain(image);
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    @autoreleasepool {
      __block std::vector<OcrBlock> blocks;
      __block std::string err_msg;

      VNRecognizeTextRequest* req = [[VNRecognizeTextRequest alloc]
          initWithCompletionHandler:^(VNRequest* request, NSError* error) {
            if (error) {
              err_msg = FromNSString(error.localizedDescription);
              return;
            }
            for (VNRecognizedTextObservation* obs in request.results) {
              VNRecognizedText* top = [[obs topCandidates:1] firstObject];
              if (!top || top.string.length == 0) continue;
              CGRect bb = obs.boundingBox;
              OcrBlock b;
              b.text = FromNSString(top.string);
              b.x = bb.origin.x;
              b.y = 1.0 - (bb.origin.y + bb.size.height);
              b.w = bb.size.width;
              b.h = bb.size.height;
              blocks.push_back(std::move(b));
            }
          }];

      req.recognitionLevel = VNRequestTextRecognitionLevelAccurate;
      req.usesLanguageCorrection = YES;
      if (@available(macOS 13.0, *)) {
        req.automaticallyDetectsLanguage = YES;
      }
      req.recognitionLanguages = @[ @"zh-Hans", @"zh-Hant", @"en-US", @"ja-JP", @"ko-KR" ];

      VNImageRequestHandler* handler =
          [[VNImageRequestHandler alloc] initWithCGImage:image options:@{}];
      NSError* perform_err = nil;
      [handler performRequests:@[ req ] error:&perform_err];
      if (perform_err && err_msg.empty()) {
        err_msg = FromNSString(perform_err.localizedDescription);
      }

      CGImageRelease(image);

      __block std::string full_text = ArrangeOcrBlocks(blocks);

      dispatch_async(dispatch_get_main_queue(), ^{
        if (callback) callback(std::move(blocks), std::move(full_text), std::move(err_msg));
      });
    }
  });
}

void RunTranslateBlocksAsync(
    const std::vector<OcrBlock>& blocks, const std::string& target_lang,
    std::function<void(std::vector<std::string> translated_blocks,
                       std::string full_translated, std::string error)>
        callback) {
  if (blocks.empty()) {
    dispatch_async(dispatch_get_main_queue(), ^{
      if (callback) callback({}, "", "未检测到可翻译的文字");
    });
    return;
  }

  // Join blocks with newline so a single fast HTTP request translates all lines
  // while preserving line-to-block alignment.
  std::string joined;
  for (size_t i = 0; i < blocks.size(); ++i) {
    if (i > 0) joined += "\n";
    // Replace any internal newlines inside a single OCR block with space.
    std::string line = blocks[i].text;
    std::replace(line.begin(), line.end(), '\n', ' ');
    joined += line;
  }

  const size_t expected_count = blocks.size();
  TranslateSingleStringAsync(
      joined, target_lang,
      [expected_count, callback = std::move(callback)](std::string translated,
                                                       std::string error) {
        if (!error.empty()) {
          if (callback) callback({}, "", error);
          return;
        }
        std::vector<std::string> lines;
        std::istringstream iss(translated);
        std::string line;
        while (std::getline(iss, line)) {
          if (!line.empty() && line.back() == '\r') line.pop_back();
          lines.push_back(line);
        }
        // Ensure size matches blocks for overlay rendering.
        while (lines.size() < expected_count) {
          lines.emplace_back();
        }
        if (callback) callback(std::move(lines), std::move(translated), "");
      });
}

}  // namespace capture
}  // namespace crossdesk

// ============================================================================
// Floating Toast Notification
// ============================================================================
@interface YDCaptureToastPanel : NSPanel
@property(nonatomic, copy) NSString* revealPath;
- (void)revealFile:(id)sender;
@end

@implementation YDCaptureToastPanel
- (void)revealFile:(id)sender {
  (void)sender;
  if (self.revealPath.length > 0) {
    NSURL* url = [NSURL fileURLWithPath:self.revealPath];
    [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[ url ]];
  }
  [self orderOut:nil];
}
@end

namespace crossdesk {
namespace capture {

void ShowCaptureToast(const std::string& title, const std::string& subtitle,
                      const std::string& reveal_file_path) {
  NSString* nsTitle = ToNSString(title);
  NSString* nsSubtitle = ToNSString(subtitle);
  NSString* nsReveal = ToNSString(reveal_file_path);
  dispatch_async(dispatch_get_main_queue(), ^{
    @autoreleasepool {
      NSScreen* screen = [NSScreen mainScreen];
      NSRect sf = screen ? screen.visibleFrame : NSMakeRect(0, 0, 1440, 900);
      const bool has_reveal = (nsReveal.length > 0);
      const bool has_sub = (nsSubtitle.length > 0);
      NSFont* title_font = [NSFont systemFontOfSize:13.0 weight:NSFontWeightSemibold];
      const CGFloat title_w =
          [nsTitle sizeWithAttributes:@{NSFontAttributeName : title_font}].width;
      const CGFloat side_w = has_reveal ? 122.0 : 32.0;
      const CGFloat w = std::clamp<CGFloat>(std::ceil(title_w) + side_w + 8.0,
                                            has_reveal ? 390.0 : 290.0, 560.0);
      const CGFloat h = !has_sub ? 46.0 : 64.0;
      NSRect frame = NSMakeRect(NSMidX(sf) - w / 2.0, NSMaxY(sf) - h - 24.0, w, h);

      YDCaptureToastPanel* panel = [[YDCaptureToastPanel alloc]
          initWithContentRect:frame
                    styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                      backing:NSBackingStoreBuffered
                        defer:NO];
      panel.level = NSFloatingWindowLevel + 10;
      panel.opaque = NO;
      panel.backgroundColor = [NSColor clearColor];
      panel.hasShadow = YES;
      panel.collectionBehavior =
          NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorTransient;
      panel.revealPath = nsReveal;

      NSView* root = style::MakePanelBackground(NSMakeRect(0, 0, w, h), 12.0);

      const CGFloat text_w = w - side_w;
      NSTextField* title_lbl = [NSTextField labelWithString:nsTitle];
      title_lbl.font = title_font;
      title_lbl.textColor = style::Text();
      title_lbl.lineBreakMode = NSLineBreakByTruncatingTail;
      title_lbl.frame =
          NSMakeRect(16, !has_sub ? 13 : 34, text_w, 18);
      [root addSubview:title_lbl];

      if (has_sub) {
        NSTextField* sub_lbl = [NSTextField labelWithString:nsSubtitle];
        sub_lbl.font = [NSFont systemFontOfSize:11.0 weight:NSFontWeightRegular];
        sub_lbl.textColor = style::SecondaryText();
        sub_lbl.lineBreakMode = NSLineBreakByTruncatingMiddle;
        sub_lbl.frame = NSMakeRect(16, 12, text_w, 16);
        [root addSubview:sub_lbl];
      }

      if (has_reveal) {
        NSButton* btn = style::MakePrimaryButton(@"访达中显示", panel, @selector(revealFile:),
                                                 NSMakeRect(w - 100, (h - 28) / 2.0, 88, 28));
        [root addSubview:btn];
      }

      panel.contentView = root;
      [ActivePanels() addObject:panel];
      [panel orderFrontRegardless];

      const int64_t dismiss_sec = has_reveal ? 4 : 2;
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, dismiss_sec * NSEC_PER_SEC),
                     dispatch_get_main_queue(), ^{
                       [panel orderOut:nil];
                       [ActivePanels() removeObject:panel];
                     });
    }
  });
}

}  // namespace capture
}  // namespace crossdesk

// ============================================================================
// Floating OCR Result Window
// ============================================================================
@interface YDOcrResultWindow : NSPanel <NSWindowDelegate> {
  CGImageRef sourceImage_;
  std::string saveDir_;
}
@property(nonatomic, strong) NSTextView* textView;
@property(nonatomic, strong) NSTextField* statusLabel;
- (instancetype)initWithImage:(CGImageRef)image saveDir:(const std::string&)dir;
@end

@implementation YDOcrResultWindow

- (instancetype)initWithImage:(CGImageRef)image saveDir:(const std::string&)dir {
  NSScreen* screen = [NSScreen mainScreen];
  NSRect sf = screen ? screen.visibleFrame : NSMakeRect(0, 0, 1440, 900);
  const CGFloat w = 520.0;
  const CGFloat h = 380.0;
  NSRect frame = NSMakeRect(NSMidX(sf) - w / 2.0, NSMidY(sf) - h / 2.0, w, h);

  self = [super initWithContentRect:frame
                          styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                    NSWindowStyleMaskResizable
                            backing:NSBackingStoreBuffered
                              defer:NO];
  if (self) {
    sourceImage_ = CGImageRetain(image);
    saveDir_ = dir;
    self.title = @"YunDesk · 截图文字提取 (OCR)";
    self.level = NSFloatingWindowLevel;
    self.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
    self.delegate = self;
    self.releasedWhenClosed = NO;
    // Panels hide with their app by default, but the point of this one is to stay
    // up while the text is used somewhere else.
    self.hidesOnDeactivate = NO;

    NSView* content = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
    content.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;

    self.statusLabel = [NSTextField labelWithString:@"正在使用 Apple Vision 离线识别文字..."];
    self.statusLabel.font = [NSFont systemFontOfSize:12.0 weight:NSFontWeightMedium];
    self.statusLabel.textColor = crossdesk::capture::style::SecondaryText();
    self.statusLabel.frame = NSMakeRect(16, h - 32, w - 32, 18);
    self.statusLabel.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [content addSubview:self.statusLabel];

    NSScrollView* scroll =
        [[NSScrollView alloc] initWithFrame:NSMakeRect(16, 54, w - 32, h - 94)];
    scroll.hasVerticalScroller = YES;
    scroll.borderType = NSBezelBorder;
    scroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;

    self.textView = [[NSTextView alloc] initWithFrame:scroll.bounds];
    self.textView.editable = YES;
    self.textView.selectable = YES;
    self.textView.font = [NSFont systemFontOfSize:13.5];
    self.textView.textContainerInset = NSMakeSize(8, 8);
    self.textView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    scroll.documentView = self.textView;
    [content addSubview:scroll];

    NSButton* copyBtn = crossdesk::capture::style::MakePrimaryButton(
        @"复制全文", self, @selector(copyAll:), NSMakeRect(w - 110, 14, 94, 28));
    copyBtn.keyEquivalent = @"\r";
    copyBtn.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
    [content addSubview:copyBtn];

    NSButton* trBtn = crossdesk::capture::style::MakeSecondaryButton(
        @"直接翻译", self, @selector(openTranslate:), NSMakeRect(w - 212, 14, 94, 28));
    trBtn.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
    [content addSubview:trBtn];

    self.contentView = content;
    [self startOcr];
  }
  return self;
}

- (void)dealloc {
  if (sourceImage_) {
    CGImageRelease(sourceImage_);
    sourceImage_ = nullptr;
  }
}

- (void)startOcr {
  __weak YDOcrResultWindow* weakSelf = self;
  crossdesk::capture::RunVisionOcrAsync(
      sourceImage_,
      [weakSelf](std::vector<crossdesk::capture::OcrBlock> blocks,
                 std::string full_text, std::string error) {
        YDOcrResultWindow* s = weakSelf;
        if (!s) return;
        if (!error.empty()) {
          s.statusLabel.stringValue =
              [NSString stringWithFormat:@"识别失败：%@",
                                         crossdesk::capture::ToNSString(error)];
          return;
        }
        if (full_text.empty()) {
          s.statusLabel.stringValue = @"未在选区中检测到文字";
          return;
        }
        s.statusLabel.stringValue =
            [NSString stringWithFormat:@"识别完成 · 共 %zu 处文本块", blocks.size()];
        s.textView.string = crossdesk::capture::ToNSString(full_text);
      });
}

- (void)copyAll:(id)sender {
  (void)sender;
  std::string text = crossdesk::capture::FromNSString(self.textView.string);
  crossdesk::capture::CopyTextToPasteboard(text);
  crossdesk::capture::ShowCaptureToast("已复制提取的文字");
}

- (void)openTranslate:(id)sender {
  (void)sender;
  if (sourceImage_) {
    crossdesk::capture::ShowTranslateResultWindow(sourceImage_, saveDir_);
  }
}

- (void)windowWillClose:(NSNotification*)notification {
  (void)notification;
  crossdesk::capture::ReleasePanelLater(self);
}

@end

// ============================================================================
// Floating Translate Result Window (Text Comparison + In-Place Image Overlay)
// ============================================================================
@interface YDTranslateResultWindow : NSPanel <NSWindowDelegate> {
  CGImageRef sourceImage_;
  std::string saveDir_;
  std::vector<crossdesk::capture::OcrBlock> ocrBlocks_;
  std::vector<std::string> translatedBlocks_;
  std::string targetLang_;
  BOOL userPickedLanguage_;
  NSUInteger translateRequest_;
}
@property(nonatomic, strong) NSTextField* statusLabel;
@property(nonatomic, strong) NSPopUpButton* langPopup;
@property(nonatomic, strong) NSSegmentedControl* modeSegment;
@property(nonatomic, strong) NSSplitView* textSplit;
@property(nonatomic, strong) NSScrollView* origScroll;
@property(nonatomic, strong) NSTextView* origTextView;
@property(nonatomic, strong) NSScrollView* transScroll;
@property(nonatomic, strong) NSTextView* transTextView;
@property(nonatomic, strong) NSImageView* overlayImageView;
@property(nonatomic, strong) NSImage* renderedOverlay;
- (instancetype)initWithImage:(CGImageRef)image saveDir:(const std::string&)dir;
@end

@implementation YDTranslateResultWindow

- (instancetype)initWithImage:(CGImageRef)image saveDir:(const std::string&)dir {
  NSScreen* screen = [NSScreen mainScreen];
  NSRect sf = screen ? screen.visibleFrame : NSMakeRect(0, 0, 1440, 900);
  const CGFloat w = 680.0;
  const CGFloat h = 480.0;
  NSRect frame = NSMakeRect(NSMidX(sf) - w / 2.0, NSMidY(sf) - h / 2.0, w, h);

  self = [super initWithContentRect:frame
                          styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                    NSWindowStyleMaskResizable
                            backing:NSBackingStoreBuffered
                              defer:NO];
  if (self) {
    sourceImage_ = CGImageRetain(image);
    saveDir_ = dir;
    targetLang_ = "zh-CN";
    self.title = @"YunDesk · 截图直接翻译";
    self.level = NSFloatingWindowLevel;
    self.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
    self.delegate = self;
    self.releasedWhenClosed = NO;
    // Panels hide with their app by default, but the point of this one is to stay
    // up while the text is used somewhere else.
    self.hidesOnDeactivate = NO;

    NSView* content = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
    content.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;

    // Top bar: status + view mode toggle + target language picker
    self.statusLabel = [NSTextField labelWithString:@"正在识别文字并翻译..."];
    self.statusLabel.font = [NSFont systemFontOfSize:12.0 weight:NSFontWeightMedium];
    self.statusLabel.textColor = crossdesk::capture::style::SecondaryText();
    self.statusLabel.frame = NSMakeRect(16, h - 34, 240, 18);
    self.statusLabel.autoresizingMask = NSViewMaxXMargin | NSViewMinYMargin;
    [content addSubview:self.statusLabel];

    self.modeSegment = [NSSegmentedControl
        segmentedControlWithLabels:@[ @"对照文本", @"译图覆盖" ]
                      trackingMode:NSSegmentSwitchTrackingSelectOne
                            target:self
                            action:@selector(modeChanged:)];
    self.modeSegment.selectedSegment = 0;
    self.modeSegment.frame = NSMakeRect(w - 310, h - 38, 160, 24);
    self.modeSegment.autoresizingMask = NSViewMinXMargin | NSViewMinYMargin;
    [content addSubview:self.modeSegment];

    self.langPopup = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(w - 140, h - 38, 124, 24)
                                                pullsDown:NO];
    [self.langPopup addItemsWithTitles:@[ @"目标：简体中文", @"目标：English",
                                          @"目标：日本語", @"目标：한국어" ]];
    self.langPopup.target = self;
    self.langPopup.action = @selector(languageChanged:);
    self.langPopup.autoresizingMask = NSViewMinXMargin | NSViewMinYMargin;
    [content addSubview:self.langPopup];

    // Text comparison views (top = original, bottom = translated)
    const CGFloat body_h = h - 102;
    const CGFloat half_h = (body_h - 10) / 2.0;

    // The split view shares extra height between both halves on resize. With
    // plain autoresizing each half grew by the full amount and they overlapped.
    self.textSplit = [[NSSplitView alloc] initWithFrame:NSMakeRect(16, 54, w - 32, body_h)];
    self.textSplit.vertical = NO;
    self.textSplit.dividerStyle = NSSplitViewDividerStylePaneSplitter;
    self.textSplit.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [content addSubview:self.textSplit];

    self.origScroll = [[NSScrollView alloc]
        initWithFrame:NSMakeRect(0, 0, w - 32, half_h)];
    self.origScroll.hasVerticalScroller = YES;
    self.origScroll.borderType = NSBezelBorder;
    self.origScroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.origTextView = [[NSTextView alloc] initWithFrame:self.origScroll.bounds];
    self.origTextView.editable = NO;
    self.origTextView.selectable = YES;
    self.origTextView.font = [NSFont systemFontOfSize:13.0];
    self.origTextView.textContainerInset = NSMakeSize(8, 8);
    self.origTextView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.origScroll.documentView = self.origTextView;
    [self.textSplit addSubview:self.origScroll];

    self.transScroll = [[NSScrollView alloc]
        initWithFrame:NSMakeRect(0, 0, w - 32, half_h)];
    self.transScroll.hasVerticalScroller = YES;
    self.transScroll.borderType = NSBezelBorder;
    self.transScroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.transTextView = [[NSTextView alloc] initWithFrame:self.transScroll.bounds];
    self.transTextView.editable = YES;
    self.transTextView.selectable = YES;
    self.transTextView.font = [NSFont systemFontOfSize:13.5 weight:NSFontWeightMedium];
    self.transTextView.textContainerInset = NSMakeSize(8, 8);
    self.transTextView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.transScroll.documentView = self.transTextView;
    [self.textSplit addSubview:self.transScroll];
    [self.textSplit adjustSubviews];

    // Overlay image view (hidden by default until user switches to "译图覆盖")
    self.overlayImageView =
        [[NSImageView alloc] initWithFrame:NSMakeRect(16, 54, w - 32, body_h)];
    self.overlayImageView.imageScaling = NSImageScaleProportionallyUpOrDown;
    self.overlayImageView.imageFrameStyle = NSImageFrameGrayBezel;
    self.overlayImageView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.overlayImageView.hidden = YES;
    [content addSubview:self.overlayImageView];

    // Bottom buttons
    NSButton* copyTextBtn = crossdesk::capture::style::MakePrimaryButton(
        @"复制译文", self, @selector(copyTranslatedText:), NSMakeRect(w - 110, 14, 94, 28));
    copyTextBtn.keyEquivalent = @"\r";
    copyTextBtn.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
    [content addSubview:copyTextBtn];

    NSButton* copyImgBtn = crossdesk::capture::style::MakeSecondaryButton(
        @"复制译图", self, @selector(copyOverlayImage:), NSMakeRect(w - 212, 14, 94, 28));
    copyImgBtn.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
    [content addSubview:copyImgBtn];

    NSButton* saveImgBtn = crossdesk::capture::style::MakeSecondaryButton(
        @"保存译图", self, @selector(saveOverlayImage:), NSMakeRect(w - 314, 14, 94, 28));
    saveImgBtn.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
    [content addSubview:saveImgBtn];

    self.contentView = content;
    [self runOcrThenTranslate];
  }
  return self;
}

- (void)dealloc {
  if (sourceImage_) {
    CGImageRelease(sourceImage_);
    sourceImage_ = nullptr;
  }
}

- (void)runOcrThenTranslate {
  __weak YDTranslateResultWindow* weakSelf = self;
  crossdesk::capture::RunVisionOcrAsync(
      sourceImage_,
      [weakSelf](std::vector<crossdesk::capture::OcrBlock> blocks,
                 std::string full_text, std::string error) {
        YDTranslateResultWindow* s = weakSelf;
        if (!s) return;
        if (!error.empty()) {
          s.statusLabel.stringValue =
              [NSString stringWithFormat:@"文字识别失败：%@",
                                         crossdesk::capture::ToNSString(error)];
          return;
        }
        if (blocks.empty()) {
          s.statusLabel.stringValue = @"未检测到可翻译的文字";
          return;
        }
        s->ocrBlocks_ = std::move(blocks);
        s.origTextView.string = crossdesk::capture::ToNSString(full_text);

        // Auto-select target language: Chinese -> English, otherwise -> Chinese,
        // unless the user already chose one while the text was being recognized.
        if (!s->userPickedLanguage_) {
          s->targetLang_ = crossdesk::capture::DetectDefaultTargetLanguage(full_text);
          [s.langPopup selectItemAtIndex:s->targetLang_ == "en" ? 1 : 0];
        }
        [s runTranslateOnly];
      });
}

- (void)runTranslateOnly {
  if (ocrBlocks_.empty()) return;
  self.statusLabel.stringValue = @"正在翻译...";
  const NSUInteger request = ++translateRequest_;
  __weak YDTranslateResultWindow* weakSelf = self;
  crossdesk::capture::RunTranslateBlocksAsync(
      ocrBlocks_, targetLang_,
      [weakSelf, request](std::vector<std::string> translated_blocks,
                          std::string full_translated, std::string error) {
        YDTranslateResultWindow* s = weakSelf;
        // The language was changed again; a newer request is on its way.
        if (!s || s->translateRequest_ != request) return;
        if (!error.empty()) {
          s.statusLabel.stringValue = crossdesk::capture::ToNSString(error);
          return;
        }
        s->translatedBlocks_ = std::move(translated_blocks);
        s.transTextView.string = crossdesk::capture::ToNSString(full_translated);
        s.renderedOverlay = crossdesk::capture::RenderTranslatedOverlayImage(
            s->sourceImage_, s->ocrBlocks_, s->translatedBlocks_);
        s.overlayImageView.image = s.renderedOverlay;
        s.statusLabel.stringValue =
            [NSString stringWithFormat:@"翻译完成 · %zu 处文本块", s->ocrBlocks_.size()];
      });
}

- (void)modeChanged:(id)sender {
  (void)sender;
  const bool show_overlay = (self.modeSegment.selectedSegment == 1);
  self.textSplit.hidden = show_overlay;
  self.overlayImageView.hidden = !show_overlay;
}

- (void)languageChanged:(id)sender {
  (void)sender;
  userPickedLanguage_ = YES;
  switch (self.langPopup.indexOfSelectedItem) {
    case 0: targetLang_ = "zh-CN"; break;
    case 1: targetLang_ = "en"; break;
    case 2: targetLang_ = "ja"; break;
    case 3: targetLang_ = "ko"; break;
    default: targetLang_ = "zh-CN"; break;
  }
  [self runTranslateOnly];
}

- (void)copyTranslatedText:(id)sender {
  (void)sender;
  crossdesk::capture::CopyTextToPasteboard(
      crossdesk::capture::FromNSString(self.transTextView.string));
  crossdesk::capture::ShowCaptureToast("已复制译文");
}

- (void)copyOverlayImage:(id)sender {
  (void)sender;
  if (!self.renderedOverlay) return;
  crossdesk::capture::CopyImageToPasteboard(self.renderedOverlay);
  crossdesk::capture::ShowCaptureToast("已复制译图到剪贴板");
}

- (void)saveOverlayImage:(id)sender {
  (void)sender;
  if (!self.renderedOverlay) return;
  std::string file = crossdesk::capture::MakeCapturePath(saveDir_, "translate", "png");
  if (crossdesk::capture::SaveNSImageToPng(self.renderedOverlay, file)) {
    crossdesk::capture::ShowCaptureToast("译图已保存", file, file);
  } else {
    crossdesk::capture::ShowCaptureToast("译图保存失败", "请检查保存目录的权限：" + saveDir_);
  }
}

- (void)windowWillClose:(NSNotification*)notification {
  (void)notification;
  crossdesk::capture::ReleasePanelLater(self);
}

@end

namespace crossdesk {
namespace capture {

void ShowOcrResultWindow(CGImageRef image, const std::string& save_dir) {
  if (!image) return;
  CGImageRetain(image);
  std::string dir_copy = save_dir;
  dispatch_async(dispatch_get_main_queue(), ^{
    @autoreleasepool {
      YDOcrResultWindow* win =
          [[YDOcrResultWindow alloc] initWithImage:image saveDir:dir_copy];
      CGImageRelease(image);
      [ActivePanels() addObject:win];
      [NSApp activateIgnoringOtherApps:YES];
      [win makeKeyAndOrderFront:nil];
    }
  });
}

void ShowTranslateResultWindow(CGImageRef image, const std::string& save_dir) {
  if (!image) return;
  CGImageRetain(image);
  std::string dir_copy = save_dir;
  dispatch_async(dispatch_get_main_queue(), ^{
    @autoreleasepool {
      YDTranslateResultWindow* win =
          [[YDTranslateResultWindow alloc] initWithImage:image saveDir:dir_copy];
      CGImageRelease(image);
      [ActivePanels() addObject:win];
      [NSApp activateIgnoringOtherApps:YES];
      [win makeKeyAndOrderFront:nil];
    }
  });
}

}  // namespace capture
}  // namespace crossdesk

#endif  // __APPLE__

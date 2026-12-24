#include "features/capture/ocr_translate_mac.h"

#if defined(__APPLE__)

#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#import <Vision/Vision.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <memory>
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

// A new connection costs several times more than the translation itself, so all
// requests share one session, which keeps its connections open for a while.
NSURLSession* TranslateSession() {
  static NSURLSession* session = [] {
    NSURLSessionConfiguration* cfg = [NSURLSessionConfiguration ephemeralSessionConfiguration];
    cfg.timeoutIntervalForRequest = 10.0;
    cfg.timeoutIntervalForResource = 15.0;
    return [NSURLSession sessionWithConfiguration:cfg];
  }();
  return session;
}

// Translations of this run, so asking again (the same word, or a language that
// was chosen before) needs no network. Kept in memory only.
NSCache<NSString*, NSString*>* TranslationCache() {
  static NSCache<NSString*, NSString*>* cache = [] {
    NSCache<NSString*, NSString*>* created = [[NSCache alloc] init];
    created.countLimit = 300;
    return created;
  }();
  return cache;
}

// The first service does not answer everywhere. When it has not within this
// time, the second one is asked as well and the first good answer is used.
constexpr double kSecondServiceDelay = 1.2;
// After that, both are asked at once for this long.
constexpr CFTimeInterval kSlowServiceMemory = 300.0;
constexpr NSUInteger kSecondServiceMaxCharacters = 500;

// Main thread only.
CFTimeInterval g_first_service_slow_until = 0.0;
CFTimeInterval g_last_translate_request = -1000.0;

// One translation, answered by whichever service is first. Main thread only.
// Functions that hand a job to a block take it by value: a block that captures a
// reference does not keep what it refers to.
struct TranslateJob {
  NSString* text = nil;
  NSString* encoded = nil;
  NSString* target = nil;
  NSString* cache_key = nil;
  std::function<void(std::string, std::string)> callback;
  std::string error;
  bool finished = false;
  bool first_running = false;
  bool second_asked = false;
  bool second_running = false;
};

void FinishTranslateJob(const std::shared_ptr<TranslateJob>& job, const std::string& translated) {
  if (job->finished) return;
  if (translated.empty() && (job->first_running || job->second_running)) return;
  job->finished = true;
  if (!translated.empty()) {
    [TranslationCache() setObject:ToNSString(translated) forKey:job->cache_key];
    job->callback(translated, "");
    return;
  }
  std::string message = "翻译请求失败，请检查网络连接";
  if (!job->error.empty()) message += " (" + job->error + ")";
  job->callback("", message);
}

void AskSecondService(std::shared_ptr<TranslateJob> job) {
  if (job->finished || job->second_asked) return;
  job->second_asked = true;
  // It refuses longer texts, so do not send them at all.
  if (job->text.length > kSecondServiceMaxCharacters) return;
  NSURL* url = [NSURL URLWithString:[NSString stringWithFormat:
      @"https://api.mymemory.translated.net/get?q=%@&langpair=Autodetect%%7C%@",
      job->encoded, job->target]];
  if (!url) return;
  job->second_running = true;
  [[TranslateSession() dataTaskWithURL:url
                     completionHandler:^(NSData* data, NSURLResponse* response, NSError* error) {
                       (void)response;
                       std::string translated;
                       if (error || !ParseMyMemoryJson(data, translated)) translated.clear();
                       dispatch_async(dispatch_get_main_queue(), ^{
                         job->second_running = false;
                         FinishTranslateJob(job, translated);
                       });
                     }] resume];
}

void AskFirstService(std::shared_ptr<TranslateJob> job) {
  // The text goes in the body: a full page of Chinese is nine bytes per
  // character once escaped and does not fit in a URL.
  NSMutableURLRequest* request = [NSMutableURLRequest
      requestWithURL:[NSURL URLWithString:[NSString stringWithFormat:
          @"https://translate.googleapis.com/translate_a/single?client=gtx&sl=auto&tl=%@&dt=t",
          job->target]]];
  request.HTTPMethod = @"POST";
  [request setValue:@"application/x-www-form-urlencoded;charset=UTF-8"
      forHTTPHeaderField:@"Content-Type"];
  request.HTTPBody =
      [[@"q=" stringByAppendingString:job->encoded] dataUsingEncoding:NSUTF8StringEncoding];
  job->first_running = true;
  [[TranslateSession()
      dataTaskWithRequest:request
        completionHandler:^(NSData* data, NSURLResponse* response, NSError* error) {
          (void)response;
          std::string translated;
          if (error || !ParseGoogleTranslateJson(data, translated)) translated.clear();
          std::string reason = error ? FromNSString(error.localizedDescription) : std::string();
          dispatch_async(dispatch_get_main_queue(), ^{
            job->first_running = false;
            job->error = reason;
            if (translated.empty()) {
              g_first_service_slow_until = CACurrentMediaTime() + kSlowServiceMemory;
              AskSecondService(job);
            } else {
              g_first_service_slow_until = 0.0;
            }
            FinishTranslateJob(job, translated);
          });
        }] resume];
}

}  // namespace

void PrepareTranslation() {
  const CFTimeInterval now = CACurrentMediaTime();
  if (now - g_last_translate_request < 20.0) return;
  g_last_translate_request = now;
  NSMutableURLRequest* request = [NSMutableURLRequest
      requestWithURL:[NSURL URLWithString:@"https://translate.googleapis.com/generate_204"]];
  request.HTTPMethod = @"HEAD";
  [[TranslateSession() dataTaskWithRequest:request] resume];
}

void TranslateTextAsync(
    const std::string& text, const std::string& target_lang,
    std::function<void(std::string translated, std::string error)> callback) {
  if (!callback) return;
  if (text.empty()) {
    dispatch_async(dispatch_get_main_queue(), ^{
      callback("", "");
    });
    return;
  }

  auto job = std::make_shared<TranslateJob>();
  job->text = ToNSString(text);
  job->target = ToNSString(target_lang);
  job->cache_key = [NSString stringWithFormat:@"%@\n%@", job->target, job->text];
  job->callback = std::move(callback);
  // Also escape '&', '+', '=' inside the query value.
  NSMutableCharacterSet* strict =
      [[NSCharacterSet URLQueryAllowedCharacterSet] mutableCopy];
  [strict removeCharactersInString:@"&+=#%"];
  job->encoded =
      [job->text stringByAddingPercentEncodingWithAllowedCharacters:strict] ?: @"";

  dispatch_async(dispatch_get_main_queue(), ^{
    if (NSString* known = [TranslationCache() objectForKey:job->cache_key]) {
      job->finished = true;
      job->callback(FromNSString(known), "");
      return;
    }
    const CFTimeInterval now = CACurrentMediaTime();
    g_last_translate_request = now;
    AskFirstService(job);
    if (now < g_first_service_slow_until) {
      AskSecondService(job);
      return;
    }
    // The second service is less careful with line breaks, which the translation
    // of a screenshot depends on. There it is only asked after a failure.
    if ([job->text containsString:@"\n"]) return;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(kSecondServiceDelay * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
                     if (job->finished) return;
                     g_first_service_slow_until = CACurrentMediaTime() + kSlowServiceMemory;
                     AskSecondService(job);
                   });
  });
}

namespace {

struct RgbaImage {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> pixels;  // top row first
};

RgbaImage ReadPixels(CGImageRef image) {
  RgbaImage out;
  out.width = static_cast<int>(CGImageGetWidth(image));
  out.height = static_cast<int>(CGImageGetHeight(image));
  out.pixels.resize(static_cast<size_t>(out.width) * out.height * 4);
  CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef ctx = CGBitmapContextCreate(
      out.pixels.data(), out.width, out.height, 8, static_cast<size_t>(out.width) * 4, space,
      static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedLast) |
          static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Big));
  CGColorSpaceRelease(space);
  if (!ctx) return {};
  CGContextDrawImage(ctx, CGRectMake(0, 0, out.width, out.height), image);
  CGContextRelease(ctx);
  return out;
}

struct Color {
  int r = 255, g = 255, b = 255;
  int Distance(const Color& o) const {
    return std::abs(r - o.r) + std::abs(g - o.g) + std::abs(b - o.b);
  }
  double Luma() const { return 0.299 * r + 0.587 * g + 0.114 * b; }
  NSColor* ToNS() const { return style::Rgb(r / 255.0, g / 255.0, b / 255.0); }
};

struct TextColors {
  Color background;
  Color text;
};

// Background: the most common color on the rim of the box, where there is no
// text. Text: the average of the pixels inside that differ most from it.
TextColors SampleTextColors(const RgbaImage& image, int x0, int y0, int x1, int y1) {
  x0 = std::clamp(x0, 0, image.width - 1);
  x1 = std::clamp(x1, x0, image.width - 1);
  y0 = std::clamp(y0, 0, image.height - 1);
  y1 = std::clamp(y1, y0, image.height - 1);
  const auto at = [&](int x, int y) {
    const uint8_t* p = image.pixels.data() + (static_cast<size_t>(y) * image.width + x) * 4;
    return Color{p[0], p[1], p[2]};
  };
  struct Bin { int n = 0, r = 0, g = 0, b = 0; };
  std::map<int, Bin> bins;
  const auto add = [&](const Color& c) {
    Bin& bin = bins[(c.r >> 4) << 8 | (c.g >> 4) << 4 | (c.b >> 4)];
    ++bin.n; bin.r += c.r; bin.g += c.g; bin.b += c.b;
  };
  for (int x = x0; x <= x1; ++x) { add(at(x, y0)); add(at(x, y1)); }
  for (int y = y0; y <= y1; ++y) { add(at(x0, y)); add(at(x1, y)); }
  const Bin* common = nullptr;
  for (const auto& [_, bin] : bins)
    if (!common || bin.n > common->n) common = &bin;
  TextColors colors;
  colors.background = {common->r / common->n, common->g / common->n, common->b / common->n};

  const int step = std::max(1, (y1 - y0) / 60);
  int farthest = 0;
  for (int y = y0; y <= y1; y += step)
    for (int x = x0; x <= x1; x += step)
      farthest = std::max(farthest, at(x, y).Distance(colors.background));
  long n = 0, r = 0, g = 0, b = 0;
  for (int y = y0; y <= y1; y += step) {
    for (int x = x0; x <= x1; x += step) {
      const Color c = at(x, y);
      if (c.Distance(colors.background) < farthest * 0.75) continue;
      ++n; r += c.r; g += c.g; b += c.b;
    }
  }
  if (n > 0) colors.text = {int(r / n), int(g / n), int(b / n)};
  // Anti-aliased thin text comes out too pale; never paint something unreadable.
  if (std::abs(colors.text.Luma() - colors.background.Luma()) < 70.0) {
    colors.text = colors.background.Luma() > 140.0 ? Color{25, 28, 35} : Color{255, 255, 255};
  }
  return colors;
}

// First column right of `x` whose pixels are not plain background any more: the
// edge of a button, an icon, other text.
int FreeSpaceEnd(const RgbaImage& image, int x, int y0, int y1, const Color& background) {
  y0 = std::clamp(y0, 0, image.height - 1);
  y1 = std::clamp(y1, y0, image.height - 1);
  for (x = std::max(x, 0); x < image.width; ++x) {
    for (int y = y0; y <= y1; ++y) {
      const uint8_t* p = image.pixels.data() + (static_cast<size_t>(y) * image.width + x) * 4;
      if (Color{p[0], p[1], p[2]}.Distance(background) > 40) return x;
    }
  }
  return image.width;
}

}  // namespace

CGImageRef CreateTranslatedImage(CGImageRef source, const std::vector<OcrBlock>& blocks,
                                 const std::vector<std::string>& translated_blocks) {
  if (!source) return nullptr;
  const RgbaImage pixels = ReadPixels(source);
  if (pixels.pixels.empty()) return nullptr;
  const CGFloat w = pixels.width;
  const CGFloat h = pixels.height;

  CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef ctx = CGBitmapContextCreate(
      nullptr, pixels.width, pixels.height, 8, 0, space,
      static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedLast));
  CGColorSpaceRelease(space);
  if (!ctx) return nullptr;
  CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), source);
  [NSGraphicsContext saveGraphicsState];
  NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:ctx flipped:NO];

  struct Item {
    NSRect box;
    NSAttributedString* text;
    NSColor* background;
    CGFloat pad;
  };
  std::vector<Item> items;
  const size_t count = std::min(blocks.size(), translated_blocks.size());
  for (size_t i = 0; i < count; ++i) {
    const OcrBlock& b = blocks[i];
    if (translated_blocks[i].empty() || b.w <= 0.0 || b.h <= 0.0) continue;
    const int lines = std::max(1, b.lines);
    const CGFloat line_h = b.h * h / lines;
    const CGFloat pad = std::max<CGFloat>(2.0, std::round(line_h * 0.12));
    const CGFloat left = std::max<CGFloat>(0.0, b.x * w - pad);
    const CGFloat top = std::max<CGFloat>(0.0, b.y * h - pad);
    CGFloat right = std::min<CGFloat>(w, (b.x + b.w) * w + pad);
    const CGFloat bottom = std::min<CGFloat>(h, (b.y + b.h) * h + pad);

    const TextColors colors = SampleTextColors(
        pixels, static_cast<int>(left), static_cast<int>(top), static_cast<int>(right) - 1,
        static_cast<int>(bottom) - 1);
    // A longer translation may use the empty space on the right.
    const CGFloat free_end = FreeSpaceEnd(pixels, static_cast<int>(right), static_cast<int>(top),
                                          static_cast<int>(bottom) - 1, colors.background);
    const CGFloat limit = std::max<CGFloat>(
        right, std::min<CGFloat>(free_end - 2.0 * pad, left + (right - left) * 2.5)) - left;

    NSMutableParagraphStyle* paragraph = [[NSMutableParagraphStyle alloc] init];
    paragraph.lineBreakMode = NSLineBreakByWordWrapping;
    const NSStringDrawingOptions options =
        NSStringDrawingUsesLineFragmentOrigin | NSStringDrawingUsesFontLeading;

    // Start at the original size and shrink until it fits. One line stays one line
    // as long as it is readable; only then may it wrap.
    const CGFloat height = bottom - top;
    const CGFloat smallest = std::max<CGFloat>(8.0, line_h * 0.45);
    NSString* string = ToNSString(translated_blocks[i]);
    NSAttributedString* text = nil;
    NSSize size = NSZeroSize;
    CGFloat width = right - left;
    for (CGFloat font_size = std::max(smallest, line_h * 0.88);; font_size *= 0.94) {
      text = [[NSAttributedString alloc]
          initWithString:string
              attributes:@{
                NSFontAttributeName : [NSFont systemFontOfSize:font_size],
                NSForegroundColorAttributeName : colors.text.ToNS(),
                NSParagraphStyleAttributeName : paragraph,
              }];
      const CGFloat natural = std::ceil(text.size.width) + 2.0 * pad + 1.0;
      width = std::clamp<CGFloat>(natural, right - left, limit);
      size = [text boundingRectWithSize:NSMakeSize(width - 2.0 * pad, CGFLOAT_MAX)
                                options:options].size;
      const bool fits = lines == 1 ? natural <= limit : size.height <= height;
      if (fits || font_size * 0.94 < smallest) break;
    }
    // Still too tall at the smallest size: grow downwards rather than cut it off.
    // A single line only needs its glyphs covered, not the font's full leading.
    const bool one_line = lines == 1 && size.height < line_h * 1.7;
    const CGFloat box_h = one_line
        ? height : std::min<CGFloat>(std::max(height, std::ceil(size.height)), h - top);
    items.push_back({NSMakeRect(left, h - top - box_h, width, box_h), text,
                     colors.background.ToNS(), pad});
  }
  // All backgrounds first, so no box covers the text of its neighbour.
  for (const Item& item : items) {
    [item.background setFill];
    NSRectFill(item.box);
  }
  for (const Item& item : items) {
    const NSRect inner = NSInsetRect(item.box, item.pad, 0.0);
    const NSSize size = [item.text
        boundingRectWithSize:NSMakeSize(inner.size.width, CGFLOAT_MAX)
                     options:NSStringDrawingUsesLineFragmentOrigin |
                             NSStringDrawingUsesFontLeading].size;
    // Centered vertically; the rectangle must be tall enough for all lines.
    [item.text drawWithRect:NSMakeRect(inner.origin.x, NSMidY(inner) - size.height / 2.0,
                                       inner.size.width, size.height)
                    options:NSStringDrawingUsesLineFragmentOrigin |
                            NSStringDrawingUsesFontLeading];
  }
  [NSGraphicsContext restoreGraphicsState];
  CGImageRef out = CGBitmapContextCreateImage(ctx);
  CGContextRelease(ctx);
  return out;
}

namespace {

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

const std::vector<TranslateLanguage>& TranslateLanguages() {
  static const std::vector<TranslateLanguage> languages = {
      {kAutoLanguage, "自动（中文 ↔ 英文）", "自动"},
      {"zh-CN", "简体中文", "简中"},
      {"zh-TW", "繁體中文", "繁中"},
      {"en", "English", "英"},
      {"ja", "日本語", "日"},
      {"ko", "한국어", "韩"},
      {"ms", "Bahasa Melayu", "马来"},
      {"th", "ไทย", "泰"},
      {"vi", "Tiếng Việt", "越"},
      {"fr", "Français", "法"},
      {"de", "Deutsch", "德"},
      {"es", "Español", "西"},
      {"ru", "Русский", "俄"},
  };
  return languages;
}

std::string TranslateLanguageName(const std::string& code) {
  for (const auto& language : TranslateLanguages())
    if (code == language.code) return language.name;
  return code;
}

static NSString* const kTargetLanguageKey = @"CaptureTranslateTargetLanguage";

std::string PreferredTargetLanguage() {
  const std::string saved =
      FromNSString([NSUserDefaults.standardUserDefaults stringForKey:kTargetLanguageKey]);
  for (const auto& language : TranslateLanguages())
    if (saved == language.code) return saved;
  return kAutoLanguage;
}

void SetPreferredTargetLanguage(const std::string& code) {
  [NSUserDefaults.standardUserDefaults setObject:ToNSString(code) forKey:kTargetLanguageKey];
}

std::string ResolveTargetLanguage(const std::string& preferred, const std::string& utf8_text) {
  return preferred == kAutoLanguage ? DetectDefaultTargetLanguage(utf8_text) : preferred;
}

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
  TranslateTextAsync(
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
  std::string originalText_;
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
    self.statusLabel.frame = NSMakeRect(16, h - 34, 300, 18);
    self.statusLabel.autoresizingMask = NSViewMaxXMargin | NSViewMinYMargin;
    [content addSubview:self.statusLabel];

    self.modeSegment = [NSSegmentedControl
        segmentedControlWithLabels:@[ @"对照文本", @"译图覆盖" ]
                      trackingMode:NSSegmentSwitchTrackingSelectOne
                            target:self
                            action:@selector(modeChanged:)];
    self.modeSegment.selectedSegment = 0;
    self.modeSegment.frame = NSMakeRect(w - 354, h - 38, 160, 24);
    self.modeSegment.autoresizingMask = NSViewMinXMargin | NSViewMinYMargin;
    [content addSubview:self.modeSegment];

    self.langPopup = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(w - 184, h - 38, 168, 24)
                                                pullsDown:NO];
    const std::string preferred = crossdesk::capture::PreferredTargetLanguage();
    for (const auto& language : crossdesk::capture::TranslateLanguages()) {
      [self.langPopup addItemWithTitle:crossdesk::capture::ToNSString(language.name)];
      if (preferred == language.code) [self.langPopup selectItem:self.langPopup.lastItem];
    }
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
  crossdesk::capture::PrepareTranslation();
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
        const double aspect = static_cast<double>(CGImageGetWidth(s->sourceImage_)) /
                              std::max<size_t>(1, CGImageGetHeight(s->sourceImage_));
        s->ocrBlocks_ = crossdesk::capture::MergeParagraphs(blocks, aspect);
        s->originalText_ = full_text;
        s.origTextView.string = crossdesk::capture::ToNSString(full_text);
        [s runTranslateOnly];
      });
}

- (void)runTranslateOnly {
  if (ocrBlocks_.empty()) return;
  self.statusLabel.stringValue = @"正在翻译...";
  const NSUInteger request = ++translateRequest_;
  __weak YDTranslateResultWindow* weakSelf = self;
  crossdesk::capture::RunTranslateBlocksAsync(
      ocrBlocks_,
      crossdesk::capture::ResolveTargetLanguage(
          crossdesk::capture::PreferredTargetLanguage(), originalText_),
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
        if (CGImageRef image = crossdesk::capture::CreateTranslatedImage(
                s->sourceImage_, s->ocrBlocks_, s->translatedBlocks_)) {
          s.renderedOverlay = [[NSImage alloc]
              initWithCGImage:image
                         size:NSMakeSize(CGImageGetWidth(image), CGImageGetHeight(image))];
          CGImageRelease(image);
        }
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
  const auto& languages = crossdesk::capture::TranslateLanguages();
  const NSInteger index = self.langPopup.indexOfSelectedItem;
  if (index < 0 || index >= static_cast<NSInteger>(languages.size())) return;
  crossdesk::capture::SetPreferredTargetLanguage(languages[index].code);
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

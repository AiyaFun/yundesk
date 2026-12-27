#include "features/capture/ocr_translate_mac.h"

#if defined(__APPLE__)

#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <utility>

#include "features/capture/capture_paths.h"
#include "features/capture/capture_style_mac.h"
#include "features/capture/recognizer_mac.h"
#include "features/capture/system_translation_mac.h"
#include "features/capture/text_replace.h"
#include "filesystem_utf8.h"
#include "rd_log.h"

// Hands a redirection back instead of following it.
@interface YDNoRedirection : NSObject <NSURLSessionTaskDelegate>
@end
@implementation YDNoRedirection
- (void)URLSession:(NSURLSession*)session
                          task:(NSURLSessionTask*)task
    willPerformHTTPRedirection:(NSHTTPURLResponse*)response
                    newRequest:(NSURLRequest*)request
             completionHandler:(void (^)(NSURLRequest*))completionHandler {
  (void)session, (void)task, (void)response, (void)request;
  completionHandler(nil);
}
@end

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
// Main thread only.
NSURLSession* g_translate_session = nil;

NSURLSession* TranslateSession() {
  if (!g_translate_session) {
    NSURLSessionConfiguration* cfg = [NSURLSessionConfiguration ephemeralSessionConfiguration];
    cfg.timeoutIntervalForRequest = 10.0;
    cfg.timeoutIntervalForResource = 15.0;
    g_translate_session = [NSURLSession sessionWithConfiguration:cfg];
  }
  return g_translate_session;
}

// Makes the next request open a new connection. One that was kept can be dead: the
// server or a proxy closes it when idle, the Mac slept, or the network changed. The
// system does not repeat a POST by itself then.
void LeaveTranslateSession(NSURLSession* session) {
  if (g_translate_session != session) return;  // left already
  g_translate_session = nil;
  [session finishTasksAndInvalidate];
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
// Without an answer after this time the first service is asked once more over a new
// connection. Long texts take longer.
double FreshConnectionDelay(NSUInteger characters) { return std::min(1.5 + characters / 4000.0, 4.0); }
// After that, both are asked at once for this long.
constexpr CFTimeInterval kSlowServiceMemory = 300.0;
constexpr NSUInteger kSecondServiceMaxCharacters = 500;
// The first service refuses a network that asks too often. Going on would only make it
// last longer, so it is left alone for this long.
constexpr CFTimeInterval kRefusalMemory = 600.0;
constexpr NSInteger kTooManyRequests = 429;

// Main thread only.
CFTimeInterval g_first_service_slow_until = 0.0;
CFTimeInterval g_first_service_refused_until = 0.0;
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
  bool system_fallback = false;
  bool system_asked = false;
  bool system_running = false;
  bool languages_missing = false;
  bool refused = false;
  int first_asked = 0;
  int first_running = 0;
  bool second_asked = false;
  bool second_running = false;
};

void FinishTranslateJob(const std::shared_ptr<TranslateJob>& job, const std::string& translated) {
  if (job->finished) return;
  if (translated.empty() && (job->first_running || job->second_running || job->system_running)) return;
  job->finished = true;
  if (!translated.empty()) {
    [TranslationCache() setObject:ToNSString(translated) forKey:job->cache_key];
    job->callback(translated, "");
    return;
  }
  std::string message = crossdesk::localization::Tr("翻译请求失败，请检查网络连接");
  if (!job->error.empty()) message += " (" + job->error + ")";
  if (job->refused) {
    message = job->languages_missing
        ? crossdesk::localization::Tr("Google 暂时限制了请求，请在“翻译服务”里下载离线语言")
        : crossdesk::localization::Tr("Google 暂时限制了请求，请稍后再试，或接入自己的大模型");
  }
  LOG_WARN("Translation of {} characters failed: {}", static_cast<size_t>(job->text.length), job->error);
  if (job->system_fallback && !job->system_asked && SystemTranslationAvailable()) {
    // Without a network the system can still translate, if it has the languages.
    SystemTranslate(FromNSString(job->text), FromNSString(job->target),
                    [job, message](SystemTranslationResult result, const std::string& text) {
                      const bool done = result == SystemTranslationResult::Done;
                      job->callback(done ? text : "", done ? "" : message);
                    });
    return;
  }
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

// The first service has refused. What the system can translate by itself comes first: it
// has no limit and keeps the lines apart.
void AskWithoutFirstService(std::shared_ptr<TranslateJob> job) {
  job->refused = true;
  if (job->finished) return;
  if (!job->system_fallback || !SystemTranslationAvailable()) {
    AskSecondService(job);
    FinishTranslateJob(job, "");
    return;
  }
  if (job->system_asked) return;
  job->system_asked = job->system_running = true;
  SystemTranslate(FromNSString(job->text), FromNSString(job->target),
                  [job](SystemTranslationResult result, const std::string& text) {
                    job->system_running = false;
                    const bool done = result == SystemTranslationResult::Done;
                    job->languages_missing = result == SystemTranslationResult::NotDownloaded;
                    if (!done) AskSecondService(job);
                    FinishTranslateJob(job, done ? text : "");
                  });
}

void AskFirstService(std::shared_ptr<TranslateJob> job) {
  if (job->finished || job->first_asked >= 2) return;
  NSURLSession* session = TranslateSession();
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
  ++job->first_asked;
  ++job->first_running;
  [[session
      dataTaskWithRequest:request
        completionHandler:^(NSData* data, NSURLResponse* response, NSError* error) {
          const NSInteger status = [response isKindOfClass:NSHTTPURLResponse.class]
              ? static_cast<NSHTTPURLResponse*>(response).statusCode : 200;
          std::string translated;
          if (error || status != 200 || !ParseGoogleTranslateJson(data, translated)) translated.clear();
          std::string reason;
          if (error) reason = FromNSString(error.localizedDescription);
          else if (status != 200) reason = "HTTP " + std::to_string(status);
          dispatch_async(dispatch_get_main_queue(), ^{
            --job->first_running;
            if (!translated.empty()) {
              g_first_service_slow_until = 0.0;
              FinishTranslateJob(job, translated);
              return;
            }
            job->error = reason;
            // Only a lost connection is worth another try, not a refusal.
            if (error) {
              LeaveTranslateSession(session);
              AskFirstService(job);
            }
            if (status == kTooManyRequests) {
              g_first_service_refused_until = CACurrentMediaTime() + kRefusalMemory;
              job->first_asked = 2;  // not once more over a new connection
              if (job->first_running == 0) AskWithoutFirstService(job);
              return;
            }
            if (job->first_running > 0) return;
            g_first_service_slow_until = CACurrentMediaTime() + kSlowServiceMemory;
            AskSecondService(job);
            FinishTranslateJob(job, "");
          });
        }] resume];
}

TranslationSettings g_translation;

// Google left mainland China and what it still offers cannot be reached from there.
// Asking it anyway would only cost time and send the text abroad.
bool InMainlandChina() {
  return [[NSLocale.currentLocale objectForKey:NSLocaleCountryCode] isEqual:@"CN"];
}

bool AsksGoogle(const TranslationSettings& settings) {
  return settings.source == TranslationSource::Google ||
         (settings.source == TranslationSource::Automatic && !InMainlandChina());
}

// Translations of one service are not those of another.
std::string CachePrefix(const TranslationSettings& settings) {
  return std::string(TranslationSourceName(settings.source)) + " " + settings.model.url + " " +
         settings.model.model + " ";
}

void TranslateWithSystem(const std::string& text, const std::string& target,
                         std::function<void(std::string, std::string)> callback) {
  using Callback = std::function<void(std::string, std::string)>;
  SystemTranslate(text, target, [callback = Callback(std::move(callback))](SystemTranslationResult result,
                                                                          const std::string& translated) {
    switch (result) {
      case SystemTranslationResult::Done: callback(translated, ""); return;
      case SystemTranslationResult::NotDownloaded:
        callback("", localization::Tr("请先在“翻译服务”里下载离线翻译语言，或接入自己的大模型"));
        return;
      case SystemTranslationResult::Unsupported:
        callback("", localization::Tr("系统离线翻译不支持这种语言，请在“翻译服务”里接入自己的大模型"));
        return;
      case SystemTranslationResult::Missing:
        callback("", localization::Tr("在中国大陆，请在“翻译服务”里接入自己的大模型"));
        return;
      case SystemTranslationResult::Failed:
        callback("", localization::Tr("系统离线翻译失败，请重试"));
        return;
    }
  });
}

}  // namespace

HttpCall SystemHttp() {
  return [](const HttpRequest& request, std::function<void(const HttpAnswer&)> done) {
    static NSURLSession* session = [NSURLSession
        sessionWithConfiguration:NSURLSessionConfiguration.ephemeralSessionConfiguration
                        delegate:[[YDNoRedirection alloc] init]
                   delegateQueue:nil];
    NSURL* url = [NSURL URLWithString:ToNSString(request.url)];
    if (!url) {
      dispatch_async(dispatch_get_main_queue(), ^{ done({0, "", "URL"}); });
      return;
    }
    NSMutableURLRequest* asked = [NSMutableURLRequest requestWithURL:url];
    asked.HTTPMethod = ToNSString(request.method);
    asked.timeoutInterval = request.timeout_seconds;
    for (const auto& [name, value] : request.headers) {
      [asked setValue:ToNSString(value) forHTTPHeaderField:ToNSString(name)];
    }
    if (!request.body.empty()) {
      asked.HTTPBody = [NSData dataWithBytes:request.body.data() length:request.body.size()];
    }
    [[session dataTaskWithRequest:asked
                completionHandler:^(NSData* data, NSURLResponse* response, NSError* error) {
                  HttpAnswer answer;
                  if (error) {
                    answer.error = FromNSString(error.localizedDescription);
                  } else {
                    answer.status = static_cast<int>(static_cast<NSHTTPURLResponse*>(response).statusCode);
                    answer.body.assign(static_cast<const char*>(data.bytes), data.length);
                  }
                  dispatch_async(dispatch_get_main_queue(), ^{ done(answer); });
                }] resume];
  };
}

void SetTranslationSettings(const TranslationSettings& settings) { g_translation = settings; }

void TestTranslationSettings(const TranslationSettings& settings,
                             std::function<void(bool, const std::string&)> done) {
  const TranslationSettings before = g_translation;
  g_translation = settings;
  // Not from the memory: the point is whether the service answers.
  [TranslationCache() removeAllObjects];
  g_first_service_refused_until = 0.0;
  TranslateTextAsync("Good morning", "zh-CN", [done = std::move(done)](std::string translated, std::string error) {
    [TranslationCache() removeAllObjects];
    done(error.empty(), error.empty() ? translated : error);
  });
  g_translation = before;
}

std::string TranslatedLabel(const std::string& target) {
  const std::string name = TranslateLanguageName(target);
  if (AsksGoogle(g_translation)) return localization::Tr("已译为 {0} · 由在线翻译服务提供", {name});
  const std::string label = localization::Tr("已译为 {0}", {name});
  return g_translation.source == TranslationSource::Model ? label + " · " + localization::Tr("我的大模型") : label;
}

bool SystemTranslationExists() { return SystemTranslationAvailable(); }

void DownloadSystemTranslation() {
  DownloadSystemLanguages([](bool done) {
    ShowCaptureToast(done ? localization::Tr("离线翻译语言已准备好") : localization::Tr("离线翻译语言没有下载完成"));
  });
}

void PrepareTranslation() {
  if (!AsksGoogle(g_translation)) return;
  const CFTimeInterval now = CACurrentMediaTime();
  if (now - g_last_translate_request < 20.0 || now < g_first_service_refused_until) return;
  g_last_translate_request = now;
  NSMutableURLRequest* request = [NSMutableURLRequest
      requestWithURL:[NSURL URLWithString:@"https://translate.googleapis.com/generate_204"]];
  request.HTTPMethod = @"HEAD";
  [[TranslateSession() dataTaskWithRequest:request] resume];
}

void TranslateTextAsync(
    const std::string& asked_text, const std::string& asked_target,
    std::function<void(std::string translated, std::string error)> callback) {
  if (!callback) return;
  // Blocks do not keep what a reference refers to.
  const std::string text = asked_text;
  const std::string target_lang = asked_target;
  if (text.empty()) {
    dispatch_async(dispatch_get_main_queue(), ^{
      callback("", "");
    });
    return;
  }

  const TranslationSettings settings = g_translation;
  NSString* const cache_key =
      ToNSString(CachePrefix(settings) + target_lang + "\n" + text);
  if (!AsksGoogle(settings)) {
    if (NSString* known = [TranslationCache() objectForKey:cache_key]) {
      dispatch_async(dispatch_get_main_queue(), ^{ callback(FromNSString(known), ""); });
      return;
    }
    const size_t length = text.size();
    const auto answered = [callback = std::move(callback), cache_key, length](const std::string& translated,
                                                                             const std::string& error) {
      if (error.empty()) [TranslationCache() setObject:ToNSString(translated) forKey:cache_key];
      else LOG_WARN("Translation of {} bytes failed: {}", length, error);
      callback(translated, error);
    };
    dispatch_async(dispatch_get_main_queue(), ^{
      if (settings.source == TranslationSource::Model) {
        TranslateWithModel(settings.model, text, target_lang, SystemHttp(), answered);
      } else {
        TranslateWithSystem(text, target_lang, answered);
      }
    });
    return;
  }

  auto job = std::make_shared<TranslateJob>();
  job->text = ToNSString(text);
  job->target = ToNSString(target_lang);
  job->cache_key = cache_key;
  job->system_fallback = settings.source == TranslationSource::Automatic;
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
    if (now < g_first_service_refused_until) {
      AskWithoutFirstService(job);
      return;
    }
    g_last_translate_request = now;
    NSURLSession* session = TranslateSession();
    AskFirstService(job);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                 int64_t(FreshConnectionDelay(job->text.length) * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
                     if (job->finished || job->first_asked > 1) return;
                     LeaveTranslateSession(session);
                     AskFirstService(job);
                   });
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

}  // namespace

static NSColor* ToNSColor(Color color) {
  return style::Rgb((color >> 16 & 255) / 255.0, (color >> 8 & 255) / 255.0, (color & 255) / 255.0);
}

static NSAttributedString* TranslatedText(const std::string& text, CGFloat font_size, NSColor* color) {
  NSMutableParagraphStyle* paragraph = [[NSMutableParagraphStyle alloc] init];
  paragraph.lineBreakMode = NSLineBreakByWordWrapping;
  return [[NSAttributedString alloc] initWithString:ToNSString(text)
                                         attributes:@{
                                           NSFontAttributeName : [NSFont systemFontOfSize:font_size],
                                           NSForegroundColorAttributeName : color,
                                           NSParagraphStyleAttributeName : paragraph,
                                         }];
}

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

  const NSStringDrawingOptions options =
      NSStringDrawingUsesLineFragmentOrigin | NSStringDrawingUsesFontLeading;
  const std::vector<TextPlacement> items = PlaceTranslations(
      {pixels.pixels.data(), pixels.width, pixels.height, false}, blocks, translated_blocks,
      [&](const std::string& text, double font_size, double max_width) -> TextSize {
        NSAttributedString* string = TranslatedText(text, font_size, NSColor.blackColor);
        const NSSize size = max_width <= 0.0
            ? string.size
            : [string boundingRectWithSize:NSMakeSize(max_width, CGFLOAT_MAX) options:options].size;
        return {size.width, size.height};
      });
  for (const TextPlacement& item : items) {
    [ToNSColor(item.background) setFill];
    NSRectFill(NSMakeRect(item.box.x, h - item.box.Bottom(), item.box.w, item.box.h));
  }
  for (const TextPlacement& item : items) {
    // The rectangle must be tall enough for all lines.
    [TranslatedText(item.text, item.font_size, ToNSColor(item.color))
        drawWithRect:NSMakeRect(item.box.x + item.pad, h - item.box.Center().y - item.text_h / 2.0,
                                item.box.w - 2.0 * item.pad, item.text_h)
             options:options];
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

namespace {

// Main thread only.
bool g_recognizer_ready = false;  // nothing has to be compiled any more
std::shared_ptr<Recognizer> g_waiting_recognizer;

// One after the other. While the system still compiles, a second process would only do
// the same work once more.
dispatch_queue_t RecognitionQueue() {
  static dispatch_queue_t queue = dispatch_queue_create(
      "cn.iyunci.yundesk.recognition",
      dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0));
  return queue;
}

// Changes with every update of YunDesk and of macOS.
NSString* RecognizerVersion() {
  NSString* path = NSBundle.mainBundle.executablePath ?: @"";
  NSDate* changed = [NSFileManager.defaultManager attributesOfItemAtPath:path error:nil].fileModificationDate;
  return [NSString stringWithFormat:@"%@ %.0f", NSProcessInfo.processInfo.operatingSystemVersionString,
                                    changed.timeIntervalSince1970];
}
NSString* const kPreparedVersionKey = @"CaptureRecognizerReadyFor";

bool PreparedForThisVersion() {
  return [[NSUserDefaults.standardUserDefaults stringForKey:kPreparedVersionKey]
      isEqualToString:RecognizerVersion()];
}

bool Prepare(Preparation step, const char* name) {
  const CFTimeInterval begin = CACurrentMediaTime();
  const bool done = PrepareRecognizer(step);
  LOG_INFO("Text recognizer, {}: {} after {:.1f} s", name, done ? "ready" : "failed", CACurrentMediaTime() - begin);
  return done;
}

}  // namespace

void PrepareRecognition() {
  if (!g_recognizer_ready && !PreparedForThisVersion()) return;  // is on its way
  g_recognizer_ready = true;
  if (!g_waiting_recognizer || !g_waiting_recognizer->Waiting()) g_waiting_recognizer = Recognizer::Start();
}

void PrepareRecognitionAfterUpdate() {
  if (g_recognizer_ready || PreparedForThisVersion()) {
    g_recognizer_ready = true;
    return;
  }
  static bool running = false;
  if (running) return;
  running = true;
  // Not while everything else is starting.
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(3 * NSEC_PER_SEC)), RecognitionQueue(), ^{
    const bool usual = Prepare(Preparation::Usual, "usual");
    dispatch_async(dispatch_get_main_queue(), ^{ g_recognizer_ready = g_recognizer_ready || usual; });
    // The rest is needed less often. Beside the queue, so that nothing waits for it.
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
      // The detection of the language sometimes takes Chinese and English for one of
      // the last two.
      const bool all = usual && Prepare(Preparation::WholeScreen, "whole screen") &&
                       Prepare(Preparation::DensePage, "dense page") &&
                       Prepare(Preparation::NarrowPage, "narrow page") &&
                       Prepare(Preparation::Hindi, "Hindi") && Prepare(Preparation::Arabic, "Arabic");
      dispatch_async(dispatch_get_main_queue(), ^{
        running = false;
        if (all) [NSUserDefaults.standardUserDefaults setObject:RecognizerVersion() forKey:kPreparedVersionKey];
      });
    });
  });
}

void WhenRecognizerIsLate(std::function<void(const std::string& status)> tell) {
  // Usually the text is there in a second. The system may have to compile its models
  // again at any time, for example when another program has replaced them.
  const double patience = g_recognizer_ready ? 5.0 : 2.0;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(patience * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
    tell(g_recognizer_ready ? localization::Tr("系统正在准备文字识别，可能要等 1 分钟左右…")
                            : localization::Tr("更新后第一次识别要准备约 1 分钟，请稍等…"));
  });
}

std::function<void()> RunVisionOcrAsync(
    CGImageRef image,
    std::function<void(std::vector<OcrBlock> blocks, std::string full_text,
                       std::string error)>
        callback) {
  if (!image) {
    dispatch_async(dispatch_get_main_queue(), ^{
      if (callback) callback({}, "", crossdesk::localization::Tr("无效的截图图像"));
    });
    return [] {};
  }

  // Everything that a stopped recognition has to know.
  struct Job {
    std::mutex mutex;
    bool stopped = false;
    std::shared_ptr<Recognizer> recognizer;
    bool Take(std::shared_ptr<Recognizer> next) {
      std::lock_guard<std::mutex> lock(mutex);
      if (!stopped) recognizer = std::move(next);
      return !stopped;
    }
    void Stop() {
      std::lock_guard<std::mutex> lock(mutex);
      stopped = true;
      if (recognizer) recognizer->Stop();
    }
  };
  const auto job = std::make_shared<Job>();
  const std::shared_ptr<Recognizer> waiting = std::exchange(g_waiting_recognizer, nullptr);
  CGImageRetain(image);
  dispatch_async(RecognitionQueue(), ^{
    __block RecognizedText text;
    const CFTimeInterval begin = CACurrentMediaTime();
    const RgbaImage pixels = job->Take(nullptr) ? ReadPixels(image) : RgbaImage();
    CGImageRelease(image);
    // The process may have given up waiting or may fail; a new one starts afresh.
    for (int attempt = 0; attempt < 2 && !pixels.pixels.empty(); ++attempt) {
      std::shared_ptr<Recognizer> recognizer = attempt == 0 && waiting && waiting->Waiting() ? waiting : Recognizer::Start();
      if (!job->Take(recognizer)) break;
      text = recognizer ? recognizer->Recognize(pixels.pixels.data(), pixels.width, pixels.height)
                        : RecognizeHere(pixels.pixels.data(), pixels.width, pixels.height);
      if (text.error.empty()) break;
      LOG_WARN("Text recognition failed: {}", text.error);
    }
    __block std::string full_text = ArrangeOcrBlocks(text.lines);
    LOG_INFO("Recognized {} lines in {:.2f} s", text.lines.size(), CACurrentMediaTime() - begin);
    dispatch_async(dispatch_get_main_queue(), ^{
      if (job->stopped) return;
      if (!text.lines.empty()) g_recognizer_ready = true;
      PrepareRecognition();  // for the next one, which often follows
      if (callback) callback(std::move(text.lines), std::move(full_text), std::move(text.error));
    });
  });
  return [job] {
    job->Stop();
    PrepareRecognition();  // another selection follows most of the time
  };
}

void RunTranslateBlocksAsync(
    const std::vector<OcrBlock>& blocks, const std::string& target_lang,
    std::function<void(std::vector<std::string> translated_blocks,
                       std::string full_translated, std::string error)>
        callback) {
  if (blocks.empty()) {
    dispatch_async(dispatch_get_main_queue(), ^{
      if (callback) callback({}, "", crossdesk::localization::Tr("未检测到可翻译的文字"));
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
      const CGFloat reveal_w = style::ButtonWidth(style::L("访达中显示"), 88.0);
      const CGFloat side_w = has_reveal ? reveal_w + 34.0 : 32.0;
      // Hints without a file are whole sentences; a path may be cut in the middle.
      const CGFloat sub_w = has_sub && !has_reveal
          ? style::TextWidth(nsSubtitle, [NSFont systemFontOfSize:11.0], 0.0) : 0.0;
      const CGFloat w = std::clamp<CGFloat>(std::ceil(std::max(title_w, sub_w)) + side_w + 8.0,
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
        NSButton* btn = style::MakePrimaryButton(crossdesk::capture::style::L("访达中显示"), panel, @selector(revealFile:),
                                                 NSMakeRect(w - 12 - reveal_w, (h - 28) / 2.0, reveal_w, 28));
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
    self.title = [@"YunDesk · " stringByAppendingString:crossdesk::capture::style::L("截图文字提取 (OCR)")];
    self.level = NSFloatingWindowLevel;
    self.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
    self.delegate = self;
    self.releasedWhenClosed = NO;
    // Panels hide with their app by default, but the point of this one is to stay
    // up while the text is used somewhere else.
    self.hidesOnDeactivate = NO;

    NSView* content = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
    content.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;

    self.statusLabel = [NSTextField labelWithString:crossdesk::capture::style::L("正在使用 Apple Vision 离线识别文字...")];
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

    const CGFloat copy_w = crossdesk::capture::style::ButtonWidth(
        crossdesk::capture::style::L("复制全文"), 94.0);
    const CGFloat translate_w = crossdesk::capture::style::ButtonWidth(
        crossdesk::capture::style::L("直接翻译"), 94.0);
    NSButton* copyBtn = crossdesk::capture::style::MakePrimaryButton(
        crossdesk::capture::style::L("复制全文"), self, @selector(copyAll:), NSMakeRect(w - 16 - copy_w, 14, copy_w, 28));
    copyBtn.keyEquivalent = @"\r";
    copyBtn.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
    [content addSubview:copyBtn];

    NSButton* trBtn = crossdesk::capture::style::MakeSecondaryButton(
        crossdesk::capture::style::L("直接翻译"), self, @selector(openTranslate:),
        NSMakeRect(w - 16 - copy_w - 8 - translate_w, 14, translate_w, 28));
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
              crossdesk::capture::style::L("识别失败：{0}", {error});
          return;
        }
        if (full_text.empty()) {
          s.statusLabel.stringValue = crossdesk::capture::style::L("未在选区中检测到文字");
          return;
        }
        s.statusLabel.stringValue =
            crossdesk::capture::style::L("识别完成 · 共 {0} 处文本块", {std::to_string(blocks.size())});
        s.textView.string = crossdesk::capture::ToNSString(full_text);
      });
  NSString* const waiting = self.statusLabel.stringValue;
  crossdesk::capture::WhenRecognizerIsLate([weakSelf, waiting](const std::string& status) {
    YDOcrResultWindow* s = weakSelf;
    if ([s.statusLabel.stringValue isEqualToString:waiting])
      s.statusLabel.stringValue = crossdesk::capture::ToNSString(status);
  });
}

- (void)copyAll:(id)sender {
  (void)sender;
  std::string text = crossdesk::capture::FromNSString(self.textView.string);
  crossdesk::capture::CopyTextToPasteboard(text);
  crossdesk::capture::ShowCaptureToast(crossdesk::localization::Tr("已复制提取的文字"));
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
    self.title = [@"YunDesk · " stringByAppendingString:crossdesk::capture::style::L("截图直接翻译")];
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
    self.statusLabel = [NSTextField labelWithString:crossdesk::capture::style::L("正在识别文字并翻译...")];
    self.statusLabel.font = [NSFont systemFontOfSize:12.0 weight:NSFontWeightMedium];
    self.statusLabel.textColor = crossdesk::capture::style::SecondaryText();
    self.statusLabel.frame = NSMakeRect(16, h - 34, 300, 18);
    self.statusLabel.autoresizingMask = NSViewMaxXMargin | NSViewMinYMargin;
    [content addSubview:self.statusLabel];

    self.modeSegment = [NSSegmentedControl
        segmentedControlWithLabels:@[ crossdesk::capture::style::L("对照文本"), crossdesk::capture::style::L("译图覆盖") ]
                      trackingMode:NSSegmentSwitchTrackingSelectOne
                            target:self
                            action:@selector(modeChanged:)];
    self.modeSegment.selectedSegment = 0;
    const CGFloat segment_w = std::max<CGFloat>(160.0, self.modeSegment.fittingSize.width);
    self.modeSegment.frame = NSMakeRect(w - 194 - segment_w, h - 38, segment_w, 24);
    self.statusLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [self.statusLabel setFrameSize:NSMakeSize(std::min<CGFloat>(300.0, w - 194 - segment_w - 24), 18)];
    self.modeSegment.autoresizingMask = NSViewMinXMargin | NSViewMinYMargin;
    [content addSubview:self.modeSegment];

    self.langPopup = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(w - 184, h - 38, 168, 24)
                                                pullsDown:NO];
    const std::string preferred = crossdesk::capture::PreferredTargetLanguage();
    for (const auto& language : crossdesk::capture::TranslateLanguages()) {
      [self.langPopup addItemWithTitle:crossdesk::capture::style::L(language.name)];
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

    // Overlay image view (hidden by default until user switches to it)
    self.overlayImageView =
        [[NSImageView alloc] initWithFrame:NSMakeRect(16, 54, w - 32, body_h)];
    self.overlayImageView.imageScaling = NSImageScaleProportionallyUpOrDown;
    self.overlayImageView.imageFrameStyle = NSImageFrameGrayBezel;
    self.overlayImageView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.overlayImageView.hidden = YES;
    [content addSubview:self.overlayImageView];

    // Bottom buttons
    const auto button_w = [](const char* key) {
      return crossdesk::capture::style::ButtonWidth(crossdesk::capture::style::L(key), 94.0);
    };
    const CGFloat copy_text_w = button_w("复制译文"), copy_image_w = button_w("复制译图");
    const CGFloat save_image_w = button_w("保存译图");
    const CGFloat copy_text_x = w - 16 - copy_text_w, copy_image_x = copy_text_x - 8 - copy_image_w;
    NSButton* copyTextBtn = crossdesk::capture::style::MakePrimaryButton(
        crossdesk::capture::style::L("复制译文"), self, @selector(copyTranslatedText:), NSMakeRect(copy_text_x, 14, copy_text_w, 28));
    copyTextBtn.keyEquivalent = @"\r";
    copyTextBtn.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
    [content addSubview:copyTextBtn];

    NSButton* copyImgBtn = crossdesk::capture::style::MakeSecondaryButton(
        crossdesk::capture::style::L("复制译图"), self, @selector(copyOverlayImage:), NSMakeRect(copy_image_x, 14, copy_image_w, 28));
    copyImgBtn.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
    [content addSubview:copyImgBtn];

    NSButton* saveImgBtn = crossdesk::capture::style::MakeSecondaryButton(
        crossdesk::capture::style::L("保存译图"), self, @selector(saveOverlayImage:),
        NSMakeRect(copy_image_x - 8 - save_image_w, 14, save_image_w, 28));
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
              crossdesk::capture::style::L("文字识别失败：{0}", {error});
          return;
        }
        if (blocks.empty()) {
          s.statusLabel.stringValue = crossdesk::capture::style::L("未检测到可翻译的文字");
          return;
        }
        const double aspect = static_cast<double>(CGImageGetWidth(s->sourceImage_)) /
                              std::max<size_t>(1, CGImageGetHeight(s->sourceImage_));
        s->ocrBlocks_ = crossdesk::capture::MergeParagraphs(blocks, aspect);
        s->originalText_ = full_text;
        s.origTextView.string = crossdesk::capture::ToNSString(full_text);
        [s runTranslateOnly];
      });
  NSString* const waiting = self.statusLabel.stringValue;
  crossdesk::capture::WhenRecognizerIsLate([weakSelf, waiting](const std::string& status) {
    YDTranslateResultWindow* s = weakSelf;
    if ([s.statusLabel.stringValue isEqualToString:waiting])
      s.statusLabel.stringValue = crossdesk::capture::ToNSString(status);
  });
}

- (void)runTranslateOnly {
  if (ocrBlocks_.empty()) return;
  self.statusLabel.stringValue = crossdesk::capture::style::L("正在翻译…");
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
            crossdesk::capture::style::L("翻译完成 · {0} 处文本块", {std::to_string(s->ocrBlocks_.size())});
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
  crossdesk::capture::ShowCaptureToast(crossdesk::localization::Tr("已复制译文"));
}

- (void)copyOverlayImage:(id)sender {
  (void)sender;
  if (!self.renderedOverlay) return;
  crossdesk::capture::CopyImageToPasteboard(self.renderedOverlay);
  crossdesk::capture::ShowCaptureToast(crossdesk::localization::Tr("已复制译图到剪贴板"));
}

- (void)saveOverlayImage:(id)sender {
  (void)sender;
  if (!self.renderedOverlay) return;
  std::string file = crossdesk::capture::MakeCapturePath(saveDir_, "translate", "png");
  if (crossdesk::capture::SaveNSImageToPng(self.renderedOverlay, file)) {
    crossdesk::capture::ShowCaptureToast(crossdesk::localization::Tr("译图已保存"), file, file);
  } else {
    crossdesk::capture::ShowCaptureToast(crossdesk::localization::Tr("译图保存失败"), crossdesk::localization::Tr("请检查保存目录的权限：{0}", {saveDir_}));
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

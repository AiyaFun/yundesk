#include "features/capture/video_editor_mac.h"

#if defined(__APPLE__)

#import <AVFoundation/AVFoundation.h>
#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>

#include <algorithm>
#include <cmath>

#include "features/capture/capture_image_mac.h"
#include "features/capture/capture_paths.h"
#include "features/capture/capture_style_mac.h"
#include "features/capture/ocr_translate_mac.h"
#include "features/capture/recording_ready.h"
#include "features/capture/trim_range.h"
#include "features/capture/video_plan.h"
#include "features/capture/video_transcoder_mac.h"
#include "rd_log.h"

namespace crossdesk {
static void LogExportError(NSError* error) {
  LOG_WARN("Video export failed: {}", error.description.UTF8String ?: "unknown");
}
}  // namespace crossdesk

namespace capture = crossdesk::capture;
namespace style = crossdesk::capture::style;

namespace {

using capture::VideoQuality;

CMTime Seconds(double seconds) { return CMTimeMakeWithSeconds(seconds, 600); }

NSString* FormatTime(double seconds) {
  const int tenths = static_cast<int>(std::round(std::max(0.0, seconds) * 10.0));
  return [NSString stringWithFormat:@"%02d:%02d.%d", tenths / 600, tenths / 10 % 60, tenths % 10];
}

unsigned long long FileSize(NSString* path) {
  return [[NSFileManager.defaultManager attributesOfItemAtPath:path error:nil] fileSize];
}

}  // namespace

// ============================================================================
// Time line: pictures, two handles and the current position
// ============================================================================
@interface YDTrimBar : NSView {
@public
  capture::TrimRange range_;
}
@property(nonatomic) double position;
@property(nonatomic, copy) void (^onSeek)(double seconds);  // while anything is dragged
@property(nonatomic, copy) void (^onRangeChanged)(void);
@end

static const int kThumbnails = 12;
static const CGFloat kHandle = 14.0;

@implementation YDTrimBar {
  NSMutableDictionary<NSNumber*, NSImage*>* thumbnails_;
  int dragging_;  // 0 nothing, 1 start, 2 end, 3 position
}

- (instancetype)initWithFrame:(NSRect)frame {
  self = [super initWithFrame:frame];
  if (self) thumbnails_ = [NSMutableDictionary dictionary];
  return self;
}

- (BOOL)acceptsFirstMouse:(NSEvent*)event { (void)event; return YES; }
- (BOOL)mouseDownCanMoveWindow { return NO; }

- (void)setThumbnail:(CGImageRef)image atIndex:(int)index {
  thumbnails_[@(index)] = [[NSImage alloc] initWithCGImage:image size:NSZeroSize];
  [self setNeedsDisplay:YES];
}

- (void)setPosition:(double)position {
  _position = position;
  [self setNeedsDisplay:YES];
}

- (NSRect)strip { return NSInsetRect(self.bounds, kHandle, 4.0); }
- (CGFloat)xForTime:(double)seconds {
  const NSRect strip = [self strip];
  return NSMinX(strip) + NSWidth(strip) * seconds / std::max(0.001, range_.Length());
}
- (double)timeForX:(CGFloat)x {
  const NSRect strip = [self strip];
  return (x - NSMinX(strip)) / std::max<CGFloat>(1.0, NSWidth(strip)) * range_.Length();
}
- (NSRect)startHandle {
  const NSRect strip = [self strip];
  return NSMakeRect([self xForTime:range_.Start()] - kHandle, NSMinY(strip) - 3.0, kHandle,
                    NSHeight(strip) + 6.0);
}
- (NSRect)endHandle {
  const NSRect strip = [self strip];
  return NSMakeRect([self xForTime:range_.End()], NSMinY(strip) - 3.0, kHandle,
                    NSHeight(strip) + 6.0);
}

- (void)resetCursorRects {
  [self addCursorRect:NSInsetRect([self startHandle], -4.0, 0) cursor:NSCursor.resizeLeftRightCursor];
  [self addCursorRect:NSInsetRect([self endHandle], -4.0, 0) cursor:NSCursor.resizeLeftRightCursor];
}

- (void)mouseDown:(NSEvent*)event {
  const NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
  // Generous targets; between two handles that touch, the nearer one.
  const CGFloat to_start = std::abs(p.x - NSMidX([self startHandle]));
  const CGFloat to_end = std::abs(p.x - NSMidX([self endHandle]));
  if (std::min(to_start, to_end) <= kHandle) {
    dragging_ = to_start <= to_end ? 1 : 2;
  } else {
    dragging_ = 3;
  }
  [self dragTo:p.x];
}
- (void)mouseDragged:(NSEvent*)event {
  [self dragTo:[self convertPoint:event.locationInWindow fromView:nil].x];
}
- (void)mouseUp:(NSEvent*)event {
  (void)event;
  dragging_ = 0;
  [self.window invalidateCursorRectsForView:self];
}

- (void)dragTo:(CGFloat)x {
  double shown = 0.0;
  if (dragging_ == 1) {
    range_.MoveStart([self timeForX:x + kHandle / 2.0]);
    if (range_.Start() < range_.Length() * 0.004) range_.MoveStart(0.0);  // easy to put back
    shown = range_.Start();
  } else if (dragging_ == 2) {
    range_.MoveEnd([self timeForX:x - kHandle / 2.0]);
    if (range_.End() > range_.Length() * 0.996) range_.MoveEnd(range_.Length());
    shown = range_.End();
  } else {
    shown = std::clamp([self timeForX:x], range_.Start(), range_.End());
  }
  self.position = shown;
  if (dragging_ != 3 && self.onRangeChanged) self.onRangeChanged();
  if (self.onSeek) self.onSeek(shown);
}

- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  const NSRect strip = [self strip];
  [style::Neutral() setFill];
  NSRectFill(strip);
  const CGFloat cell = NSWidth(strip) / kThumbnails;
  for (int i = 0; i < kThumbnails; ++i) {
    NSImage* image = thumbnails_[@(i)];
    if (!image) continue;
    const NSRect target = NSMakeRect(NSMinX(strip) + i * cell, NSMinY(strip), cell, NSHeight(strip));
    // Fill the cell and cut what is too much, instead of distorting the picture.
    const NSSize size = image.size;
    const CGFloat scale = std::max(target.size.width / size.width, target.size.height / size.height);
    const NSSize part = NSMakeSize(target.size.width / scale, target.size.height / scale);
    [image drawInRect:target
             fromRect:NSMakeRect((size.width - part.width) / 2.0, (size.height - part.height) / 2.0,
                                 part.width, part.height)
            operation:NSCompositingOperationSourceOver
             fraction:1.0];
  }

  const NSRect start = [self startHandle];
  const NSRect end = [self endHandle];
  [[NSColor colorWithWhite:1.0 alpha:0.72] setFill];
  NSRectFillUsingOperation(NSMakeRect(NSMinX(strip), NSMinY(strip), NSMaxX(start) - NSMinX(strip),
                                      NSHeight(strip)), NSCompositingOperationSourceOver);
  NSRectFillUsingOperation(NSMakeRect(NSMinX(end), NSMinY(strip), NSMaxX(strip) - NSMinX(end),
                                      NSHeight(strip)), NSCompositingOperationSourceOver);

  [style::Accent() setFill];
  NSRectFill(NSMakeRect(NSMaxX(start), NSMaxY(start) - 3.0, NSMinX(end) - NSMaxX(start), 3.0));
  NSRectFill(NSMakeRect(NSMaxX(start), NSMinY(start), NSMinX(end) - NSMaxX(start), 3.0));
  for (const NSRect& handle : {start, end}) {
    [style::Accent() setFill];
    [[NSBezierPath bezierPathWithRoundedRect:handle xRadius:4.0 yRadius:4.0] fill];
    [NSColor.whiteColor setFill];
    [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(NSMidX(handle) - 1.25, NSMidY(handle) - 8.0,
                                                        2.5, 16.0)
                                     xRadius:1.25
                                     yRadius:1.25] fill];
  }

  const CGFloat x = std::clamp([self xForTime:self.position], NSMaxX(start), NSMinX(end));
  const NSRect needle = NSMakeRect(x - 1.5, NSMinY(self.bounds), 3.0, NSHeight(self.bounds));
  [style::Red() setFill];
  [[NSBezierPath bezierPathWithRoundedRect:needle xRadius:1.5 yRadius:1.5] fill];
}

@end

// ============================================================================
// Picture; a click plays or pauses
// ============================================================================
@interface YDPlayerView : NSView
@property(nonatomic, copy) void (^onClick)(void);
@end

@implementation YDPlayerView
- (BOOL)mouseDownCanMoveWindow { return NO; }
- (void)mouseDown:(NSEvent*)event { (void)event; if (self.onClick) self.onClick(); }
@end

// ============================================================================
// Editor window
// ============================================================================
@interface YDVideoEditorWindow : NSPanel <NSWindowDelegate>
- (instancetype)initWithPath:(NSString*)path;
@end

@implementation YDVideoEditorWindow {
  NSString* path_;
  AVURLAsset* asset_;
  AVPlayer* player_;
  id timeObserver_;
  AVAssetImageGenerator* thumbnails_;
  YDTrimBar* bar_;
  NSButton* playButton_;
  NSButton* saveButton_;
  NSButton* copyButton_;
  NSArray<NSButton*>* qualityButtons_;
  NSTextField* timeLabel_;
  NSTextField* sizeLabel_;
  VideoQuality quality_;
  int width_;
  int height_;
  double bitsPerSecond_;

  // Seeking takes longer than the mouse takes to move on; only the latest
  // position is sought after the one that is under way.
  BOOL seeking_;
  double nextSeek_;

  // One of them while something is being saved.
  AVAssetExportSession* copying_;
  YDVideoTranscoder* encoding_;
  NSTimer* progressTimer_;
  BOOL closed_;
  BOOL told_;  // where the result is
}

- (instancetype)initWithPath:(NSString*)path {
  AVURLAsset* asset = [AVURLAsset assetWithURL:[NSURL fileURLWithPath:path]];
  AVAssetTrack* track = [asset tracksWithMediaType:AVMediaTypeVideo].firstObject;
  const double duration = CMTimeGetSeconds(asset.duration);
  if (!track || !(duration > 0.0)) return nil;
  const CGSize natural = CGSizeApplyAffineTransform(track.naturalSize, track.preferredTransform);
  const CGFloat pw = std::max<CGFloat>(1.0, std::abs(natural.width));
  const CGFloat ph = std::max<CGFloat>(1.0, std::abs(natural.height));

  NSScreen* screen = NSScreen.mainScreen;
  const NSRect area = screen ? screen.visibleFrame : NSMakeRect(0, 0, 1440, 900);
  const CGFloat controls = 148.0;
  const CGFloat max_h = std::max<CGFloat>(200.0, NSHeight(area) - controls - 120.0);
  const CGFloat w = std::clamp<CGFloat>(std::min(900.0, max_h * pw / ph), 640.0, 900.0);
  const CGFloat video_h = std::clamp<CGFloat>(w * ph / pw, 200.0, std::min<CGFloat>(max_h, 560.0));
  const CGFloat h = video_h + controls;

  self = [super initWithContentRect:NSMakeRect(NSMidX(area) - w / 2.0, NSMidY(area) - h / 2.0, w, h)
                          styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                    NSWindowStyleMaskResizable
                            backing:NSBackingStoreBuffered
                              defer:NO];
  if (!self) return nil;
  path_ = [path copy];
  asset_ = asset;
  quality_ = VideoQuality::Original;
  width_ = static_cast<int>(track.naturalSize.width);
  height_ = static_cast<int>(track.naturalSize.height);
  bitsPerSecond_ = std::max<double>(track.estimatedDataRate, FileSize(path) * 8.0 / duration);
  self.title = [@"YunDesk · " stringByAppendingString:style::L("录屏")];
  self.level = NSFloatingWindowLevel;
  self.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
  self.delegate = self;
  self.releasedWhenClosed = NO;
  self.hidesOnDeactivate = NO;
  self.contentMinSize = NSMakeSize(640.0, 348.0);

  NSView* content = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
  __weak YDVideoEditorWindow* weakSelf = self;

  YDPlayerView* video = [[YDPlayerView alloc] initWithFrame:NSMakeRect(0, controls, w, video_h)];
  video.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
  player_ = [AVPlayer playerWithPlayerItem:[AVPlayerItem playerItemWithAsset:asset]];
  player_.actionAtItemEnd = AVPlayerActionAtItemEndPause;
  AVPlayerLayer* layer = [AVPlayerLayer playerLayerWithPlayer:player_];
  layer.videoGravity = AVLayerVideoGravityResizeAspect;
  layer.backgroundColor = NSColor.blackColor.CGColor;
  video.layer = layer;
  video.wantsLayer = YES;
  video.onClick = ^{ [weakSelf togglePlay:nil]; };
  [content addSubview:video];

  playButton_ = style::MakeSecondaryButton(@"▶", self, @selector(togglePlay:),
                                           NSMakeRect(16, 86, 44, 44));
  playButton_.toolTip = style::L("播放 / 暂停（空格）");
  [content addSubview:playButton_];
  bar_ = [[YDTrimBar alloc] initWithFrame:NSMakeRect(68, 82, w - 84, 52)];
  bar_.autoresizingMask = NSViewWidthSizable;
  bar_->range_ = capture::TrimRange(duration, 0.5);
  bar_.toolTip = style::L("拖动两端剪掉开头和结尾");
  bar_.onSeek = ^(double seconds) { [weakSelf showTime:seconds]; };
  bar_.onRangeChanged = ^{ [weakSelf rangeChanged]; };
  [content addSubview:bar_];

  timeLabel_ = [NSTextField labelWithString:@""];
  timeLabel_.font = [NSFont monospacedDigitSystemFontOfSize:12.0 weight:NSFontWeightMedium];
  timeLabel_.textColor = style::Text();
  timeLabel_.frame = NSMakeRect(82, 60, 330, 16);
  [content addSubview:timeLabel_];
  sizeLabel_ = [NSTextField labelWithString:@""];
  sizeLabel_.font = [NSFont systemFontOfSize:12.0];
  sizeLabel_.textColor = style::SecondaryText();
  sizeLabel_.alignment = NSTextAlignmentRight;
  sizeLabel_.lineBreakMode = NSLineBreakByTruncatingTail;
  sizeLabel_.frame = NSMakeRect(w - 236, 60, 220, 16);
  sizeLabel_.autoresizingMask = NSViewMinXMargin;
  [content addSubview:sizeLabel_];

  NSMutableArray<NSButton*>* qualities = [NSMutableArray array];
  CGFloat x = 16.0;
  struct Choice { NSString* title; NSString* tip; CGFloat width; };
  const Choice choices[] = {{style::L("原画质"), style::L("不压缩"), 70.0},
                            {style::L("较小"), style::L("压缩到约一半，最高 1080p"), 60.0},
                            {style::L("最小"), style::L("压缩到约四分之一，最高 720p，适合发微信"), 60.0}};
  for (const Choice& choice : choices) {
    const CGFloat width = style::ButtonWidth(choice.title, choice.width);
    NSButton* button = style::MakeSecondaryButton(choice.title, self, @selector(selectQuality:),
                                                  NSMakeRect(x, 16, width, 28));
    button.tag = static_cast<NSInteger>(qualities.count);
    button.toolTip = choice.tip;
    [content addSubview:button];
    [qualities addObject:button];
    x += width + 6.0;
  }
  qualityButtons_ = qualities;

  const CGFloat save_w = style::ButtonWidth(style::L("保存"), 84.0);
  const CGFloat copy_w = style::ButtonWidth(style::L("复制"), 70.0);
  saveButton_ = style::MakePrimaryButton(style::L("保存"), self, @selector(save:), NSMakeRect(w - 16 - save_w, 16, save_w, 28));
  saveButton_.toolTip = style::L("存成新文件，原来的录像会保留（回车）");
  saveButton_.autoresizingMask = NSViewMinXMargin;
  [content addSubview:saveButton_];
  copyButton_ = style::MakeSecondaryButton(style::L("复制"), self, @selector(copyVideo:),
                                           NSMakeRect(w - 16 - save_w - 8 - copy_w, 16, copy_w, 28));
  copyButton_.toolTip = style::L("保存并复制，可以直接粘贴到微信等软件里（⌘C）");
  copyButton_.autoresizingMask = NSViewMinXMargin;
  [content addSubview:copyButton_];
  self.contentView = content;

  timeObserver_ = [player_ addPeriodicTimeObserverForInterval:CMTimeMake(1, 30)
                                                        queue:dispatch_get_main_queue()
                                                   usingBlock:^(CMTime time) {
                                                     [weakSelf played:CMTimeGetSeconds(time)];
                                                   }];
  [self refreshQuality];
  [self rangeChanged];
  [self loadThumbnails:duration];
  return self;
}

- (void)dealloc { [self stopEverything]; }

- (BOOL)canBecomeKeyWindow { return YES; }

- (void)stopEverything {
  if (timeObserver_) [player_ removeTimeObserver:timeObserver_];
  timeObserver_ = nil;
  [player_ pause];
  [thumbnails_ cancelAllCGImageGeneration];
  [progressTimer_ invalidate];
  progressTimer_ = nil;
}

- (void)loadThumbnails:(double)duration {
  thumbnails_ = [AVAssetImageGenerator assetImageGeneratorWithAsset:asset_];
  thumbnails_.appliesPreferredTrackTransform = YES;
  thumbnails_.maximumSize = CGSizeMake(240, 240);
  NSMutableArray<NSValue*>* times = [NSMutableArray array];
  for (int i = 0; i < kThumbnails; ++i) {
    [times addObject:[NSValue valueWithCMTime:Seconds(duration * (i + 0.5) / kThumbnails)]];
  }
  __weak YDTrimBar* weakBar = bar_;
  [thumbnails_ generateCGImagesAsynchronouslyForTimes:times
                                    completionHandler:^(CMTime requested, CGImageRef image,
                                                        CMTime actual, AVAssetImageGeneratorResult result,
                                                        NSError* error) {
                                      (void)actual;
                                      (void)error;
                                      if (result != AVAssetImageGeneratorSucceeded || !image) return;
                                      const int index = static_cast<int>(
                                          CMTimeGetSeconds(requested) / duration * kThumbnails);
                                      CGImageRetain(image);
                                      dispatch_async(dispatch_get_main_queue(), ^{
                                        [weakBar setThumbnail:image atIndex:index];
                                        CGImageRelease(image);
                                      });
                                    }];
}

// --- playing ----------------------------------------------------------------

- (BOOL)isPlaying { return player_.rate != 0.0f; }

- (void)togglePlay:(id)sender {
  (void)sender;
  if (self.isPlaying) {
    [player_ pause];
  } else {
    const auto& range = bar_->range_;
    if (bar_.position >= range.End() - 0.05 || bar_.position < range.Start()) {
      [self showTime:range.Start()];
    }
    [player_ play];
  }
  [self refreshPlayButton];
}

- (void)refreshPlayButton { style::SetPillTitle(playButton_, self.isPlaying ? @"❚❚" : @"▶"); }

- (void)played:(double)seconds {
  if (!self.isPlaying) {
    [self refreshPlayButton];
    return;
  }
  const auto& range = bar_->range_;
  if (seconds >= range.End() - 0.02) {
    [player_ pause];
    [self showTime:range.Start()];
    [self refreshPlayButton];
    return;
  }
  bar_.position = seconds;
  [self refreshTime];
}

- (void)showTime:(double)seconds {
  if (self.isPlaying) {
    [player_ pause];
    [self refreshPlayButton];
  }
  bar_.position = seconds;
  [self refreshTime];
  nextSeek_ = seconds;
  if (!seeking_) [self seekToLatest];
}

- (void)seekToLatest {
  seeking_ = YES;
  const double target = nextSeek_;
  __weak YDVideoEditorWindow* weakSelf = self;
  [player_ seekToTime:Seconds(target)
        toleranceBefore:kCMTimeZero
         toleranceAfter:kCMTimeZero
      completionHandler:^(BOOL finished) {
        (void)finished;
        dispatch_async(dispatch_get_main_queue(), ^{
          YDVideoEditorWindow* window = weakSelf;
          if (!window) return;
          window->seeking_ = NO;
          if (window->nextSeek_ != target) [window seekToLatest];
        });
      }];
}

// --- what will be saved -----------------------------------------------------

- (BOOL)hasChanges { return bar_->range_.Changed() || quality_ != VideoQuality::Original; }

- (void)refreshTime {
  const auto& range = bar_->range_;
  timeLabel_.stringValue =
      range.Changed()
          ? style::L("{0}　剪后 {1}（原来 {2}）",
                     {FormatTime(bar_.position).UTF8String, FormatTime(range.Kept()).UTF8String,
                      FormatTime(range.Length()).UTF8String})
          : [NSString stringWithFormat:@"%@ / %@", FormatTime(bar_.position), FormatTime(range.Length())];
}

- (void)rangeChanged {
  [self refreshTime];
  [self refreshSize];
}

- (void)refreshQuality {
  for (NSButton* button in qualityButtons_) {
    const bool selected = button.tag == static_cast<NSInteger>(quality_);
    button.layer.backgroundColor = (selected ? style::Accent() : style::Neutral()).CGColor;
    button.attributedTitle =
        style::PillTitle(button.attributedTitle.string, selected ? NSColor.whiteColor : style::Text());
  }
}

- (void)selectQuality:(id)sender {
  if (self.isSaving) return;
  quality_ = static_cast<VideoQuality>([(NSButton*)sender tag]);
  [self refreshQuality];
  [self refreshSize];
}

- (void)showSize:(unsigned long long)bytes about:(BOOL)about {
  NSString* size = [NSByteCountFormatter stringFromByteCount:static_cast<long long>(bytes)
                                                  countStyle:NSByteCountFormatterCountStyleFile];
  sizeLabel_.stringValue = about ? style::L("大小约 {0}", {size.UTF8String})
                                 : style::L("大小 {0}", {size.UTF8String});
}

- (void)refreshSize {
  const auto& range = bar_->range_;
  const double share = range.Length() > 0.0 ? range.Kept() / range.Length() : 1.0;
  double bytes = FileSize(path_) * share;
  if (quality_ != VideoQuality::Original) {
    const auto plan = capture::PlanVideo(width_, height_, bitsPerSecond_, quality_);
    bytes = std::min(bytes, plan.bits_per_second * range.Kept() / 8.0);
  }
  [self showSize:static_cast<unsigned long long>(bytes) about:[self hasChanges]];
}

// --- saving -----------------------------------------------------------------

- (BOOL)isSaving { return copying_ != nil || encoding_ != nil; }

- (void)setBusy:(BOOL)busy {
  for (NSButton* button in [qualityButtons_ arrayByAddingObjectsFromArray:@[ saveButton_, copyButton_ ]]) {
    button.enabled = !busy;
    button.alphaValue = busy ? 0.5 : 1.0;
  }
}

// Calls back with the file that holds the result: the recording itself when
// there is nothing to change. Not called when it fails or is cancelled.
- (void)finish:(void (^)(NSString* path))done {
  if (self.isSaving) return;
  [player_ pause];
  [self refreshPlayButton];
  if (![self hasChanges]) {
    done(path_);
    return;
  }
  const auto& range = bar_->range_;
  const BOOL only_smaller = !range.Changed();
  const std::string source = path_.UTF8String ?: "";
  NSString* target = crossdesk::CaptureNSString(capture::MakeSiblingPath(source, "_edited", "mp4"));
  NSURL* url = [NSURL fileURLWithPath:target];
  const CMTimeRange part = CMTimeRangeFromTimeToTime(Seconds(range.Start()), Seconds(range.End()));
  __weak YDVideoEditorWindow* weakSelf = self;
  void (^ended)(NSError*) = ^(NSError* error) {
    [weakSelf savedTo:target error:error onlySmaller:only_smaller then:done];
  };

  if (quality_ == VideoQuality::Original && range.Start() <= 0.0) {
    // Only the end is cut: the rest can be copied as it is, at once and without
    // any loss.
    AVAssetExportSession* session =
        [[AVAssetExportSession alloc] initWithAsset:asset_ presetName:AVAssetExportPresetPassthrough];
    session.outputFileType = AVFileTypeMPEG4;
    session.outputURL = url;
    session.timeRange = part;
    if (!session) {
      capture::ShowCaptureToast(crossdesk::localization::Tr("导出失败"), crossdesk::localization::Tr("无法读取这个视频"));
      return;
    }
    copying_ = session;
    [session exportAsynchronouslyWithCompletionHandler:^{
      NSError* error = session.status == AVAssetExportSessionStatusCompleted
          ? nil
          : session.error ?: [NSError errorWithDomain:NSCocoaErrorDomain
                                                 code:NSUserCancelledError
                                             userInfo:nil];
      if (error) [NSFileManager.defaultManager removeItemAtURL:url error:nil];
      dispatch_async(dispatch_get_main_queue(), ^{ ended(error); });
    }];
  } else {
    encoding_ = [[YDVideoTranscoder alloc]
        initWithAsset:asset_
                range:part
                 plan:capture::PlanVideo(width_, height_, bitsPerSecond_, quality_)
               output:url];
    [encoding_ startWithCompletion:ended];
  }

  [self setBusy:YES];
  sizeLabel_.stringValue = style::L("正在导出…");
  progressTimer_ = [NSTimer scheduledTimerWithTimeInterval:0.2 repeats:YES block:^(NSTimer* timer) {
    (void)timer;
    [weakSelf showProgress];
  }];
}

- (void)showProgress {
  const double progress = encoding_ ? encoding_.progress : copying_.progress;
  sizeLabel_.stringValue =
      style::L("正在导出 {0}", {std::to_string(static_cast<int>(progress * 100.0)) + "%"});
}

- (void)savedTo:(NSString*)target
          error:(NSError*)error
    onlySmaller:(BOOL)only_smaller
           then:(void (^)(NSString* path))done {
  copying_ = nil;
  encoding_ = nil;
  if (closed_) {
    // Finished in the very moment it was given up.
    [NSFileManager.defaultManager removeItemAtPath:target error:nil];
    return;
  }
  [progressTimer_ invalidate];
  progressTimer_ = nil;
  [self setBusy:NO];
  [self refreshSize];
  if (error) {
    if ([error.domain isEqual:NSCocoaErrorDomain] && error.code == NSUserCancelledError) return;
    crossdesk::LogExportError(error);
    capture::ShowCaptureToast(crossdesk::localization::Tr("导出失败"), error.localizedDescription.UTF8String ?: "");
    return;
  }
  if (only_smaller && FileSize(target) >= FileSize(path_)) {
    // Recordings of still content are tiny already.
    [NSFileManager.defaultManager removeItemAtPath:target error:nil];
    capture::ShowCaptureToast(crossdesk::localization::Tr("原来的录像已经更小"), crossdesk::localization::Tr("没有再压缩，直接使用原文件"));
    done(path_);
    return;
  }
  done(target);
}

- (void)save:(id)sender {
  (void)sender;
  __weak YDVideoEditorWindow* weakSelf = self;
  [self finish:^(NSString* path) {
    const std::string file = path.UTF8String ?: "";
    capture::RecordingReady::Notify(file, true);
    capture::ShowCaptureToast(crossdesk::localization::Tr("录屏已保存"), file, file);
    [weakSelf closeAfterTelling];
  }];
}

- (void)copyVideo:(id)sender {
  (void)sender;
  __weak YDVideoEditorWindow* weakSelf = self;
  [self finish:^(NSString* path) {
    NSPasteboard* pasteboard = NSPasteboard.generalPasteboard;
    [pasteboard clearContents];
    if ([pasteboard writeObjects:@[ [NSURL fileURLWithPath:path] ]]) {
      const std::string file = path.UTF8String ?: "";
      capture::ShowCaptureToast(crossdesk::localization::Tr("录屏已复制，可以直接粘贴"), file, file);
      [weakSelf closeAfterTelling];
    } else {
      capture::ShowCaptureToast(crossdesk::localization::Tr("复制失败，请重试"));
    }
  }];
}

- (BOOL)performKeyEquivalent:(NSEvent*)event {
  const NSEventModifierFlags mods =
      event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagShift |
                             NSEventModifierFlagOption | NSEventModifierFlagControl);
  if (mods == NSEventModifierFlagCommand) {
    if (event.keyCode == kVK_ANSI_C) { [self copyVideo:nil]; return YES; }
    if (event.keyCode == kVK_ANSI_S) { [self save:nil]; return YES; }
    if (event.keyCode == kVK_ANSI_W) { [self performClose:nil]; return YES; }
  }
  return [super performKeyEquivalent:event];
}

- (void)keyDown:(NSEvent*)event {
  const auto& range = bar_->range_;
  switch (event.keyCode) {
    case kVK_Space: [self togglePlay:nil]; break;
    case kVK_LeftArrow:
      [self showTime:std::max(range.Start(), bar_.position - 0.1)];
      break;
    case kVK_RightArrow:
      [self showTime:std::min(range.End(), bar_.position + 0.1)];
      break;
    case kVK_Return:
    case kVK_ANSI_KeypadEnter: [self save:nil]; break;
    case kVK_Escape: [self performClose:nil]; break;
    default: [super keyDown:event];
  }
}

- (void)closeAfterTelling {
  told_ = YES;
  [self close];
}

- (void)windowWillClose:(NSNotification*)notification {
  (void)notification;
  closed_ = YES;
  if (!told_) {
    // Closing the editor does not throw the recording away.
    const std::string file = path_.UTF8String ?: "";
    capture::ShowCaptureToast(crossdesk::localization::Tr("录屏已保存"), file, file);
  }
  [copying_ cancelExport];
  [encoding_ cancel];
  [self stopEverything];
  crossdesk::ForgetCaptureWindowLater(self);
}

@end

namespace crossdesk {
namespace capture {

bool OpenVideoEditor(const std::string& path) {
  YDVideoEditorWindow* window =
      [[YDVideoEditorWindow alloc] initWithPath:CaptureNSString(path)];
  if (!window) return false;
  [OpenCaptureWindows() addObject:window];
  [NSApp activateIgnoringOtherApps:YES];
  [window makeKeyAndOrderFront:nil];
  return true;
}

}  // namespace capture
}  // namespace crossdesk

#endif  // __APPLE__

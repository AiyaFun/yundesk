#include "features/capture/long_image_window_mac.h"

#if defined(__APPLE__)

#import <Carbon/Carbon.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "features/capture/capture_image_mac.h"
#include "features/capture/capture_paths.h"
#include "features/capture/capture_style_mac.h"
#include "features/capture/live_text_view_mac.h"
#include "features/capture/ocr_translate_mac.h"
#include "features/capture/selection_translate_mac.h"
#include "features/capture/trim_range.h"

namespace capture = crossdesk::capture;
namespace style = crossdesk::capture::style;

// ============================================================================
// Preview while scrolling
// ============================================================================
@interface YDLongPreviewView : NSView
@property(nonatomic, strong) NSImage* image;
@end

@implementation YDLongPreviewView
- (BOOL)isFlipped { return YES; }
- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  if (!self.image) return;
  const CGFloat width = NSWidth(self.bounds);
  const CGFloat height = std::round(width * self.image.size.height / self.image.size.width);
  const CGFloat y = std::min<CGFloat>(0.0, NSHeight(self.bounds) - height);
  [self.image drawInRect:NSMakeRect(0, y, width, height)
                fromRect:NSZeroRect
               operation:NSCompositingOperationSourceOver
                fraction:1.0
          respectFlipped:YES
                   hints:nil];
}
@end

@implementation YDLongPreviewPanel {
  YDLongPreviewView* view_;
  NSTextField* label_;
}

+ (instancetype)panelBesideRegion:(NSRect)region onScreen:(NSScreen*)screen {
  const NSRect area = NSInsetRect(screen.visibleFrame, 12.0, 12.0);
  const CGFloat w = 172.0;
  const CGFloat h = std::clamp<CGFloat>(NSHeight(region), 240.0, NSHeight(area));
  CGFloat x = NSMaxX(region) + 18.0;
  if (x + w > NSMaxX(area)) x = NSMinX(region) - w - 18.0;
  if (x < NSMinX(area)) x = NSMaxX(area) - w;  // no room beside it
  const CGFloat y = std::clamp<CGFloat>(NSMaxY(region) - h, NSMinY(area), NSMaxY(area) - h);

  YDLongPreviewPanel* panel = [[YDLongPreviewPanel alloc]
      initWithContentRect:NSMakeRect(x, y, w, h)
                styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                  backing:NSBackingStoreBuffered
                    defer:NO];
  panel.level = NSFloatingWindowLevel + 7;
  panel.animationBehavior = NSWindowAnimationBehaviorNone;
  panel.opaque = NO;
  panel.backgroundColor = NSColor.clearColor;
  panel.hasShadow = YES;
  panel.ignoresMouseEvents = YES;
  panel.releasedWhenClosed = NO;
  panel.collectionBehavior =
      NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorTransient;
  [panel build];
  return panel;
}

- (void)build {
  const NSSize size = self.frame.size;
  NSView* root = style::MakePanelBackground(NSMakeRect(0, 0, size.width, size.height));
  label_ = [NSTextField labelWithString:style::L("长图预览")];
  label_.font = [NSFont systemFontOfSize:11.0 weight:NSFontWeightMedium];
  label_.textColor = style::SecondaryText();
  label_.alignment = NSTextAlignmentCenter;
  label_.frame = NSMakeRect(8, 6, size.width - 16, 15);
  [root addSubview:label_];
  view_ = [[YDLongPreviewView alloc]
      initWithFrame:NSMakeRect(10, 26, size.width - 20, size.height - 36)];
  view_.wantsLayer = YES;
  view_.layer.masksToBounds = YES;
  view_.layer.cornerRadius = 4.0;
  view_.layer.backgroundColor = style::Neutral().CGColor;
  [root addSubview:view_];
  self.contentView = root;
}

- (void)showPreview:(const crossdesk::ScrollPreview&)preview {
  if (preview.Height() <= 0) return;
  NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
                                                                  pixelsWide:preview.Width()
                                                                  pixelsHigh:preview.Height()
                                                               bitsPerSample:8
                                                             samplesPerPixel:4
                                                                    hasAlpha:YES
                                                                    isPlanar:NO
                                                              colorSpaceName:NSDeviceRGBColorSpace
                                                                 bytesPerRow:preview.Width() * 4
                                                                bitsPerPixel:32];
  if (!rep) return;
  std::copy(preview.RgbaPixels().begin(), preview.RgbaPixels().end(), rep.bitmapData);
  NSImage* image = [[NSImage alloc] initWithSize:NSMakeSize(preview.Width(), preview.Height())];
  [image addRepresentation:rep];
  view_.image = image;
  [view_ setNeedsDisplay:YES];
}

@end

// ============================================================================
// Viewer
// ============================================================================

// One of the two edges that cut the picture.
@interface YDCutHandle : NSView
@property(nonatomic) BOOL atTop;
@property(nonatomic, copy) void (^onMoved)(CGFloat y);  // in the superview
@end

@implementation YDCutHandle
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent*)event { (void)event; return YES; }
- (BOOL)mouseDownCanMoveWindow { return NO; }
- (void)resetCursorRects { [self addCursorRect:self.bounds cursor:NSCursor.resizeUpDownCursor]; }
- (void)mouseDown:(NSEvent*)event { (void)event; }
- (void)mouseDragged:(NSEvent*)event {
  [self.superview autoscroll:event];
  if (self.onMoved) {
    self.onMoved([self.superview convertPoint:event.locationInWindow fromView:nil].y);
  }
}
- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  const CGFloat line = self.atTop ? 0.0 : NSHeight(self.bounds) - 3.0;
  [style::Accent() setFill];
  NSRectFill(NSMakeRect(0, line, NSWidth(self.bounds), 3.0));
  NSDictionary* attributes = @{
    NSFontAttributeName : [NSFont systemFontOfSize:10.5 weight:NSFontWeightSemibold],
    NSForegroundColorAttributeName : NSColor.whiteColor,
  };
  NSString* title = [@"↕ " stringByAppendingString:style::L("拖动裁剪")];
  const NSSize size = [title sizeWithAttributes:attributes];
  const CGFloat grip_w = std::max<CGFloat>(92.0, size.width + 20.0);
  const NSRect grip = NSMakeRect(NSMidX(self.bounds) - grip_w / 2.0,
                                 self.atTop ? 0.0 : NSHeight(self.bounds) - 18.0, grip_w, 18.0);
  [[NSBezierPath bezierPathWithRoundedRect:grip xRadius:6.0 yRadius:6.0] fill];
  [title drawAtPoint:NSMakePoint(NSMidX(grip) - size.width / 2.0, NSMidY(grip) - size.height / 2.0)
      withAttributes:attributes];
}
@end

@interface YDLongImageView : NSView {
@public
  CGImageRef image_;
  capture::TrimRange rows_;
}
@property(nonatomic, strong) YDLiveTextView* liveText;
@property(nonatomic, strong) YDCutHandle* topHandle;
@property(nonatomic, strong) YDCutHandle* bottomHandle;
@property(nonatomic, copy) void (^onCutChanged)(void);
@end

@implementation YDLongImageView

- (instancetype)initWithImage:(CGImageRef)image {
  self = [super initWithFrame:NSMakeRect(0, 0, 100, 100)];
  if (self) {
    image_ = CGImageRetain(image);
    rows_ = capture::TrimRange(CGImageGetHeight(image), 64.0);
    self.liveText = [[YDLiveTextView alloc] initWithFrame:self.bounds];
    self.liveText.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.liveText.takesKeyboard = YES;
    [self addSubview:self.liveText];
    __weak YDLongImageView* weakSelf = self;
    self.topHandle = [[YDCutHandle alloc] initWithFrame:NSMakeRect(0, 0, 100, 20)];
    self.topHandle.atTop = YES;
    self.topHandle.onMoved = ^(CGFloat y) {
      YDLongImageView* view = weakSelf;
      if (!view) return;
      view->rows_.MoveStart([view rowAt:y]);
      [view cutChanged];
    };
    self.bottomHandle = [[YDCutHandle alloc] initWithFrame:NSMakeRect(0, 0, 100, 20)];
    self.bottomHandle.onMoved = ^(CGFloat y) {
      YDLongImageView* view = weakSelf;
      if (!view) return;
      view->rows_.MoveEnd([view rowAt:y]);
      [view cutChanged];
    };
    [self addSubview:self.topHandle];
    [self addSubview:self.bottomHandle];
  }
  return self;
}

- (void)dealloc { CGImageRelease(image_); }

- (BOOL)isFlipped { return YES; }
- (BOOL)isOpaque { return YES; }

- (CGFloat)pointsPerRow { return NSHeight(self.bounds) / CGImageGetHeight(image_); }
- (double)rowAt:(CGFloat)y { return std::round(y / [self pointsPerRow]); }

- (void)cutChanged {
  [self placeHandles];
  [self setNeedsDisplay:YES];
  if (self.onCutChanged) self.onCutChanged();
}

- (void)placeHandles {
  const CGFloat scale = [self pointsPerRow];
  const CGFloat width = NSWidth(self.bounds);
  self.topHandle.frame = NSMakeRect(0, rows_.Start() * scale, width, 20);
  self.bottomHandle.frame = NSMakeRect(0, rows_.End() * scale - 20, width, 20);
}

- (void)fitWidth:(CGFloat)width {
  [self setFrameSize:NSMakeSize(width, std::round(width * CGImageGetHeight(image_) /
                                                  CGImageGetWidth(image_)))];
  [self placeHandles];
  [self setNeedsDisplay:YES];
}

- (void)drawRect:(NSRect)dirtyRect {
  // Only the visible part is taken from the picture, which may be very tall.
  const CGFloat scale = [self pointsPerRow];
  const NSRect dirty = NSIntersectionRect(dirtyRect, self.bounds);
  if (NSIsEmptyRect(dirty)) return;
  const CGFloat total = CGImageGetHeight(image_);
  const CGFloat first = std::max<CGFloat>(0.0, std::floor(NSMinY(dirty) / scale) - 1.0);
  const CGFloat last = std::min<CGFloat>(total, std::ceil(NSMaxY(dirty) / scale) + 1.0);
  CGImageRef part = CGImageCreateWithImageInRect(
      image_, CGRectMake(0, first, CGImageGetWidth(image_), last - first));
  if (part) {
    CGContextRef ctx = NSGraphicsContext.currentContext.CGContext;
    CGContextSaveGState(ctx);
    CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
    // The view is flipped, images are not.
    CGContextTranslateCTM(ctx, 0, last * scale);
    CGContextScaleCTM(ctx, 1, -1);
    CGContextDrawImage(ctx, CGRectMake(0, 0, NSWidth(self.bounds), (last - first) * scale), part);
    CGContextRestoreGState(ctx);
    CGImageRelease(part);
  }
  [[NSColor colorWithWhite:0.0 alpha:0.55] setFill];
  const NSRect cut_top = NSMakeRect(0, 0, NSWidth(self.bounds), rows_.Start() * scale);
  const NSRect cut_bottom = NSMakeRect(0, rows_.End() * scale, NSWidth(self.bounds),
                                       (total - rows_.End()) * scale);
  NSRectFillUsingOperation(NSIntersectionRect(cut_top, dirty), NSCompositingOperationSourceOver);
  NSRectFillUsingOperation(NSIntersectionRect(cut_bottom, dirty), NSCompositingOperationSourceOver);
}

@end

@interface YDLongImageWindow : NSPanel <NSWindowDelegate>
- (instancetype)initWithImage:(CGImageRef)image
                        scale:(CGFloat)scale
                      saveDir:(const std::string&)dir;
@end

@implementation YDLongImageWindow {
  YDLongImageView* picture_;
  NSScrollView* scroll_;
  NSTextField* status_;
  NSButton* copyTextButton_;
  std::string saveDir_;
  capture::ImageText text_;
  BOOL recognized_;
  std::string textState_;
  BOOL kept_;    // copied or saved since the last change
  BOOL warned_;  // that closing would lose the picture
}

static const CGFloat kBarHeight = 54.0;

- (instancetype)initWithImage:(CGImageRef)image
                        scale:(CGFloat)scale
                      saveDir:(const std::string&)dir {
  NSScreen* screen = NSScreen.mainScreen;
  const NSRect area = screen ? screen.visibleFrame : NSMakeRect(0, 0, 1440, 900);
  const CGFloat points = CGImageGetWidth(image) / std::max<CGFloat>(1.0, scale);
  const CGFloat w = std::clamp<CGFloat>(points, 620.0, std::min<CGFloat>(1000.0, NSWidth(area) - 80));
  const CGFloat h = std::clamp<CGFloat>(w * CGImageGetHeight(image) / CGImageGetWidth(image) + kBarHeight,
                                        360.0, NSHeight(area) - 80);
  self = [super initWithContentRect:NSMakeRect(NSMidX(area) - w / 2.0, NSMidY(area) - h / 2.0, w, h)
                          styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                    NSWindowStyleMaskResizable
                            backing:NSBackingStoreBuffered
                              defer:NO];
  if (!self) return nil;
  saveDir_ = dir;
  textState_ = crossdesk::localization::Tr("正在识别文字…");
  self.title = [@"YunDesk · " stringByAppendingString:style::L("长图")];
  self.level = NSFloatingWindowLevel;
  self.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
  self.delegate = self;
  self.releasedWhenClosed = NO;
  self.hidesOnDeactivate = NO;
  self.contentMinSize = NSMakeSize(620.0, 300.0);

  NSView* content = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
  scroll_ = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, kBarHeight, w, h - kBarHeight)];
  scroll_.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
  scroll_.hasVerticalScroller = YES;
  scroll_.scrollerStyle = NSScrollerStyleOverlay;
  scroll_.allowsMagnification = YES;
  scroll_.minMagnification = 1.0;
  scroll_.maxMagnification = 4.0;
  scroll_.backgroundColor = style::Neutral();
  picture_ = [[YDLongImageView alloc] initWithImage:image];
  scroll_.documentView = picture_;
  [content addSubview:scroll_];

  status_ = [NSTextField labelWithString:@""];
  status_.font = [NSFont systemFontOfSize:12.0];
  status_.textColor = style::SecondaryText();
  status_.lineBreakMode = NSLineBreakByTruncatingTail;
  status_.autoresizingMask = NSViewWidthSizable;
  status_.frame = NSMakeRect(16, 19, w - 16 - 372, 16);
  [content addSubview:status_];

  CGFloat x = w - 16;
  const auto add = [&](NSButton* button) {
    x -= NSWidth(button.frame);
    [button setFrameOrigin:NSMakePoint(x, 13)];
    x -= 8.0;
    button.autoresizingMask = NSViewMinXMargin;
    [content addSubview:button];
  };
  NSButton* copy = style::MakePrimaryButton(style::L("复制图片"), self, @selector(copyPicture:),
                                            NSMakeRect(0, 0, style::ButtonWidth(style::L("复制图片"), 84.0), 28));
  copy.toolTip = style::L("回车键");
  add(copy);
  NSButton* save = style::MakeSecondaryButton(style::L("保存"), self, @selector(savePicture:),
                                              NSMakeRect(0, 0, style::ButtonWidth(style::L("保存"), 64.0), 28));
  save.toolTip = @"⌘S";
  add(save);
  add(style::MakeSecondaryButton(style::L("翻译"), self, @selector(translate:),
                                 NSMakeRect(0, 0, style::ButtonWidth(style::L("翻译"), 64.0), 28)));
  copyTextButton_ = style::MakeSecondaryButton(style::L("复制全部文字"), self, @selector(copyText:),
                                               NSMakeRect(0, 0, std::max(style::ButtonWidth(style::L("复制全部文字"), 108.0),
                                                                style::ButtonWidth(style::L("复制 {0} 个字", {"8888"}), 108.0)), 28));
  add(copyTextButton_);
  [status_ setFrameSize:NSMakeSize(std::max<CGFloat>(60.0, x - 16.0), 16)];

  self.contentView = content;
  [self fitPicture];
  __weak YDLongImageWindow* weakSelf = self;
  picture_.onCutChanged = ^{ [weakSelf cutChanged]; };
  picture_.liveText.onSelectionChanged = ^{ [weakSelf refresh]; };
  self.initialFirstResponder = picture_.liveText;
  [self refresh];
  [self recognize];
  return self;
}

- (BOOL)canBecomeKeyWindow { return YES; }

- (void)fitPicture {
  // Keep the same part in view while the window changes its width.
  const CGFloat before = NSHeight(picture_.frame);
  const NSPoint origin = scroll_.contentView.bounds.origin;
  [picture_ fitWidth:NSWidth(scroll_.contentView.frame)];
  if (before > 0.0) {
    [picture_ scrollPoint:NSMakePoint(origin.x, origin.y * NSHeight(picture_.frame) / before)];
  }
}

- (void)windowDidResize:(NSNotification*)notification {
  (void)notification;
  [self fitPicture];
}

- (void)recognize {
  __weak YDLongImageWindow* weakSelf = self;
  capture::RunVisionOcrAsync(
      picture_->image_,
      [weakSelf](std::vector<capture::OcrBlock> blocks, std::string text, std::string error) {
        (void)text;
        YDLongImageWindow* window = weakSelf;
        if (!window) return;
        window->text_ = capture::ImageText(std::move(blocks));
        window->textState_ = !error.empty() ? crossdesk::localization::Tr("文字识别失败")
                             : window->text_.Empty() ? crossdesk::localization::Tr("没有识别到文字") : crossdesk::localization::Tr("文字可以直接选中");
        [window->picture_.liveText setText:window->text_];
        window->recognized_ = YES;
        [window refresh];
      });
  capture::WhenRecognizerIsLate([weakSelf](const std::string& status) {
    YDLongImageWindow* window = weakSelf;
    if (!window || window->recognized_) return;
    window->textState_ = status;
    [window refresh];
  });
}

- (void)refresh {
  const NSUInteger count = picture_.liveText.selectedCount;
  const int height = static_cast<int>(picture_->rows_.Kept());
  if (!warned_) {
    status_.textColor = style::SecondaryText();
    status_.stringValue = [NSString stringWithFormat:@"%zu × %d · %@", CGImageGetWidth(picture_->image_),
                                                     height, crossdesk::CaptureNSString(textState_)];
  }
  style::SetPillTitle(copyTextButton_, count > 0 ? style::L("复制 {0} 个字", {std::to_string(count)})
                                                 : style::L("复制全部文字"));
  copyTextButton_.enabled = picture_.liveText.hasText;
}

- (void)cutChanged {
  kept_ = NO;
  warned_ = NO;
  [self refresh];
}

// The caller releases it.
- (CGImageRef)finishedPicture {
  const auto& rows = picture_->rows_;
  if (!rows.Changed()) return CGImageRetain(picture_->image_);
  return CGImageCreateWithImageInRect(
      picture_->image_, CGRectMake(0, rows.Start(), CGImageGetWidth(picture_->image_), rows.Kept()));
}

- (void)copyPicture:(id)sender {
  (void)sender;
  CGImageRef image = [self finishedPicture];
  const bool copied = crossdesk::CopyCGImageToPasteboard(image);
  CGImageRelease(image);
  kept_ = kept_ || copied;
  capture::ShowCaptureToast(copied ? crossdesk::localization::Tr("长图已复制到剪贴板") : crossdesk::localization::Tr("长图复制失败"));
}

- (void)savePicture:(id)sender {
  (void)sender;
  CGImageRef image = [self finishedPicture];
  const std::string path = capture::MakeCapturePath(saveDir_, "longshot", "png");
  const bool saved = crossdesk::SaveCGImageToPng(image, path);
  CGImageRelease(image);
  kept_ = kept_ || saved;
  if (saved) {
    capture::ShowCaptureToast(crossdesk::localization::Tr("长图已保存"), path, path);
  } else {
    capture::ShowCaptureToast(crossdesk::localization::Tr("保存失败"), crossdesk::localization::Tr("请检查保存目录的权限：{0}", {saveDir_}));
  }
}

// The selection, or everything that is not cut off.
- (NSString*)wantedText {
  if (picture_.liveText.selectedCount > 0) return picture_.liveText.selectedText;
  const double total = CGImageGetHeight(picture_->image_);
  std::vector<capture::OcrBlock> kept;
  for (const auto& line : text_.Lines()) {
    const double row = (line.y + line.h / 2.0) * total;
    if (row >= picture_->rows_.Start() && row < picture_->rows_.End()) kept.push_back(line);
  }
  return crossdesk::CaptureNSString(capture::ImageText(std::move(kept)).Text({{}, {}, true}));
}

- (void)copyText:(id)sender {
  (void)sender;
  NSString* text = [self wantedText];
  if (crossdesk::CopyTextToPasteboard(text)) {
    capture::ShowCaptureToast(crossdesk::localization::Tr("文字已复制"));
  } else {
    capture::ShowCaptureToast(text.length ? crossdesk::localization::Tr("复制失败，请重试") : crossdesk::localization::Tr("这里没有文字"));
  }
}

- (void)translate:(id)sender {
  (void)sender;
  if (picture_.liveText.selectedCount > 0) {
    capture::TranslateText(picture_.liveText.selectedText, NSEvent.mouseLocation);
    return;
  }
  CGImageRef image = [self finishedPicture];
  capture::ShowTranslateResultWindow(image, saveDir_);
  CGImageRelease(image);
}

- (BOOL)performKeyEquivalent:(NSEvent*)event {
  const NSEventModifierFlags mods =
      event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagShift |
                             NSEventModifierFlagOption | NSEventModifierFlagControl);
  if (mods == NSEventModifierFlagCommand) {
    switch (event.keyCode) {
      case kVK_ANSI_C:
        // Whatever is selected; without a selection that is the picture.
        if (picture_.liveText.selectedCount > 0) [self copyText:nil];
        else [self copyPicture:nil];
        return YES;
      case kVK_ANSI_S: [self savePicture:nil]; return YES;
      case kVK_ANSI_A: [picture_.liveText selectAll:nil]; return YES;
      case kVK_ANSI_W: [self performClose:nil]; return YES;
      default: break;
    }
  }
  return [super performKeyEquivalent:event];
}

- (void)keyDown:(NSEvent*)event {
  if (event.keyCode == kVK_Return || event.keyCode == kVK_ANSI_KeypadEnter) {
    [self copyPicture:nil];
  } else if (event.keyCode == kVK_Escape) {
    [self performClose:nil];
  } else {
    [super keyDown:event];
  }
}

// Scrolling through everything again is a lot of work, so the first attempt to
// close an unsaved picture only warns.
- (BOOL)windowShouldClose:(NSWindow*)sender {
  (void)sender;
  if (kept_ || warned_) return YES;
  warned_ = YES;
  status_.textColor = style::Red();
  status_.stringValue = style::L("还没有复制或保存，再关一次就丢弃");
  return NO;
}

- (void)windowWillClose:(NSNotification*)notification {
  (void)notification;
  crossdesk::ForgetCaptureWindowLater(self);
}

@end

namespace crossdesk {
namespace capture {

void OpenLongImage(CGImageRef image, CGFloat scale, const std::string& save_dir) {
  if (!image) return;
  YDLongImageWindow* window = [[YDLongImageWindow alloc] initWithImage:image
                                                                 scale:scale
                                                               saveDir:save_dir];
  if (!window) return;
  [OpenCaptureWindows() addObject:window];
  [NSApp activateIgnoringOtherApps:YES];
  [window makeKeyAndOrderFront:nil];
}

}  // namespace capture
}  // namespace crossdesk

#endif  // __APPLE__

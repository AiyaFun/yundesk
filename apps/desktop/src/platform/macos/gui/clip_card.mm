#include "features/clipboard/clip_card.h"

#import <Cocoa/Cocoa.h>

#include <algorithm>
#include <utility>

namespace {
constexpr CGFloat kWidth = 316, kHeight = 68, kMargin = 16, kPicture = 48;
NSString* Text(const std::string& text) { return [NSString stringWithUTF8String:text.c_str()] ?: @""; }
NSColor* Gray(CGFloat white) { return [NSColor colorWithSRGBRed:white green:white blue:white alpha:1]; }
}  // namespace

// Never becomes the key window, so typing goes on where it was.
@interface YDClipCardPanel : NSPanel
@end
@implementation YDClipCardPanel
- (BOOL)canBecomeKeyWindow { return NO; }
- (BOOL)canBecomeMainWindow { return NO; }
@end

@interface YDClipCardView : NSView
@property(copy) void (^onButton)(void);
@property(copy) void (^onClose)(void);
@property BOOL hovered;
@property(strong) NSImageView* picture;
@property(strong) NSTextField* title;
@property(strong) NSTextField* detail;
@property(strong) NSButton* button;
@property(strong) NSButton* closeButton;
@property(strong) NSView* track;
@property(strong) NSView* bar;
@end

@implementation YDClipCardView
- (instancetype)initWithFrame:(NSRect)frame {
  if (!(self = [super initWithFrame:frame])) return nil;
  self.wantsLayer = YES;
  self.layer.backgroundColor = NSColor.whiteColor.CGColor;
  self.layer.cornerRadius = 12;
  self.layer.borderWidth = 0.5;
  self.layer.borderColor = Gray(0.82).CGColor;
  _picture = [[NSImageView alloc] initWithFrame:NSMakeRect(10, 10, kPicture, kPicture)];
  _picture.wantsLayer = YES;
  _picture.layer.cornerRadius = 6;
  _picture.layer.masksToBounds = YES;
  _picture.layer.backgroundColor = Gray(0.95).CGColor;
  _picture.imageScaling = NSImageScaleProportionallyUpOrDown;
  _title = [NSTextField labelWithString:@""];
  _title.font = [NSFont systemFontOfSize:12.5 weight:NSFontWeightSemibold];
  _title.textColor = Gray(0.1);
  _title.lineBreakMode = NSLineBreakByTruncatingMiddle;
  _detail = [NSTextField labelWithString:@""];
  _detail.font = [NSFont systemFontOfSize:11.5];
  _detail.textColor = Gray(0.4);
  _detail.lineBreakMode = NSLineBreakByTruncatingTail;
  _button = [NSButton buttonWithTitle:@"" target:self action:@selector(press:)];
  _button.bezelStyle = NSBezelStyleRounded;
  _button.controlSize = NSControlSizeSmall;
  _button.font = [NSFont systemFontOfSize:11.5];
  _closeButton = [NSButton buttonWithTitle:@"✕" target:self action:@selector(shut:)];
  _closeButton.bordered = NO;
  _closeButton.font = [NSFont systemFontOfSize:10];
  _closeButton.contentTintColor = Gray(0.55);
  _closeButton.hidden = YES;
  _track = [[NSView alloc] initWithFrame:NSZeroRect];
  _track.wantsLayer = YES;
  _track.layer.backgroundColor = Gray(0.9).CGColor;
  _track.layer.cornerRadius = 1.5;
  _bar = [[NSView alloc] initWithFrame:NSZeroRect];
  _bar.wantsLayer = YES;
  _bar.layer.backgroundColor =
      [NSColor colorWithSRGBRed:0.15 green:0.39 blue:0.92 alpha:1].CGColor;
  _bar.layer.cornerRadius = 1.5;
  for (NSView* view in @[ _picture, _title, _detail, _button, _closeButton, _track, _bar ])
    [self addSubview:view];
  [self addTrackingArea:[[NSTrackingArea alloc]
                            initWithRect:NSZeroRect
                                 options:NSTrackingMouseEnteredAndExited |
                                         NSTrackingActiveAlways | NSTrackingInVisibleRect
                                   owner:self
                                userInfo:nil]];
  return self;
}
- (void)press:(id)sender { if (self.onButton) self.onButton(); }
- (void)shut:(id)sender { if (self.onClose) self.onClose(); }
- (BOOL)acceptsFirstMouse:(NSEvent*)event { return YES; }
- (void)mouseEntered:(NSEvent*)event { self.hovered = YES; self.closeButton.hidden = NO; }
- (void)mouseExited:(NSEvent*)event { self.hovered = NO; self.closeButton.hidden = YES; }
- (void)arrange:(double)progress {
  const CGFloat left = _picture.hidden ? 14 : 10 + kPicture + 10;
  CGFloat right = kWidth - 12;
  if (!_button.hidden) {
    const CGFloat width = std::min<CGFloat>(110, std::max<CGFloat>(56, _button.fittingSize.width));
    _button.frame = NSMakeRect(right - width, (kHeight - 22) / 2 - 4, width, 22);
    right -= width + 8;
  }
  _closeButton.frame = NSMakeRect(kWidth - 20, kHeight - 19, 16, 16);
  _title.frame = NSMakeRect(left, 35, right - left, 18);
  _detail.frame = NSMakeRect(left, 17, right - left, 16);
  _track.hidden = _bar.hidden = progress < 0;
  _track.frame = NSMakeRect(left, 9, right - left, 3);
  _bar.frame = NSMakeRect(left, 9, (right - left) * std::clamp(progress, 0.0, 1.0), 3);
}
@end

namespace crossdesk {
namespace {
class MacClipCard : public ClipCard {
 public:
  MacClipCard(std::function<void(const std::string&)> pressed,
              std::function<void(const std::string&)> closed)
      : pressed_(std::move(pressed)), closed_(std::move(closed)) {}
  ~MacClipCard() override { Hide(); }

  void Show(const ClipCardView& view) override {
    @autoreleasepool {
      if (!panel_) Create();
      const bool fresh = view.id != id_;
      id_ = view.id;
      if (fresh) {
        NSImage* image = nil;
        if (!view.thumbnail.empty())
          image = [[NSImage alloc] initWithData:[NSData dataWithBytes:view.thumbnail.data()
                                                               length:view.thumbnail.size()]];
        view_.picture.image = image;
        view_.picture.hidden = image == nil;
      }
      view_.title.stringValue = Text(view.title);
      view_.detail.stringValue = Text(view.detail);
      view_.button.hidden = view.button.empty();
      view_.button.title = Text(view.button);
      [view_ arrange:view.progress];
      if (panel_.visible && !fresh) return;
      // On the screen that the user works on, not necessarily that of YunDesk.
      const NSPoint mouse = NSEvent.mouseLocation;
      NSScreen* screen = NSScreen.mainScreen;
      for (NSScreen* candidate in NSScreen.screens)
        if (NSPointInRect(mouse, candidate.frame)) screen = candidate;
      const NSRect area = screen.visibleFrame;
      [panel_ setFrameOrigin:NSMakePoint(NSMaxX(area) - kWidth - kMargin, NSMinY(area) + kMargin)];
      panel_.alphaValue = 1;
      [panel_ orderFrontRegardless];
    }
  }
  void Hide() override {
    if (!panel_) {
      id_.clear();
      return;
    }
    if (!panel_.visible && !view_.hovered && id_.empty()) {
      return;
    }
    if (panel_.visible) {
      [panel_ orderOut:nil];
    }
    view_.hovered = NO;
    view_.closeButton.hidden = YES;
    id_.clear();
  }
  bool Hovered() const override { return panel_ && panel_.visible && view_.hovered; }

 private:
  void Create() {
    panel_ = [[YDClipCardPanel alloc]
        initWithContentRect:NSMakeRect(0, 0, kWidth, kHeight)
                  styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                    backing:NSBackingStoreBuffered
                      defer:NO];
    panel_.level = NSStatusWindowLevel;
    panel_.opaque = NO;
    panel_.backgroundColor = NSColor.clearColor;
    panel_.hasShadow = YES;
    panel_.hidesOnDeactivate = NO;
    panel_.releasedWhenClosed = NO;
    panel_.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
    panel_.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                                NSWindowCollectionBehaviorFullScreenAuxiliary |
                                NSWindowCollectionBehaviorIgnoresCycle;
    view_ = [[YDClipCardView alloc] initWithFrame:NSMakeRect(0, 0, kWidth, kHeight)];
    view_.onButton = ^{ if (pressed_) pressed_(id_); };
    view_.onClose = ^{ if (closed_) closed_(id_); };
    panel_.contentView = view_;
  }
  const std::function<void(const std::string&)> pressed_, closed_;
  YDClipCardPanel* panel_ = nil;
  YDClipCardView* view_ = nil;
  std::string id_;
};
}  // namespace

std::unique_ptr<ClipCard> CreateClipCard(std::function<void(const std::string&)> pressed,
                                         std::function<void(const std::string&)> closed) {
  return std::make_unique<MacClipCard>(std::move(pressed), std::move(closed));
}
}  // namespace crossdesk

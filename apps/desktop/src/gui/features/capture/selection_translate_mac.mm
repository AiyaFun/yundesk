#include "features/capture/selection_translate_mac.h"

#if defined(__APPLE__)

#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <thread>

#include "features/capture/capture_style_mac.h"
#include "features/capture/ocr_translate_mac.h"
#include "platform/macos/foreign_accessibility.h"
#include "platform/macos/input/mac_injected_event.h"
#include "platform/macos/input/mac_pasteboard_types.h"
#include "rd_log.h"

namespace capture = crossdesk::capture;
namespace style = crossdesk::capture::style;

namespace {

constexpr NSUInteger kMaxCharacters = 20000;

NSString* Trimmed(NSString* text) {
  return [text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
}

// Worker thread. Null when the application does not expose its selection.
NSString* SelectionFromAccessibility() {
  AXUIElementRef focused = crossdesk::foreign_accessibility::CopyFocusedElement(0.3f);
  if (!focused) return nil;
  CFTypeRef value = nullptr;
  AXUIElementCopyAttributeValue(focused, kAXSelectedTextAttribute, &value);
  CFRelease(focused);
  if (!value) return nil;
  NSString* text = nil;
  if (CFGetTypeID(value) == CFStringGetTypeID()) {
    text = [(__bridge NSString*)value copy];
  }
  CFRelease(value);
  return Trimmed(text).length > 0 ? text : nil;
}

struct SavedClipboard {
  NSArray<NSPasteboardItem*>* items = nil;
  bool complete = true;
};

// Same limits as the paste path of the keyboard controller. A clipboard that is
// too large to keep must not be overwritten.
SavedClipboard SaveClipboard(NSPasteboard* pasteboard) {
  SavedClipboard saved;
  NSMutableArray<NSPasteboardItem*>* items = [NSMutableArray array];
  size_t total = 0;
  if (pasteboard.pasteboardItems.count > 32) saved.complete = false;
  for (NSPasteboardItem* item in pasteboard.pasteboardItems) {
    if (!saved.complete) break;
    NSPasteboardItem* copy = [[NSPasteboardItem alloc] init];
    for (NSPasteboardType type in item.types) {
      if ([type isEqual:@(crossdesk::kMacPasteboardRestoredType)]) continue;
      NSData* data = [item dataForType:type];
      if (!data) continue;
      total += data.length;
      if (total > 48 * 1024 * 1024) {
        saved.complete = false;
        break;
      }
      [copy setData:data forType:type];
    }
    if (copy.types.count > 0) [items addObject:copy];
  }
  saved.items = items;
  return saved;
}

void RestoreClipboard(NSPasteboard* pasteboard, const SavedClipboard& saved) {
  [pasteboard clearContents];
  if (saved.items.count == 0) return;
  // Tells our own clipboard sync that this is old content, not a new copy.
  [saved.items.firstObject setData:[@"1" dataUsingEncoding:NSUTF8StringEncoding]
                           forType:@(crossdesk::kMacPasteboardRestoredType)];
  [pasteboard writeObjects:saved.items];
}

void PostCopyShortcut() {
  CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
  for (const bool down : {true, false}) {
    CGEventRef event = CGEventCreateKeyboardEvent(source, kVK_ANSI_C, down);
    if (!event) continue;
    CGEventSetFlags(event, static_cast<CGEventFlags>(kCGEventFlagMaskCommand | NX_DEVICELCMDKEYMASK));
    CGEventSetIntegerValueField(event, kCGEventSourceUserData, crossdesk::kCrossDeskInjectedEvent);
    CGEventPost(kCGHIDEventTap, event);
    CFRelease(event);
  }
  if (source) CFRelease(source);
}

// Worker thread.
NSString* SelectionFromCopy(const std::function<void()>& before_clipboard_use) {
  using namespace std::chrono;
  // The shortcut that started this may still be held. Its modifiers would turn
  // the Cmd+C into something else.
  constexpr CGEventFlags kModifiers = kCGEventFlagMaskCommand | kCGEventFlagMaskShift |
                                      kCGEventFlagMaskAlternate | kCGEventFlagMaskControl;
  const auto released_by = steady_clock::now() + milliseconds(1000);
  while (CGEventSourceFlagsState(kCGEventSourceStateCombinedSessionState) & kModifiers) {
    if (steady_clock::now() > released_by) return nil;
    std::this_thread::sleep_for(milliseconds(15));
  }

  NSPasteboard* pasteboard = NSPasteboard.generalPasteboard;
  const SavedClipboard saved = SaveClipboard(pasteboard);
  if (!saved.complete) return nil;
  const NSInteger before = pasteboard.changeCount;
  dispatch_sync(dispatch_get_main_queue(), ^{
    if (before_clipboard_use) before_clipboard_use();
  });
  PostCopyShortcut();
  const auto deadline = steady_clock::now() + milliseconds(600);
  while (pasteboard.changeCount == before) {
    if (steady_clock::now() > deadline) return nil;
    std::this_thread::sleep_for(milliseconds(15));
  }
  // Some applications clear the clipboard first and write the text a bit later.
  NSString* text = nil;
  NSInteger copied = pasteboard.changeCount;
  for (int i = 0; i < 10 && text.length == 0; ++i) {
    if (i > 0) std::this_thread::sleep_for(milliseconds(20));
    copied = pasteboard.changeCount;
    text = [pasteboard stringForType:NSPasteboardTypeString];
  }
  // Leave it alone if somebody else has copied something in the meantime.
  if (pasteboard.changeCount == copied) RestoreClipboard(pasteboard, saved);
  return Trimmed(text).length > 0 ? text : nil;
}

// Our own windows are asked directly: Accessibility must not query this process
// from a worker thread.
NSString* SelectionInOwnWindow() {
  NSResponder* responder = NSApp.keyWindow.firstResponder;
  if (![responder isKindOfClass:NSTextView.class]) return nil;
  NSTextView* view = (NSTextView*)responder;
  const NSRange range = view.selectedRange;
  if (range.length == 0 || NSMaxRange(range) > view.string.length) return nil;
  return [view.string substringWithRange:range];
}

}  // namespace

// ============================================================================
// Result bubble next to the pointer
// ============================================================================
@interface YDSelectionTranslatePanel : NSPanel {
  NSString* source_;
  NSUInteger request_;
  NSPoint anchor_;
  NSPopUpButton* languagePopup_;
  NSTextField* sourceLabel_;
  NSTextField* statusLabel_;
  NSScrollView* resultScroll_;
  NSTextView* resultView_;
  NSButton* copyButton_;
  NSArray* monitors_;
}
- (instancetype)initWithSource:(NSString*)source anchor:(NSPoint)anchor;
- (void)translate;
- (void)dismiss;
@end

static YDSelectionTranslatePanel* gTranslatePanel = nil;

static const CGFloat kPanelWidth = 420.0;
static const CGFloat kPanelMargin = 14.0;

@implementation YDSelectionTranslatePanel

- (instancetype)initWithSource:(NSString*)source anchor:(NSPoint)anchor {
  self = [super initWithContentRect:NSMakeRect(0, 0, kPanelWidth, 120)
                          styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                            backing:NSBackingStoreBuffered
                              defer:NO];
  if (!self) return nil;
  source_ = [source copy];
  anchor_ = anchor;
  self.level = NSFloatingWindowLevel + 6;
  self.opaque = NO;
  self.backgroundColor = NSColor.clearColor;
  self.hasShadow = YES;
  self.hidesOnDeactivate = NO;
  self.releasedWhenClosed = NO;
  self.movableByWindowBackground = YES;
  self.collectionBehavior =
      NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;

  NSView* root = style::MakePanelBackground(NSMakeRect(0, 0, kPanelWidth, 120), 12.0);
  const CGFloat inner = kPanelWidth - 2.0 * kPanelMargin;

  languagePopup_ = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(kPanelMargin - 2, 0, 190, 26)
                                              pullsDown:NO];
  const std::string preferred = capture::PreferredTargetLanguage();
  for (const auto& language : capture::TranslateLanguages()) {
    [languagePopup_ addItemWithTitle:@(language.name)];
    if (preferred == language.code) [languagePopup_ selectItem:languagePopup_.lastItem];
  }
  languagePopup_.target = self;
  languagePopup_.action = @selector(languageChanged:);
  [root addSubview:languagePopup_];

  copyButton_ = style::MakePrimaryButton(@"复制译文", self, @selector(copyResult:),
                                         NSMakeRect(kPanelWidth - 134, 0, 80, 26));
  [root addSubview:copyButton_];
  NSButton* close = style::MakeSecondaryButton(@"✕", self, @selector(closeClicked:),
                                               NSMakeRect(kPanelWidth - 46, 0, 32, 26));
  close.toolTip = @"关闭 (Esc)";
  close.identifier = @"close";
  [root addSubview:close];

  // One line is enough to recognize the text; line breaks would hide the rest.
  NSString* preview = [[source componentsSeparatedByCharactersInSet:
                                   NSCharacterSet.newlineCharacterSet]
      componentsJoinedByString:@" "];
  sourceLabel_ = [NSTextField labelWithString:preview.length > 300 ? [preview substringToIndex:300]
                                                                   : preview];
  sourceLabel_.font = [NSFont systemFontOfSize:12.0];
  sourceLabel_.textColor = style::SecondaryText();
  sourceLabel_.lineBreakMode = NSLineBreakByTruncatingTail;
  sourceLabel_.frame = NSMakeRect(kPanelMargin, 0, inner, 16);
  [root addSubview:sourceLabel_];

  resultScroll_ = [[NSScrollView alloc] initWithFrame:NSMakeRect(kPanelMargin, 0, inner, 24)];
  resultScroll_.hasVerticalScroller = YES;
  resultScroll_.autohidesScrollers = YES;
  resultScroll_.drawsBackground = NO;
  resultScroll_.borderType = NSNoBorder;
  resultView_ = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, inner, 24)];
  resultView_.editable = NO;
  resultView_.selectable = YES;
  resultView_.drawsBackground = NO;
  resultView_.font = [NSFont systemFontOfSize:15.0];
  resultView_.textColor = style::Text();
  resultView_.textContainerInset = NSZeroSize;
  resultView_.textContainer.lineFragmentPadding = 0.0;
  resultView_.autoresizingMask = NSViewWidthSizable;
  resultScroll_.documentView = resultView_;
  [root addSubview:resultScroll_];

  statusLabel_ = [NSTextField labelWithString:@""];
  statusLabel_.font = [NSFont systemFontOfSize:11.0];
  statusLabel_.textColor = style::SecondaryText();
  statusLabel_.lineBreakMode = NSLineBreakByTruncatingTail;
  statusLabel_.frame = NSMakeRect(kPanelMargin, 0, inner, 15);
  [root addSubview:statusLabel_];

  self.contentView = root;
  [self showResult:@"" status:@"正在翻译…"];

  // Esc and a click anywhere else close the bubble. It does not take the keyboard,
  // so these are only observed: globally for other applications, locally for
  // YunDesk's own windows, which global monitors never report.
  __weak YDSelectionTranslatePanel* weakSelf = self;
  const NSEventMask clicks = NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown;
  void (^observe)(NSEvent*) = ^(NSEvent* event) {
    YDSelectionTranslatePanel* panel = weakSelf;
    // Menus of the language button are windows of their own, above this one.
    if (!panel || event.window == panel || event.window.level > panel.level) return;
    if (event.type != NSEventTypeKeyDown || event.keyCode == kVK_Escape) [panel dismiss];
  };
  NSMutableArray* monitors = [NSMutableArray array];
  id global = [NSEvent addGlobalMonitorForEventsMatchingMask:clicks | NSEventMaskKeyDown
                                                     handler:observe];
  if (global) [monitors addObject:global];
  id local = [NSEvent addLocalMonitorForEventsMatchingMask:clicks | NSEventMaskKeyDown
                                                   handler:^NSEvent*(NSEvent* event) {
                                                     observe(event);
                                                     return event;
                                                   }];
  if (local) [monitors addObject:local];
  monitors_ = monitors;
  return self;
}

- (BOOL)canBecomeKeyWindow { return YES; }
- (void)cancelOperation:(id)sender { (void)sender; [self dismiss]; }

- (void)removeMonitors {
  for (id monitor in monitors_) [NSEvent removeMonitor:monitor];
  monitors_ = nil;
}

- (void)dealloc { [self removeMonitors]; }

- (void)dismiss {
  [self removeMonitors];
  ++request_;
  [self orderOut:nil];
  if (gTranslatePanel != self) return;
  gTranslatePanel = nil;
  // Buttons call this from their own action; AppKit still uses the window then.
  dispatch_async(dispatch_get_main_queue(), ^{
    [self setDelegate:nil];
  });
}

// Lays the bubble out from the top, as tall as the text needs, and keeps it on
// the screen the pointer was on.
- (void)showResult:(NSString*)result status:(NSString*)status {
  const CGFloat inner = kPanelWidth - 2.0 * kPanelMargin;
  resultView_.string = result;
  statusLabel_.stringValue = status;
  copyButton_.hidden = result.length == 0;

  CGFloat text_h = 0.0;
  if (result.length > 0) {
    [resultView_.layoutManager ensureLayoutForTextContainer:resultView_.textContainer];
    text_h = std::ceil([resultView_.layoutManager
        usedRectForTextContainer:resultView_.textContainer].size.height);
  }
  const CGFloat body_h = std::min<CGFloat>(text_h, 320.0);
  const CGFloat height =
      kPanelMargin + 26 + 10 + 16 + 8 + (body_h > 0 ? body_h + 8 : 0) + 15 + 10;

  const NSPoint top = self.visible ? NSMakePoint(NSMinX(self.frame), NSMaxY(self.frame))
                                   : NSMakePoint(anchor_.x - 24.0, anchor_.y - 18.0);
  NSScreen* screen = NSScreen.mainScreen;
  for (NSScreen* candidate in NSScreen.screens) {
    if (NSPointInRect(anchor_, candidate.frame)) screen = candidate;
  }
  NSRect frame = NSMakeRect(top.x, top.y - height, kPanelWidth, height);
  if (screen) {
    const NSRect area = NSInsetRect(screen.visibleFrame, 8.0, 8.0);
    frame.origin.x = std::max(NSMinX(area), std::min(frame.origin.x, NSMaxX(area) - kPanelWidth));
    frame.origin.y = std::max(NSMinY(area), std::min(frame.origin.y, NSMaxY(area) - height));
  }
  [self setFrame:frame display:YES];

  CGFloat y = height - kPanelMargin - 26;
  for (NSView* view in self.contentView.subviews) {
    if (view == languagePopup_ || [view isKindOfClass:NSButton.class]) {
      [view setFrameOrigin:NSMakePoint(view.frame.origin.x, y)];
    }
  }
  y -= 10 + 16;
  sourceLabel_.frame = NSMakeRect(kPanelMargin, y, inner, 16);
  y -= 8 + body_h;
  resultScroll_.hidden = body_h <= 0;
  resultScroll_.frame = NSMakeRect(kPanelMargin, y, inner, std::max<CGFloat>(body_h, 1.0));
  statusLabel_.frame = NSMakeRect(kPanelMargin, 10, inner, 15);
}

- (void)translate {
  const NSUInteger request = ++request_;
  const std::string text = source_.UTF8String ? source_.UTF8String : "";
  const std::string target =
      capture::ResolveTargetLanguage(capture::PreferredTargetLanguage(), text);
  [self showResult:@"" status:@"正在翻译…"];
  __weak YDSelectionTranslatePanel* weakSelf = self;
  capture::TranslateTextAsync(text, target, [weakSelf, request, target](std::string translated,
                                                                       std::string error) {
    YDSelectionTranslatePanel* panel = weakSelf;
    if (!panel || panel->request_ != request) return;
    if (!error.empty()) {
      [panel showResult:@"" status:@(error.c_str()) ?: @"翻译失败"];
      return;
    }
    [panel showResult:@(translated.c_str()) ?: @""
               status:[NSString stringWithFormat:@"已译为 %@ · 由在线翻译服务提供",
                                                 @(capture::TranslateLanguageName(target).c_str())]];
  });
}

- (void)languageChanged:(id)sender {
  (void)sender;
  const auto& languages = capture::TranslateLanguages();
  const NSInteger index = languagePopup_.indexOfSelectedItem;
  if (index < 0 || index >= static_cast<NSInteger>(languages.size())) return;
  capture::SetPreferredTargetLanguage(languages[index].code);
  [self translate];
}

- (void)copyResult:(id)sender {
  (void)sender;
  NSPasteboard* pasteboard = NSPasteboard.generalPasteboard;
  [pasteboard clearContents];
  if ([pasteboard setString:resultView_.string forType:NSPasteboardTypeString]) {
    capture::ShowCaptureToast("已复制译文");
    [self dismiss];
  } else {
    capture::ShowCaptureToast("复制失败，请重试");
  }
}

- (void)closeClicked:(id)sender { (void)sender; [self dismiss]; }

@end

namespace crossdesk {
namespace capture {

namespace {

void ShowBubble(NSString* selection, NSPoint anchor) {
  [gTranslatePanel dismiss];
  if (selection.length > kMaxCharacters) {
    // Do not cut a character that takes two UTF-16 units in half.
    const NSRange last = [selection rangeOfComposedCharacterSequenceAtIndex:kMaxCharacters];
    selection = [selection substringToIndex:last.location];
    ShowCaptureToast("选中的文字太长", "只翻译前面 2 万字");
  }
  gTranslatePanel = [[YDSelectionTranslatePanel alloc] initWithSource:selection anchor:anchor];
  [gTranslatePanel orderFrontRegardless];
  [gTranslatePanel translate];
}

}  // namespace

void TranslateSelectedText(std::function<void()> before_clipboard_use) {
  const NSPoint anchor = NSEvent.mouseLocation;
  if (NSString* own = SelectionInOwnWindow()) {
    ShowBubble(own, anchor);
    return;
  }
  if (!AXIsProcessTrusted()) {
    // Opens the system's own prompt with a button to the right settings page.
    AXIsProcessTrustedWithOptions(
        (__bridge CFDictionaryRef) @{(__bridge NSString*)kAXTrustedCheckOptionPrompt : @YES});
    ShowCaptureToast("划词翻译需要“辅助功能”权限", "请在 系统设置 → 隐私与安全性 → 辅助功能 中允许 YunDesk");
    return;
  }
  // One at a time: a second run would save the first one's copy as the user's
  // clipboard.
  static bool reading = false;
  if (reading) return;
  reading = true;
  const bool own_app = NSApp.isActive;
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    @autoreleasepool {
      NSString* text = SelectionFromAccessibility();
      if (!text && !own_app) text = SelectionFromCopy(before_clipboard_use);
      dispatch_async(dispatch_get_main_queue(), ^{
        reading = false;
        if (text) {
          ShowBubble(text, anchor);
        } else if (own_app) {
          ShowCaptureToast("这里没有选中的文字", "远程画面里的文字，请用截图里的“翻译”");
        } else {
          ShowCaptureToast("没有取到选中的文字", "请先选中文字，再按快捷键");
        }
      });
    }
  });
}

}  // namespace capture
}  // namespace crossdesk

#endif  // __APPLE__

#include "features/capture/selection_translate_mac.h"

#if defined(__APPLE__)

#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <string>
#include <thread>

#include "features/capture/capture_style_mac.h"
#include "features/capture/ocr_translate_mac.h"
#include "features/capture/selection_rules.h"
#include "platform/macos/foreign_accessibility.h"
#include "platform/macos/gui/runtime/system_cursor_mac.h"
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

struct AccessibleSelection {
  NSString* text = nil;  // nil when the application does not expose it
  capture::Evidence touches_gesture = capture::Evidence::Unknown;
  bool secret = false;  // a password field
};

// Whether the selected text lies where the mouse has just been.
capture::Evidence SelectionTouches(AXUIElementRef element, const capture::MouseGesture& gesture) {
  CFTypeRef range = nullptr;
  if (AXUIElementCopyAttributeValue(element, kAXSelectedTextRangeAttribute, &range) !=
          kAXErrorSuccess ||
      !range) {
    return capture::Evidence::Unknown;
  }
  CFTypeRef value = nullptr;
  AXUIElementCopyParameterizedAttributeValue(element, kAXBoundsForRangeParameterizedAttribute,
                                             range, &value);
  CFRelease(range);
  if (!value) return capture::Evidence::Unknown;
  CGRect bounds = CGRectZero;
  const bool known = CFGetTypeID(value) == AXValueGetTypeID() &&
                     AXValueGetValue(static_cast<AXValueRef>(value), kAXValueTypeCGRect, &bounds);
  CFRelease(value);
  if (!known || bounds.size.width <= 0.0 || bounds.size.height <= 0.0) {
    return capture::Evidence::Unknown;
  }
  const CGRect path = CGRectMake(std::min(gesture.down_x, gesture.up_x),
                                 std::min(gesture.down_y, gesture.up_y),
                                 std::abs(gesture.up_x - gesture.down_x),
                                 std::abs(gesture.up_y - gesture.down_y));
  return CGRectIntersectsRect(CGRectInset(path, -20.0, -20.0), bounds) ? capture::Evidence::Yes
                                                                       : capture::Evidence::No;
}

// Worker thread.
AccessibleSelection SelectionFromAccessibility(const capture::MouseGesture* gesture) {
  AccessibleSelection selection;
  AXUIElementRef focused = crossdesk::foreign_accessibility::CopyFocusedElement(0.3f);
  if (!focused) return selection;
  CFTypeRef subrole = nullptr;
  AXUIElementCopyAttributeValue(focused, kAXSubroleAttribute, &subrole);
  if (subrole) {
    selection.secret = CFEqual(subrole, kAXSecureTextFieldSubrole);
    CFRelease(subrole);
  }
  CFTypeRef value = nullptr;
  if (!selection.secret) {
    AXUIElementCopyAttributeValue(focused, kAXSelectedTextAttribute, &value);
  }
  if (value) {
    if (CFGetTypeID(value) == CFStringGetTypeID()) {
      NSString* text = [(__bridge NSString*)value copy];
      if (Trimmed(text).length > 0) selection.text = text;
    }
    CFRelease(value);
  }
  if (selection.text && gesture) selection.touches_gesture = SelectionTouches(focused, *gesture);
  CFRelease(focused);
  return selection;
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

// Returns the change count this leaves behind.
NSInteger RestoreClipboard(NSPasteboard* pasteboard, const SavedClipboard& saved) {
  const NSInteger change = [pasteboard clearContents];
  if (saved.items.count == 0) return change;
  // Tells our own clipboard sync that this is old content, not a new copy.
  [saved.items.firstObject setData:[@"1" dataUsingEncoding:NSUTF8StringEncoding]
                           forType:@(crossdesk::kMacPasteboardRestoredType)];
  [pasteboard writeObjects:saved.items];
  return change;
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

CGEventFlags HeldModifiers() {
  return CGEventSourceFlagsState(kCGEventSourceStateCombinedSessionState) &
         (kCGEventFlagMaskCommand | kCGEventFlagMaskShift | kCGEventFlagMaskAlternate |
          kCGEventFlagMaskControl);
}

// The user is pressing Cmd+C or Cmd+X. Our own Cmd+C sets the flag of the event
// but never presses the Command key itself.
bool UserIsCopying() {
  const auto down = [](CGKeyCode key) {
    return CGEventSourceKeyState(kCGEventSourceStateCombinedSessionState, key);
  };
  return (down(kVK_Command) || down(kVK_RightCommand)) && (down(kVK_ANSI_C) || down(kVK_ANSI_X));
}

// Worker thread. With `automatic` the user has only selected text and may go on
// to copy it, which must work as if this had not happened.
NSString* SelectionFromCopy(const crossdesk::ClipboardBorrowing& borrowing, bool automatic) {
  using namespace std::chrono;
  // The shortcut that started this may still be held, or Shift after extending a
  // selection. Modifiers would turn the Cmd+C into something else. When there was
  // no shortcut, any other modifier means that the user is just pressing one.
  const auto released_by = steady_clock::now() + milliseconds(1000);
  while (const CGEventFlags held = HeldModifiers()) {
    if (automatic && held != kCGEventFlagMaskShift) return nil;
    if (steady_clock::now() > released_by) return nil;
    std::this_thread::sleep_for(milliseconds(15));
  }

  __block bool allowed = false;
  dispatch_sync(dispatch_get_main_queue(), ^{
    allowed = !borrowing.begin || borrowing.begin();
  });
  if (!allowed) return nil;
  NSPasteboard* pasteboard = NSPasteboard.generalPasteboard;
  const NSInteger before = pasteboard.changeCount;
  const auto finish = [&](NSString* text, NSInteger handled_change) {
    const auto end = borrowing.end;
    dispatch_async(dispatch_get_main_queue(), ^{
      if (end) end(static_cast<uint64_t>(handled_change));
    });
    return text;
  };

  const SavedClipboard saved = SaveClipboard(pasteboard);
  if (!saved.complete || pasteboard.changeCount != before || (automatic && HeldModifiers())) {
    return finish(nil, before);
  }
  PostCopyShortcut();
  bool user_copies = false;
  const auto deadline = steady_clock::now() + milliseconds(600);
  while (pasteboard.changeCount == before) {
    if (steady_clock::now() > deadline) return finish(nil, before);
    std::this_thread::sleep_for(milliseconds(5));
    user_copies = user_copies || UserIsCopying();
  }
  // Some applications clear the clipboard first and write the text a bit later.
  NSString* text = nil;
  NSInteger copied = pasteboard.changeCount;
  for (int i = 0; i < 10 && text.length == 0; ++i) {
    if (i > 0) std::this_thread::sleep_for(milliseconds(20));
    copied = pasteboard.changeCount;
    text = [pasteboard stringForType:NSPasteboardTypeString];
    user_copies = user_copies || UserIsCopying();
  }
  if (Trimmed(text).length == 0) text = nil;
  // The user has asked for the same copy, or somebody else has copied something
  // in the meantime: then that stays, and is synced like any other copy.
  if (user_copies || pasteboard.changeCount != copied) return finish(text, before);
  return finish(text, RestoreClipboard(pasteboard, saved));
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

std::u32string CodePoints(NSString* text) {
  NSData* data = [text dataUsingEncoding:NSUTF32LittleEndianStringEncoding];
  std::u32string result(data.length / sizeof(char32_t), U'\0');
  [data getBytes:result.data() length:result.size() * sizeof(char32_t)];
  return result;
}

// Reads selections one after the other. Two at a time would each take the other
// one's copy for the user's clipboard.
dispatch_queue_t ReadingQueue() {
  static dispatch_queue_t queue = dispatch_queue_create(
      "cn.iyunci.yundesk.selection",
      dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0));
  return queue;
}

// Counts mouse presses and shortcuts. Work for an older one is dropped.
std::atomic<uint64_t> g_latest_gesture{0};

// Reports what happens outside `panel`: globally for other applications, locally
// for YunDesk's own windows, which global monitors never report. The panels here
// do not take the keyboard, so events are only observed, never held back.
NSArray* ObserveOutside(NSPanel* panel, void (^handler)(NSEvent*)) {
  __weak NSPanel* weakPanel = panel;
  const NSEventMask mask = NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown | NSEventMaskKeyDown;
  void (^observe)(NSEvent*) = ^(NSEvent* event) {
    NSPanel* strongPanel = weakPanel;
    // Menus of the language button are windows of their own, above this one.
    if (!strongPanel || event.window == strongPanel || event.window.level > strongPanel.level) return;
    handler(event);
  };
  NSMutableArray* monitors = [NSMutableArray array];
  id global = [NSEvent addGlobalMonitorForEventsMatchingMask:mask handler:observe];
  if (global) [monitors addObject:global];
  id local = [NSEvent addLocalMonitorForEventsMatchingMask:mask
                                                   handler:^NSEvent*(NSEvent* event) {
                                                     observe(event);
                                                     return event;
                                                   }];
  if (local) [monitors addObject:local];
  return monitors;
}

void SetUpBubble(NSPanel* panel) {
  panel.level = NSFloatingWindowLevel + 6;
  panel.animationBehavior = NSWindowAnimationBehaviorNone;
  panel.opaque = NO;
  panel.backgroundColor = NSColor.clearColor;
  panel.hasShadow = YES;
  panel.hidesOnDeactivate = NO;
  panel.releasedWhenClosed = NO;
  panel.movableByWindowBackground = YES;
  panel.collectionBehavior =
      NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
}

// A frame with its top left corner at `top`, moved as needed to stay on the
// screen that contains `anchor`.
NSRect BubbleFrame(NSPoint top, NSSize size, NSPoint anchor) {
  NSScreen* screen = NSScreen.mainScreen;
  for (NSScreen* candidate in NSScreen.screens) {
    if (NSPointInRect(anchor, candidate.frame)) screen = candidate;
  }
  NSRect frame = NSMakeRect(top.x, top.y - size.height, size.width, size.height);
  if (screen) {
    const NSRect area = NSInsetRect(screen.visibleFrame, 8.0, 8.0);
    frame.origin.x = std::max(NSMinX(area), std::min(frame.origin.x, NSMaxX(area) - size.width));
    frame.origin.y = std::max(NSMinY(area), std::min(frame.origin.y, NSMaxY(area) - size.height));
  }
  return frame;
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
  NSButton* stopButton_;  // only when shown without being asked
  NSArray* monitors_;
  BOOL automatic_;
}
// `automatic`: the user has only selected text. Then the bubble stays out of the
// way: typing closes it, and it does not appear without anything to show.
- (instancetype)initWithSource:(NSString*)source anchor:(NSPoint)anchor automatic:(BOOL)automatic;
- (void)translate;
- (void)dismiss;
@end

static YDSelectionTranslatePanel* gTranslatePanel = nil;

static const CGFloat kPanelWidth = 420.0;
static const CGFloat kPanelMargin = 14.0;

@implementation YDSelectionTranslatePanel

- (instancetype)initWithSource:(NSString*)source anchor:(NSPoint)anchor automatic:(BOOL)automatic {
  self = [super initWithContentRect:NSMakeRect(0, 0, kPanelWidth, 120)
                          styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                            backing:NSBackingStoreBuffered
                              defer:NO];
  if (!self) return nil;
  source_ = [source copy];
  anchor_ = anchor;
  automatic_ = automatic;
  SetUpBubble(self);

  NSView* root = style::MakePanelBackground(NSMakeRect(0, 0, kPanelWidth, 120), 12.0);
  const CGFloat inner = kPanelWidth - 2.0 * kPanelMargin;

  languagePopup_ = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(kPanelMargin - 2, 0, 190, 26)
                                              pullsDown:NO];
  const std::string preferred = capture::PreferredTargetLanguage();
  for (const auto& language : capture::TranslateLanguages()) {
    [languagePopup_ addItemWithTitle:style::L(language.name)];
    if (preferred == language.code) [languagePopup_ selectItem:languagePopup_.lastItem];
  }
  languagePopup_.target = self;
  languagePopup_.action = @selector(languageChanged:);
  [root addSubview:languagePopup_];

  const CGFloat copy_w = style::ButtonWidth(style::L("复制译文"), 80.0);
  copyButton_ = style::MakePrimaryButton(style::L("复制译文"), self, @selector(copyResult:),
                                         NSMakeRect(kPanelWidth - 54 - copy_w, 0, copy_w, 26));
  [root addSubview:copyButton_];
  NSButton* close = style::MakeSecondaryButton(@"✕", self, @selector(closeClicked:),
                                               NSMakeRect(kPanelWidth - 46, 0, 32, 26));
  close.toolTip = style::L("关闭 (Esc)");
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
  if (automatic) {
    stopButton_ = [NSButton buttonWithTitle:style::L("关闭自动翻译") target:self action:@selector(stopAutomatic:)];
    stopButton_.bordered = NO;
    stopButton_.font = [NSFont systemFontOfSize:11.0];
    stopButton_.contentTintColor = style::Accent();
    stopButton_.toolTip = style::L("以后选中文字不再自动弹出，可在菜单栏图标里重新打开");
    [stopButton_ sizeToFit];
    [root addSubview:stopButton_];
  }

  self.contentView = root;
  [self showResult:@"" status:style::L("正在翻译…")];

  // Esc and a click anywhere else close the bubble. One that came up by itself
  // also makes way for typing, but not for Cmd+C and the like.
  __weak YDSelectionTranslatePanel* weakSelf = self;
  monitors_ = ObserveOutside(self, ^(NSEvent* event) {
    const bool shortcut = event.modifierFlags & NSEventModifierFlagCommand;
    if (event.type != NSEventTypeKeyDown || event.keyCode == kVK_Escape ||
        (automatic && !shortcut)) {
      [weakSelf dismiss];
    }
  });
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
  // Buttons call this from their own action; AppKit still uses the window then.
  dispatch_async(dispatch_get_main_queue(), ^{
    [self setDelegate:nil];
  });
  gTranslatePanel = nil;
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
  const NSRect frame = BubbleFrame(top, NSMakeSize(kPanelWidth, height), anchor_);
  [self setFrame:frame display:YES];

  CGFloat y = height - kPanelMargin - 26;
  for (NSView* view in self.contentView.subviews) {
    if (view != stopButton_ && [view isKindOfClass:NSButton.class]) {
      [view setFrameOrigin:NSMakePoint(view.frame.origin.x, y)];
    }
  }
  y -= 10 + 16;
  sourceLabel_.frame = NSMakeRect(kPanelMargin, y, inner, 16);
  y -= 8 + body_h;
  resultScroll_.hidden = body_h <= 0;
  resultScroll_.frame = NSMakeRect(kPanelMargin, y, inner, std::max<CGFloat>(body_h, 1.0));
  const CGFloat stop_w = stopButton_ ? NSWidth(stopButton_.frame) + 8.0 : 0.0;
  statusLabel_.frame = NSMakeRect(kPanelMargin, 10, inner - stop_w, 15);
  [stopButton_ setFrameOrigin:NSMakePoint(kPanelMargin + inner - NSWidth(stopButton_.frame),
                                          17.5 - NSHeight(stopButton_.frame) / 2.0)];
}

- (void)translate {
  const NSUInteger request = ++request_;
  const std::string text = source_.UTF8String ? source_.UTF8String : "";
  const std::string target =
      capture::ResolveTargetLanguage(capture::PreferredTargetLanguage(), text);
  [self showResult:@"" status:style::L("正在翻译…")];
  __weak YDSelectionTranslatePanel* weakSelf = self;
  capture::TranslateTextAsync(text, target, [weakSelf, request, target](std::string translated,
                                                                       std::string error) {
    YDSelectionTranslatePanel* panel = weakSelf;
    if (!panel || panel->request_ != request) return;
    // The first answer of an automatic bubble was not asked for. Text that is in
    // the wanted language already comes back unchanged.
    if (panel->automatic_ && request == 1) {
      const bool same = error.empty() &&
          [Trimmed(@(translated.c_str()) ?: @"")
              compare:Trimmed(panel->source_)
              options:NSCaseInsensitiveSearch] == NSOrderedSame;
      if (same || (!error.empty() && !panel.visible)) {
        [panel dismiss];
        return;
      }
    }
    if (!error.empty()) {
      [panel showResult:@"" status:@(error.c_str()) ?: style::L("翻译失败")];
      return;
    }
    [panel showResult:@(translated.c_str()) ?: @""
               status:@(capture::TranslatedLabel(target).c_str()) ?: @""];
    if (!panel.visible) [panel orderFrontRegardless];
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
    capture::ShowCaptureToast(crossdesk::localization::Tr("已复制译文"));
    [self dismiss];
  } else {
    capture::ShowCaptureToast(crossdesk::localization::Tr("复制失败，请重试"));
  }
}

- (void)closeClicked:(id)sender { (void)sender; [self dismiss]; }

- (void)stopAutomatic:(id)sender {
  (void)sender;
  capture::SetSelectionAutoTranslateEnabled(false);
  capture::ShowCaptureToast(crossdesk::localization::Tr("已关闭自动翻译"), crossdesk::localization::Tr("可以从菜单栏的 YunDesk 图标重新打开"));
  [self dismiss];
}

@end

// ============================================================================
// The question asked once before selected text is translated by itself
// ============================================================================
@interface YDAutoTranslateQuestionPanel : NSPanel {
  NSArray* monitors_;
}
@property(nonatomic, copy) void (^onAnswer)(BOOL enable);
- (instancetype)initWithAnchor:(NSPoint)anchor;
- (void)dismiss;
@end

static YDAutoTranslateQuestionPanel* gQuestionPanel = nil;

@implementation YDAutoTranslateQuestionPanel

- (instancetype)initWithAnchor:(NSPoint)anchor {
  NSString* detail_text = style::L(
      "在任何软件里选中文字，译文会马上弹出。选中的文字会发送给在线翻译"
      "服务（Google、MyMemory），密码框和链接除外。随时可以从菜单栏图标关闭。");
  NSFont* detail_font = [NSFont systemFontOfSize:12.0];
  const CGFloat width = style::TextWidth(
      style::L("以后选中文字就自动翻译？"),
      [NSFont systemFontOfSize:14.0 weight:NSFontWeightSemibold], 312.0) + 2.0 * kPanelMargin;
  const CGFloat detail_h = std::max<CGFloat>(54.0, std::ceil(
      [detail_text boundingRectWithSize:NSMakeSize(width - 2.0 * kPanelMargin - 4.0, 400.0)
                                options:NSStringDrawingUsesLineFragmentOrigin
                             attributes:@{NSFontAttributeName : detail_font}].size.height) + 6.0);
  const NSSize size = NSMakeSize(width, detail_h + 92.0);
  self = [super initWithContentRect:NSMakeRect(0, 0, size.width, size.height)
                          styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                            backing:NSBackingStoreBuffered
                              defer:NO];
  if (!self) return nil;
  SetUpBubble(self);
  NSView* root = style::MakePanelBackground(NSMakeRect(0, 0, size.width, size.height), 12.0);
  const CGFloat inner = size.width - 2.0 * kPanelMargin;

  NSTextField* title = [NSTextField labelWithString:style::L("以后选中文字就自动翻译？")];
  title.font = [NSFont systemFontOfSize:14.0 weight:NSFontWeightSemibold];
  title.textColor = style::Text();
  title.frame = NSMakeRect(kPanelMargin, size.height - 34, inner, 20);
  [root addSubview:title];

  NSTextField* detail = [NSTextField wrappingLabelWithString:detail_text];
  detail.font = detail_font;
  detail.textColor = style::SecondaryText();
  detail.selectable = NO;
  detail.frame = NSMakeRect(kPanelMargin, 50, inner, detail_h);
  [root addSubview:detail];

  const CGFloat accept_w = style::ButtonWidth(style::L("开启"), 78.0);
  const CGFloat decline_w = style::ButtonWidth(style::L("不用"), 76.0);
  [root addSubview:style::MakeSecondaryButton(
                       style::L("不用"), self, @selector(decline:),
                       NSMakeRect(size.width - 14 - accept_w - 8 - decline_w, 14, decline_w, 28))];
  [root addSubview:style::MakePrimaryButton(style::L("开启"), self, @selector(accept:),
                                            NSMakeRect(size.width - 14 - accept_w, 14, accept_w, 28))];
  self.contentView = root;
  [self setFrame:BubbleFrame(NSMakePoint(anchor.x - 24.0, anchor.y - 18.0), size, anchor)
         display:YES];

  __weak YDAutoTranslateQuestionPanel* weakSelf = self;
  monitors_ = ObserveOutside(self, ^(NSEvent* event) {
    (void)event;
    [weakSelf dismiss];
  });
  return self;
}

- (void)removeMonitors {
  for (id monitor in monitors_) [NSEvent removeMonitor:monitor];
  monitors_ = nil;
}

- (void)dealloc { [self removeMonitors]; }

- (void)dismiss {
  [self removeMonitors];
  [self orderOut:nil];
  self.onAnswer = nil;
  if (gQuestionPanel != self) return;
  // Buttons call this from their own action; AppKit still uses the window then.
  dispatch_async(dispatch_get_main_queue(), ^{
    [self setDelegate:nil];
  });
  gQuestionPanel = nil;
}

- (void)answer:(BOOL)enable {
  void (^answer)(BOOL) = self.onAnswer;
  [self dismiss];
  if (answer) answer(enable);
}
- (void)accept:(id)sender { (void)sender; [self answer:YES]; }
- (void)decline:(id)sender { (void)sender; [self answer:NO]; }

@end

namespace crossdesk {
namespace capture {

namespace {

NSString* const kAutoTranslateKey = @"SelectionAutoTranslate";

void ShowBubble(NSString* selection, NSPoint anchor, bool automatic) {
  [gTranslatePanel dismiss];
  if (selection.length > kMaxCharacters) {
    // Do not cut a character that takes two UTF-16 units in half.
    const NSRange last = [selection rangeOfComposedCharacterSequenceAtIndex:kMaxCharacters];
    selection = [selection substringToIndex:last.location];
    ShowCaptureToast(crossdesk::localization::Tr("选中的文字太长"), crossdesk::localization::Tr("只翻译前面 2 万字"));
  }
  YDSelectionTranslatePanel* panel =
      [[YDSelectionTranslatePanel alloc] initWithSource:selection anchor:anchor automatic:automatic];
  gTranslatePanel = panel;
  if (!automatic) {
    [panel orderFrontRegardless];
  } else {
    // Usually the answer is there before this and the bubble opens with it,
    // instead of opening empty and changing its size right away.
    __weak YDSelectionTranslatePanel* weakPanel = panel;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 250 * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
                     YDSelectionTranslatePanel* waiting = weakPanel;
                     if (waiting && waiting == gTranslatePanel && !waiting.visible) {
                       [waiting orderFrontRegardless];
                     }
                   });
  }
  [panel translate];
}

void AskForAccessibility() {
  // Opens the system's own prompt with a button to the right settings page.
  AXIsProcessTrustedWithOptions(
      (__bridge CFDictionaryRef) @{(__bridge NSString*)kAXTrustedCheckOptionPrompt : @YES});
  ShowCaptureToast(crossdesk::localization::Tr("划词翻译需要“辅助功能”权限"), crossdesk::localization::Tr("请在 系统设置 → 隐私与安全性 → 辅助功能 中允许 YunDesk"));
}

// ----------------------------------------------------------------------------
// Watching for text selected with the mouse
// ----------------------------------------------------------------------------

// Main thread only.
struct SelectionWatcher {
  ClipboardBorrowing borrowing;
  std::function<bool()> paused;
  id monitor = nil;
  bool pressed = false;
  NSPoint down = NSZeroPoint;
  Evidence pointer_at_down = Evidence::Unknown;
  bool asked = false;  // since YunDesk was started
};
std::unique_ptr<SelectionWatcher> g_watcher;

Evidence TextPointer() {
  const std::optional<bool> text = SystemCursorIsTextBeam();
  if (!text) return Evidence::Unknown;
  return *text ? Evidence::Yes : Evidence::No;
}

// Applications where a selection is not text to read, holds passwords, or belongs
// to another computer, which would receive the Cmd+C as its own shortcut.
bool IsExcludedApplication(NSString* bundle) {
  static NSArray<NSString*>* const prefixes = @[
    @"com.apple.finder", @"com.apple.dock", @"com.apple.Passwords", @"com.apple.keychainaccess",
    @"com.1password.", @"com.agilebits.", @"com.bitwarden.", @"org.keepassxc.", @"com.lastpass.",
    @"com.apple.ScreenSharing", @"com.apple.RemoteDesktop", @"com.microsoft.rdc", @"com.parallels.",
    @"com.vmware.", @"com.utmapp.", @"org.virtualbox.", @"com.teamviewer.", @"com.philandro.anydesk",
    @"com.carriez.rustdesk", @"com.youqu.todesk", @"com.oray.",
  ];
  for (NSString* prefix in prefixes) {
    if (bundle && [bundle rangeOfString:prefix
                                options:NSCaseInsensitiveSearch | NSAnchoredSearch].location != NSNotFound) {
      return true;
    }
  }
  return false;
}

struct FinishedGesture {
  MouseGesture mouse;  // global display coordinates, from the top
  NSPoint anchor = NSZeroPoint;
  Evidence text_pointer = Evidence::Unknown;
};

// Reading queue. Null when there is nothing new to translate.
NSString* ReadNewSelection(const FinishedGesture& gesture, uint64_t id,
                           const ClipboardBorrowing& borrowing) {
  static NSString* last = nil;
  const AccessibleSelection found = SelectionFromAccessibility(&gesture.mouse);
  if (found.secret) return nil;
  NSString* text = found.text;
  if (text) {
    SelectionEvidence evidence;
    evidence.text_pointer = gesture.text_pointer;
    evidence.touches_gesture = found.touches_gesture;
    evidence.same_as_last = [text isEqualToString:last ?: @""];
    if (!SelectionIsNew(evidence)) return nil;
  }
  // Text in some other place, such as the input box below the message that was
  // selected, is not what the user means.
  if (found.touches_gesture == Evidence::No) text = nil;
  if (!text && g_latest_gesture == id &&
      MayCopyToReadSelection(gesture.text_pointer, IsSecureEventInputEnabled())) {
    text = SelectionFromCopy(borrowing, true);
  }
  if (text) last = text;
  return text;
}

// By value, as in the next function: the blocks below outlive this call, and a
// block does not keep what a captured reference refers to.
void TranslateGesture(FinishedGesture gesture) {
  if (!g_watcher) return;
  const uint64_t id = g_latest_gesture;
  const ClipboardBorrowing borrowing = g_watcher->borrowing;
  const std::string target = PreferredTargetLanguage();
  // A double click may turn into a triple click, which selects something else.
  const bool dragged = std::hypot(gesture.mouse.up_x - gesture.mouse.down_x,
                                  gesture.mouse.up_y - gesture.mouse.down_y) >= 5.0;
  const int64_t wait = gesture.mouse.click_count == 2 && !dragged ? 220 : 30;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, wait * NSEC_PER_MSEC), ReadingQueue(), ^{
    @autoreleasepool {
      if (g_latest_gesture != id) return;
      NSString* text = ReadNewSelection(gesture, id, borrowing);
      if (!text || !WorthTranslating(CodePoints(text), ResolveTargetLanguage(target, text.UTF8String ?: ""))) return;
      dispatch_async(dispatch_get_main_queue(), ^{
        if (g_latest_gesture == id && g_watcher) ShowBubble(text, gesture.anchor, true);
      });
    }
  });
}

void AskWhetherToTranslate(FinishedGesture gesture) {
  [gQuestionPanel dismiss];
  gQuestionPanel = [[YDAutoTranslateQuestionPanel alloc] initWithAnchor:gesture.anchor];
  gQuestionPanel.onAnswer = ^(BOOL enable) {
    SetSelectionAutoTranslateEnabled(enable);
    // The text is still selected: show what the answer was about.
    if (enable && AXIsProcessTrusted()) TranslateGesture(gesture);
  };
  [gQuestionPanel orderFrontRegardless];
}

void HandleMouse(NSEvent* event) {
  if (!g_watcher) return;
  SelectionWatcher& watcher = *g_watcher;
  // Events of other applications have no window; their location is on the screen.
  const NSPoint point = event.window ? [event.window convertPointToScreen:event.locationInWindow]
                                     : event.locationInWindow;
  const bool enabled = SelectionAutoTranslateEnabled();
  if (!enabled && watcher.asked) return;
  if (event.type == NSEventTypeLeftMouseDown) {
    ++g_latest_gesture;
    watcher.pressed = true;
    watcher.down = point;
    watcher.pointer_at_down = TextPointer();
    // By the time the text is selected, the connection is there.
    if (enabled && watcher.pointer_at_down == Evidence::Yes) PrepareTranslation();
    return;
  }
  if (!watcher.pressed) return;
  watcher.pressed = false;

  FinishedGesture gesture;
  const CGFloat top = NSMaxY(NSScreen.screens.firstObject.frame);
  gesture.mouse.down_x = watcher.down.x;
  gesture.mouse.down_y = top - watcher.down.y;
  gesture.mouse.up_x = point.x;
  gesture.mouse.up_y = top - point.y;
  gesture.mouse.click_count = static_cast<int>(event.clickCount);
  gesture.mouse.shift = event.modifierFlags & NSEventModifierFlagShift;
  gesture.mouse.other_modifiers =
      event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl |
                             NSEventModifierFlagOption);
  if (!MaySelectText(gesture.mouse)) return;
  if (NSApp.isActive || (watcher.paused && watcher.paused())) return;
  if (IsExcludedApplication(NSWorkspace.sharedWorkspace.frontmostApplication.bundleIdentifier)) return;

  gesture.text_pointer =
      watcher.pointer_at_down == Evidence::Yes ? Evidence::Yes : TextPointer();
  // Below the selection in whichever direction it was made.
  gesture.anchor = NSMakePoint(point.x, std::min(point.y, watcher.down.y));
  if (enabled) {
    if (AXIsProcessTrusted()) TranslateGesture(gesture);
  } else if (gesture.text_pointer == Evidence::Yes && !watcher.asked) {
    watcher.asked = true;
    AskWhetherToTranslate(gesture);
  }
}

// Off means that clicks in other applications are not even looked at.
void UpdateSelectionMonitor() {
  if (!g_watcher) return;
  const bool declined = [NSUserDefaults.standardUserDefaults objectForKey:kAutoTranslateKey] &&
                        !SelectionAutoTranslateEnabled();
  if (declined && g_watcher->monitor) {
    [NSEvent removeMonitor:g_watcher->monitor];
    g_watcher->monitor = nil;
  } else if (!declined && !g_watcher->monitor) {
    g_watcher->monitor = [NSEvent
        addGlobalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown | NSEventMaskLeftMouseUp
                                      handler:^(NSEvent* event) {
                                        HandleMouse(event);
                                      }];
    if (!g_watcher->monitor) LOG_WARN("Selection translation: failed to watch the mouse");
  }
}

}  // namespace

bool SelectionAutoTranslateEnabled() {
  return [NSUserDefaults.standardUserDefaults boolForKey:kAutoTranslateKey];
}

void SetSelectionAutoTranslateEnabled(bool enabled) {
  [NSUserDefaults.standardUserDefaults setBool:enabled forKey:kAutoTranslateKey];
  UpdateSelectionMonitor();
  if (enabled && !AXIsProcessTrusted()) AskForAccessibility();
}

void StartSelectionWatcher(ClipboardBorrowing borrowing, std::function<bool()> paused) {
  StopSelectionWatcher();
  g_watcher = std::make_unique<SelectionWatcher>();
  g_watcher->borrowing = std::move(borrowing);
  g_watcher->paused = std::move(paused);
  UpdateSelectionMonitor();
}

void StopSelectionWatcher() {
  ++g_latest_gesture;
  [gQuestionPanel dismiss];
  if (!g_watcher) return;
  if (g_watcher->monitor) [NSEvent removeMonitor:g_watcher->monitor];
  g_watcher.reset();
}

void TranslateText(NSString* text, NSPoint anchor) {
  if (Trimmed(text).length > 0) ShowBubble(text, anchor, false);
}

void TranslateSelectedText(ClipboardBorrowing borrowing) {
  const NSPoint anchor = NSEvent.mouseLocation;
  if (NSString* own = SelectionInOwnWindow()) {
    ShowBubble(own, anchor, false);
    return;
  }
  if (!AXIsProcessTrusted()) {
    AskForAccessibility();
    return;
  }
  static bool reading = false;
  if (reading) return;
  reading = true;
  ++g_latest_gesture;
  PrepareTranslation();
  const bool own_app = NSApp.isActive;
  dispatch_async(ReadingQueue(), ^{
    @autoreleasepool {
      NSString* text = SelectionFromAccessibility(nullptr).text;
      if (!text && !own_app) text = SelectionFromCopy(borrowing, false);
      dispatch_async(dispatch_get_main_queue(), ^{
        reading = false;
        if (text) {
          ShowBubble(text, anchor, false);
        } else if (own_app) {
          ShowCaptureToast(crossdesk::localization::Tr("这里没有选中的文字"), crossdesk::localization::Tr("远程画面里的文字，请用截图里的“翻译”"));
        } else {
          ShowCaptureToast(crossdesk::localization::Tr("没有取到选中的文字"), crossdesk::localization::Tr("请先选中文字，再按快捷键"));
        }
      });
    }
  });
}

}  // namespace capture
}  // namespace crossdesk

#endif  // __APPLE__

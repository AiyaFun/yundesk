#include "mac_voice_input_panel.h"
#include "clipboard.h"
#include "localization.h"

#import <Cocoa/Cocoa.h>

#include <cstdint>
#include <utility>

@interface YunDeskVoicePanel : NSPanel
@end

@implementation YunDeskVoicePanel
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }
@end

@interface YunDeskCenteredTextFieldCell : NSTextFieldCell
@end

@implementation YunDeskCenteredTextFieldCell

- (NSRect)titleRectForBounds:(NSRect)rect {
  NSRect titleFrame = [super titleRectForBounds:rect];
  NSFont* font = [self font] ?: [NSFont systemFontOfSize:14.5];
  CGFloat lineHeight = ceil(font.ascender - font.descender + font.leading);
  if (lineHeight <= 0.0) {
    lineHeight = 20.0;
  }
  titleFrame.origin.y = rect.origin.y + floor((rect.size.height - lineHeight) * 0.5);
  titleFrame.size.height = lineHeight;
  return titleFrame;
}

- (void)drawInteriorWithFrame:(NSRect)cellFrame inView:(NSView*)controlView {
  NSRect titleRect = [self titleRectForBounds:cellFrame];
  [super drawInteriorWithFrame:titleRect inView:controlView];
}

- (void)editWithFrame:(NSRect)rect
               inView:(NSView*)controlView
               editor:(NSText*)textObj
             delegate:(id)delegate
                event:(NSEvent*)event {
  NSRect titleRect = [self titleRectForBounds:rect];
  [super editWithFrame:titleRect
                inView:controlView
                editor:textObj
              delegate:delegate
                 event:event];
}

- (void)selectWithFrame:(NSRect)rect
                 inView:(NSView*)controlView
                 editor:(NSText*)textObj
               delegate:(id)delegate
                  start:(NSInteger)selStart
                 length:(NSInteger)selLength {
  NSRect titleRect = [self titleRectForBounds:rect];
  [super selectWithFrame:titleRect
                  inView:controlView
                  editor:textObj
                delegate:delegate
                   start:selStart
                  length:selLength];
}

@end

@interface YunDeskVoiceTextField : NSTextField
@property(nonatomic, copy) void (^onCmdEnter)(void);
@property(nonatomic, copy) void (^onPasteMedia)(void);
@end

@implementation YunDeskVoiceTextField

+ (Class)cellClass {
  return [YunDeskCenteredTextFieldCell class];
}

// Slint/winit does not install a standard macOS Edit menu, so Cmd+V/C/X/A/Z
// are ignored by NSTextField unless handled explicitly in performKeyEquivalent.
// Voice tools like Doubao commit recognized text by posting Cmd+V.
- (BOOL)performKeyEquivalent:(NSEvent*)event {
  if ([event type] == NSEventTypeKeyDown) {
    NSEventModifierFlags flags =
        [event modifierFlags] & NSEventModifierFlagDeviceIndependentFlagsMask;
    if (flags == (NSEventModifierFlagCommand | NSEventModifierFlagShift) &&
        [event keyCode] == 49) {
      if (self.onCmdEnter) {
        self.onCmdEnter();
        return YES;
      }
    }
    if (flags == NSEventModifierFlagCommand) {
      if ([event keyCode] == 36 || [event keyCode] == 76) {
        if (self.onCmdEnter) {
          self.onCmdEnter();
          return YES;
        }
      }
      NSString* chars = [[event charactersIgnoringModifiers] lowercaseString];
      if ([chars isEqualToString:@"v"]) {
        // paste: reports success for an image too, but inserts nothing.
        if (self.onPasteMedia && crossdesk::Clipboard::PrefersMedia()) {
          if (![event isARepeat]) self.onPasteMedia();
          return YES;
        }
        if ([NSApp sendAction:@selector(paste:) to:nil from:self]) return YES;
        NSString* clip = [[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString];
        if (clip && [clip length] > 0) {
          NSText* editor = [self currentEditor];
          if (editor) {
            [editor replaceCharactersInRange:[editor selectedRange] withString:clip];
          } else {
            [self setStringValue:[[self stringValue] stringByAppendingString:clip]];
          }
          [[NSNotificationCenter defaultCenter]
              postNotificationName:NSControlTextDidChangeNotification
                            object:self];
          return YES;
        }
      } else if ([chars isEqualToString:@"c"]) {
        return [NSApp sendAction:@selector(copy:) to:nil from:self];
      } else if ([chars isEqualToString:@"x"]) {
        return [NSApp sendAction:@selector(cut:) to:nil from:self];
      } else if ([chars isEqualToString:@"a"]) {
        return [NSApp sendAction:@selector(selectAll:) to:nil from:self];
      } else if ([chars isEqualToString:@"z"]) {
        return [NSApp sendAction:NSSelectorFromString(@"undo:") to:nil from:self];
      }
    }
  }
  return [super performKeyEquivalent:event];
}

@end

@interface YunDeskVoicePanelController : NSObject <NSTextFieldDelegate, NSWindowDelegate> {
 @public
  YunDeskVoicePanel* panel_;
  YunDeskVoiceTextField* input_field_;
  std::function<void(const std::string&)> on_commit_;
  std::function<void()> on_paste_media_;
  std::function<void()> on_close_;
  uint64_t debounce_gen_;
  BOOL closing_programmatically_;
  BOOL auto_close_on_commit_;
}
- (void)showWithCommit:(std::function<void(const std::string&)>)onCommit
            pasteMedia:(std::function<void()>)onPasteMedia
                 close:(std::function<void()>)onClose
     autoCloseOnCommit:(BOOL)autoClose
        startDictation:(BOOL)startDictation;
- (void)hidePanel;
- (void)commitTextWithEnter:(BOOL)pressEnter closeAfter:(BOOL)closeAfter;
@end

@implementation YunDeskVoicePanelController

- (instancetype)init {
  self = [super init];
  if (self) {
    debounce_gen_ = 0;
    closing_programmatically_ = NO;
  }
  return self;
}

- (void)ensurePanel {
  if (panel_) return;

  const CGFloat width = 520.0;
  const CGFloat height = 48.0;
  NSRect frame = NSMakeRect(0, 0, width, height);
  panel_ = [[YunDeskVoicePanel alloc]
      initWithContentRect:frame
                styleMask:NSWindowStyleMaskBorderless
                  backing:NSBackingStoreBuffered
                    defer:NO];
  [panel_ setOpaque:NO];
  [panel_ setBackgroundColor:[NSColor clearColor]];
  [panel_ setHasShadow:YES];
  [panel_ setLevel:NSFloatingWindowLevel];
  [panel_ setHidesOnDeactivate:NO];
  [panel_ setReleasedWhenClosed:NO];
  [panel_ setMovableByWindowBackground:YES];
  [panel_ setAppearance:[NSAppearance appearanceNamed:NSAppearanceNameVibrantDark]];
  [panel_ setCollectionBehavior:NSWindowCollectionBehaviorMoveToActiveSpace |
                                NSWindowCollectionBehaviorFullScreenAuxiliary];
  [panel_ setDelegate:self];

  NSVisualEffectView* glass = [[NSVisualEffectView alloc] initWithFrame:frame];
  [glass setMaterial:NSVisualEffectMaterialHUDWindow];
  [glass setBlendingMode:NSVisualEffectBlendingModeBehindWindow];
  [glass setState:NSVisualEffectStateActive];
  [glass setWantsLayer:YES];
  glass.layer.cornerRadius = height * 0.5;
  glass.layer.masksToBounds = YES;
  glass.layer.borderWidth = 1.0;
  glass.layer.borderColor = [[NSColor colorWithWhite:1.0 alpha:0.16] CGColor];
  [panel_ setContentView:glass];

  // Left glowing badge with SF Symbol icon
  NSView* iconBadge = [[NSView alloc] initWithFrame:NSMakeRect(10, 10, 28, 28)];
  [iconBadge setWantsLayer:YES];
  iconBadge.layer.cornerRadius = 14.0;
  iconBadge.layer.backgroundColor =
      [[NSColor colorWithRed:0.23 green:0.51 blue:0.96 alpha:0.24] CGColor];
  [glass addSubview:iconBadge];

  if (@available(macOS 11.0, *)) {
    NSImage* sym = [NSImage imageWithSystemSymbolName:@"waveform"
                             accessibilityDescription:@"Voice Input"];
    NSImageView* iv = [[NSImageView alloc] initWithFrame:NSMakeRect(5, 5, 18, 18)];
    [iv setImage:sym];
    [iv setContentTintColor:[NSColor colorWithRed:0.46 green:0.72 blue:1.0 alpha:1.0]];
    [iconBadge addSubview:iv];
  } else {
    NSTextField* dot = [NSTextField labelWithString:@"●"];
    [dot setFrame:NSMakeRect(7, 5, 14, 18)];
    [dot setTextColor:[NSColor colorWithRed:0.46 green:0.72 blue:1.0 alpha:1.0]];
    [iconBadge addSubview:dot];
  }

  // Borderless transparent text field vertically centered inside the capsule
  input_field_ = [[YunDeskVoiceTextField alloc] initWithFrame:NSMakeRect(48, 0, 374, height)];
  [input_field_ setBordered:NO];
  [input_field_ setBezeled:NO];
  [input_field_ setDrawsBackground:NO];
  [input_field_ setFocusRingType:NSFocusRingTypeNone];
  [input_field_ setUsesSingleLineMode:YES];
  [[input_field_ cell] setWraps:NO];
  [[input_field_ cell] setScrollable:YES];
  [input_field_ setTextColor:[NSColor colorWithWhite:0.98 alpha:1.0]];
  NSFont* inputFont = [NSFont systemFontOfSize:14.5 weight:NSFontWeightRegular];
  [input_field_ setFont:inputFont];
  NSMutableAttributedString* ph = [[NSMutableAttributedString alloc]
      initWithString:@(crossdesk::localization::Tr("直接说话或输入中文，自动上屏远程…").c_str())
          attributes:@{
            NSForegroundColorAttributeName: [NSColor colorWithWhite:1.0 alpha:0.46],
            NSFontAttributeName: inputFont,
          }];
  [input_field_ setPlaceholderAttributedString:ph];
  [input_field_ setDelegate:self];
  __weak YunDeskVoicePanelController* weakSelf = self;
  input_field_.onCmdEnter = ^{
    YunDeskVoicePanelController* strongSelf = weakSelf;
    if (strongSelf) [strongSelf closeAndNotify];
  };
  input_field_.onPasteMedia = ^{
    YunDeskVoicePanelController* strongSelf = weakSelf;
    if (!strongSelf || !strongSelf->on_paste_media_) return;
    // Text still in the field was entered first.
    strongSelf->debounce_gen_++;
    [strongSelf commitTextWithEnter:NO closeAfter:NO];
    strongSelf->on_paste_media_();
  };
  [glass addSubview:input_field_];

  // Minimal Esc keycap hint (container view + centered label for exact vertical centering)
  NSView* escPill = [[NSView alloc] initWithFrame:NSMakeRect(430, 13, 36, 22)];
  [escPill setWantsLayer:YES];
  escPill.layer.cornerRadius = 6.0;
  escPill.layer.backgroundColor = [[NSColor colorWithWhite:1.0 alpha:0.09] CGColor];
  NSTextField* escLabel = [NSTextField labelWithString:@"Esc"];
  [escLabel setFont:[NSFont monospacedSystemFontOfSize:10.5 weight:NSFontWeightMedium]];
  [escLabel setTextColor:[NSColor colorWithWhite:1.0 alpha:0.60]];
  [escLabel setAlignment:NSTextAlignmentCenter];
  [escLabel sizeToFit];
  NSRect escBounds = [escLabel frame];
  [escLabel setFrame:NSMakeRect(floor((36.0 - escBounds.size.width) * 0.5),
                                floor((22.0 - escBounds.size.height) * 0.5),
                                escBounds.size.width,
                                escBounds.size.height)];
  [escPill addSubview:escLabel];
  [glass addSubview:escPill];

  // Circular close button
  NSButton* closeBtn = [NSButton buttonWithTitle:@"✕"
                                          target:self
                                          action:@selector(onCloseClicked:)];
  [closeBtn setFrame:NSMakeRect(474, 11, 26, 26)];
  [closeBtn setBordered:NO];
  [closeBtn setWantsLayer:YES];
  closeBtn.layer.cornerRadius = 13.0;
  closeBtn.layer.backgroundColor = [[NSColor colorWithWhite:1.0 alpha:0.10] CGColor];
  [closeBtn setFont:[NSFont systemFontOfSize:12.0 weight:NSFontWeightMedium]];
  NSMutableAttributedString* closeTitle = [[NSMutableAttributedString alloc]
      initWithString:@"✕"
          attributes:@{
            NSForegroundColorAttributeName: [NSColor colorWithWhite:1.0 alpha:0.78],
            NSFontAttributeName: [NSFont systemFontOfSize:12.0 weight:NSFontWeightMedium],
          }];
  [closeBtn setAttributedTitle:closeTitle];
  [glass addSubview:closeBtn];
}

- (void)onSendClicked:(id)sender {
  (void)sender;
  debounce_gen_++;
  [self commitTextWithEnter:NO closeAfter:YES];
}

- (void)onSendEnterClicked:(id)sender {
  (void)sender;
  debounce_gen_++;
  [self commitTextWithEnter:YES closeAfter:YES];
}

- (void)onCloseClicked:(id)sender {
  (void)sender;
  [self closeAndNotify];
}

- (void)closeAndNotify {
  debounce_gen_++;
  auto close_cb = std::move(on_close_);
  [self hidePanel];
  if (close_cb) close_cb();
}

- (void)positionPanel {
  NSScreen* screen = [NSScreen mainScreen];
  if (!screen) return;
  NSRect visible = [screen visibleFrame];
  NSRect frame = [panel_ frame];
  CGFloat x = visible.origin.x + (visible.size.width - frame.size.width) * 0.5;
  CGFloat y = visible.origin.y + 64.0;
  [panel_ setFrameOrigin:NSMakePoint(x, y)];
}

- (void)showWithCommit:(std::function<void(const std::string&)>)onCommit
            pasteMedia:(std::function<void()>)onPasteMedia
                 close:(std::function<void()>)onClose
     autoCloseOnCommit:(BOOL)autoClose
        startDictation:(BOOL)startDictation {
  [self ensurePanel];
  on_commit_ = std::move(onCommit);
  on_paste_media_ = std::move(onPasteMedia);
  on_close_ = std::move(onClose);
  auto_close_on_commit_ = autoClose;
  debounce_gen_++;
  [input_field_ setStringValue:@""];
  [self positionPanel];
  [NSApp activateIgnoringOtherApps:YES];
  [panel_ makeKeyAndOrderFront:nil];
  [panel_ makeFirstResponder:input_field_];
  if (startDictation) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(80 * NSEC_PER_MSEC)),
                   dispatch_get_main_queue(), ^{
                     [NSApp sendAction:NSSelectorFromString(@"startDictation:")
                                    to:nil
                                  from:nil];
                   });
  }
}

- (void)hidePanel {
  if (!panel_) return;
  debounce_gen_++;
  closing_programmatically_ = YES;
  [input_field_ setStringValue:@""];
  [panel_ orderOut:nil];
  closing_programmatically_ = NO;
  on_commit_ = nullptr;
  on_paste_media_ = nullptr;
  on_close_ = nullptr;
}

- (void)commitTextWithEnter:(BOOL)pressEnter closeAfter:(BOOL)closeAfter {
  if (!input_field_) return;
  NSTextView* editor = (NSTextView*)[input_field_ currentEditor];
  if (editor && [editor hasMarkedText]) return;

  NSString* text = [input_field_ stringValue];
  std::string payload;
  if (text && [text length] > 0) {
    const char* utf8 = [text UTF8String];
    if (utf8) payload = std::string(utf8);
  }
  [input_field_ setStringValue:@""];

  auto commit_cb = on_commit_;
  if (!payload.empty() && commit_cb) {
    commit_cb(payload);
    if (pressEnter) {
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(55 * NSEC_PER_MSEC)),
                     dispatch_get_main_queue(), ^{
                       commit_cb("\n");
                     });
    }
  } else if (pressEnter && commit_cb) {
    commit_cb("\n");
  }

  if (closeAfter) {
    [self closeAndNotify];
  }
}

- (void)controlTextDidChange:(NSNotification*)obj {
  (void)obj;
  if (!input_field_) return;
  NSTextView* editor = (NSTextView*)[input_field_ currentEditor];
  if (editor && [editor hasMarkedText]) return;

  NSString* text = [input_field_ stringValue];
  if (!text || [text length] == 0) return;

  // Always auto-stream committed Chinese IME / voice text straight to remote.
  const uint64_t expected_gen = ++debounce_gen_;
  __weak YunDeskVoicePanelController* weakSelf = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(220 * NSEC_PER_MSEC)),
                 dispatch_get_main_queue(), ^{
                   YunDeskVoicePanelController* strongSelf = weakSelf;
                   if (!strongSelf || strongSelf->debounce_gen_ != expected_gen) return;
                   [strongSelf commitTextWithEnter:NO closeAfter:strongSelf->auto_close_on_commit_];
                 });
}

- (BOOL)control:(NSControl*)control
               textView:(NSTextView*)textView
    doCommandBySelector:(SEL)commandSelector {
  (void)control;
  if (commandSelector == @selector(insertNewline:)) {
    if ([textView hasMarkedText]) return NO;
    debounce_gen_++;
    [self commitTextWithEnter:YES closeAfter:auto_close_on_commit_];
    return YES;
  }
  if (commandSelector == @selector(cancelOperation:)) {
    [self closeAndNotify];
    return YES;
  }
  return NO;
}

- (void)windowWillClose:(NSNotification*)notification {
  (void)notification;
  debounce_gen_++;
  if (closing_programmatically_) return;
  auto close_cb = std::move(on_close_);
  on_commit_ = nullptr;
  on_paste_media_ = nullptr;
  on_close_ = nullptr;
  if (close_cb) close_cb();
}

@end

namespace crossdesk {

namespace {
YunDeskVoicePanelController* SharedVoicePanelController() {
  static YunDeskVoicePanelController* controller = [[YunDeskVoicePanelController alloc] init];
  return controller;
}
}  // namespace

void ShowMacVoiceInputPanel(std::function<void(const std::string&)> on_commit,
                            std::function<void()> on_paste_media,
                            std::function<void()> on_close,
                            bool auto_close_on_commit,
                            bool start_dictation) {
  auto commit_copy = std::move(on_commit);
  auto paste_copy = std::move(on_paste_media);
  auto close_copy = std::move(on_close);
  BOOL auto_close = auto_close_on_commit ? YES : NO;
  BOOL dictation = start_dictation ? YES : NO;
  if ([NSThread isMainThread]) {
    [SharedVoicePanelController() showWithCommit:std::move(commit_copy)
                                      pasteMedia:std::move(paste_copy)
                                           close:std::move(close_copy)
                               autoCloseOnCommit:auto_close
                                  startDictation:dictation];
  } else {
    dispatch_async(dispatch_get_main_queue(), ^{
      [SharedVoicePanelController() showWithCommit:commit_copy
                                        pasteMedia:paste_copy
                                             close:close_copy
                                 autoCloseOnCommit:auto_close
                                    startDictation:dictation];
    });
  }
}

void TileMacDualWindows(void* left_nsview, void* right_nsview) {
  auto apply = ^{
    NSView* leftView = (__bridge NSView*)left_nsview;
    NSView* rightView = (__bridge NSView*)right_nsview;
    NSWindow* leftWin = leftView ? [leftView window] : nil;
    NSWindow* rightWin = rightView ? [rightView window] : nil;
    if (!leftWin || !rightWin || leftWin == rightWin) return;

    auto doTile = ^(BOOL animate) {
      if (!leftWin.isVisible || !rightWin.isVisible) return;
      NSScreen* screen = [leftWin screen] ?: [NSScreen mainScreen];
      if (!screen) return;
      NSRect visible = [screen visibleFrame];
      CGFloat halfW = floor(visible.size.width * 0.5);
      NSRect leftRect = NSMakeRect(visible.origin.x, visible.origin.y, halfW, visible.size.height);
      NSRect rightRect = NSMakeRect(visible.origin.x + halfW, visible.origin.y,
                                    visible.size.width - halfW, visible.size.height);
      [leftWin setFrame:leftRect display:YES animate:animate];
      [rightWin setFrame:rightRect display:YES animate:animate];
      [leftWin orderFront:nil];
      [rightWin makeKeyAndOrderFront:nil];
    };

    if (([leftWin styleMask] & NSWindowStyleMaskFullScreen) != 0) {
      [leftWin toggleFullScreen:nil];
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(750 * NSEC_PER_MSEC)),
                     dispatch_get_main_queue(), ^{ doTile(NO); });
      return;
    }

    doTile(NO);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(80 * NSEC_PER_MSEC)),
                   dispatch_get_main_queue(), ^{ doTile(NO); });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(240 * NSEC_PER_MSEC)),
                   dispatch_get_main_queue(), ^{ doTile(NO); });
  };
  if ([NSThread isMainThread]) {
    apply();
  } else {
    dispatch_async(dispatch_get_main_queue(), apply);
  }
}

void HideMacVoiceInputPanel() {
  if ([NSThread isMainThread]) {
    [SharedVoicePanelController() hidePanel];
  } else {
    dispatch_async(dispatch_get_main_queue(), ^{
      [SharedVoicePanelController() hidePanel];
    });
  }
}

namespace {
id g_shortcut_monitor = nil;

std::string MacKeyCodeDisplayName(unsigned short kc, NSString* charsIgnoringMods) {
  switch (kc) {
    case 49: return "Space";
    case 48: return "Tab";
    case 36: return "Return";
    case 51: return "Delete";
    case 122: return "F1";  case 120: return "F2";  case 99: return "F3";
    case 118: return "F4";  case 96: return "F5";   case 97: return "F6";
    case 98: return "F7";   case 100: return "F8";  case 101: return "F9";
    case 109: return "F10"; case 103: return "F11"; case 111: return "F12";
    case 50: return "`";    case 27: return "-";    case 24: return "=";
    case 33: return "[";    case 30: return "]";    case 42: return "\\";
    case 41: return ";";    case 39: return "'";    case 43: return ",";
    case 47: return ".";    case 44: return "/";
    default: break;
  }
  if (charsIgnoringMods && [charsIgnoringMods length] > 0) {
    NSString* upper = [[charsIgnoringMods substringToIndex:1] uppercaseString];
    const char* utf8 = [upper UTF8String];
    if (utf8 && utf8[0] >= 33 && utf8[0] <= 126) return std::string(utf8);
  }
  return "Key" + std::to_string(kc);
}
}  // namespace

void StopMacVoiceShortcutCapture() {
  auto stop = ^{
    if (g_shortcut_monitor) {
      [NSEvent removeMonitor:g_shortcut_monitor];
      g_shortcut_monitor = nil;
    }
  };
  if ([NSThread isMainThread]) stop();
  else dispatch_async(dispatch_get_main_queue(), stop);
}

void StartMacVoiceShortcutCapture(
    std::function<void(int keycode, int mod_bits, const std::string& label)> on_captured,
    std::function<void()> on_cancelled) {
  auto captured_cb = std::move(on_captured);
  auto cancel_cb = std::move(on_cancelled);
  auto start = ^{
    if (g_shortcut_monitor) {
      [NSEvent removeMonitor:g_shortcut_monitor];
      g_shortcut_monitor = nil;
    }
    g_shortcut_monitor = [NSEvent
        addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown
                                     handler:^NSEvent*(NSEvent* event) {
      const unsigned short kc = [event keyCode];
      if (g_shortcut_monitor) {
        [NSEvent removeMonitor:g_shortcut_monitor];
        g_shortcut_monitor = nil;
      }
      if (kc == 53) {  // Escape cancels recording
        if (cancel_cb) cancel_cb();
        return nil;
      }
      const NSEventModifierFlags mf =
          [event modifierFlags] & NSEventModifierFlagDeviceIndependentFlagsMask;
      int mod_bits = 0;
      std::string label;
      if (mf & NSEventModifierFlagControl) { mod_bits |= 2; label += "⌃ + "; }
      if (mf & NSEventModifierFlagOption)  { mod_bits |= 4; label += "⌥ + "; }
      if (mf & NSEventModifierFlagShift)   { mod_bits |= 8; label += "⇧ + "; }
      if (mf & NSEventModifierFlagCommand) { mod_bits |= 1; label += "⌘ + "; }
      label += MacKeyCodeDisplayName(kc, [event charactersIgnoringModifiers]);
      if (captured_cb) captured_cb(static_cast<int>(kc), mod_bits, label);
      return nil;
    }];
  };
  if ([NSThread isMainThread]) start();
  else dispatch_async(dispatch_get_main_queue(), start);
}

}  // namespace crossdesk

#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_CAPTURE_STYLE_MAC_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_CAPTURE_STYLE_MAC_H_

#if defined(__APPLE__)

#import <Cocoa/Cocoa.h>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <string>

#include "localization.h"

// Shared light look of the capture tools: white panels, dark text, saturated
// buttons. Colors are fixed and the Aqua appearance is forced, so nothing turns
// dark or grey with the system theme or while YunDesk is not the active app.
namespace crossdesk {
namespace capture {
namespace style {

inline NSColor* Rgb(CGFloat r, CGFloat g, CGFloat b, CGFloat a = 1.0) {
  return [NSColor colorWithSRGBRed:r green:g blue:b alpha:a];
}
inline NSColor* Accent() { return Rgb(0.10, 0.47, 1.00); }
inline NSColor* Red() { return Rgb(0.96, 0.25, 0.25); }
inline NSColor* Green() { return Rgb(0.07, 0.70, 0.36); }
inline NSColor* Neutral() { return Rgb(0.91, 0.93, 0.96); }
inline NSColor* Text() { return Rgb(0.09, 0.11, 0.15); }
inline NSColor* SecondaryText() { return Rgb(0.33, 0.37, 0.43); }

inline NSAttributedString* PillTitle(NSString* title, NSColor* text) {
  NSMutableParagraphStyle* centered = [[NSMutableParagraphStyle alloc] init];
  centered.alignment = NSTextAlignmentCenter;
  return [[NSAttributedString alloc]
      initWithString:title
          attributes:@{
            NSFontAttributeName : [NSFont systemFontOfSize:12.5 weight:NSFontWeightSemibold],
            NSForegroundColorAttributeName : text,
            NSParagraphStyleAttributeName : centered,
          }];
}

// Texts of the capture tools, in the language of the application.
inline NSString* L(const char* key) {
  return [NSString stringWithUTF8String:localization::Tr(key).c_str()] ?: @"";
}
inline NSString* L(const char* key, std::initializer_list<std::string> values) {
  return [NSString stringWithUTF8String:localization::Tr(key, values).c_str()] ?: @"";
}

// Width a text needs in a font, at least `minimum`: translations are often
// longer than the Chinese text the bars were laid out for.
inline CGFloat TextWidth(NSString* text, NSFont* font, CGFloat minimum) {
  const CGFloat width = [text sizeWithAttributes:@{NSFontAttributeName : font}].width;
  return std::max(minimum, static_cast<CGFloat>(std::ceil(width)) + 4.0);
}
inline CGFloat ButtonWidth(NSString* title, CGFloat minimum) {
  return std::max(minimum,
                  static_cast<CGFloat>(std::ceil(PillTitle(title, Text()).size.width)) + 18.0);
}

// Changes the title of a button made below; setting `title` would lose its color.
inline void SetPillTitle(NSButton* button, NSString* title) {
  NSColor* text = button.attributedTitle.length > 0
      ? [button.attributedTitle attribute:NSForegroundColorAttributeName
                                  atIndex:0
                           effectiveRange:nullptr]
      : nil;
  button.attributedTitle = PillTitle(title, text ?: Text());
}

inline NSButton* MakePillButton(NSString* title, NSColor* background, NSColor* text,
                                id target, SEL action, NSRect frame) {
  NSButton* button = [[NSButton alloc] initWithFrame:frame];
  button.bordered = NO;
  button.wantsLayer = YES;
  button.layer.backgroundColor = background.CGColor;
  button.layer.cornerRadius = 6.0;
  button.attributedTitle = PillTitle(title, text);
  button.target = target;
  button.action = action;
  return button;
}

inline NSButton* MakePrimaryButton(NSString* title, id target, SEL action, NSRect frame) {
  return MakePillButton(title, Accent(), NSColor.whiteColor, target, action, frame);
}
inline NSButton* MakeSecondaryButton(NSString* title, id target, SEL action, NSRect frame) {
  return MakePillButton(title, Neutral(), Text(), target, action, frame);
}

// Rounded white background used by every floating bar.
inline NSView* MakePanelBackground(NSRect frame, CGFloat radius = 10.0) {
  NSView* view = [[NSView alloc] initWithFrame:frame];
  view.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
  view.wantsLayer = YES;
  view.layer.backgroundColor = NSColor.whiteColor.CGColor;
  view.layer.cornerRadius = radius;
  view.layer.borderWidth = 1.0;
  view.layer.borderColor = Rgb(0.0, 0.0, 0.0, 0.14).CGColor;
  return view;
}

}  // namespace style
}  // namespace capture
}  // namespace crossdesk

#endif  // __APPLE__

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_CAPTURE_STYLE_MAC_H_

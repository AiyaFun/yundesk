#include "features/capture/live_text_view_mac.h"

#if defined(__APPLE__)

#include <algorithm>
#include <utility>

#include "features/capture/capture_image_mac.h"
#include "features/capture/capture_style_mac.h"

namespace capture = crossdesk::capture;
namespace style = crossdesk::capture::style;

@implementation YDLiveTextView {
  capture::ImageText text_;
  capture::TextSelection selection_;
  BOOL selecting_;
}

- (instancetype)initWithFrame:(NSRect)frame {
  self = [super initWithFrame:frame];
  if (self) {
    [self addTrackingArea:[[NSTrackingArea alloc]
                              initWithRect:NSZeroRect
                                   options:NSTrackingMouseMoved | NSTrackingActiveAlways |
                                           NSTrackingInVisibleRect
                                     owner:self
                                  userInfo:nil]];
  }
  return self;
}

// Same origin as the recognized text.
- (BOOL)isFlipped { return YES; }
- (BOOL)isOpaque { return NO; }
- (BOOL)acceptsFirstResponder { return self.takesKeyboard; }
- (BOOL)acceptsFirstMouse:(NSEvent*)event { (void)event; return YES; }
- (BOOL)mouseDownCanMoveWindow { return NO; }

- (void)setText:(capture::ImageText)text {
  text_ = std::move(text);
  selection_ = {};
  [self selectionChanged];
}

- (BOOL)hasText { return !text_.Empty(); }
- (NSUInteger)selectedCount { return text_.CharacterCount(selection_); }
- (NSString*)selectedText { return crossdesk::CaptureNSString(text_.Text(selection_)); }
- (NSString*)allText { return crossdesk::CaptureNSString(text_.Text({{}, {}, true})); }

- (void)selectAll:(id)sender {
  (void)sender;
  selection_ = {{}, {}, true};
  [self selectionChanged];
}

- (void)selectionChanged {
  [self setNeedsDisplay:YES];
  if (self.onSelectionChanged) self.onSelectionChanged();
}

- (NSPoint)normalized:(NSPoint)point {
  return NSMakePoint(point.x / std::max<CGFloat>(1.0, NSWidth(self.bounds)),
                     point.y / std::max<CGFloat>(1.0, NSHeight(self.bounds)));
}

- (BOOL)isOnText:(NSPoint)point {
  const NSPoint p = [self normalized:point];
  return text_.Hits(p.x, p.y);
}

- (NSCursor*)cursorAtPoint:(NSPoint)point {
  return selecting_ || [self isOnText:point] ? NSCursor.IBeamCursor : NSCursor.arrowCursor;
}

- (NSView*)hitTest:(NSPoint)point {
  NSView* hit = [super hitTest:point];
  if (hit != self || self.edgeMargin <= 0.0) return hit;
  const NSPoint local = [self convertPoint:point fromView:self.superview];
  const BOOL inside = NSPointInRect(local, NSInsetRect(self.bounds, self.edgeMargin, self.edgeMargin));
  return inside || [self isOnText:local] ? self : nil;
}

- (void)mouseMoved:(NSEvent*)event {
  const NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
  if (NSPointInRect(point, self.visibleRect)) [[self cursorAtPoint:point] set];
}

- (void)mouseDown:(NSEvent*)event {
  if (self.takesKeyboard) [self.window makeFirstResponder:self];
  const NSPoint p = [self normalized:[self convertPoint:event.locationInWindow fromView:nil]];
  const capture::TextPoint place = text_.Nearest(p.x, p.y);
  selecting_ = NO;
  if (text_.Empty()) return;
  if (event.clickCount >= 3 && text_.Hits(p.x, p.y)) {
    selection_ = {{place.line, 0}, {place.line, text_.Lines()[place.line].characters.size()}};
  } else if (event.clickCount == 2 && text_.Hits(p.x, p.y)) {
    [self selectWordInLine:place.line at:p.x];
  } else if ((event.modifierFlags & NSEventModifierFlagShift) && !selection_.all &&
             self.selectedCount > 0) {
    selection_.focus = place;
    selecting_ = YES;
  } else {
    // Also from beside the text, which is how most people start.
    selection_ = {place, place};
    selecting_ = YES;
  }
  [self selectionChanged];
}

- (void)selectWordInLine:(size_t)line at:(double)x {
  const auto& characters = text_.Lines()[line].characters;
  NSMutableString* string = [NSMutableString string];
  std::vector<NSUInteger> offsets;
  NSUInteger clicked = 0;
  for (const auto& c : characters) {
    if (x >= c.x) clicked = string.length;
    offsets.push_back(string.length);
    [string appendString:crossdesk::CaptureNSString(c.text)];
  }
  if (string.length == 0) return;
  const NSRange word = [[[NSAttributedString alloc] initWithString:string]
      doubleClickAtIndex:std::min(clicked, string.length - 1)];
  const auto index = [&](NSUInteger offset) {
    return static_cast<size_t>(std::lower_bound(offsets.begin(), offsets.end(), offset) -
                               offsets.begin());
  };
  selection_ = {{line, index(word.location)}, {line, index(NSMaxRange(word))}};
}

- (void)mouseDragged:(NSEvent*)event {
  if (!selecting_) return;
  [self autoscroll:event];
  const NSPoint p = [self normalized:[self convertPoint:event.locationInWindow fromView:nil]];
  const capture::TextPoint place = text_.Nearest(p.x, p.y);
  if (place == selection_.focus) return;
  selection_.focus = place;
  [self selectionChanged];
}

- (void)mouseUp:(NSEvent*)event {
  (void)event;
  selecting_ = NO;
}

- (void)fill:(const capture::TextRect&)rect inside:(NSRect)dirty grow:(CGFloat)grow {
  const NSSize size = self.bounds.size;
  const NSRect r = NSInsetRect(NSMakeRect(rect.x * size.width, rect.y * size.height,
                                          rect.w * size.width, rect.h * size.height),
                               -grow, -grow);
  if (!NSIntersectsRect(r, dirty)) return;
  [[NSBezierPath bezierPathWithRoundedRect:r xRadius:3.0 yRadius:3.0] fill];
}

- (void)drawRect:(NSRect)dirtyRect {
  // A faint tint shows what can be selected at all.
  [[style::Accent() colorWithAlphaComponent:0.10] setFill];
  for (const auto& line : text_.Lines()) {
    [self fill:{line.x, line.y, line.w, line.h} inside:dirtyRect grow:2.0];
  }
  [[style::Accent() colorWithAlphaComponent:0.36] setFill];
  for (const auto& rect : text_.Rects(selection_)) [self fill:rect inside:dirtyRect grow:1.0];
}

@end

#endif  // __APPLE__

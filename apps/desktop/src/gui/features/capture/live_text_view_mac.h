#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_LIVE_TEXT_VIEW_MAC_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_LIVE_TEXT_VIEW_MAC_H_

#if defined(__APPLE__)

#import <Cocoa/Cocoa.h>

#include "features/capture/image_text.h"

// Lies transparently over a picture and makes its recognized text selectable
// like in a document: drag, double-click a word, triple-click a line, Shift to
// extend. Draws nothing but the highlights.
@interface YDLiveTextView : NSView
@property(nonatomic, copy) void (^onSelectionChanged)(void);
// Whether a click makes this view the first responder of its window.
@property(nonatomic) BOOL takesKeyboard;
// Clicks this close to the edge go to the view below, except on text.
@property(nonatomic) CGFloat edgeMargin;

- (void)setText:(crossdesk::capture::ImageText)text;
- (BOOL)hasText;
- (NSUInteger)selectedCount;  // characters, 0 without a selection
- (NSString*)selectedText;    // empty without a selection
- (NSString*)allText;
- (void)selectAll:(id)sender;
- (NSCursor*)cursorAtPoint:(NSPoint)point;  // own coordinates
@end

#endif  // __APPLE__

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_LIVE_TEXT_VIEW_MAC_H_

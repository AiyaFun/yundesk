#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_LONG_IMAGE_WINDOW_MAC_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_LONG_IMAGE_WINDOW_MAC_H_

#if defined(__APPLE__)

#import <Cocoa/Cocoa.h>

#include <string>

#include "features/capture/scroll_stitcher.h"

// The picture so far, next to the area that is being scrolled. Always shows the
// end, where new content arrives. Mouse events pass through it.
@interface YDLongPreviewPanel : NSPanel
+ (instancetype)panelBesideRegion:(NSRect)region onScreen:(NSScreen*)screen;
- (void)showPreview:(const crossdesk::ScrollPreview&)preview;
@end

namespace crossdesk {
namespace capture {

// Opens a finished long screenshot: scroll through it, select its text, drag the
// top and bottom edges to cut, copy, save or translate. Retains the image.
// `scale` is the number of pixels per point it was captured with.
void OpenLongImage(CGImageRef image, CGFloat scale, const std::string& save_dir);

}  // namespace capture
}  // namespace crossdesk

#endif  // __APPLE__

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_LONG_IMAGE_WINDOW_MAC_H_

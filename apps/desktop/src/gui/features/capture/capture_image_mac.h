#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_CAPTURE_IMAGE_MAC_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_CAPTURE_IMAGE_MAC_H_

#if defined(__APPLE__)

#import <Cocoa/Cocoa.h>

#include <filesystem>
#include <string>

#include "filesystem_utf8.h"

// Small helpers shared by the windows of the capture tools.
namespace crossdesk {

inline NSString* CaptureNSString(const std::string& text) {
  return [[NSString alloc] initWithBytes:text.data()
                                  length:text.size()
                                encoding:NSUTF8StringEncoding] ?: @"";
}

inline bool CopyCGImageToPasteboard(CGImageRef cg_image) {
  if (!cg_image) return false;
  NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:cg_image];
  if (!rep) return false;
  NSImage* img = [[NSImage alloc] initWithSize:NSMakeSize(rep.pixelsWide, rep.pixelsHigh)];
  [img addRepresentation:rep];
  NSPasteboard* pb = [NSPasteboard generalPasteboard];
  [pb clearContents];
  return [pb writeObjects:@[ img ]];
}

inline bool CopyTextToPasteboard(NSString* text) {
  if (text.length == 0) return false;
  NSPasteboard* pb = [NSPasteboard generalPasteboard];
  [pb clearContents];
  return [pb setString:text forType:NSPasteboardTypeString];
}

inline bool SaveCGImageToPng(CGImageRef cg_image, const std::string& path) {
  if (!cg_image || path.empty()) return false;
  NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:cg_image];
  NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
  if (!png) return false;
  std::error_code ec;
  std::filesystem::create_directories(PathFromUtf8(path).parent_path(), ec);
  return [png writeToFile:CaptureNSString(path) atomically:YES];
}

// Windows without another owner, kept alive until they are closed.
inline NSMutableArray<NSWindow*>* OpenCaptureWindows() {
  static NSMutableArray<NSWindow*>* windows = [NSMutableArray array];
  return windows;
}

// From windowWillClose:, where AppKit is still using the window. Dropping the
// last reference there would free it in the middle of -close.
inline void ForgetCaptureWindowLater(NSWindow* window) {
  dispatch_async(dispatch_get_main_queue(), ^{
    [OpenCaptureWindows() removeObject:window];
  });
}

}  // namespace crossdesk

#endif  // __APPLE__

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_CAPTURE_IMAGE_MAC_H_

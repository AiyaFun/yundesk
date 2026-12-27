#ifndef CROSSDESK_PLATFORM_WINDOWS_CAPTURE_SCREENSHOT_OVERLAY_H_
#define CROSSDESK_PLATFORM_WINDOWS_CAPTURE_SCREENSHOT_OVERLAY_H_

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "features/capture/overlay_model.h"
#include "platform/windows/capture/capture_ui.h"

namespace crossdesk {
namespace capture {

// Draws annotations onto a picture whose top left corner is at `origin`.
void DrawAnnotation(Canvas& canvas, gp::Graphics& g, const Annotation& item, Point origin,
                    double scale);

// What the overlay hands over. It has closed itself when `finish` is called.
struct OverlayResult {
  Effect effect = Effect::Close;  // Copy, Save, Pin, LongScreenshot, Record,
                                  // OpenTextWindow, OpenTranslateWindow
  RECT area{};                    // selection in screen coordinates
  Picture picture;                // finished, except for the two capture modes
};

// Covers one monitor with a still picture of it and lets the user select, draw,
// read and translate. Returns false if the screen could not be captured.
bool ShowScreenshotOverlay(HMONITOR monitor, CaptureMode mode,
                           std::function<void(OverlayResult)> finish);
bool ScreenshotOverlayIsOpen();
void CloseScreenshotOverlay();

// Keeps a picture on top of everything at `area`: drag to move, wheel to zoom,
// double click or Esc to close, right click for more.
void PinPicture(Picture picture, const RECT& area, const std::string& save_dir);

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_PLATFORM_WINDOWS_CAPTURE_SCREENSHOT_OVERLAY_H_

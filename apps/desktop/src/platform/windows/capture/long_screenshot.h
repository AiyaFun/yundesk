#ifndef CROSSDESK_PLATFORM_WINDOWS_CAPTURE_LONG_SCREENSHOT_H_
#define CROSSDESK_PLATFORM_WINDOWS_CAPTURE_LONG_SCREENSHOT_H_

#include <string>

#include "platform/windows/capture/capture_ui.h"

namespace crossdesk {
namespace capture {

// Joins what is shown in an area into one tall picture while the user scrolls,
// with a small bar and a preview beside the area.
void StartLongScreenshot(const RECT& area, const std::string& save_dir);
bool LongScreenshotIsRunning();
void CancelLongScreenshot();

// A finished tall picture: scroll through it, select its text, drag the top and
// bottom edges to cut, copy, save or translate.
void OpenLongPicture(Picture picture, const std::string& save_dir);

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_PLATFORM_WINDOWS_CAPTURE_LONG_SCREENSHOT_H_

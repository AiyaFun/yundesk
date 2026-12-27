#ifndef CROSSDESK_PLATFORM_WINDOWS_CAPTURE_TEXT_WINDOWS_H_
#define CROSSDESK_PLATFORM_WINDOWS_CAPTURE_TEXT_WINDOWS_H_

#include <string>

#include "platform/windows/capture/capture_ui.h"

namespace crossdesk {
namespace capture {

// The text of a picture in a window, to edit, copy or translate.
void ShowTextWindow(Picture picture);
// The text of a picture and its translation below each other.
void ShowTranslationWindow(Picture picture);

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_PLATFORM_WINDOWS_CAPTURE_TEXT_WINDOWS_H_

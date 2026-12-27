#ifndef CROSSDESK_PLATFORM_WINDOWS_CAPTURE_RECOGNIZE_TEXT_H_
#define CROSSDESK_PLATFORM_WINDOWS_CAPTURE_RECOGNIZE_TEXT_H_

#include <functional>
#include <string>
#include <vector>

#include "features/capture/ocr_layout.h"
#include "platform/windows/capture/capture_ui.h"

namespace crossdesk {
namespace capture {

// Reads the text of a picture with the recognizer of Windows, on this computer.
// Calls back on the UI thread with lines in reading order, the joined text, or a
// message for the user. No text at all is not an error.
void RecognizeText(Picture picture,
                   std::function<void(std::vector<OcrBlock> lines, const std::string& text,
                                      const std::string& error)>
                       done);

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_PLATFORM_WINDOWS_CAPTURE_RECOGNIZE_TEXT_H_

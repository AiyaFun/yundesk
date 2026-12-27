#ifndef CROSSDESK_PLATFORM_WINDOWS_CAPTURE_SCREEN_RECORDER_H_
#define CROSSDESK_PLATFORM_WINDOWS_CAPTURE_SCREEN_RECORDER_H_

#include <string>

#include "platform/windows/capture/capture_ui.h"

namespace crossdesk {
namespace capture {

// Records an area of the screen as MP4, with a small bar to stop it. The finished
// recording opens in the editor.
void StartRecording(const RECT& area, const std::string& save_dir);
bool IsRecording();
void StopRecording();
// At the end of the program: returns when the file is complete.
void StopRecordingAndWait();

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_PLATFORM_WINDOWS_CAPTURE_SCREEN_RECORDER_H_

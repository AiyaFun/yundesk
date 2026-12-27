#ifndef CROSSDESK_PLATFORM_WINDOWS_CAPTURE_VIDEO_EDITOR_H_
#define CROSSDESK_PLATFORM_WINDOWS_CAPTURE_VIDEO_EDITOR_H_

#include <string>

namespace crossdesk {
namespace capture {

// Opens a finished recording: play it, drag both ends to cut it, make it smaller,
// save or copy the result. The recording itself is never changed.
bool OpenVideoEditor(const std::string& path);

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_PLATFORM_WINDOWS_CAPTURE_VIDEO_EDITOR_H_

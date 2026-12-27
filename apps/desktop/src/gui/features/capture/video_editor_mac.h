#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_VIDEO_EDITOR_MAC_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_VIDEO_EDITOR_MAC_H_

#if defined(__APPLE__)

#include <string>

namespace crossdesk {
namespace capture {

// Opens a finished recording: play it, drag both ends to cut it, make it
// smaller, save or copy the result. The recording itself is never changed.
// Returns false if the file cannot be shown.
bool OpenVideoEditor(const std::string& path);

}  // namespace capture
}  // namespace crossdesk

#endif  // __APPLE__

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_VIDEO_EDITOR_MAC_H_

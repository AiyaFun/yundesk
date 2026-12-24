#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_SELECTION_TRANSLATE_MAC_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_SELECTION_TRANSLATE_MAC_H_

#if defined(__APPLE__)

#include <functional>

namespace crossdesk {
namespace capture {

// Translates the text selected in the application the user is working in and
// shows the result next to the pointer. Main thread only.
//
// The selection is read through Accessibility. Applications that do not offer it
// there get a Cmd+C, after which the previous clipboard is put back;
// `before_clipboard_use` runs first so clipboard sync can ignore both changes.
void TranslateSelectedText(std::function<void()> before_clipboard_use);

}  // namespace capture
}  // namespace crossdesk

#endif  // __APPLE__

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_SELECTION_TRANSLATE_MAC_H_

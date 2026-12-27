#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_SELECTION_TRANSLATE_MAC_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_SELECTION_TRANSLATE_MAC_H_

#if defined(__APPLE__)

#import <Cocoa/Cocoa.h>

#include <functional>

#include "features/capture/capture_toolkit.h"

namespace crossdesk {
namespace capture {

// Translates the text selected in the application the user is working in and
// shows the result next to the pointer. Main thread only.
//
// The selection is read through Accessibility. Applications that do not offer it
// there get a Cmd+C, after which the previous clipboard is put back.
void TranslateSelectedText(ClipboardBorrowing borrowing);

// Shows the translation of a text next to a point on the screen. Main thread.
void TranslateText(NSString* text, NSPoint anchor);

// Translating without a shortcut: text selected with the mouse in any other
// application is translated as soon as the button is released. The text leaves
// the computer, so this stays off until the user has agreed; the first selection
// asks once. The choice is remembered.
bool SelectionAutoTranslateEnabled();
void SetSelectionAutoTranslateEnabled(bool enabled);

// Watches for such selections until stopped. Nothing is translated while
// `paused` returns true.
void StartSelectionWatcher(ClipboardBorrowing borrowing, std::function<bool()> paused);
void StopSelectionWatcher();

}  // namespace capture
}  // namespace crossdesk

#endif  // __APPLE__

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_SELECTION_TRANSLATE_MAC_H_

#ifndef CROSSDESK_PLATFORM_WINDOWS_CAPTURE_SELECTION_TRANSLATE_H_
#define CROSSDESK_PLATFORM_WINDOWS_CAPTURE_SELECTION_TRANSLATE_H_

#include <functional>
#include <string>

#include "features/capture/capture_toolkit.h"
#include "platform/windows/capture/capture_ui.h"

namespace crossdesk {
namespace capture {

// Everything here belongs to the UI thread.

// Shows the translation of a text next to a point on the screen. `automatic`: the
// user has only selected text. Then typing closes the bubble, and it does not
// appear without anything to show.
void ShowTranslationBubble(const std::string& text, POINT anchor, bool automatic);

// Translates the text selected in the program the user is working in. It is read
// through UI Automation, or else with a copy shortcut, after which the previous
// clipboard is put back.
void TranslateSelectedText(ClipboardBorrowing borrowing);

// Translating without a shortcut: text selected with the mouse in any other
// program is translated as soon as the button is released. The text leaves the
// computer, so this stays off until the user has agreed; the first selection asks
// once. The choice is remembered.
bool AutoTranslateEnabled();
void SetAutoTranslateEnabled(bool enabled);

// Watches for such selections until stopped. Nothing is translated while `paused`
// returns true.
void StartSelectionWatcher(ClipboardBorrowing borrowing, std::function<bool()> paused);
void StopSelectionWatcher();

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_PLATFORM_WINDOWS_CAPTURE_SELECTION_TRANSLATE_H_

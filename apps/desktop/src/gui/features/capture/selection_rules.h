#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_SELECTION_RULES_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_SELECTION_RULES_H_

#include <string>

namespace crossdesk {
namespace capture {

// Decides when text selected with the mouse is translated without a shortcut.
// Every click in every application passes through here, so when in doubt the
// answer is no: a missed selection can still be translated with the shortcut.

// One press and release of the left button. Points on the screen, any origin.
struct MouseGesture {
  double down_x = 0.0;
  double down_y = 0.0;
  double up_x = 0.0;
  double up_y = 0.0;
  int click_count = 1;
  bool shift = false;
  // Command, Control or Option: these gestures mean something else.
  bool other_modifiers = false;
};
bool MaySelectText(const MouseGesture& gesture);

enum class Evidence { No, Yes, Unknown };

// What is known about the selection an application reports after a gesture. It
// may be an old one that a dragged window or scroll bar has left untouched.
struct SelectionEvidence {
  Evidence text_pointer = Evidence::Unknown;    // the pointer was a text cursor
  Evidence touches_gesture = Evidence::Unknown;  // the selected text lies under it
  bool same_as_last = false;
};
bool SelectionIsNew(const SelectionEvidence& evidence);

// Whether a Cmd+C may be sent to find out what is selected. Without a selection
// it beeps, or copies something else, such as files or the current line.
bool MayCopyToReadSelection(Evidence text_pointer, bool secure_input);

// How the selection of a Windows program may be read. Names are file names such
// as "chrome.exe" and window classes, in any case.
enum class ProgramAccess {
  None,           // file lists, password managers, other computers' screens
  ReadOnly,       // consoles: a copy shortcut may stop what is running there
  ReadOrCopy,
};
ProgramAccess AccessForProgram(const std::string& file_name, const std::string& window_class);

// What to do with a format on the Windows clipboard while its contents are kept
// aside. `id` is the CF_ value; `name` that of a registered format.
enum class ClipboardFormat {
  Keep,    // a block of memory
  Skip,    // Windows makes it again from another one, or it only means something
           // to the program that has put it there
  Refuse,  // cannot be put back, so the clipboard must be left alone
};
ClipboardFormat PlanClipboardFormat(unsigned id, const std::string& name, bool has_unicode_text,
                                    bool has_dib);

// False for text nobody wants translated (numbers, links, file names) or that
// should not leave the computer unasked (anything shaped like a key or password),
// and for text already written in `target_language` as far as the script tells.
bool WorthTranslating(const std::u32string& text, const std::string& target_language);

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_SELECTION_RULES_H_

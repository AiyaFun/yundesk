#ifndef CROSSDESK_MAC_VOICE_INPUT_PANEL_H_
#define CROSSDESK_MAC_VOICE_INPUT_PANEL_H_

#include <functional>
#include <string>

namespace crossdesk {

// The panel holds the keyboard and carries text only. `on_paste_media` runs
// when the user pastes an image or files, which belong to the remote side.
void ShowMacVoiceInputPanel(std::function<void(const std::string&)> on_commit,
                            std::function<void()> on_paste_media,
                            std::function<void()> on_close,
                            bool auto_close_on_commit = false,
                            bool start_dictation = false);
void HideMacVoiceInputPanel();
void TileMacDualWindows(void* left_nsview, void* right_nsview);
void StartMacVoiceShortcutCapture(
    std::function<void(int keycode, int mod_bits, const std::string& label)> on_captured,
    std::function<void()> on_cancelled);
void StopMacVoiceShortcutCapture();

}  // namespace crossdesk

#endif  // CROSSDESK_MAC_VOICE_INPUT_PANEL_H_

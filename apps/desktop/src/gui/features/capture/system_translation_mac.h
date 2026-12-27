#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_SYSTEM_TRANSLATION_MAC_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_SYSTEM_TRANSLATION_MAC_H_

#if defined(__APPLE__)

#include <functional>
#include <string>

// Translation by macOS, on this computer. Implemented in system_translation_mac.swift,
// as Apple offers it to Swift only.
namespace crossdesk {
namespace capture {

enum class SystemTranslationResult {
  Done = 0,
  Missing = 1,        // this version of macOS has none that works without a window
  NotDownloaded = 2,
  Unsupported = 3,
  Failed = 4,
};

bool SystemTranslationAvailable();  // from macOS 26
// Lines stay lines. `target` is a code of TranslateLanguages(). The answer comes on the
// main thread.
void SystemTranslate(const std::string& text, const std::string& target,
                     std::function<void(SystemTranslationResult result, const std::string& text)> done);
// Lets the system ask for Chinese and English. Main thread.
void DownloadSystemLanguages(std::function<void(bool done)> done);

}  // namespace capture
}  // namespace crossdesk

#endif  // __APPLE__

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_SYSTEM_TRANSLATION_MAC_H_

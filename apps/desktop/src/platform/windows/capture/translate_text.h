#ifndef CROSSDESK_PLATFORM_WINDOWS_CAPTURE_TRANSLATE_TEXT_H_
#define CROSSDESK_PLATFORM_WINDOWS_CAPTURE_TRANSLATE_TEXT_H_

#include <functional>
#include <string>
#include <vector>

#include "features/capture/model_translation.h"
#include "features/capture/ocr_layout.h"
#include "platform/windows/capture/capture_ui.h"

namespace crossdesk {
namespace capture {

// Who translates from now on. UI thread, like everything about translating.
void SetTranslationSettings(const TranslationSettings& settings);
void TestTranslationSettings(const TranslationSettings& settings,
                             std::function<void(bool good, const std::string& message)> done);
HttpCall SystemHttp();
// "Translated to ...", with who has done it.
std::string TranslatedLabel(const std::string& target);

// Opens the connection to the translation service, without sending any text, so
// the translation that is about to be asked for does not wait for it. UI thread.
void PrepareTranslation();

// Translates plain text, keeping line breaks. Calls back on the UI thread with the
// translation or a message for the user. UI thread.
void TranslateTextAsync(const std::string& text, const std::string& target_language,
                        std::function<void(const std::string& translated, const std::string& error)>
                            done);

// `picture` with the text of each block replaced by its translation.
Picture ReplaceText(const Picture& picture, const std::vector<OcrBlock>& blocks,
                    const std::vector<std::string>& translated);

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_PLATFORM_WINDOWS_CAPTURE_TRANSLATE_TEXT_H_

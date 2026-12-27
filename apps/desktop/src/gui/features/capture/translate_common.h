#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_TRANSLATE_COMMON_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_TRANSLATE_COMMON_H_

#include <string>
#include <vector>

namespace crossdesk {
namespace capture {

struct TranslateLanguage {
  const char* code;
  const char* name;
  const char* short_name;
};
// Selectable target languages; the first one is kAutoLanguage.
inline constexpr char kAutoLanguage[] = "auto";
const std::vector<TranslateLanguage>& TranslateLanguages();
std::string TranslateLanguageName(const std::string& code);
// Index in TranslateLanguages, 0 for an unknown code.
int TranslateLanguageIndex(const std::string& code);

// Default target language: "en" for mostly Chinese text, otherwise "zh-CN".
std::string DetectDefaultTargetLanguage(const std::string& utf8_text);
// `preferred`, or the detected language when that is kAutoLanguage. Chinese that is to
// become Chinese becomes English, and English that is to become English Chinese.
std::string ResolveTargetLanguage(const std::string& preferred, const std::string& utf8_text);

std::u32string DecodeUtf8(const std::string& text);
// For a value in a query or a form body.
std::string EscapeQuery(const std::string& text);

// Answers of the two translation services. Empty unless the translation is there.
std::string ParseGoogleTranslation(const std::string& json);
std::string ParseMyMemoryTranslation(const std::string& json);

// One entry per paragraph that was sent, whatever number of lines came back.
std::vector<std::string> SplitTranslatedLines(const std::string& text, size_t count);

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_TRANSLATE_COMMON_H_

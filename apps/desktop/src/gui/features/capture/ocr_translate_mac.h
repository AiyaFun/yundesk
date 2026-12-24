#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_OCR_TRANSLATE_MAC_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_OCR_TRANSLATE_MAC_H_

#if defined(__APPLE__)

#import <CoreGraphics/CoreGraphics.h>
#include <functional>
#include <string>
#include <vector>

#include "features/capture/ocr_layout.h"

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

// The language chosen last, shared by every translation surface and remembered
// across launches. kAutoLanguage until the user picks one.
std::string PreferredTargetLanguage();
void SetPreferredTargetLanguage(const std::string& code);

// Detects default target language ("en" if mostly CJK, otherwise "zh-CN").
std::string DetectDefaultTargetLanguage(const std::string& utf8_text);
// `preferred`, or the detected language when that is kAutoLanguage.
std::string ResolveTargetLanguage(const std::string& preferred, const std::string& utf8_text);

// Opens the connection to the translation service, without sending any text, so
// the translation that is about to be asked for does not wait for it. Main thread.
void PrepareTranslation();

// Translates plain text, keeping line breaks. Callback runs on the main queue.
void TranslateTextAsync(const std::string& text, const std::string& target_lang,
                        std::function<void(std::string translated, std::string error)>
                            callback);

// Returns `source` with each block's text replaced by its translation, using the
// colors found around and inside the original text. The caller releases it.
CGImageRef CreateTranslatedImage(CGImageRef source, const std::vector<OcrBlock>& blocks,
                                 const std::vector<std::string>& translated_blocks);

// Runs macOS Apple Vision offline OCR asynchronously on a background queue.
// Retains `image` internally until completion; callback runs on the main queue.
void RunVisionOcrAsync(
    CGImageRef image,
    std::function<void(std::vector<OcrBlock> blocks, std::string full_text,
                       std::string error)>
        callback);

// Translates OCR blocks via zero-config HTTP translation endpoint.
// Callback runs on the main queue.
void RunTranslateBlocksAsync(
    const std::vector<OcrBlock>& blocks, const std::string& target_lang,
    std::function<void(std::vector<std::string> translated_blocks,
                       std::string full_translated, std::string error)>
        callback);

// Presents a floating native OCR result window with Copy & One-Click Translate.
void ShowOcrResultWindow(CGImageRef image, const std::string& save_dir);

// Presents a floating native Translation window with Text Comparison &
// In-Place Translated Image Overlay modes.
void ShowTranslateResultWindow(CGImageRef image, const std::string& save_dir);

// Shows a transient floating toast notification near the top-center of screen.
void ShowCaptureToast(const std::string& title, const std::string& subtitle = {},
                      const std::string& reveal_file_path = {});

}  // namespace capture
}  // namespace crossdesk

#endif  // __APPLE__
#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_OCR_TRANSLATE_MAC_H_

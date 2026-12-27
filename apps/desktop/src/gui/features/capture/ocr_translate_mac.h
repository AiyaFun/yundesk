#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_OCR_TRANSLATE_MAC_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_OCR_TRANSLATE_MAC_H_

#if defined(__APPLE__)

#import <CoreGraphics/CoreGraphics.h>
#include <functional>
#include <string>
#include <vector>

#include "features/capture/model_translation.h"
#include "features/capture/ocr_layout.h"
#include "features/capture/translate_common.h"

namespace crossdesk {
namespace capture {

// The language chosen last, shared by every translation surface and remembered
// across launches. kAutoLanguage until the user picks one.
std::string PreferredTargetLanguage();
void SetPreferredTargetLanguage(const std::string& code);

// Who translates from now on. Main thread, like everything about translating.
void SetTranslationSettings(const TranslationSettings& settings);
void TestTranslationSettings(const TranslationSettings& settings,
                             std::function<void(bool good, const std::string& message)> done);
HttpCall SystemHttp();
// "Translated to ...", with who has done it.
std::string TranslatedLabel(const std::string& target);
// Translation by macOS itself, from macOS 26.
bool SystemTranslationExists();
void DownloadSystemTranslation();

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

// Makes the recognizer ready in the background, so that the text that is about to be
// asked for does not wait for it. Usually this takes a moment. After an update of
// YunDesk or of macOS the system may compile the recognizer for this Mac first,
// which has taken more than a minute. Main thread.
void PrepareRecognition();
// The same some time after the start, if that has not been done since the last update.
void PrepareRecognitionAfterUpdate();
// Calls `tell` after a time in which the text usually is there, with a text that
// explains the wait. The caller has to check whether it still waits. Main thread.
void WhenRecognizerIsLate(std::function<void(const std::string& status)> tell);

// Runs macOS Apple Vision offline OCR asynchronously on a background queue.
// Retains `image` internally until completion; callback runs on the main queue.
// The returned function, for the main thread, stops the work; the callback is not
// called after that.
std::function<void()> RunVisionOcrAsync(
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

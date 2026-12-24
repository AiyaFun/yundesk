#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_OCR_TRANSLATE_MAC_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_OCR_TRANSLATE_MAC_H_

#if defined(__APPLE__)

#import <CoreGraphics/CoreGraphics.h>
#include <functional>
#include <string>
#include <vector>

namespace crossdesk {
namespace capture {

struct OcrBlock {
  std::string text;
  // Normalized [0, 1] coordinates in top-left origin space.
  double x = 0.0;
  double y = 0.0;
  double w = 0.0;
  double h = 0.0;
};

// Detects default target language ("en" if mostly CJK, otherwise "zh-CN").
std::string DetectDefaultTargetLanguage(const std::string& utf8_text);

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

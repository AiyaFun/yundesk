#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_CAPTURE_TOOLKIT_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_CAPTURE_TOOLKIT_H_

#include <functional>
#include <memory>
#include <string>

namespace crossdesk {

enum class CaptureMode {
  Screenshot = 0,
  ScreenRecord = 1,
  LongScreenshot = 2,
  OcrExtract = 3,
  Translate = 4,
  // Not a screen capture: translates the text selected in the active application.
  TranslateSelection = 5,
};

struct CaptureHotkeys {
  std::string screenshot = "Cmd+Shift+A";
  std::string screen_record = "Cmd+Shift+R";
  std::string long_screenshot = "Cmd+Shift+L";
  std::string ocr_extract = "Cmd+Shift+O";
  std::string translate = "Cmd+Shift+T";
  // No Option here: a lone Option press opens voice input in a remote session,
  // and other dictation tools listen for it too.
  std::string translate_selection = "Ctrl+Shift+D";

  std::string ForMode(CaptureMode mode) const {
    switch (mode) {
      case CaptureMode::Screenshot: return screenshot;
      case CaptureMode::ScreenRecord: return screen_record;
      case CaptureMode::LongScreenshot: return long_screenshot;
      case CaptureMode::OcrExtract: return ocr_extract;
      case CaptureMode::Translate: return translate;
      case CaptureMode::TranslateSelection: return translate_selection;
    }
    return {};
  }
};

// Cross-platform screen capture toolkit integrated into YunDesk desktop:
// - Quick region screenshot with floating toolbar
// - Region / fullscreen H.264 MP4 video recording
// - Scrolling long screenshot with automatic vertical stitching
// - Offline OCR text extraction (Apple Vision on macOS)
// - Direct screenshot translation (in place on the screenshot, or as text)
// - Translation of the text selected in any application, by shortcut or as soon
//   as it is selected
// - Customizable persistent global hotkeys
class CaptureToolkit {
 public:
  CaptureToolkit();
  ~CaptureToolkit();

  CaptureToolkit(const CaptureToolkit&) = delete;
  CaptureToolkit& operator=(const CaptureToolkit&) = delete;

  // Initializes global hotkeys (loading saved custom bindings from config_dir)
  // and prepares the capture output directory.
  bool Initialize(const std::string& save_dir = {},
                  const std::string& config_dir = {});
  void Shutdown();

  // Called on the main thread right before the clipboard is borrowed to read a
  // selection, so clipboard sync can ignore the change.
  void SetClipboardGuard(std::function<void()> before_clipboard_use);

  // Whether text selected with the mouse in another application is translated
  // right away, without the shortcut. Off until the user agrees; remembered.
  bool AutoTranslateSelection() const;
  void SetAutoTranslateSelection(bool enabled);

  // Triggers an interactive capture flow on the main/UI thread.
  void Trigger(CaptureMode mode);

  // Starts region selection for video recording, or stops if already recording.
  void ToggleRecording();

  // Opens the interactive shortcut customization panel.
  void ShowShortcutSettings();

  bool IsRecording() const;
  bool IsActive() const;

  CaptureHotkeys Hotkeys() const;
  bool SetHotkeys(const CaptureHotkeys& hotkeys);
  // Human-readable display label (e.g. "⌘⇧A") for a mode's current shortcut.
  std::string HotkeyDisplayLabel(CaptureMode mode) const;

  void SetSaveDirectory(const std::string& dir);
  std::string SaveDirectory() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace crossdesk

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_CAPTURE_TOOLKIT_H_

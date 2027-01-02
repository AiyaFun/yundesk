#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_CAPTURE_TOOLKIT_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_CAPTURE_TOOLKIT_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "features/capture/model_translation.h"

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
#if defined(_WIN32)
  std::string screenshot = "Ctrl+Shift+A";
#else
  std::string screenshot = "Cmd+Shift+A";
#endif
  std::string screen_record = "Cmd+Shift+R";
  std::string long_screenshot = "Cmd+Shift+L";
  std::string ocr_extract = "Cmd+Shift+O";
  std::string translate = "Cmd+Shift+T";
  // No Option on the Mac: a lone Option press opens voice input in a remote
  // session, and other dictation tools listen for it too. On Windows browsers use
  // Ctrl+Shift+D themselves.
#if defined(_WIN32)
  std::string translate_selection = "Ctrl+Alt+D";
#else
  std::string translate_selection = "Ctrl+Shift+D";
#endif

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

// Reading a selection may take a Cmd+C, after which the earlier contents of the
// clipboard are put back. Both functions run on the main thread.
struct ClipboardBorrowing {
  // Before the clipboard is touched. Returning false forbids it.
  std::function<bool()> begin;
  // Afterwards, with the change count of the last change made by the borrowing.
  // Later changes are copies made by the user.
  std::function<void(uint64_t handled_change)> end;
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

  // Loads the saved shortcuts from config_dir and prepares the capture output
  // directory. Nothing works before SetEnabled(true).
  bool Initialize(const std::string& save_dir = {},
                  const std::string& config_dir = {});
  void Shutdown();

  // The switch of the user. While it is off there are no shortcuts, selected text is
  // not watched and the text recognition is not prepared.
  void SetEnabled(bool enabled);
  bool IsEnabled() const;

  // Temporarily unregisters global shortcuts while a remote control session owns
  // keyboard focus so shortcut chords reach the remote host instead of opening
  // local screenshot or selection-translation tools.
  void SetHotkeysPaused(bool paused);

  // Who translates. The key of a model is only kept in memory here.
  void SetTranslation(const capture::TranslationSettings& settings);
  // Translates a word with settings that are not in use yet. `message` is the
  // translation or the reason why there is none.
  void TestTranslation(const capture::TranslationSettings& settings,
                       std::function<void(bool good, const std::string& message)> done);
  void ListTranslationModels(
      const capture::ModelService& service,
      std::function<void(const std::vector<std::string>& models, const std::string& error)> done);
  // Translation by the system itself, without the network. Its languages have to be
  // downloaded once, which the system asks the user for.
  static bool HasSystemTranslation();
  void DownloadSystemTranslation();

  // Lets clipboard sync ignore the clipboard while it is borrowed.
  void SetClipboardBorrowing(ClipboardBorrowing borrowing);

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

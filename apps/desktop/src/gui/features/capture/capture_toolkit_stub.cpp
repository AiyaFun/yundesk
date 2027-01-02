#include "features/capture/capture_toolkit.h"

namespace crossdesk {

struct CaptureToolkit::Impl {
  std::string save_dir;
  CaptureHotkeys hotkeys;
};

CaptureToolkit::CaptureToolkit() : impl_(std::make_unique<Impl>()) {}
CaptureToolkit::~CaptureToolkit() = default;

bool CaptureToolkit::Initialize(const std::string& save_dir,
                                const std::string&) {
  impl_->save_dir = save_dir;
  return false;
}

void CaptureToolkit::Shutdown() {}

void CaptureToolkit::SetEnabled(bool) {}

bool CaptureToolkit::IsEnabled() const { return false; }

void CaptureToolkit::SetHotkeysPaused(bool) {}

void CaptureToolkit::SetTranslation(const capture::TranslationSettings&) {}

void CaptureToolkit::TestTranslation(const capture::TranslationSettings&,
                                     std::function<void(bool, const std::string&)> done) {
  if (done) done(false, {});
}

void CaptureToolkit::ListTranslationModels(
    const capture::ModelService&,
    std::function<void(const std::vector<std::string>&, const std::string&)> done) {
  if (done) done({}, {});
}

bool CaptureToolkit::HasSystemTranslation() { return false; }

void CaptureToolkit::DownloadSystemTranslation() {}

void CaptureToolkit::SetClipboardBorrowing(ClipboardBorrowing) {}

bool CaptureToolkit::AutoTranslateSelection() const { return false; }

void CaptureToolkit::SetAutoTranslateSelection(bool) {}

void CaptureToolkit::Trigger(CaptureMode) {}

void CaptureToolkit::ToggleRecording() {}

void CaptureToolkit::ShowShortcutSettings() {}

bool CaptureToolkit::IsRecording() const { return false; }

bool CaptureToolkit::IsActive() const { return false; }

CaptureHotkeys CaptureToolkit::Hotkeys() const {
  return impl_ ? impl_->hotkeys : CaptureHotkeys{};
}

bool CaptureToolkit::SetHotkeys(const CaptureHotkeys& hotkeys) {
  if (!impl_) return false;
  impl_->hotkeys = hotkeys;
  return true;
}

std::string CaptureToolkit::HotkeyDisplayLabel(CaptureMode mode) const {
  return impl_ ? impl_->hotkeys.ForMode(mode) : std::string();
}

void CaptureToolkit::SetSaveDirectory(const std::string& dir) {
  impl_->save_dir = dir;
}

std::string CaptureToolkit::SaveDirectory() const { return impl_->save_dir; }

}  // namespace crossdesk

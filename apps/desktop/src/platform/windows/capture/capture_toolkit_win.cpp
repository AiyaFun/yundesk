#include "features/capture/capture_toolkit.h"

// Before the other system headers: it keeps their min and max macros away.
#include "platform/windows/capture/capture_ui.h"

#include <shlobj.h>

#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "features/capture/capture_paths.h"
#include "features/capture/hotkey_spec_win.h"
#include "filesystem_utf8.h"
#include "platform/windows/capture/long_screenshot.h"
#include "platform/windows/capture/screen_recorder.h"
#include "platform/windows/capture/screenshot_overlay.h"
#include "platform/windows/capture/selection_translate.h"
#include "platform/windows/capture/text_windows.h"
#include "platform/windows/capture/translate_text.h"
#include "rd_log.h"

namespace crossdesk {

namespace {

using namespace capture;  // NOLINT: this file is the front of that namespace

std::string KnownFolder(REFKNOWNFOLDERID id) {
  PWSTR path = nullptr;
  std::string result;
  if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path))) result = Narrow(path);
  CoTaskMemFree(path);
  return result;
}

struct ShortcutRow {
  const char* title;
  CaptureMode mode;
};
constexpr ShortcutRow kRows[] = {{"截图工具（截图/录屏/长图/翻译）", CaptureMode::Screenshot},
                                 {"翻译选中的文字", CaptureMode::TranslateSelection}};

std::string& SpecOf(CaptureHotkeys& hotkeys, CaptureMode mode) {
  return mode == CaptureMode::TranslateSelection ? hotkeys.translate_selection : hotkeys.screenshot;
}

class SettingsWindow : public PanelWindow {
 public:
  // `apply` gets the new shortcuts; `recording` is told while a new key is waited
  // for, when the current shortcuts have to be released.
  bool Start(const CaptureHotkeys& hotkeys, std::function<void(const CaptureHotkeys&)> apply,
             std::function<void(bool)> recording) {
    draft_ = hotkeys;
    apply_ = std::move(apply);
    recording_changed_ = std::move(recording);
    automatic_ = AutoTranslateEnabled();
    const HMONITOR monitor = MonitorAtPointer();
    const RECT area = MonitorArea(monitor, true);
    const double scale = ScaleOf(monitor);
    // As wide as the longest text needs.
    double needed = 460.0 * scale;
    const auto fit = [&](const std::string& text, double units, double around) {
      needed = std::max(needed, MeasureString(text, units * scale, 0.0).w + around * scale);
    };
    for (const ShortcutRow& row : kRows) fit(Tr(row.title), 13.5, 20.0 + 10.0 + 196.0);
    fit(Tr("点右侧按钮后按下新的组合键，按 Delete 关闭该快捷键"), 12.5, 44.0);
    fit(Tr("两个快捷键不能相同，请改掉其中一个"), 12.5, 44.0);
    fit(Tr("选中文字后自动弹出译文，不用按快捷键"), 13.5, 72.0);
    fit(Tr("选中的文字会发送给在线翻译服务（Google、MyMemory）"), 12.0, 72.0);
    RECT frame{0, 0, static_cast<LONG>(std::ceil(needed)), static_cast<LONG>(236.0 * scale)};
    AdjustWindowRectEx(&frame, kStyle, FALSE, WS_EX_TOPMOST);
    const int w = frame.right - frame.left;
    const int h = frame.bottom - frame.top;
    const int x = (area.left + area.right - w) / 2;
    const int y = (area.top + area.bottom - h) / 2;
    if (!Open("YunDesk · " + Tr("截图与翻译设置"), kStyle, WS_EX_TOPMOST, {x, y, x + w, y + h})) return false;
    Layout();
    ShowWindow(hwnd(), SW_SHOW);
    SetForegroundWindow(hwnd());
    return true;
  }

 protected:
  void Layout() override {
    buttons_.clear();
    double y = U(44.0);
    for (int i = 0; i < 2; ++i) {
      PanelButton key;
      key.label = recording_ == i ? Tr("请按下新快捷键...") : Tr(WinHotkeyLabel(SpecOf(draft_, kRows[i].mode)));
      key.rect = {Client().w - U(196.0), y, U(176.0), U(30.0)};
      key.click = [this, i] { Record(i); };
      buttons_.push_back(key);
      y += U(40.0);
    }
    PanelButton check;
    check.label = automatic_ ? "✓" : "";
    check.look = automatic_ ? PanelButton::Look::Primary : PanelButton::Look::Secondary;
    check.rect = {U(20.0), y + U(6.0), U(20.0), U(20.0)};
    check.click = [this] {
      automatic_ = !automatic_;
      Layout();
      Invalidate();
    };
    buttons_.push_back(check);

    const double bottom = Client().h - U(44.0);
    PanelButton reset;
    reset.label = Tr("恢复默认");
    reset.rect = {U(20.0), bottom, Fit(reset.label, 92.0), U(28.0)};
    reset.click = [this] {
      draft_ = CaptureHotkeys{};
      Record(-1);
    };
    buttons_.push_back(reset);
    PanelButton cancel;
    cancel.label = Tr("取消");
    const double save_w = Fit(Tr("保存并生效"), 102.0);
    const double cancel_w = Fit(cancel.label, 82.0);
    cancel.rect = {Client().w - U(28.0) - save_w - cancel_w, bottom, cancel_w, U(28.0)};
    cancel.click = [this] { Close(); };
    buttons_.push_back(cancel);
    PanelButton save;
    save.label = Tr("保存并生效");
    save.look = PanelButton::Look::Primary;
    save.rect = {Client().w - U(20.0) - save_w, bottom, save_w, U(28.0)};
    save.click = [this] { Save(); };
    buttons_.push_back(save);
  }

  void PaintPanel(Canvas& canvas, gp::Graphics& g) override {
    canvas.Fill(Client(), look::kWhite);
    const double w = Client().w - U(40.0);
    PutLine(g, problem_.empty() ? Tr("点右侧按钮后按下新的组合键，按 Delete 关闭该快捷键") : problem_,
            {U(20.0), U(12.0), w, U(22.0)}, U(12.5), problem_.empty() ? look::kSecondaryText : look::kRed);
    for (int i = 0; i < 2; ++i) {
      PutLine(g, Tr(kRows[i].title), {U(20.0), U(44.0 + 40.0 * i), w - U(190.0), U(30.0)}, U(13.5), look::kText);
    }
    PutLine(g, Tr("选中文字后自动弹出译文，不用按快捷键"), {U(48.0), U(130.0), w, U(20.0)}, U(13.5), look::kText);
    PutLine(g, Tr("选中的文字会发送给在线翻译服务（Google、MyMemory）"), {U(48.0), U(152.0), w, U(20.0)}, U(12.0),
            look::kSecondaryText);
  }

  void OnMouseDown(Point p, int) override {
    // The text beside the box belongs to it.
    if (p.y > U(126.0) && p.y < U(174.0)) {
      automatic_ = !automatic_;
      Layout();
      Invalidate();
    }
  }

  LRESULT OnMessage(UINT message, WPARAM wparam, LPARAM lparam) override {
    if ((message == WM_KEYDOWN || message == WM_SYSKEYDOWN) && recording_ >= 0) {
      PressKey(static_cast<unsigned>(wparam));
      return 0;
    }
    // Print Screen only reports that it was released.
    if (message == WM_KEYUP && wparam == VK_SNAPSHOT && recording_ >= 0) {
      PressKey(VK_SNAPSHOT);
      return 0;
    }
    if (message == WM_KILLFOCUS) Record(-1);
    return PanelWindow::OnMessage(message, wparam, lparam);
  }
  void OnKey(WPARAM key, bool, bool) override {
    if (key == VK_ESCAPE) Close();
    if (key == VK_RETURN) Save();
  }
  void OnClosed() override {
    if (recording_ >= 0 && recording_changed_) recording_changed_(false);
    recording_ = -1;
  }

 private:
  static constexpr DWORD kStyle = WS_POPUP | WS_CAPTION | WS_SYSMENU;

  void Record(int row) {
    const bool before = recording_ >= 0;
    recording_ = row;
    if (before != (row >= 0) && recording_changed_) recording_changed_(row >= 0);
    Layout();
    Invalidate();
  }
  void PressKey(unsigned key) {
    if (key == VK_ESCAPE) {
      Record(-1);
      return;
    }
    std::string& spec = SpecOf(draft_, kRows[recording_].mode);
    if (key == VK_DELETE || key == VK_BACK) {
      spec.clear();
      Record(-1);
      return;
    }
    unsigned modifiers = 0;
    if (GetKeyState(VK_CONTROL) < 0) modifiers |= WinHotkey::kControl;
    if (GetKeyState(VK_MENU) < 0) modifiers |= WinHotkey::kAlt;
    if (GetKeyState(VK_SHIFT) < 0) modifiers |= WinHotkey::kShift;
    if (GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) modifiers |= WinHotkey::kWin;
    const std::string pressed = FormatWinHotkey(modifiers, key);
    if (pressed.empty()) return;  // only a modifier so far
    spec = pressed;
    problem_.clear();
    Record(-1);
  }
  void Save() {
    Record(-1);
    if (!draft_.screenshot.empty() && draft_.screenshot == draft_.translate_selection) {
      problem_ = Tr("两个快捷键不能相同，请改掉其中一个");
      Invalidate();
      return;
    }
    // Left alone when unchanged, so an unanswered question stays unanswered.
    if (automatic_ != AutoTranslateEnabled()) SetAutoTranslateEnabled(automatic_);
    const auto apply = apply_;
    const CaptureHotkeys hotkeys = draft_;
    Close();
    if (apply) apply(hotkeys);
  }

  CaptureHotkeys draft_;
  std::function<void(const CaptureHotkeys&)> apply_;
  std::function<void(bool)> recording_changed_;
  int recording_ = -1;
  bool automatic_ = false;
  std::string problem_;
};

}  // namespace

// ----------------------------------------------------------------------- toolkit

struct CaptureToolkit::Impl {
  std::string save_dir;
  CaptureHotkeys hotkeys;
  ClipboardBorrowing borrowing;
  HWND window = nullptr;  // receives the shortcuts
  std::weak_ptr<SettingsWindow> settings;
  // Expires with this object. Everything here runs on the UI thread, so functions
  // that check it first never touch a destroyed toolkit.
  std::shared_ptr<bool> alive = std::make_shared<bool>(true);
  bool started = false;
  bool enabled = false;
  bool hotkeys_paused = false;
  bool recording_shortcut = false;

  static constexpr wchar_t kClass[] = L"YunDesk.CaptureHotkeys";

  static LRESULT CALLBACK Procedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_HOTKEY && self) {
      if (!self->enabled || self->hotkeys_paused || self->recording_shortcut) return 0;
      const auto mode = static_cast<CaptureMode>(wparam);
      // A second press of the shortcut ends a recording.
      if (mode == CaptureMode::Screenshot && capture::IsRecording()) StopRecording();
      else self->Trigger(mode);
      return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
  }

  bool Open() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = Procedure;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);
    window = CreateWindowExW(0, kClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    if (window) SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    return window != nullptr;
  }

  // Returns the shortcuts that are configured but could not be registered.
  std::vector<std::string> RegisterHotkeys() {
    UnregisterHotkeys();
    std::vector<std::string> failed;
    if (!enabled || hotkeys_paused || recording_shortcut) return failed;
    for (const ShortcutRow& row : kRows) {
      const std::string& spec = SpecOf(hotkeys, row.mode);
      if (spec.empty()) continue;
      const WinHotkey hotkey = ParseWinHotkey(spec);
      if (!hotkey.Valid() || !window ||
          !RegisterHotKey(window, static_cast<int>(row.mode), hotkey.modifiers | 0x4000,  // MOD_NOREPEAT
                          hotkey.key)) {
        LOG_WARN("CaptureToolkit: failed to register hotkey '{}'", spec);
        failed.push_back(WinHotkeyLabel(spec));
      }
    }
    return failed;
  }
  void UnregisterHotkeys() {
    if (!window) return;
    for (const ShortcutRow& row : kRows) UnregisterHotKey(window, static_cast<int>(row.mode));
  }

  void SaveHotkeys() const {
    CaptureSettings::Get().Set("hotkey_screenshot", hotkeys.screenshot);
    CaptureSettings::Get().Set("hotkey_translate_selection", hotkeys.translate_selection);
  }

  bool Active() const {
    return ScreenshotOverlayIsOpen() || capture::IsRecording() || LongScreenshotIsRunning();
  }

  // For readers on other threads, which may finish after this object is gone.
  ClipboardBorrowing SafeBorrowing() {
    std::weak_ptr<bool> token = alive;
    ClipboardBorrowing safe;
    safe.begin = [this, token] {
      return !token.expired() && (!borrowing.begin || borrowing.begin());
    };
    safe.end = [this, token](uint64_t handled_change) {
      if (!token.expired() && borrowing.end) borrowing.end(handled_change);
    };
    return safe;
  }

  // Ends what is running. A recording is finished and saved.
  void TurnOff() {
    StopSelectionWatcher();
    CloseScreenshotOverlay();
    CancelLongScreenshot();
    StopRecording();
    // Closing the settings may register the shortcuts again, so unregister last.
    if (const auto open = settings.lock()) open->Close();
    recording_shortcut = false;
    UnregisterHotkeys();
  }

  void Trigger(CaptureMode mode) {
    if (!enabled) return;
    if (mode == CaptureMode::TranslateSelection) {
      TranslateSelectedText(SafeBorrowing());
      return;
    }
    if (mode == CaptureMode::ScreenRecord && capture::IsRecording()) {
      StopRecording();
      return;
    }
    // The open one would be on the new picture.
    if (ScreenshotOverlayIsOpen()) return;
    CancelLongScreenshot();
    const std::string dir = save_dir;
    if (!ShowScreenshotOverlay(MonitorAtPointer(), mode, [dir](OverlayResult result) {
          Handle(std::move(result), dir);
        })) {
      ShowNotice(Tr("无法捕获屏幕画面"), Tr("请稍后再试"));
    }
  }

  static void Handle(OverlayResult result, const std::string& dir) {
    switch (result.effect) {
      case Effect::Copy:
        ShowNotice(CopyPicture(result.picture) ? Tr("截图已复制到剪贴板") : Tr("截图复制失败，请重试"));
        break;
      case Effect::Save: {
        const std::string path = MakeCapturePath(dir, "screenshot", "png");
        if (SavePicture(result.picture, path)) ShowNotice(Tr("截图已保存"), path, path);
        else ShowNotice(Tr("保存失败"), Tr("请检查保存目录的权限：{0}", {dir}));
        break;
      }
      case Effect::Pin: PinPicture(std::move(result.picture), result.area, dir); break;
      case Effect::LongScreenshot:
      case Effect::Record:
        // The overlay is gone from the screen only after the next refresh.
        RunLater(80, [area = result.area, dir, record = result.effect == Effect::Record] {
          if (record) StartRecording(area, dir);
          else StartLongScreenshot(area, dir);
        });
        break;
      case Effect::OpenTextWindow: ShowTextWindow(std::move(result.picture)); break;
      case Effect::OpenTranslateWindow: ShowTranslationWindow(std::move(result.picture)); break;
      default: break;
    }
  }

  void ShowSettings() {
    if (const auto open = settings.lock(); open && open->hwnd()) {
      SetForegroundWindow(open->hwnd());
      return;
    }
    std::weak_ptr<bool> token = alive;
    auto created = std::make_shared<SettingsWindow>();
    if (created->Start(
            hotkeys,
            [this, token](const CaptureHotkeys& updated) {
              if (token.expired()) return;
              hotkeys = updated;
              SaveHotkeys();
              const std::vector<std::string> failed = RegisterHotkeys();
              if (failed.empty()) ShowNotice(Tr("设置已保存并生效"));
              else ShowNotice(Tr("快捷键无法启用：{0}", {failed.front()}), Tr("可能被其他应用占用，请换一个组合"));
            },
            [this, token](bool recording) {
              if (token.expired()) return;
              recording_shortcut = recording;
              if (recording_shortcut) UnregisterHotkeys();
              else RegisterHotkeys();
            })) {
      settings = created;
    }
  }
};

CaptureToolkit::CaptureToolkit() : impl_(std::make_unique<Impl>()) {}
CaptureToolkit::~CaptureToolkit() { Shutdown(); }

bool CaptureToolkit::Initialize(const std::string& save_dir, const std::string& config_dir) {
  if (impl_->started) return true;
  if (!StartCaptureUi() || !impl_->Open()) {
    LOG_WARN("CaptureToolkit: could not be started");
    return false;
  }
  impl_->started = true;
  impl_->save_dir =
      save_dir.empty() ? KnownFolder(FOLDERID_Pictures) + "\\YunDesk Captures" : save_dir;
  const std::string settings_dir =
      config_dir.empty() ? KnownFolder(FOLDERID_RoamingAppData) + "\\CrossDesk" : config_dir;
  CaptureSettings& settings = CaptureSettings::Get();
  settings.Load(PathUtf8(PathFromUtf8(settings_dir) / "capture_settings.json"));
  impl_->hotkeys.screenshot = settings.Text("hotkey_screenshot", impl_->hotkeys.screenshot);
  impl_->hotkeys.translate_selection =
      settings.Text("hotkey_translate_selection", impl_->hotkeys.translate_selection);
  LOG_INFO("CaptureToolkit initialized (save_dir={})", impl_->save_dir);
  return true;
}

void CaptureToolkit::SetEnabled(bool enabled) {
  if (!impl_->started || impl_->enabled == enabled) return;
  impl_->enabled = enabled;
  LOG_INFO("Capture tools turned {}", enabled ? "on" : "off");
  if (!enabled) {
    impl_->TurnOff();
    return;
  }
  impl_->RegisterHotkeys();
  std::weak_ptr<bool> token = impl_->alive;
  Impl* impl = impl_.get();
  // A bubble would end up in the recording or the long screenshot.
  StartSelectionWatcher(impl->SafeBorrowing(),
                        [impl, token] { return token.expired() || impl->Active(); });
}

bool CaptureToolkit::IsEnabled() const { return impl_->enabled; }

void CaptureToolkit::SetHotkeysPaused(bool paused) {
  if (!impl_ || impl_->hotkeys_paused == paused) return;
  impl_->hotkeys_paused = paused;
  if (!impl_->started || !impl_->enabled) return;
  if (paused) impl_->UnregisterHotkeys();
  else impl_->RegisterHotkeys();
}

void CaptureToolkit::SetTranslation(const TranslationSettings& settings) { SetTranslationSettings(settings); }

void CaptureToolkit::TestTranslation(const TranslationSettings& settings,
                                     std::function<void(bool, const std::string&)> done) {
  TestTranslationSettings(settings, std::move(done));
}

void CaptureToolkit::ListTranslationModels(
    const ModelService& service,
    std::function<void(const std::vector<std::string>&, const std::string&)> done) {
  ListModels(service, SystemHttp(), std::move(done));
}

bool CaptureToolkit::HasSystemTranslation() { return false; }

void CaptureToolkit::DownloadSystemTranslation() {}

void CaptureToolkit::Shutdown() {
  if (!impl_ || !impl_->started) return;
  impl_->started = false;
  impl_->alive.reset();
  impl_->enabled = false;
  impl_->TurnOff();
  // Quitting must not leave an unplayable recording behind.
  StopRecordingAndWait();
  if (impl_->window) DestroyWindow(std::exchange(impl_->window, nullptr));
  StopCaptureUi();
}

void CaptureToolkit::SetClipboardBorrowing(ClipboardBorrowing borrowing) {
  impl_->borrowing = std::move(borrowing);
}

bool CaptureToolkit::AutoTranslateSelection() const { return AutoTranslateEnabled(); }

void CaptureToolkit::SetAutoTranslateSelection(bool enabled) { SetAutoTranslateEnabled(enabled); }

void CaptureToolkit::Trigger(CaptureMode mode) {
  if (!impl_->started) return;
  // Not from inside a menu or a click of the main window, which would still be on
  // the picture.
  std::weak_ptr<bool> token = impl_->alive;
  RunLater(mode == CaptureMode::TranslateSelection ? 10 : 120, [this, token, mode] {
    if (!token.expired()) impl_->Trigger(mode);
  });
}

void CaptureToolkit::ToggleRecording() {
  if (IsRecording()) StopRecording();
  else Trigger(CaptureMode::ScreenRecord);
}

void CaptureToolkit::ShowShortcutSettings() {
  if (impl_->enabled) impl_->ShowSettings();
}

bool CaptureToolkit::IsRecording() const { return capture::IsRecording(); }

bool CaptureToolkit::IsActive() const { return impl_->Active(); }

CaptureHotkeys CaptureToolkit::Hotkeys() const { return impl_->hotkeys; }

bool CaptureToolkit::SetHotkeys(const CaptureHotkeys& hotkeys) {
  impl_->hotkeys = hotkeys;
  impl_->SaveHotkeys();
  return impl_->RegisterHotkeys().empty();
}

std::string CaptureToolkit::HotkeyDisplayLabel(CaptureMode mode) const {
  return WinHotkeyLabel(impl_->hotkeys.ForMode(mode));
}

void CaptureToolkit::SetSaveDirectory(const std::string& dir) {
  if (!dir.empty()) impl_->save_dir = dir;
}

std::string CaptureToolkit::SaveDirectory() const { return impl_->save_dir; }

}  // namespace crossdesk

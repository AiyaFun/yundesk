#include "platform/windows/capture/screen_recorder.h"

#include <timeapi.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <thread>
#include <utility>

#include "features/capture/capture_paths.h"
#include "features/capture/recording_ready.h"
#include "platform/windows/capture/video_editor.h"
#include "platform/windows/capture/video_io.h"
#include "filesystem_utf8.h"

namespace crossdesk {
namespace capture {

namespace {

constexpr int kFps = 30;

struct Recording {
  std::atomic<bool> stop{false};
  std::thread worker;
  std::string path;
};

// Worker thread. True if there is a complete file.
bool Record(const RECT& area, Recording& recording) {
  const MediaThread media;
  VideoWriter writer;
  const int width = area.right - area.left;
  const int height = area.bottom - area.top;
  // Enough for sharp text; quiet pictures need much less than this.
  const double bits = std::clamp(width * static_cast<double>(height) * kFps * 0.09, 2e6, 2.4e7);
  if (!writer.Open(recording.path, width, height, bits, kFps)) return false;
  timeBeginPeriod(1);  // or Sleep would be off by half a frame
  using Clock = std::chrono::steady_clock;
  const auto begin = Clock::now();
  const auto seconds = [&] { return std::chrono::duration<double>(Clock::now() - begin).count(); };
  Picture waiting;
  double waiting_time = 0.0;
  bool any = false;
  bool good = true;
  while (good) {
    const bool last = recording.stop;
    const double now = seconds();
    Picture picture = CaptureScreenArea(area, Capturing::Repeatedly, true);
    if (!waiting.Empty()) {
      // Written with its real duration, so a slow computer drops pictures but the
      // recording keeps its speed.
      good = writer.Add(waiting, waiting_time, std::max(0.001, now - waiting_time));
      any = any || good;
    }
    if (last) break;
    if (!picture.Empty()) {
      waiting = std::move(picture);
      waiting_time = now;
    }
    const double next = (std::floor(now * kFps) + 1.0) / kFps;
    const double pause = next - seconds();
    if (pause > 0.0) std::this_thread::sleep_for(std::chrono::duration<double>(pause));
  }
  timeEndPeriod(1);
  return any && writer.Finish() && good;
}

class RecorderBar : public PanelWindow {
 public:
  bool Start(const RECT& area, const std::string& save_dir) {
    const HMONITOR monitor = MonitorFromRect(&area, MONITOR_DEFAULTTONEAREST);
    const double scale = ScaleOf(monitor);
    const RECT screen = MonitorArea(monitor, true);
    time_w_ = std::max(108.0 * scale, MeasureString(TimeText(0), 13.5 * scale, 0.0, true).w + 6.0 * scale);
    const int w = static_cast<int>(44.0 * scale + time_w_ + FitLabel(Tr("停止录制"), 80.0, scale));
    const int h = static_cast<int>(42.0 * scale);
    const int gap = static_cast<int>(14.0 * scale);
    const int x = std::clamp<int>((area.left + area.right - w) / 2, screen.left + gap,
                                  std::max<int>(screen.left + gap, screen.right - w - gap));
    int y = area.bottom + gap;
    if (y + h > screen.bottom - gap) y = area.top - h - gap;
    if (y < screen.top + gap) y = screen.bottom - h - gap;
    const RECT frame{x, y, x + w, y + h};
    if (!Open("", kFloatingStyle, kFloatingExStyle, frame)) return false;
    Layout();
    RoundCorners(hwnd(), U(10.0));
    RECT both{};
    if (IntersectRect(&both, &frame, &area)) HideFromCapture();
    ShowWindow(hwnd(), SW_SHOWNOACTIVATE);
    border_ = ShowAreaFrame(area, look::kRed, scale);

    started_ = GetTickCount64();
    recording_ = std::make_shared<Recording>();
    recording_->path = MakeCapturePath(save_dir, "recording", "mp4");
    const std::weak_ptr<RecorderBar> weak = std::static_pointer_cast<RecorderBar>(shared_from_this());
    recording_->worker = std::thread([area, recording = recording_, weak] {
      const bool complete = Record(area, *recording);
      if (!complete) {
        std::error_code error;
        std::filesystem::remove(PathFromUtf8(recording->path), error);
      }
      RunOnUi([recording, complete, weak] {
        if (recording->worker.joinable()) recording->worker.join();
        if (const auto bar = weak.lock()) bar->Close();  // it may have ended by itself
        if (!complete) {
          ShowNotice(Tr("录屏失败"), Tr("这台电脑的视频编码器无法使用，或磁盘空间不足"));
        } else {
          RecordingReady::Notify(recording->path, false);
          // The editor stays away while the next recording is already running.
          if (IsRecording() || !OpenVideoEditor(recording->path))
            ShowNotice(Tr("录屏已保存"), recording->path, recording->path);
        }
      });
    });
    SetTimer(hwnd(), 1, 500, nullptr);
    return true;
  }
  void Stop() {
    if (recording_) recording_->stop = true;
    Close();
  }
  std::shared_ptr<Recording> Current() const { return recording_; }

 protected:
  void Layout() override {
    PanelButton stop;
    stop.label = Tr("停止录制");
    stop.look = PanelButton::Look::Red;
    const double stop_w = Fit(stop.label, 80.0);
    stop.rect = {Client().w - U(10.0) - stop_w, U(8.0), stop_w, U(26.0)};
    stop.click = [this] { Stop(); };
    buttons_ = {stop};
  }
  void PaintPanel(Canvas& canvas, gp::Graphics& g) override {
    canvas.Fill(Client(), look::kWhite);
    StrokeRound(g, Client().Inset(0.5), U(10.0), look::kLine, 1.0);
    FillRound(g, {U(14.0), U(15.0), U(12.0), U(12.0)}, U(6.0), look::kRed);
    PutLine(g, TimeText((GetTickCount64() - started_) / 1000), {U(34.0), 0.0, time_w_, Client().h}, U(13.5),
            look::kText, Align::Left, true);
  }
  LRESULT OnMessage(UINT message, WPARAM wparam, LPARAM lparam) override {
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (message == WM_TIMER) {
      Invalidate();
      return 0;
    }
    return PanelWindow::OnMessage(message, wparam, lparam);
  }
  void OnClosed() override {
    if (recording_) recording_->stop = true;
    if (border_) border_->Close();
  }

 private:
  static std::string TimeText(ULONGLONG seconds) {
    char time[32];
    std::snprintf(time, sizeof(time), "%02llu:%02llu", seconds / 60, seconds % 60);
    return Tr("录制中 {0}", {time});
  }

  double time_w_ = 0.0;
  ULONGLONG started_ = 0;
  std::shared_ptr<Recording> recording_;
  std::shared_ptr<Window> border_;
};

std::weak_ptr<RecorderBar> g_bar;
std::vector<std::weak_ptr<Recording>> g_recordings;  // whose files may not be finished

}  // namespace

void StartRecording(const RECT& area, const std::string& save_dir) {
  if (IsRecording()) {
    ShowNotice(Tr("正在录制中，请先停止当前录制"));
    return;
  }
  // Even numbers, and not less than the encoder takes.
  RECT even = area;
  even.right = even.left + std::max<LONG>(32, (area.right - area.left) / 2 * 2);
  even.bottom = even.top + std::max<LONG>(32, (area.bottom - area.top) / 2 * 2);
  auto bar = std::make_shared<RecorderBar>();
  if (!bar->Start(even, save_dir)) {
    ShowNotice(Tr("录屏启动失败"));
    return;
  }
  g_bar = bar;
  g_recordings.erase(std::remove_if(g_recordings.begin(), g_recordings.end(),
                                    [](const auto& recording) { return recording.expired(); }),
                     g_recordings.end());
  g_recordings.push_back(bar->Current());
}

bool IsRecording() {
  const auto bar = g_bar.lock();
  return bar && bar->hwnd();
}

void StopRecording() {
  if (const auto bar = g_bar.lock()) bar->Stop();
}

void StopRecordingAndWait() {
  std::vector<std::shared_ptr<Recording>> recordings;
  for (const auto& recording : g_recordings) {
    if (auto running = recording.lock()) recordings.push_back(std::move(running));
  }
  StopRecording();
  for (const auto& recording : recordings) {
    if (recording->worker.joinable()) recording->worker.join();
  }
}

}  // namespace capture
}  // namespace crossdesk

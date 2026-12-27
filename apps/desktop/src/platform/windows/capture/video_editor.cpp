#include "platform/windows/capture/video_editor.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <thread>
#include <utility>

#include "features/capture/capture_paths.h"
#include "features/capture/trim_range.h"
#include "filesystem_utf8.h"
#include "platform/windows/capture/capture_ui.h"
#include "platform/windows/capture/video_io.h"

namespace crossdesk {
namespace capture {

namespace {

constexpr int kThumbnails = 12;

std::string FormatTime(double seconds) {
  const int tenths = static_cast<int>(std::lround(std::max(0.0, seconds) * 10.0));
  char text[32];
  std::snprintf(text, sizeof(text), "%02d:%02d.%d", tenths / 600, tenths / 10 % 60, tenths % 10);
  return text;
}

std::string FormatSize(double bytes) {
  char text[32];
  if (bytes >= 1024.0 * 1024.0) std::snprintf(text, sizeof(text), "%.1f MB", bytes / 1024.0 / 1024.0);
  else std::snprintf(text, sizeof(text), "%.0f KB", std::max(1.0, bytes / 1024.0));
  return text;
}

double FileSize(const std::string& path) {
  std::error_code error;
  const auto size = std::filesystem::file_size(PathFromUtf8(path), error);
  return error ? 0.0 : static_cast<double>(size);
}

// Decodes pictures on a thread of its own, one for every place that is asked for,
// or one after the other while playing. Only the latest wish counts.
class Player {
 public:
  using Shown = std::function<void(Picture picture, double time, bool ended)>;

  // `opened` and `shown` run on the UI thread.
  void Start(const std::string& path, std::function<void(bool, int, int, double)> opened, Shown shown) {
    shown_ = std::move(shown);
    thread_ = std::thread([this, path, opened = std::move(opened)] { Run(path, opened); });
  }
  void ShowAt(double time) { Wish(time, 0.0, false); }
  void Play(double from, double until) { Wish(from, until, true); }
  void Stop() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      quit_ = true;
      ++wish_;
    }
    wake_.notify_one();
    if (thread_.joinable()) thread_.join();
  }
  ~Player() { Stop(); }

 private:
  void Wish(double time, double until, bool play) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      time_ = time;
      until_ = until;
      play_ = play;
      ++wish_;
    }
    wake_.notify_one();
  }

  void Run(const std::string& path, const std::function<void(bool, int, int, double)>& opened) {
    const MediaThread media;
    VideoReader reader;
    const bool good = reader.Open(path);
    RunOnUi([opened, good, w = reader.Width(), h = reader.Height(), d = reader.Duration()] {
      opened(good, w, h, d);
    });
    if (!good) return;
    uint64_t done = 0;
    for (;;) {
      double time = 0.0;
      double until = 0.0;
      bool play = false;
      uint64_t wish = 0;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        wake_.wait(lock, [&] { return quit_ || wish_ != done; });
        if (quit_) return;
        time = time_;
        until = until_;
        play = play_;
        wish = done = wish_;
      }
      if (!reader.Seek(time)) continue;
      using Clock = std::chrono::steady_clock;
      const auto begin = Clock::now();
      for (bool first = true;; first = false) {
        Picture picture;
        double at = 0.0;
        const bool more = reader.Next(picture, at) && (first || at < until);
        if (play && more && !first) {
          // Wait for the moment of this picture, or for something else to do.
          std::unique_lock<std::mutex> lock(mutex_);
          if (wake_.wait_until(lock, begin + std::chrono::duration_cast<Clock::duration>(
                                                 std::chrono::duration<double>(at - time)),
                               [&] { return quit_ || wish_ != wish; })) {
            break;
          }
        }
        {
          std::lock_guard<std::mutex> lock(mutex_);
          if (quit_ || wish_ != wish) break;
        }
        const bool ended = play && !more;
        if (more || ended) {
          RunOnUi([shown = shown_, picture = std::move(picture), at, ended]() mutable {
            shown(std::move(picture), at, ended);
          });
        }
        if (!play || !more) break;
      }
    }
  }

  std::thread thread_;
  std::mutex mutex_;
  std::condition_variable wake_;
  uint64_t wish_ = 0;
  double time_ = 0.0;
  double until_ = 0.0;
  bool play_ = false;
  bool quit_ = false;
  Shown shown_;
};

struct Export {
  std::atomic<double> progress{0.0};
  std::atomic<bool> cancelled{false};
};

class Editor : public PanelWindow {
 public:
  bool Start(const std::string& path) {
    path_ = path;
    const HMONITOR monitor = MonitorAtPointer();
    const RECT area = MonitorArea(monitor, true);
    const double scale = ScaleOf(monitor);
    const int w = static_cast<int>(820.0 * scale);
    const int h = std::min<int>(static_cast<int>(660.0 * scale), area.bottom - area.top - 80);
    const int x = (area.left + area.right - w) / 2;
    const int y = (area.top + area.bottom - h) / 2;
    if (!Open("YunDesk · " + Tr("录屏"), WS_OVERLAPPEDWINDOW, WS_EX_TOPMOST, {x, y, x + w, y + h})) return false;
    Layout();
    ShowWindow(hwnd(), SW_SHOW);
    SetForegroundWindow(hwnd());
    const std::weak_ptr<Editor> weak = Self();
    player_.Start(
        path,
        [weak](bool good, int width, int height, double duration) {
          const auto editor = weak.lock();
          if (!editor || !editor->hwnd()) return;
          if (!good) {
            editor->Close();  // says where the file is
            return;
          }
          editor->video_w_ = width;
          editor->video_h_ = height;
          editor->range_ = TrimRange(duration, 0.5);
          editor->bits_per_second_ = FileSize(editor->path_) * 8.0 / duration;
          editor->player_.ShowAt(0.0);
          editor->LoadThumbnails();
          editor->Layout();
          editor->Invalidate();
        },
        [weak](Picture picture, double time, bool ended) {
          const auto editor = weak.lock();
          if (!editor || !editor->hwnd()) return;
          if (ended) {
            editor->playing_ = false;
            editor->MoveTo(editor->range_.Start());
            return;
          }
          editor->frame_ = std::make_unique<Canvas>(picture.width, picture.height);
          editor->frame_->Put(picture, 0, 0);
          if (editor->playing_) editor->position_ = std::clamp(time, editor->range_.Start(), editor->range_.End());
          editor->Invalidate();
        });
    return true;
  }

 protected:
  bool Saving() const { return export_ != nullptr; }
  bool HasChanges() const { return range_.Changed() || quality_ != VideoQuality::Original; }

  Rect VideoArea() const { return {0.0, 0.0, Client().w, std::max(1.0, Client().h - U(148.0))}; }
  Rect Strip() const { return {U(84.0), Client().h - U(130.0), Client().w - U(114.0), U(44.0)}; }
  double XOf(double time) const { return Strip().x + Strip().w * time / std::max(0.001, range_.Length()); }
  double TimeAt(double x) const { return (x - Strip().x) / std::max(1.0, Strip().w) * range_.Length(); }
  Rect Handle(bool start) const {
    const double x = XOf(start ? range_.Start() : range_.End());
    return {start ? x - U(14.0) : x, Strip().y - U(3.0), U(14.0), Strip().h + U(6.0)};
  }

  void Layout() override {
    const double h = Client().h;
    buttons_.clear();
    PanelButton play;
    play.label = playing_ ? "❚❚" : "▶";
    play.tip = Tr("播放 / 暂停（空格）");
    play.rect = {U(16.0), h - U(130.0), U(44.0), U(44.0)};
    play.enabled = range_.Length() > 0.0;
    play.click = [this] { TogglePlay(); };
    buttons_.push_back(play);
    struct Choice { std::string title; std::string tip; double width; };
    const Choice choices[] = {{Tr("原画质"), Tr("不压缩"), 74.0},
                              {Tr("较小"), Tr("压缩到约一半，最高 1080p"), 60.0},
                              {Tr("最小"), Tr("压缩到约四分之一，最高 720p，适合发微信"), 60.0}};
    double x = U(16.0);
    for (int i = 0; i < 3; ++i) {
      PanelButton b;
      b.label = choices[i].title;
      b.tip = choices[i].tip;
      b.look = static_cast<int>(quality_) == i ? PanelButton::Look::Primary : PanelButton::Look::Secondary;
      b.rect = {x, h - U(44.0), Fit(b.label, choices[i].width), U(28.0)};
      b.enabled = !Saving();
      b.click = [this, i] {
        quality_ = static_cast<VideoQuality>(i);
        Layout();
        Invalidate();
      };
      buttons_.push_back(b);
      x += b.rect.w + U(6.0);
    }
    const bool ready = !Saving() && range_.Length() > 0.0;
    PanelButton save;
    save.label = Tr("保存");
    save.tip = Tr("存成新文件，原来的录像会保留（回车）");
    save.look = PanelButton::Look::Primary;
    const double save_w = Fit(save.label, 84.0);
    save.rect = {Client().w - U(16.0) - save_w, h - U(44.0), save_w, U(28.0)};
    save.enabled = ready;
    save.click = [this] { Save(false); };
    buttons_.push_back(save);
    PanelButton copy;
    copy.label = Tr("复制");
    copy.tip = Tr("保存并复制，可以直接粘贴到微信等软件里（Ctrl+C）");
    const double copy_w = Fit(copy.label, 70.0);
    copy.rect = {Client().w - U(24.0) - save_w - copy_w, h - U(44.0), copy_w, U(28.0)};
    copy.enabled = ready;
    copy.click = [this] { Save(true); };
    buttons_.push_back(copy);
  }

  void PaintPanel(Canvas& canvas, gp::Graphics& g) override {
    canvas.Fill(Client(), look::kWhite);
    const Rect video = VideoArea();
    canvas.Fill(video, 0xFF000000);
    if (frame_ && frame_->Valid()) {
      const double fit = std::min(video.w / frame_->Width(), video.h / frame_->Height());
      const double w = frame_->Width() * fit;
      const double h = frame_->Height() * fit;
      SetStretchBltMode(canvas.Dc(), playing_ ? COLORONCOLOR : HALFTONE);
      SetBrushOrgEx(canvas.Dc(), 0, 0, nullptr);
      StretchBlt(canvas.Dc(), static_cast<int>((video.w - w) / 2.0), static_cast<int>((video.h - h) / 2.0),
                 static_cast<int>(w), static_cast<int>(h), frame_->Dc(), 0, 0, frame_->Width(), frame_->Height(),
                 SRCCOPY);
    }

    const Rect strip = Strip();
    canvas.Fill(strip, look::kNeutral);
    const double cell = strip.w / kThumbnails;
    for (int i = 0; i < kThumbnails; ++i) {
      const auto& picture = thumbnails_[static_cast<size_t>(i)];
      if (!picture) continue;
      // Fill the cell and cut what is too much, instead of distorting the picture.
      const double scale = std::max(cell / picture->Width(), strip.h / picture->Height());
      const double w = cell / scale;
      const double h = strip.h / scale;
      SetStretchBltMode(canvas.Dc(), HALFTONE);
      StretchBlt(canvas.Dc(), static_cast<int>(strip.x + i * cell), static_cast<int>(strip.y),
                 static_cast<int>(std::ceil(cell)), static_cast<int>(strip.h), picture->Dc(),
                 static_cast<int>((picture->Width() - w) / 2.0), static_cast<int>((picture->Height() - h) / 2.0),
                 std::max(1, static_cast<int>(w)), std::max(1, static_cast<int>(h)), SRCCOPY);
    }
    const Rect start = Handle(true);
    const Rect end = Handle(false);
    canvas.Fill({strip.x, strip.y, start.Right() - strip.x, strip.h}, look::kWhite, 0.72);
    canvas.Fill({end.x, strip.y, strip.Right() - end.x, strip.h}, look::kWhite, 0.72);
    canvas.Fill({start.Right(), start.y, end.x - start.Right(), U(3.0)}, look::kAccent);
    canvas.Fill({start.Right(), start.Bottom() - U(3.0), end.x - start.Right(), U(3.0)}, look::kAccent);
    for (const Rect& handle : {start, end}) {
      FillRound(g, handle, U(4.0), look::kAccent);
      FillRound(g, {handle.Center().x - U(1.25), handle.Center().y - U(8.0), U(2.5), U(16.0)}, U(1.25), look::kWhite);
    }
    const double x = std::clamp(XOf(position_), start.Right(), std::max(start.Right(), end.x));
    FillRound(g, {x - U(1.5), strip.y - U(5.0), U(3.0), strip.h + U(10.0)}, U(1.5), look::kRed);

    const std::string time =
        range_.Changed() ? Tr("{0}　剪后 {1}（原来 {2}）",
                              {FormatTime(position_), FormatTime(range_.Kept()), FormatTime(range_.Length())})
                         : FormatTime(position_) + " / " + FormatTime(range_.Length());
    const Rect line{U(84.0), Client().h - U(80.0), Client().w - U(100.0), U(24.0)};
    PutLine(g, hint_.empty() ? time : hint_, line, U(13.0), look::kText);
    if (hint_.empty()) PutLine(g, SizeText(), line, U(13.0), look::kSecondaryText, Align::Right);
  }

  void OnMouseDown(Point p, int) override {
    if (Saving()) return;
    if (VideoArea().Contains(p)) {
      TogglePlay();
      return;
    }
    const Rect strip = Strip();
    if (p.y < strip.y - U(10.0) || p.y > strip.Bottom() + U(10.0) || range_.Length() <= 0.0) return;
    // Generous targets; between two handles that touch, the nearer one.
    const double to_start = std::abs(p.x - Handle(true).Center().x);
    const double to_end = std::abs(p.x - Handle(false).Center().x);
    drag_ = std::min(to_start, to_end) <= U(14.0) ? (to_start <= to_end ? 1 : 2) : 3;
    playing_ = false;
    OnMouseMove(p, true);
  }
  void OnMouseMove(Point p, bool pressed) override {
    if (!pressed || drag_ == 0) return;
    double shown = 0.0;
    if (drag_ == 1) {
      range_.MoveStart(TimeAt(p.x + U(7.0)));
      if (range_.Start() < range_.Length() * 0.004) range_.MoveStart(0.0);  // easy to put back
      shown = range_.Start();
    } else if (drag_ == 2) {
      range_.MoveEnd(TimeAt(p.x - U(7.0)));
      if (range_.End() > range_.Length() * 0.996) range_.MoveEnd(range_.Length());
      shown = range_.End();
    } else {
      shown = std::clamp(TimeAt(p.x), range_.Start(), range_.End());
    }
    MoveTo(shown);
  }
  void OnMouseUp(Point) override { drag_ = 0; }
  HCURSOR CursorAt(Point p) override {
    const bool edge = Handle(true).Inset(-U(4.0)).Contains(p) || Handle(false).Inset(-U(4.0)).Contains(p);
    return edge ? LoadCursorW(nullptr, MAKEINTRESOURCEW(32644)) : nullptr;  // IDC_SIZEWE
  }
  void OnKey(WPARAM key, bool control, bool) override {
    if (key == VK_ESCAPE) Close();
    else if (key == VK_SPACE) TogglePlay();
    else if (key == VK_RETURN || (control && key == 'S')) Save(false);
    else if (control && key == 'C') Save(true);
    else if (key == VK_LEFT) MoveTo(std::max(range_.Start(), position_ - 0.1));
    else if (key == VK_RIGHT) MoveTo(std::min(range_.End(), position_ + 0.1));
  }

  LRESULT OnMessage(UINT message, WPARAM wparam, LPARAM lparam) override {
    if (message == WM_TIMER) {  // the progress
      Invalidate();
      return 0;
    }
    if (message == WM_GETMINMAXINFO) {
      reinterpret_cast<MINMAXINFO*>(lparam)->ptMinTrackSize = {static_cast<LONG>(U(660.0)),
                                                               static_cast<LONG>(U(400.0))};
      return 0;
    }
    return PanelWindow::OnMessage(message, wparam, lparam);
  }

  void OnClosed() override {
    if (export_) export_->cancelled = true;
    if (thumbnails_cancelled_) *thumbnails_cancelled_ = true;
    player_.Stop();
    // Closing the editor does not throw the recording away.
    if (!told_) ShowNotice(Tr("录屏已保存"), path_, path_);
  }

 private:
  std::shared_ptr<Editor> Self() { return std::static_pointer_cast<Editor>(shared_from_this()); }

  void MoveTo(double time) {
    playing_ = false;
    position_ = time;
    player_.ShowAt(time);
    Layout();
    Invalidate();
  }

  void TogglePlay() {
    if (Saving() || range_.Length() <= 0.0) return;
    if (playing_) {
      MoveTo(position_);
      return;
    }
    if (position_ >= range_.End() - 0.05 || position_ < range_.Start()) position_ = range_.Start();
    playing_ = true;
    player_.Play(position_, range_.End());
    Layout();
    Invalidate();
  }

  void LoadThumbnails() {
    thumbnails_cancelled_ = std::make_shared<std::atomic<bool>>(false);
    const std::weak_ptr<Editor> weak = Self();
    std::thread([weak, path = path_, duration = range_.Length(), cancelled = thumbnails_cancelled_] {
      const MediaThread media;
      VideoReader reader;
      if (!reader.Open(path)) return;
      for (int i = 0; i < kThumbnails && !*cancelled; ++i) {
        Picture picture;
        double time = 0.0;
        if (!reader.Seek(duration * (i + 0.5) / kThumbnails) || !reader.Next(picture, time)) continue;
        RunOnUi([weak, i, picture = std::move(picture)] {
          const auto editor = weak.lock();
          if (!editor || !editor->hwnd()) return;
          // Kept small: twelve full pictures of a large screen would be a lot.
          Canvas full(picture.width, picture.height);
          const double scale = std::min(1.0, 160.0 / picture.height);
          auto thumbnail = std::make_unique<Canvas>(static_cast<int>(picture.width * scale),
                                                static_cast<int>(picture.height * scale));
          if (!full.Valid() || !thumbnail->Valid()) return;
          full.Put(picture, 0, 0);
          SetStretchBltMode(thumbnail->Dc(), HALFTONE);
          StretchBlt(thumbnail->Dc(), 0, 0, thumbnail->Width(), thumbnail->Height(), full.Dc(), 0, 0, full.Width(),
                     full.Height(), SRCCOPY);
          editor->thumbnails_[static_cast<size_t>(i)] = std::move(thumbnail);
          editor->Invalidate();
        });
      }
    }).detach();
  }

  std::string SizeText() const {
    if (Saving()) {
      return Tr("正在导出 {0}", {std::to_string(static_cast<int>(export_->progress.load() * 100.0)) + "%"});
    }
    if (range_.Length() <= 0.0) return {};
    double bytes = FileSize(path_) * range_.Kept() / range_.Length();
    if (quality_ != VideoQuality::Original) {
      const VideoPlan plan = PlanVideo(video_w_, video_h_, bits_per_second_, quality_);
      bytes = std::min(bytes, plan.bits_per_second * range_.Kept() / 8.0);
    }
    return HasChanges() ? Tr("大小约 {0}", {FormatSize(bytes)}) : Tr("大小 {0}", {FormatSize(bytes)});
  }

  void Tell(bool copy, const std::string& path) {
    if (copy && !CopyFile(path)) {
      ShowNotice(Tr("复制失败，请重试"));
      return;
    }
    told_ = true;
    ShowNotice(copy ? Tr("录屏已复制，可以直接粘贴") : Tr("录屏已保存"), path, path);
    Close();
  }

  void Save(bool copy) {
    if (Saving() || range_.Length() <= 0.0) return;
    MoveTo(position_);
    if (!HasChanges()) {
      Tell(copy, path_);
      return;
    }
    export_ = std::make_shared<Export>();
    SetTimer(hwnd(), 1, 200, nullptr);
    Layout();
    Invalidate();
    const std::string target = MakeSiblingPath(path_, "_edited", "mp4");
    const std::weak_ptr<Editor> weak = Self();
    std::thread([weak, copy, target, source = path_, range = range_, quality = quality_,
                 bits = bits_per_second_, state = export_] {
      const MediaThread media;
      const bool done = ExportVideo(source, target, range.Start(), range.End(), quality, bits,
                                    state->progress, state->cancelled);
      RunOnUi([weak, copy, target, source, done, state, only_smaller = !range.Changed()] {
        std::error_code error;
        const auto editor = weak.lock();
        if (state->cancelled || !editor || !editor->hwnd()) {
          // Finished in the very moment it was given up.
          std::filesystem::remove(PathFromUtf8(target), error);
          return;
        }
        editor->export_.reset();
        KillTimer(editor->hwnd(), 1);
        editor->Layout();
        editor->Invalidate();
        if (!done) {
          ShowNotice(Tr("导出失败"), Tr("原来的录像没有改动"));
        } else if (only_smaller && FileSize(target) >= FileSize(source)) {
          // Recordings of still content are tiny already.
          std::filesystem::remove(PathFromUtf8(target), error);
          editor->Tell(copy, source);
        } else {
          editor->Tell(copy, target);
        }
      });
    }).detach();
  }

  std::string path_;
  Player player_;
  std::unique_ptr<Canvas> frame_;
  std::array<std::unique_ptr<Canvas>, kThumbnails> thumbnails_;
  std::shared_ptr<std::atomic<bool>> thumbnails_cancelled_;
  int video_w_ = 0;
  int video_h_ = 0;
  double bits_per_second_ = 0.0;
  TrimRange range_;
  VideoQuality quality_ = VideoQuality::Original;
  double position_ = 0.0;
  bool playing_ = false;
  bool told_ = false;  // where the result is
  int drag_ = 0;       // 1 start, 2 end, 3 position
  std::shared_ptr<Export> export_;
};

}  // namespace

bool OpenVideoEditor(const std::string& path) {
  return std::make_shared<Editor>()->Start(path);
}

}  // namespace capture
}  // namespace crossdesk

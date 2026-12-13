#ifndef CROSSDESK_GUI_VIDEO_RECORDER_H_
#define CROSSDESK_GUI_VIDEO_RECORDER_H_

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <string>

namespace crossdesk {

// Cross-platform screen video recorder that encodes to a compact H.264 MP4
// file suitable for instant transfer and playback in chat/browser dialogs.
class ScreenVideoRecorder {
 public:
  using OnFinished = std::function<void(const std::string& mp4_path, bool ok)>;

  ScreenVideoRecorder();
  ~ScreenVideoRecorder();

  bool Start(const std::string& output_mp4_path, OnFinished on_finished = {});
  void Stop();
  bool IsRecording() const { return recording_.load(std::memory_order_acquire); }
  int ElapsedSeconds() const;
  std::string OutputPath() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  std::atomic<bool> recording_{false};
  std::chrono::steady_clock::time_point started_at_{};
  std::string output_path_;
};

}  // namespace crossdesk

#endif

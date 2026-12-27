#ifndef CROSSDESK_PLATFORM_WINDOWS_CAPTURE_VIDEO_IO_H_
#define CROSSDESK_PLATFORM_WINDOWS_CAPTURE_VIDEO_IO_H_

#include <atomic>
#include <functional>
#include <memory>
#include <string>

#include "features/capture/video_plan.h"
#include "platform/windows/capture/capture_ui.h"

namespace crossdesk {
namespace capture {

// Media Foundation and COM for the thread that holds this.
class MediaThread {
 public:
  MediaThread();
  ~MediaThread();
  MediaThread(const MediaThread&) = delete;
  MediaThread& operator=(const MediaThread&) = delete;

 private:
  bool com_ = false;
  bool media_ = false;
};

// Writes pictures as an H.264 MP4. One thread.
class VideoWriter {
 public:
  VideoWriter();
  ~VideoWriter();  // without Finish the file is not usable
  bool Open(const std::string& path, int width, int height, double bits_per_second, int fps);
  // Pictures of any size are scaled. Times in seconds, increasing.
  bool Add(const Picture& picture, double time, double duration);
  bool Finish();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Reads the pictures of a video file. One thread.
class VideoReader {
 public:
  VideoReader();
  ~VideoReader();
  bool Open(const std::string& path);
  int Width() const;
  int Height() const;
  double Duration() const;
  // The next picture is the last one that is not after `time`, or the first.
  bool Seek(double time);
  bool Next(Picture& picture, double& time);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Writes the part from `start` to `end` as a new file and returns true if it is
// complete; otherwise there is no file. Only the end being cut without a smaller
// size copies the data as it is; everything else is encoded again.
bool ExportVideo(const std::string& source, const std::string& target, double start, double end,
                 VideoQuality quality, double source_bits_per_second, std::atomic<double>& progress,
                 const std::atomic<bool>& cancelled);

}  // namespace capture
}  // namespace crossdesk

#endif  // CROSSDESK_PLATFORM_WINDOWS_CAPTURE_VIDEO_IO_H_

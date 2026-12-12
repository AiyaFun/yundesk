#include "features/chat/video_recorder.h"

#import <AVFoundation/AVFoundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>

#include <filesystem>
#include <mutex>

#include "filesystem_utf8.h"
#include "rd_log.h"

@interface YunDeskMovieDelegate : NSObject <AVCaptureFileOutputRecordingDelegate>
@property(nonatomic, assign) std::function<void(std::string, bool)>* callback;
@end

@implementation YunDeskMovieDelegate
- (void)captureOutput:(AVCaptureFileOutput*)output
    didFinishRecordingToOutputFileAtURL:(NSURL*)outputFileURL
                        fromConnections:(NSArray<AVCaptureConnection*>*)connections
                                  error:(NSError*)error {
  (void)output;
  (void)connections;
  const bool ok = (error == nil) ||
      ([error.userInfo[AVErrorRecordingSuccessfullyFinishedKey] boolValue]);
  std::string path = outputFileURL.path.UTF8String ? outputFileURL.path.UTF8String : "";
  if (self.callback && *(self.callback)) {
    auto fn = *(self.callback);
    fn(path, ok);
  }
}
@end

namespace crossdesk {

struct ScreenVideoRecorder::Impl {
  std::mutex mutex;
  AVCaptureSession* session = nil;
  AVCaptureMovieFileOutput* output = nil;
  YunDeskMovieDelegate* delegate = nil;
  std::function<void(std::string, bool)> on_done;
};

ScreenVideoRecorder::ScreenVideoRecorder() : impl_(std::make_unique<Impl>()) {}

ScreenVideoRecorder::~ScreenVideoRecorder() { Stop(); }

bool ScreenVideoRecorder::Start(const std::string& output_mp4_path,
                                OnFinished on_finished) {
  if (recording_.load(std::memory_order_acquire)) return false;
  @autoreleasepool {
    std::lock_guard lock(impl_->mutex);
    std::error_code ec;
    const auto p = PathFromUtf8(output_mp4_path);
    std::filesystem::create_directories(p.parent_path(), ec);
    std::filesystem::remove(p, ec);

    AVCaptureSession* session = [[AVCaptureSession alloc] init];
    if ([session canSetSessionPreset:AVCaptureSessionPresetHigh]) {
      session.sessionPreset = AVCaptureSessionPresetHigh;
    }
    AVCaptureScreenInput* input =
        [[AVCaptureScreenInput alloc] initWithDisplayID:CGMainDisplayID()];
    if (!input) {
      LOG_ERROR("ScreenVideoRecorder: failed to create AVCaptureScreenInput");
      return false;
    }
    input.minFrameDuration = CMTimeMake(1, 20);
    input.capturesCursor = YES;
    input.capturesMouseClicks = YES;
    if (![session canAddInput:input]) {
      LOG_ERROR("ScreenVideoRecorder: cannot add screen input");
      return false;
    }
    [session addInput:input];

    AVCaptureMovieFileOutput* output = [[AVCaptureMovieFileOutput alloc] init];
    if (![session canAddOutput:output]) {
      LOG_ERROR("ScreenVideoRecorder: cannot add movie output");
      return false;
    }
    [session addOutput:output];

    if (AVCaptureConnection* conn = [output connectionWithMediaType:AVMediaTypeVideo]) {
      if ([output respondsToSelector:@selector(setOutputSettings:forConnection:)]) {
        NSDictionary* settings = @{
          AVVideoCodecKey : AVVideoCodecTypeH264,
        };
        [output setOutputSettings:settings forConnection:conn];
      }
    }

    impl_->on_done = [this, on_finished = std::move(on_finished)](
                         std::string path, bool ok) {
      recording_.store(false, std::memory_order_release);
      if (on_finished) on_finished(path, ok);
    };
    YunDeskMovieDelegate* delegate = [[YunDeskMovieDelegate alloc] init];
    delegate.callback = &impl_->on_done;

    impl_->session = session;
    impl_->output = output;
    impl_->delegate = delegate;
    output_path_ = output_mp4_path;
    started_at_ = std::chrono::steady_clock::now();
    recording_.store(true, std::memory_order_release);

    [session startRunning];
    NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:output_mp4_path.c_str()]];
    [output startRecordingToOutputFileURL:url recordingDelegate:delegate];
    return true;
  }
}

void ScreenVideoRecorder::Stop() {
  @autoreleasepool {
    std::lock_guard lock(impl_->mutex);
    if (impl_->output && impl_->output.isRecording) {
      [impl_->output stopRecording];
    }
    if (impl_->session && impl_->session.isRunning) {
      [impl_->session stopRunning];
    }
    impl_->session = nil;
    impl_->output = nil;
    recording_.store(false, std::memory_order_release);
  }
}

int ScreenVideoRecorder::ElapsedSeconds() const {
  if (!recording_.load(std::memory_order_acquire)) return 0;
  const auto sec = std::chrono::duration_cast<std::chrono::seconds>(
      std::chrono::steady_clock::now() - started_at_).count();
  return static_cast<int>(sec < 0 ? 0 : sec);
}

std::string ScreenVideoRecorder::OutputPath() const { return output_path_; }

}  // namespace crossdesk

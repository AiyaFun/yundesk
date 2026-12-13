#include "features/chat/video_recorder.h"

namespace crossdesk {

struct ScreenVideoRecorder::Impl {};

ScreenVideoRecorder::ScreenVideoRecorder() : impl_(std::make_unique<Impl>()) {}
ScreenVideoRecorder::~ScreenVideoRecorder() = default;

bool ScreenVideoRecorder::Start(const std::string&, OnFinished) { return false; }
void ScreenVideoRecorder::Stop() { recording_.store(false, std::memory_order_release); }
int ScreenVideoRecorder::ElapsedSeconds() const { return 0; }
std::string ScreenVideoRecorder::OutputPath() const { return output_path_; }

}  // namespace crossdesk

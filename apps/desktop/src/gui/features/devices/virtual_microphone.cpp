#include "virtual_microphone.h"

#ifndef __OHOS__
#include <SDL3/SDL_audio.h>

#include <string_view>
#include <utility>

#include "rd_log.h"
#endif

namespace crossdesk {

#ifndef __OHOS__
namespace {

constexpr int kSampleRate = 48000;
constexpr int kMaxQueueBytes = kSampleRate * sizeof(std::int16_t) / 4;

bool IsVirtualCable(std::string_view name) {
#if defined(__APPLE__)
  return name == "CrossDesk Microphone";
#elif defined(_WIN32)
  return name == "CABLE Input (VB-Audio Virtual Cable)" || name == "CABLE Input";
#else
  return false;
#endif
}

// Look up a physical device explicitly. Opening the default playback device
// would route speech to the host's speakers and follow output-device changes.
SDL_AudioDeviceID FindVirtualCable() {
  int count = 0;
  auto* devices = SDL_GetAudioPlaybackDevices(&count);
  SDL_AudioDeviceID match = 0;
  for (int i = 0; i < count; ++i) {
    const char* name = SDL_GetAudioDeviceName(devices[i]);
    if (name && IsVirtualCable(name)) {
      match = devices[i];
      break;
    }
  }
  SDL_free(devices);
  return match;
}

}  // namespace
#endif

VirtualMicrophone::VirtualMicrophone() = default;

VirtualMicrophone::~VirtualMicrophone() { Close(); }

bool VirtualMicrophone::Open() {
#ifdef __OHOS__
  return false;
#else
  {
    std::lock_guard lock(mutex_);
    if (stream_) return true;
  }
  // Never hold mutex_ across blocking CoreAudio/WASAPI open/resume calls.
  const auto device = FindVirtualCable();
  if (!device) {
#ifdef __APPLE__
    LOG_WARN("Core Audio did not publish the bundled CrossDesk Microphone");
#else
    LOG_WARN("Microphone forwarding requires a virtual audio cable on the host");
#endif
    return false;
  }

  SDL_AudioSpec pcm{};
  pcm.format = SDL_AUDIO_S16;
  pcm.channels = 1;
  pcm.freq = kSampleRate;
  SDL_AudioStream* s = SDL_OpenAudioDeviceStream(device, &pcm, nullptr, nullptr);
  if (!s || !SDL_ResumeAudioStreamDevice(s)) {
    LOG_WARN("Cannot open the virtual microphone output: {}", SDL_GetError());
    if (s) SDL_DestroyAudioStream(s);
    return false;
  }
  SDL_AudioStream* extra = nullptr;
  {
    std::lock_guard lock(mutex_);
    if (stream_) {
      extra = s;
    } else {
      stream_ = s;
      physical_device_ = device;
      logical_device_ = SDL_GetAudioStreamDevice(s);
    }
  }
  if (extra) SDL_DestroyAudioStream(extra);
  return true;
#endif
}

bool VirtualMicrophone::Push(const void* pcm, std::size_t bytes) {
#ifdef __OHOS__
  return false;
#else
  if (!pcm || !bytes || bytes % sizeof(std::int16_t) || bytes > kMaxQueueBytes)
    return false;
  SDL_AudioStream* stale = nullptr;
  {
    std::lock_guard lock(mutex_);
    if (!stream_) return false;

    const int queued = SDL_GetAudioStreamQueued(stream_);
    const int length = static_cast<int>(bytes);
    // Drop stale speech if output has stalled.
    bool writable = queued >= 0;
    if (queued > kMaxQueueBytes - length) writable = SDL_ClearAudioStream(stream_);
    if (writable && SDL_PutAudioStreamData(stream_, pcm, length)) return true;
    LOG_WARN("Cannot feed the virtual microphone: {}", SDL_GetError());
    stale = DetachLocked();
  }
  if (stale) SDL_DestroyAudioStream(stale);
  return false;
#endif
}

bool VirtualMicrophone::DeviceRemoved(std::uint32_t device) {
  SDL_AudioStream* stale = nullptr;
  {
    std::lock_guard lock(mutex_);
    if (!stream_ || (device != physical_device_ && device != logical_device_)) return false;
    stale = DetachLocked();
  }
  if (stale) SDL_DestroyAudioStream(stale);
  return true;
}

SDL_AudioStream* VirtualMicrophone::DetachLocked() {
#ifndef __OHOS__
  physical_device_ = 0;
  logical_device_ = 0;
  return std::exchange(stream_, nullptr);
#else
  return nullptr;
#endif
}

void VirtualMicrophone::Close() {
  SDL_AudioStream* stale = nullptr;
  {
    std::lock_guard lock(mutex_);
    stale = DetachLocked();
  }
  if (stale) SDL_DestroyAudioStream(stale);
}

}  // namespace crossdesk

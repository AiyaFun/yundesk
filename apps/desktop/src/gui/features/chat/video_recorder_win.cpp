#include "features/chat/video_recorder.h"

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>

#include <atomic>
#include <cstring>
#include <filesystem>
#include <thread>
#include <vector>

#include "filesystem_utf8.h"
#include "rd_log.h"

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")

namespace crossdesk {

struct ScreenVideoRecorder::Impl {
  std::atomic<bool> stop_requested{false};
  std::thread worker;
};

ScreenVideoRecorder::ScreenVideoRecorder() : impl_(std::make_unique<Impl>()) {}

ScreenVideoRecorder::~ScreenVideoRecorder() { Stop(); }

bool ScreenVideoRecorder::Start(const std::string& output_mp4_path,
                                OnFinished on_finished) {
  if (recording_.load(std::memory_order_acquire)) return false;
  if (impl_->worker.joinable()) impl_->worker.join();

  std::error_code ec;
  const auto p = PathFromUtf8(output_mp4_path);
  std::filesystem::create_directories(p.parent_path(), ec);
  std::filesystem::remove(p, ec);

  output_path_ = output_mp4_path;
  started_at_ = std::chrono::steady_clock::now();
  impl_->stop_requested.store(false, std::memory_order_release);
  recording_.store(true, std::memory_order_release);

  const std::wstring wpath = p.native();
  impl_->worker = std::thread([this, output_mp4_path, wpath,
                               on_finished = std::move(on_finished)]() {
    bool ok = false;
    const HRESULT co_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool mf_ok = SUCCEEDED(MFStartup(MF_VERSION));
    if (mf_ok) {
      int width = GetSystemMetrics(SM_CXSCREEN);
      int height = GetSystemMetrics(SM_CYSCREEN);
      // H.264 requires even dimensions.
      width &= ~1;
      height &= ~1;
      if (width > 1920) {
        height = (height * 1920 / width) & ~1;
        width = 1920;
      }
      constexpr UINT32 kFps = 15;
      constexpr UINT64 kFrameDuration = 10000000ULL / kFps;

      IMFSinkWriter* writer = nullptr;
      IMFMediaType* out_type = nullptr;
      IMFMediaType* in_type = nullptr;
      DWORD stream_index = 0;

      HRESULT hr = MFCreateSinkWriterFromURL(wpath.c_str(), nullptr, nullptr, &writer);
      if (SUCCEEDED(hr)) hr = MFCreateMediaType(&out_type);
      if (SUCCEEDED(hr)) {
        out_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        out_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        out_type->SetUINT32(MF_MT_AVG_BITRATE, 2500000);
        out_type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(out_type, MF_MT_FRAME_SIZE, static_cast<UINT32>(width),
                           static_cast<UINT32>(height));
        MFSetAttributeRatio(out_type, MF_MT_FRAME_RATE, kFps, 1);
        MFSetAttributeRatio(out_type, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        hr = writer->AddStream(out_type, &stream_index);
      }
      if (SUCCEEDED(hr)) hr = MFCreateMediaType(&in_type);
      if (SUCCEEDED(hr)) {
        in_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        in_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        in_type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(in_type, MF_MT_FRAME_SIZE, static_cast<UINT32>(width),
                           static_cast<UINT32>(height));
        MFSetAttributeRatio(in_type, MF_MT_FRAME_RATE, kFps, 1);
        MFSetAttributeRatio(in_type, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        hr = writer->SetInputMediaType(stream_index, in_type, nullptr);
      }
      if (SUCCEEDED(hr)) hr = writer->BeginWriting();

      if (SUCCEEDED(hr)) {
        const int src_w = GetSystemMetrics(SM_CXSCREEN);
        const int src_h = GetSystemMetrics(SM_CYSCREEN);
        HDC screen_dc = GetDC(nullptr);
        HDC mem_dc = CreateCompatibleDC(screen_dc);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = width;
        bmi.bmiHeader.biHeight = height;  // bottom-up matches MF RGB32
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* dib_bits = nullptr;
        HBITMAP dib = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, &dib_bits, nullptr, 0);
        HGDIOBJ old_obj = SelectObject(mem_dc, dib);
        SetStretchBltMode(mem_dc, HALFTONE);

        const DWORD buf_bytes = static_cast<DWORD>(width) * static_cast<DWORD>(height) * 4u;
        LONGLONG rt_start = 0;
        bool any_frame = false;

        while (!impl_->stop_requested.load(std::memory_order_acquire)) {
          const auto t0 = std::chrono::steady_clock::now();
          if (src_w == width && src_h == height) {
            BitBlt(mem_dc, 0, 0, width, height, screen_dc, 0, 0, SRCCOPY);
          } else {
            StretchBlt(mem_dc, 0, 0, width, height, screen_dc, 0, 0, src_w, src_h, SRCCOPY);
          }

          IMFSample* sample = nullptr;
          IMFMediaBuffer* buffer = nullptr;
          if (SUCCEEDED(MFCreateMemoryBuffer(buf_bytes, &buffer))) {
            BYTE* dst = nullptr;
            if (SUCCEEDED(buffer->Lock(&dst, nullptr, nullptr))) {
              std::memcpy(dst, dib_bits, buf_bytes);
              buffer->Unlock();
              buffer->SetCurrentLength(buf_bytes);
              if (SUCCEEDED(MFCreateSample(&sample))) {
                sample->AddBuffer(buffer);
                sample->SetSampleTime(rt_start);
                sample->SetSampleDuration(static_cast<LONGLONG>(kFrameDuration));
                if (SUCCEEDED(writer->WriteSample(stream_index, sample))) {
                  any_frame = true;
                  rt_start += static_cast<LONGLONG>(kFrameDuration);
                }
                sample->Release();
              }
            }
            buffer->Release();
          }

          const auto elapsed = std::chrono::steady_clock::now() - t0;
          const auto target = std::chrono::milliseconds(1000 / kFps);
          if (elapsed < target) {
            std::this_thread::sleep_for(target - elapsed);
          }
        }

        SelectObject(mem_dc, old_obj);
        DeleteObject(dib);
        DeleteDC(mem_dc);
        ReleaseDC(nullptr, screen_dc);
        if (any_frame && SUCCEEDED(writer->Finalize())) {
          ok = true;
        }
      }

      if (in_type) in_type->Release();
      if (out_type) out_type->Release();
      if (writer) writer->Release();
      MFShutdown();
    }
    if (SUCCEEDED(co_hr)) CoUninitialize();
    recording_.store(false, std::memory_order_release);
    if (on_finished) on_finished(output_mp4_path, ok);
  });
  return true;
}

void ScreenVideoRecorder::Stop() {
  impl_->stop_requested.store(true, std::memory_order_release);
  if (impl_->worker.joinable()) {
    impl_->worker.join();
  }
  recording_.store(false, std::memory_order_release);
}

int ScreenVideoRecorder::ElapsedSeconds() const {
  if (!recording_.load(std::memory_order_acquire)) return 0;
  const auto sec = std::chrono::duration_cast<std::chrono::seconds>(
      std::chrono::steady_clock::now() - started_at_).count();
  return static_cast<int>(sec < 0 ? 0 : sec);
}

std::string ScreenVideoRecorder::OutputPath() const { return output_path_; }

}  // namespace crossdesk

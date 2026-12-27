#include "platform/windows/capture/video_io.h"

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propvarutil.h>
#include <wrl/client.h>

#include <cmath>
#include <cstring>
#include <filesystem>

#include "filesystem_utf8.h"
#include "rd_log.h"

namespace crossdesk {
namespace capture {

namespace {

using Microsoft::WRL::ComPtr;

constexpr double kTicks = 1e7;  // Media Foundation counts in 100 ns
constexpr DWORD kVideo = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);

LONGLONG Ticks(double seconds) { return static_cast<LONGLONG>(std::llround(seconds * kTicks)); }

Picture Scale(const Picture& picture, int width, int height) {
  if (picture.width == width && picture.height == height) return picture;
  Canvas source(picture.width, picture.height);
  Canvas target(width, height);
  if (!source.Valid() || !target.Valid()) return {};
  source.Put(picture, 0, 0);
  SetStretchBltMode(target.Dc(), HALFTONE);
  SetBrushOrgEx(target.Dc(), 0, 0, nullptr);
  StretchBlt(target.Dc(), 0, 0, width, height, source.Dc(), 0, 0, picture.width, picture.height, SRCCOPY);
  return target.Take();
}

ComPtr<IMFMediaType> VideoType(const GUID& subtype, int width, int height, int fps) {
  ComPtr<IMFMediaType> type;
  if (FAILED(MFCreateMediaType(&type))) return nullptr;
  type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  type->SetGUID(MF_MT_SUBTYPE, subtype);
  type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
  MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(width), static_cast<UINT32>(height));
  MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(fps), 1);
  MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
  return type;
}

}  // namespace

MediaThread::MediaThread() {
  com_ = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
  media_ = SUCCEEDED(MFStartup(MF_VERSION));
}
MediaThread::~MediaThread() {
  if (media_) MFShutdown();
  if (com_) CoUninitialize();
}

// --------------------------------------------------------------------- writing

struct VideoWriter::Impl {
  ComPtr<IMFSinkWriter> writer;
  DWORD stream = 0;
  int width = 0;
  int height = 0;

  bool Start(const std::wstring& path, double bits_per_second, int fps, bool hardware) {
    writer.Reset();
    ComPtr<IMFAttributes> attributes;
    if (SUCCEEDED(MFCreateAttributes(&attributes, 1)) && hardware) {
      attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    }
    const auto encoded = VideoType(MFVideoFormat_H264, width, height, fps);
    const auto pictures = VideoType(MFVideoFormat_RGB32, width, height, fps);
    if (!encoded || !pictures) return false;
    encoded->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(bits_per_second));
    HRESULT hr = MFCreateSinkWriterFromURL(path.c_str(), nullptr, attributes.Get(), &writer);
    if (SUCCEEDED(hr)) hr = writer->AddStream(encoded.Get(), &stream);
    if (SUCCEEDED(hr)) hr = writer->SetInputMediaType(stream, pictures.Get(), nullptr);
    if (SUCCEEDED(hr)) hr = writer->BeginWriting();
    if (FAILED(hr)) {
      LOG_WARN("Video writer ({}): {:#x}", hardware ? "hardware" : "software", static_cast<uint32_t>(hr));
      writer.Reset();
    }
    return SUCCEEDED(hr);
  }
};

VideoWriter::VideoWriter() : impl_(std::make_unique<Impl>()) {}
VideoWriter::~VideoWriter() = default;

bool VideoWriter::Open(const std::string& path, int width, int height, double bits_per_second, int fps) {
  impl_->width = width / 2 * 2;  // the encoder takes even numbers only
  impl_->height = height / 2 * 2;
  if (impl_->width < 16 || impl_->height < 16) return false;
  const auto file = PathFromUtf8(path);
  std::error_code error;
  std::filesystem::create_directories(file.parent_path(), error);
  if (impl_->Start(file.wstring(), bits_per_second, fps, true)) return true;
  // Graphics cards refuse some sizes; the encoder of Windows takes them.
  std::filesystem::remove(file, error);
  return impl_->Start(file.wstring(), bits_per_second, fps, false);
}

bool VideoWriter::Add(const Picture& picture, double time, double duration) {
  if (!impl_->writer) return false;
  const Picture scaled = picture.width == impl_->width && picture.height == impl_->height
                             ? Picture()
                             : Scale(picture, impl_->width, impl_->height);
  const Picture& frame = scaled.Empty() ? picture : scaled;
  if (frame.Empty() || frame.width != impl_->width) return false;
  const size_t row = static_cast<size_t>(frame.width) * 4;
  const DWORD size = static_cast<DWORD>(row * frame.height);
  ComPtr<IMFMediaBuffer> buffer;
  ComPtr<IMFSample> sample;
  BYTE* data = nullptr;
  if (FAILED(MFCreateMemoryBuffer(size, &buffer)) || FAILED(buffer->Lock(&data, nullptr, nullptr))) {
    return false;
  }
  // RGB pictures in Media Foundation begin with the bottom row.
  for (int y = 0; y < frame.height; ++y) {
    std::memcpy(data + row * y, frame.pixels.data() + row * (frame.height - 1 - y), row);
  }
  buffer->Unlock();
  buffer->SetCurrentLength(size);
  return SUCCEEDED(MFCreateSample(&sample)) && SUCCEEDED(sample->AddBuffer(buffer.Get())) &&
         SUCCEEDED(sample->SetSampleTime(Ticks(time))) &&
         SUCCEEDED(sample->SetSampleDuration(Ticks(duration))) &&
         SUCCEEDED(impl_->writer->WriteSample(impl_->stream, sample.Get()));
}

bool VideoWriter::Finish() {
  if (!impl_->writer) return false;
  const HRESULT hr = impl_->writer->Finalize();
  impl_->writer.Reset();
  if (FAILED(hr)) LOG_WARN("Video writer: the file could not be finished, {:#x}", static_cast<uint32_t>(hr));
  return SUCCEEDED(hr);
}

// --------------------------------------------------------------------- reading

struct VideoReader::Impl {
  ComPtr<IMFSourceReader> reader;
  int width = 0;
  int height = 0;
  int coded_height = 0;  // decoders round up to whole blocks, 1080 to 1088
  LONG stride = 0;
  double duration = 0.0;
  double wanted = 0.0;     // pictures that end before this are passed over
  bool searching = false;

  bool ReadFormat() {
    ComPtr<IMFMediaType> type;
    UINT32 w = 0;
    UINT32 h = 0;
    if (FAILED(reader->GetCurrentMediaType(kVideo, &type)) ||
        FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &w, &h)) || w == 0 || h == 0) {
      return false;
    }
    width = static_cast<int>(w);
    height = coded_height = static_cast<int>(h);
    MFVideoArea area{};
    if (SUCCEEDED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&area),
                                sizeof(area), nullptr)) &&
        area.OffsetX.value == 0 && area.OffsetY.value == 0 && area.Area.cx > 0 && area.Area.cy > 0) {
      width = std::min<int>(width, area.Area.cx);
      height = std::min<int>(height, area.Area.cy);
    }
    UINT32 value = 0;
    LONG standard = 0;
    if (SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &value))) {
      stride = static_cast<LONG>(value);
    } else if (SUCCEEDED(MFGetStrideForBitmapInfoHeader(MFVideoFormat_RGB32.Data1, w, &standard))) {
      stride = standard;
    } else {
      stride = -static_cast<LONG>(w) * 4;
    }
    return true;
  }

  bool Copy(IMFSample* sample, Picture& picture) const {
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) return false;
    picture.width = width;
    picture.height = height;
    const size_t row = static_cast<size_t>(width) * 4;
    picture.pixels.resize(row * height);
    // The two-dimensional view knows where the top row is.
    ComPtr<IMF2DBuffer> flat;
    BYTE* top = nullptr;
    LONG pitch = 0;
    if (SUCCEEDED(buffer.As(&flat)) && SUCCEEDED(flat->Lock2D(&top, &pitch))) {
      for (int y = 0; y < height; ++y) {
        std::memcpy(picture.pixels.data() + row * y, top + static_cast<ptrdiff_t>(pitch) * y, row);
      }
      flat->Unlock2D();
    } else {
      BYTE* data = nullptr;
      DWORD length = 0;
      if (FAILED(buffer->Lock(&data, nullptr, &length))) return false;
      const size_t step = static_cast<size_t>(std::abs(stride));
      const bool enough = step >= row && length >= step * (coded_height - 1) + row;
      for (int y = 0; enough && y < height; ++y) {
        const int from = stride < 0 ? coded_height - 1 - y : y;
        std::memcpy(picture.pixels.data() + row * y, data + step * from, row);
      }
      buffer->Unlock();
      if (!enough) return false;
    }
    for (size_t i = 3; i < picture.pixels.size(); i += 4) picture.pixels[i] = 255;
    return true;
  }
};

VideoReader::VideoReader() : impl_(std::make_unique<Impl>()) {}
VideoReader::~VideoReader() = default;
int VideoReader::Width() const { return impl_->width; }
int VideoReader::Height() const { return impl_->height; }
double VideoReader::Duration() const { return impl_->duration; }

bool VideoReader::Open(const std::string& path) {
  ComPtr<IMFAttributes> attributes;
  if (FAILED(MFCreateAttributes(&attributes, 1))) return false;
  attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
  if (FAILED(MFCreateSourceReaderFromURL(PathFromUtf8(path).wstring().c_str(), attributes.Get(),
                                         &impl_->reader))) {
    return false;
  }
  impl_->reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
  impl_->reader->SetStreamSelection(kVideo, TRUE);
  ComPtr<IMFMediaType> type;
  if (FAILED(MFCreateMediaType(&type))) return false;
  type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
  if (FAILED(impl_->reader->SetCurrentMediaType(kVideo, nullptr, type.Get())) || !impl_->ReadFormat()) {
    return false;
  }
  PROPVARIANT length;
  PropVariantInit(&length);
  if (SUCCEEDED(impl_->reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE),
                                                        MF_PD_DURATION, &length))) {
    impl_->duration = static_cast<double>(length.uhVal.QuadPart) / kTicks;
  }
  PropVariantClear(&length);
  return impl_->duration > 0.0;
}

bool VideoReader::Seek(double time) {
  if (!impl_->reader) return false;
  PROPVARIANT position;
  PropVariantInit(&position);
  position.vt = VT_I8;
  position.hVal.QuadPart = Ticks(std::max(0.0, time));
  const HRESULT hr = impl_->reader->SetCurrentPosition(GUID_NULL, position);
  PropVariantClear(&position);
  // It goes to the key frame before; Next passes over what is too early.
  impl_->wanted = time;
  impl_->searching = true;
  return SUCCEEDED(hr);
}

bool VideoReader::Next(Picture& picture, double& time) {
  if (!impl_->reader) return false;
  ComPtr<IMFSample> last;
  double last_time = 0.0;
  for (;;) {
    DWORD flags = 0;
    LONGLONG at = 0;
    ComPtr<IMFSample> sample;
    if (FAILED(impl_->reader->ReadSample(kVideo, 0, nullptr, &flags, &at, &sample)) ||
        (flags & MF_SOURCE_READERF_ERROR)) {
      return false;
    }
    if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) && !impl_->ReadFormat()) return false;
    const bool ended = (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0;
    if (sample) {
      LONGLONG length = 0;
      sample->GetSampleDuration(&length);
      last = sample;
      last_time = at / kTicks;
      const double until = (at + std::max<LONGLONG>(length, 1)) / kTicks;
      if (impl_->searching && !ended && until <= impl_->wanted + 1e-4) continue;
    } else if (!ended) {
      continue;  // a gap in the stream
    }
    // While searching, the end of the file means its last picture.
    if (ended && !(impl_->searching && last)) return false;
    impl_->searching = false;
    time = last_time;
    return last && impl_->Copy(last.Get(), picture);
  }
}

// ------------------------------------------------------------------- exporting

namespace {

// The end is cut: the rest is copied as it is, at once and without any loss.
bool CopyBeginning(const std::string& source, const std::string& target, double end,
                   std::atomic<double>& progress, const std::atomic<bool>& cancelled) {
  ComPtr<IMFSourceReader> reader;
  ComPtr<IMFSinkWriter> writer;
  ComPtr<IMFMediaType> type;
  DWORD stream = 0;
  if (FAILED(MFCreateSourceReaderFromURL(PathFromUtf8(source).wstring().c_str(), nullptr, &reader))) {
    return false;
  }
  reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
  reader->SetStreamSelection(kVideo, TRUE);
  if (FAILED(reader->GetNativeMediaType(kVideo, 0, &type)) ||
      FAILED(reader->SetCurrentMediaType(kVideo, nullptr, type.Get())) ||
      FAILED(MFCreateSinkWriterFromURL(PathFromUtf8(target).wstring().c_str(), nullptr, nullptr, &writer)) ||
      FAILED(writer->AddStream(type.Get(), &stream)) ||
      FAILED(writer->SetInputMediaType(stream, type.Get(), nullptr)) || FAILED(writer->BeginWriting())) {
    return false;
  }
  while (!cancelled) {
    DWORD flags = 0;
    LONGLONG at = 0;
    ComPtr<IMFSample> sample;
    if (FAILED(reader->ReadSample(kVideo, 0, nullptr, &flags, &at, &sample)) ||
        (flags & MF_SOURCE_READERF_ERROR)) {
      return false;
    }
    if (sample) {
      if (at >= Ticks(end)) break;
      if (FAILED(writer->WriteSample(stream, sample.Get()))) return false;
      progress = std::clamp(at / kTicks / std::max(0.001, end), 0.0, 1.0);
    }
    if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
  }
  return !cancelled && SUCCEEDED(writer->Finalize());
}

bool EncodePart(const std::string& source, const std::string& target, double start, double end,
                VideoQuality quality, double source_bits_per_second, std::atomic<double>& progress,
                const std::atomic<bool>& cancelled) {
  VideoReader reader;
  if (!reader.Open(source)) return false;
  const VideoPlan plan = PlanVideo(reader.Width(), reader.Height(), source_bits_per_second, quality);
  VideoWriter writer;
  if (!writer.Open(target, plan.width, plan.height, plan.bits_per_second, 30) || !reader.Seek(start)) {
    return false;
  }
  // One picture behind, because its duration is known only with the next one.
  Picture waiting;
  double waiting_time = 0.0;
  bool any = false;
  for (;;) {
    if (cancelled) return false;
    Picture picture;
    double time = 0.0;
    const bool more = reader.Next(picture, time) && time < end;
    if (!waiting.Empty()) {
      const double until = more ? time : end;
      const double from = std::max(waiting_time, start);
      if (until > from) {
        if (!writer.Add(waiting, from - start, until - from)) return false;
        any = true;
      }
      progress = std::clamp((until - start) / std::max(0.001, end - start), 0.0, 1.0);
    }
    if (!more) break;
    waiting = std::move(picture);
    waiting_time = time;
  }
  return any && writer.Finish();
}

}  // namespace

bool ExportVideo(const std::string& source, const std::string& target, double start, double end,
                 VideoQuality quality, double source_bits_per_second, std::atomic<double>& progress,
                 const std::atomic<bool>& cancelled) {
  const bool copies = quality == VideoQuality::Original && start <= 0.0;
  bool done = copies && CopyBeginning(source, target, end, progress, cancelled);
  std::error_code error;
  if (!done && !cancelled) {
    if (copies) std::filesystem::remove(PathFromUtf8(target), error);
    done = EncodePart(source, target, start, end, quality, source_bits_per_second, progress, cancelled);
  }
  if (!done) std::filesystem::remove(PathFromUtf8(target), error);
  return done;
}

}  // namespace capture
}  // namespace crossdesk
